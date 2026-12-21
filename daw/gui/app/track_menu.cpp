// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "track_menu.h"

#include <algorithm>
#include <cctype>
#include <memory>
#include <set>
#include <tuple>
#include <utility>
#include <vector>

#include "supple/model/objects.h"
#include "supple/ui/popup.h"
#include "supple/ui/text_field.h"
#include "supple/views/modulation_words.h"
#include "supple/views/object_name.h"
#include "supple/views/track_layout.h"

namespace supple::gui {

Status removeTracks(cmd::Dispatcher& dispatcher, const model::Session& session,
                    const std::vector<std::string>& tracks, json::Value* warnings) {
    // Deepest first: a folder can go once its children have.
    std::vector<std::pair<int, model::Id>> order;
    for (const std::string& text : tracks) {
        const auto id = model::Id::parse(text);
        if (!id || *id == model::kMaster || !session.tracks.find(*id)) continue;
        int depth = 0;
        for (const model::Track* t = session.tracks.find(*id); t && t->parent;
             t = session.tracks.find(*t->parent))
            ++depth;
        order.emplace_back(depth, *id);
    }
    if (order.empty()) return {};
    std::stable_sort(order.begin(), order.end(),
                     [](const auto& a, const auto& b) { return a.first > b.first; });
    const cmd::Origin origin{cmd::Origin::Type::Ui, "gui", {}};
    auto r = dispatcher.transact("Remove tracks", origin, [&]() -> Result<json::Value> {
        for (const auto& [depth, id] : order) {
            auto args = json::Value::object({{"track", id.str()}});
            auto one = dispatcher.execute({"track.remove", std::move(args), origin});
            // Its Notes modules left playing their rack's channel would loop
            // a modulation: said in the GUI's words.
            if (!one) return views::modulationRefusal(session, "track.remove", one.error());
            if (warnings) views::collectWarnings(*warnings, *one);
        }
        return json::Value::object();
    });
    if (!r) return std::move(r).error();
    return {};
}

Result<std::vector<std::string>> duplicateTracks(cmd::Dispatcher& dispatcher,
                                                 const model::Session& session,
                                                 const std::vector<std::string>& tracks,
                                                 std::string* note) {
    json::Value ids = json::Value::array();
    for (const std::string& text : tracks) {
        const auto id = model::Id::parse(text);
        const model::Track* t = id ? session.tracks.find(*id) : nullptr;
        if (t && t->type != model::StripType::Master) ids.push_back(text);
    }
    std::vector<std::string> copies;
    if (ids.asArray().empty()) return copies;
    auto args = json::Value::object({{"tracks", std::move(ids)}});
    auto r = dispatcher.execute(
        {"track.duplicate", std::move(args), {cmd::Origin::Type::Ui, "gui", {}}});
    if (!r) return views::modulationRefusal(session, "track.duplicate", r.error());
    if (note) *note = views::modulationNote(session, "track.duplicate", *r);
    for (const json::Value& id : (*r)["tracks"].asArray()) copies.push_back(id.asString());
    return copies;
}

void TrackMenu::commit(std::string_view command, json::Value args) const {
    auto r = dispatcher.execute(
        {std::string(command), std::move(args), {cmd::Origin::Type::Ui, "gui", {}}});
    if (!r && onError) onError(r.error().toString());
}

// Move the selected roots only. A selected buss already carries its descendants.
static std::vector<model::Id> selectedRoots(const model::Session& s,
                                            const std::vector<std::string>& selection) {
    std::set<model::Id> ids;
    for (const auto& text : selection)
        if (auto id = model::Id::parse(text)) ids.insert(*id);
    std::vector<model::Id> roots;
    for (auto id : views::stripOrder(s)) {
        if (!ids.contains(id)) continue;
        const auto* track = s.tracks.find(id);
        if (!track->parent) continue;
        while (track->parent && !ids.contains(*track->parent))
            track = s.tracks.find(*track->parent);
        if (!track->parent || s.tracks.find(*track->parent)->type == model::StripType::Master)
            roots.push_back(id);
    }
    return roots;
}

void TrackMenu::moveTracks(std::vector<model::Id> tracks, model::Id target,
                           std::optional<std::string> newName,
                           std::optional<model::Id> after) const {
    // A copy: the commands below replace the head, and the places are the ones before them.
    const auto s = app.head();
    const auto* dest = s.tracks.find(target);
    if (!dest || tracks.empty()) return;
    const cmd::Origin origin{cmd::Origin::Type::Ui, "gui", {}};
    const char* label = newName ? "Group into new buss"
                        : after ? "Move out of buss"
                                : "Move to buss";
    auto result = dispatcher.transact(label, origin, [&]() -> Result<json::Value> {
        auto position = [&](model::Id id) {
            return static_cast<std::int64_t>(
                std::find(dest->children.begin(), dest->children.end(), id) -
                dest->children.begin());
        };
        if (newName) {
            auto args = json::Value::object({{"type", "buss"},
                                             {"name", *newName},
                                             {"parent", target.str()},
                                             {"index", position(tracks.front())}});
            auto added = dispatcher.execute({"track.add", std::move(args), origin});
            if (!added) return std::move(added).error();
            target = *model::Id::parse((*added)["track"].asString());
        } else {
            // Reveal the moved tracks, including a destination inside a folded buss.
            for (auto id = std::optional{target}; id; id = s.tracks.find(*id)->parent) {
                const auto* t = s.tracks.find(*id);
                if (t->type != model::StripType::Buss || t->folderCompact != 2) continue;
                auto args = json::Value::object({{"track", id->str()}, {"collapsed", false}});
                SUPPLE_TRY(dispatcher.execute({"track.set", std::move(args), origin}));
            }
        }
        auto index = after ? position(*after) + 1 : 0;
        for (auto id : tracks) {
            const auto* track = s.tracks.find(id);
            if (!track)
                return Error("gui.track.missing", "The selected track no longer exists.", "/track",
                             "Select the tracks again");
            if (track->parent == target) continue;
            if (!newName && track->parentSend.enabled) {
                for (const auto& entry : s.routes) {
                    const auto& r = *entry.value;
                    if (r.from.track != id || r.to.track != target || r.to.fx || r.midi) continue;
                    if (!r.channels.to.empty() &&
                        std::none_of(r.channels.to.begin(), r.channels.to.end(),
                                     [](int ch) { return ch <= 2; }))
                        continue;
                    if (!r.channels.from.empty() &&
                        std::none_of(r.channels.from.begin(), r.channels.from.end(),
                                     [](int ch) { return ch <= 2; }))
                        continue;
                    return Error("gui.track.double_send",
                                 model::trackLabel(s, id) + " already sends to " +
                                     model::trackLabel(s, target) +
                                     ". Remove that send or turn off the main output first.",
                                 "/parent", "Check the routing matrix");
                }
            }
            auto args = json::Value::object({{"track", id.str()}, {"parent", target.str()}});
            if (after) args["index"] = index++;
            SUPPLE_TRY(dispatcher.execute({"track.move", std::move(args), origin}));
        }
        return json::Value::object();
    });
    if (!result) {
        if (onError) onError(result.error().message);
        return;
    }
    if (select) {
        std::vector<std::string> ids;
        if (newName)
            ids.push_back(target.str());
        else
            for (auto id : tracks) ids.push_back(id.str());
        select(std::move(ids));
    }
}

void TrackMenu::bussItems(std::vector<ui::MenuItem>& items, model::Id track,
                          ui::Rect anchor) const {
    const auto& s = app.head();
    const auto* t = s.tracks.find(track);
    if (!t->parent) return;
    auto chosen = selection ? selection() : std::vector<std::string>{};
    if (std::find(chosen.begin(), chosen.end(), track.str()) == chosen.end())
        chosen = {track.str()};
    auto tracks = selectedRoots(s, chosen);
    if (tracks.empty()) return;
    const auto parent = *s.tracks.find(tracks.front())->parent;
    const bool siblings = std::all_of(tracks.begin(), tracks.end(),
                                      [&](auto id) { return s.tracks.find(id)->parent == parent; });
    items.push_back({"Group into new buss…",
                     "",
                     [this, tracks, parent, anchor] {
                         auto field = std::make_unique<ui::TextField>(
                             "track.buss.name",
                             model::nextTrackName(app.head(), model::StripType::Buss));
                         auto* input = field.get();
                         input->layout.width = ui::SizeRule::fixed(240);
                         input->layout.height = ui::SizeRule::fixed(28);
                         input->onSubmit = [this, tracks, parent](const std::string& name) {
                             moveTracks(tracks, parent, name, {});
                             root.closePopup();
                         };
                         input->onCancel = [this] { root.closePopup(); };
                         root.openPopup(std::move(field), anchor);
                         input->selectAll();
                         root.focus(input);
                     },
                     siblings,
                     false,
                     false,
                     {},
                     ui::Icon::Folder});
    std::vector<ui::MenuItem> destinations;
    for (auto id : views::stripOrder(s)) {
        const auto* b = s.tracks.find(id);
        if (b->type != model::StripType::Buss || (siblings && id == parent)) continue;
        auto p = std::optional{id};
        std::string path = model::trackLabel(s, id);
        while (p && std::find(tracks.begin(), tracks.end(), *p) == tracks.end()) {
            p = s.tracks.find(*p)->parent;
            if (p && *p != model::kMaster) path = model::trackLabel(s, *p) + " / " + path;
        }
        if (p) continue;
        destinations.push_back({path, "", [this, tracks, id] { moveTracks(tracks, id, {}, {}); }});
    }
    if (!destinations.empty())
        items.push_back({"Move to buss…",
                         "",
                         [this, anchor, choices = std::move(destinations)]() mutable {
                             root.openPopup(ui::makeMenu("track.buss.targets", std::move(choices),
                                                         [this] { root.closePopup(); }),
                                            anchor);
                         },
                         true,
                         false,
                         false,
                         {},
                         ui::Icon::Routing});
    if (auto outer = s.tracks.find(parent)->parent; siblings && outer)
        items.push_back({"Move out of buss",
                         "",
                         [this, tracks, parent, outer] { moveTracks(tracks, *outer, {}, parent); },
                         true,
                         false,
                         false,
                         {},
                         ui::Icon::Previous});
    if (!t->children.empty()) {
        const bool folded = t->folderCompact == 2;
        items.push_back({folded ? "Expand buss" : "Collapse buss",
                         "",
                         [this, track, folded] {
                             commit("track.set", json::Value::object({{"track", track.str()},
                                                                      {"collapsed", !folded}}));
                         },
                         true,
                         false,
                         false,
                         {},
                         folded ? ui::Icon::Next : ui::Icon::Down});
        items.push_back({"Ungroup tracks",
                         "",
                         [this, track] {
                             const auto* buss = app.head().tracks.find(track);
                             if (buss && buss->parent)
                                 moveTracks(buss->children, *buss->parent, {}, track);
                         },
                         true,
                         false,
                         false,
                         {},
                         ui::Icon::Split});
    }
}

void TrackMenu::open(const model::Id& track, const ui::Rect& anchor,
                     std::function<void()> rename) const {
    if (!app.head().tracks.find(track)) return;
    std::vector<ui::MenuItem> items;
    ui::MenuItem m;
    m.icon = ui::Icon::Edit;
    m.label = "Rename";
    m.run = [this, track, anchor, rename] {
        if (rename)
            rename();
        else
            openRename(track, anchor);
    };
    items.push_back(std::move(m));
    m = {};
    m.icon = ui::Icon::Theme;
    m.label = "Color…";
    m.run = [this, track, anchor] { (void)openColors(track, anchor); };
    items.push_back(std::move(m));
    if (app.head().tracks.find(track)->type == model::StripType::Channel) {
        m = {};
        m.icon = ui::Icon::Clock;
        m.label = "Timebase…";
        m.run = [this, track, anchor] { openTimebase(track, anchor); };
        items.push_back(std::move(m));
    }
    if (const auto* t = app.head().tracks.find(track); t->type == model::StripType::Channel) {
        m = {};
        const bool frozen = t->freeze.has_value();
        m.icon = ui::Icon::Freeze;
        m.label = frozen ? "Unfreeze" : "Freeze";
        m.run = [this, track, frozen] {
            auto args = json::Value::object({{"track", track.str()}});
            if (!frozen) args["job"] = true;
            commit(frozen ? "track.unfreeze" : "track.freeze", std::move(args));
        };
        items.push_back(std::move(m));
    }
    m = {};
    m.icon = ui::Icon::Routing;
    m.label = "Channels…";
    m.run = [this, track, anchor] { openChannels(track, anchor); };
    items.push_back(std::move(m));
    m = {};
    m.icon = ui::Icon::Group;
    m.label = "Groups…";
    m.run = [this, track, anchor] {
        auto selected = selection ? selection() : std::vector<std::string>{};
        if (std::find(selected.begin(), selected.end(), track.str()) == selected.end())
            selected = {track.str()};
        openGroups(std::move(selected), anchor);
    };
    items.push_back(std::move(m));
    bussItems(items, track, anchor);
    // A channel's racks (ADR-0062): the window on its first, or a new one.
    if (action && app.head().tracks.find(track)->type == model::StripType::Channel) {
        bool hasRack = false;
        for (const auto& e : app.head().racks) hasRack = hasRack || e.value->track == track;
        items.push_back({"", "", {}, true, true});
        if (hasRack) {
            items.push_back({"Show rack", "", [this, track] { action("ui.rack.show", track); }});
            items.back().icon = ui::Icon::Rack;
        }
        items.push_back({hasRack ? "Add another rack" : "Add rack", "",
                         [this, track] { action("ui.rack.add", track); }});
        items.back().icon = ui::Icon::Plus;
    }
    items.push_back({"", "", {}, true, true});  // separator
    // Duplicate and Delete: the whole selection when the track is part of it.
    std::vector<std::string> doomed{track.str()};
    if (selection) {
        auto selected = selection();
        if (std::find(selected.begin(), selected.end(), track.str()) != selected.end())
            doomed = std::move(selected);
    }
    std::vector<std::string> copied = doomed;
    std::erase_if(copied, [&](const std::string& text) {
        const auto id = model::Id::parse(text);
        const model::Track* t = id ? app.head().tracks.find(*id) : nullptr;
        return !t || t->type == model::StripType::Master;
    });
    m = {};
    m.label =
        copied.size() > 1 ? "Duplicate " + std::to_string(copied.size()) + " tracks" : "Duplicate";
    m.icon = ui::Icon::Copy;
    m.enabled = !copied.empty();  // masters are not duplicated
    m.run = [this, copied] {
        std::string note;
        auto r = duplicateTracks(dispatcher, app.head(), copied, &note);
        if (!r) {
            if (onError) onError(r.error().message);
            return;
        }
        if (select) select(std::move(*r));
        if (!note.empty() && onNotice) onNotice(note);
    };
    items.push_back(std::move(m));
    std::erase(doomed, model::kMaster.str());
    m = {};
    m.label = doomed.size() > 1 ? "Delete " + std::to_string(doomed.size()) + " tracks" : "Delete";
    m.icon = ui::Icon::Trash;
    m.enabled = !doomed.empty();  // the main master stays
    m.run = [this, doomed] {
        // A route that went with them is named from the session before.
        const model::Session before = app.head();
        json::Value warnings = json::Value::object();
        if (auto r = removeTracks(dispatcher, before, doomed, &warnings); !r) {
            if (onError) onError(r.error().message);
            return;
        }
        if (const std::string note = views::modulationNote(before, "track.remove", warnings);
            !note.empty() && onNotice)
            onNotice(note);
    };
    items.push_back(std::move(m));
    root.openPopup(
        ui::makeMenu("track.menu." + track.str(), std::move(items), [this] { root.closePopup(); }),
        anchor);
}

void TrackMenu::openGroups(std::vector<std::string> tracks, const ui::Rect& anchor) const {
    std::vector<ui::MenuItem> items;
    items.push_back({"Create group from selected tracks…", "", [this, tracks, anchor] {
                         auto field = std::make_unique<ui::TextField>("group.name", "Group");
                         auto* input = field.get();
                         input->layout.width = ui::SizeRule::fixed(240);
                         input->onSubmit = [this, tracks](const std::string& name) {
                             json::Value args = json::Value::object(),
                                         members = json::Value::array();
                             for (const auto& id : tracks) members.push_back(id);
                             args["name"] = name;
                             args["color"] = "teal";
                             args["members"] = std::move(members);
                             commit("group.add", std::move(args));
                             root.closePopup();
                         };
                         input->onCancel = [this] { root.closePopup(); };
                         root.openPopup(std::move(field), anchor);
                         input->selectAll();
                         root.focus(input);
                     }});
    for (const auto& entry : app.head().groups) {
        ui::MenuItem item;
        item.label = views::objectName(app.head(), entry.id);
        item.run = [this, id = entry.id, tracks, anchor] { openGroup(id, tracks, anchor); };
        items.push_back(std::move(item));
    }
    root.openPopup(ui::makeMenu("track.groups", std::move(items), [this] { root.closePopup(); }),
                   anchor);
}
void TrackMenu::openGroup(model::Id id, std::vector<std::string> tracks,
                          const ui::Rect& anchor) const {
    const auto* group = app.head().groups.find(id);
    if (!group) return;
    const auto value = *group;
    std::vector<ui::MenuItem> items;
    auto ref = [id] { return json::Value::object({{"group", id.str()}}); };
    items.push_back(
        {value.active ? "Suspend links" : "Resume links", "", [this, ref, active = value.active] {
             auto args = ref();
             args["active"] = !active;
             commit("group.set", std::move(args));
         }});
    for (bool add : {true, false})
        items.push_back({add ? "Assign selected tracks" : "Remove selected tracks", "",
                         [this, ref, tracks, add, value] {
                             auto members = value.members;
                             for (const auto& text : tracks)
                                 if (auto track = model::Id::parse(text)) {
                                     if (add)
                                         members.push_back(*track);
                                     else
                                         std::erase(members, *track);
                                 }
                             auto args = ref();
                             auto list = json::Value::array();
                             for (auto track : members) list.push_back(track.str());
                             args["members"] = std::move(list);
                             commit("group.members.set", std::move(args));
                         }});
    items.push_back({value.vca ? "Remove VCA fader" : "Add VCA fader", "",
                     [this, ref, present = value.vca.has_value()] {
                         commit(present ? "vca.remove" : "vca.add", ref());
                     }});
    items.push_back({"Rename…", "", [this, ref, value, anchor] {
                         auto field = std::make_unique<ui::TextField>("group.rename", value.name);
                         auto* input = field.get();
                         input->layout.width = ui::SizeRule::fixed(240);
                         input->onSubmit = [this, ref](const std::string& name) {
                             auto args = ref();
                             args["name"] = name;
                             commit("group.set", std::move(args));
                             root.closePopup();
                         };
                         input->onCancel = [this] { root.closePopup(); };
                         root.openPopup(std::move(field), anchor);
                         input->selectAll();
                         root.focus(input);
                     }});
    items.push_back({"Color…", "", [this, ref, anchor] {
                         std::vector<ui::MenuItem> colors;
                         for (auto color : model::kTrackColors)
                             colors.push_back({std::string(color), "", [this, ref, color] {
                                                   auto args = ref();
                                                   args["color"] = std::string(color);
                                                   commit("group.set", std::move(args));
                                               }});
                         root.openPopup(ui::makeMenu("group.colors", std::move(colors),
                                                     [this] { root.closePopup(); }),
                                        anchor);
                     }});
    items.push_back({"Linked attributes…", "", [this, ref, value, anchor] {
                         std::vector<ui::MenuItem> links;
                         for (const char* name : {"volume", "pan", "mute", "solo", "armed",
                                                  "monitor", "selection", "edit"}) {
                             const bool on = std::find(value.links.begin(), value.links.end(),
                                                       name) != value.links.end();
                             ui::MenuItem item;
                             item.label = name;
                             item.checked = on;
                             item.run = [this, ref, value, on, name = std::string(name)] {
                                 auto list = value.links;
                                 if (on)
                                     std::erase(list, name);
                                 else
                                     list.push_back(name);
                                 auto args = ref();
                                 auto array = json::Value::array();
                                 for (const auto& link : list) array.push_back(link);
                                 args["links"] = std::move(array);
                                 commit("group.set", std::move(args));
                             };
                             links.push_back(std::move(item));
                         }
                         root.openPopup(ui::makeMenu("group.links", std::move(links),
                                                     [this] { root.closePopup(); }),
                                        anchor);
                     }});
    items.push_back({"Delete group", "", [this, ref] { commit("group.remove", ref()); }});
    root.openPopup(
        ui::makeMenu("group.menu." + id.str(), std::move(items), [this] { root.closePopup(); }),
        anchor);
}

Status TrackMenu::openColors(const model::Id& track, const ui::Rect& anchor) const {
    const model::Track* tr = app.head().tracks.find(track);
    if (!tr) return Error("track.unknown", "no track " + track.str(), "/track", "use track.list");
    // The whole selection when the track is part of it, as one undo step.
    std::vector<std::string> tracks{track.str()};
    if (selection) {
        auto selected = selection();
        if (std::find(selected.begin(), selected.end(), track.str()) != selected.end())
            tracks = std::move(selected);
    }
    std::vector<ui::MenuItem> items;
    auto pick = [this, tracks](std::string colour) {
        const cmd::Origin origin{cmd::Origin::Type::Ui, "gui", {}};
        auto r = dispatcher.transact("Track color", origin, [&]() -> Result<json::Value> {
            for (const std::string& id : tracks) {
                const auto parsed = model::Id::parse(id);
                if (!parsed || !app.head().tracks.find(*parsed)) continue;  // gone meanwhile
                auto args = json::Value::object({{"track", id}, {"color", colour}});
                auto one = dispatcher.execute({"track.set", std::move(args), origin});
                if (!one) return one;
            }
            return json::Value::object();
        });
        if (!r && onError) onError(r.error().toString());
    };
    for (std::string_view name : model::kTrackColors) {
        ui::MenuItem m;
        m.label = std::string(name);
        m.label[0] = static_cast<char>(std::toupper(static_cast<unsigned char>(m.label[0])));
        m.checked = tr->color == name;
        m.swatch = root.theme().trackColor(name);
        m.run = [pick, colour = std::string(name)] { pick(colour); };
        items.push_back(std::move(m));
    }
    items.push_back({"", "", {}, true, true});  // separator
    ui::MenuItem none;
    none.label = "None";
    none.checked = tr->color.empty();
    none.run = [pick] { pick(""); };
    items.push_back(std::move(none));
    root.openPopup(
        ui::makeMenu("track.color." + track.str(), std::move(items), [this] { root.closePopup(); }),
        anchor, anchor.w > 0 ? ui::Placement::Below : ui::Placement::Center);
    return {};
}

void TrackMenu::openChannels(const model::Id& track, const ui::Rect& anchor) const {
    const model::Track* tr = app.head().tracks.find(track);
    if (!tr) return;
    std::vector<ui::MenuItem> items;
    std::vector<std::pair<std::string, int>> counts = {
        {"Mono (1)", 1},      {"Stereo (2)", 2},    {"4: aux 3/4", 4},
        {"6: aux 3-6", 6},    {"8: aux 3-8", 8},    {"16: aux 3-16", 16},
        {"32: aux 3-32", 32}, {"64: aux 3-64", 64}, {"128: aux 3-128", 128}};
    // A count set elsewhere (a multi-out instrument's, ADR-0021) shows too.
    if (std::none_of(counts.begin(), counts.end(),
                     [&](const auto& c) { return c.second == tr->channels; })) {
        counts.emplace_back(
            std::to_string(tr->channels) + ": aux 3-" + std::to_string(tr->channels), tr->channels);
        std::sort(counts.begin(), counts.end(),
                  [](const auto& x, const auto& y) { return x.second < y.second; });
    }
    for (const auto& [label, count] : counts) {
        ui::MenuItem m;
        m.label = label;
        m.checked = tr->channels == count;
        m.enabled = count >= 2 || tr->type == model::StripType::Channel;
        m.run = [this, track, count] {
            auto args = json::Value::object(
                {{"track", track.str()}, {"channels", static_cast<std::int64_t>(count)}});
            commit("track.set", std::move(args));
        };
        items.push_back(std::move(m));
    }
    root.openPopup(ui::makeMenu("track.channels." + track.str(), std::move(items),
                                [this] { root.closePopup(); }),
                   anchor, anchor.w > 0 ? ui::Placement::Below : ui::Placement::Center);
}

void TrackMenu::openTimebase(const model::Id& track, const ui::Rect& anchor) const {
    const model::Track* tr = app.head().tracks.find(track);
    if (!tr) return;
    std::vector<ui::MenuItem> items;
    for (auto [label, value, name] :
         {std::tuple{"Follow the project", model::TrackTimebase::Project, "project"},
          {"Follow the beat", model::TrackTimebase::Beats, "beats"},
          {"Follow time", model::TrackTimebase::Time, "time"},
          {"Follow the beat (start only)", model::TrackTimebase::BeatsPosition,
           "beats_position"}}) {
        ui::MenuItem m;
        m.label = label;
        m.checked = tr->timebase == value;
        m.run = [this, track, timebase = std::string(name)] {
            auto args = json::Value::object({{"track", track.str()}, {"timebase", timebase}});
            commit("track.set", std::move(args));
        };
        items.push_back(std::move(m));
    }
    root.openPopup(ui::makeMenu("track.timebase." + track.str(), std::move(items),
                                [this] { root.closePopup(); }),
                   anchor, anchor.w > 0 ? ui::Placement::Below : ui::Placement::Center);
}

void TrackMenu::openRename(const model::Id& track, const ui::Rect& anchor) const {
    const model::Track* tr = app.head().tracks.find(track);
    if (!tr) return;
    auto field = std::make_unique<ui::TextField>("track.rename." + track.str(), tr->name);
    ui::TextField* f = field.get();
    f->layout.width = ui::SizeRule::fixed(180);
    f->layout.height = ui::SizeRule::fixed(24);
    f->onSubmit = [this, track](const std::string& text) {
        json::Value args = json::Value::object();
        args["track"] = track.str();
        args["name"] = text;  // a copy: closing destroys the field and its text
        ui::Root& r = root;
        commit("track.set", std::move(args));
        r.closePopup();  // last: it destroys this lambda's field
    };
    f->onCancel = [this] { root.closePopup(); };
    root.openPopup(std::move(field), anchor);
    f->selectAll();
    root.focus(f);
}

}  // namespace supple::gui
