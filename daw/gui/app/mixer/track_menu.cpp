// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "mixer/track_menu.h"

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
#include "supple/views/object_name.h"
#include "supple/views/track_layout.h"

namespace supple::gui {

Status removeTracks(UiCommands& commands, const std::vector<model::Id>& tracks) {
    const model::Session session = commands.app().head();
    // Deepest first: a folder can go once its children have.
    std::vector<std::pair<int, model::Id>> order;
    for (model::Id id : tracks) {
        if (id == model::kMaster || !session.tracks.find(id)) continue;
        int depth = 0;
        for (const model::Track* t = session.tracks.find(id); t && t->parent;
             t = session.tracks.find(*t->parent))
            ++depth;
        order.emplace_back(depth, id);
    }
    if (order.empty()) return {};
    std::stable_sort(order.begin(), order.end(),
                     [](const auto& a, const auto& b) { return a.first > b.first; });
    return commands.tryTransact("Remove tracks", [&]() -> Status {
        for (const auto& [depth, id] : order)
            SUPPLE_TRY(commands.tryRun("track.remove", json::Value::object({{"track", id.str()}})));
        return {};
    });
}

Result<std::vector<model::Id>> duplicateTracks(UiCommands& commands,
                                               const std::vector<model::Id>& tracks) {
    json::Value ids = json::Value::array();
    for (model::Id id : tracks) {
        const model::Track* t = commands.app().head().tracks.find(id);
        if (t && t->type != model::StripType::Master) ids.push_back(id.str());
    }
    if (ids.asArray().empty()) return std::vector<model::Id>{};
    auto r = commands.tryRun("track.duplicate", json::Value::object({{"tracks", std::move(ids)}}));
    if (!r) return std::move(r).error();
    return views::idsIn(*r, "tracks");
}

// Move the selected roots only. A selected buss already carries its descendants.
static std::vector<model::Id> selectedRoots(const model::Session& s,
                                            const std::vector<model::Id>& selection) {
    const std::set<model::Id> ids(selection.begin(), selection.end());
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

std::vector<model::Id> TrackMenu::chosen(model::Id track) const {
    return selection.hasTrack(track) ? selection.tracks() : std::vector{track};
}

bool TrackMenu::moveTracks(std::vector<model::Id> tracks, model::Id target,
                           std::optional<std::string> newName,
                           std::optional<model::Id> after) const {
    // A copy: the commands below replace the head, and the places are the ones before them.
    const auto s = head();
    const auto* dest = s.tracks.find(target);
    if (!dest || tracks.empty()) return false;
    const char* label = newName ? "Group into new buss"
                        : after ? "Move out of buss"
                                : "Move to buss";
    const bool moved = commands.transact(label, [&]() -> Status {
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
            auto added = commands.tryRun("track.add", std::move(args));
            if (!added) return std::move(added).error();
            target = *model::Id::parse((*added)["track"].asString());
        } else {
            // Reveal the moved tracks, including a destination inside a folded buss.
            for (auto id = std::optional{target}; id; id = s.tracks.find(*id)->parent) {
                const auto* t = s.tracks.find(*id);
                if (t->type != model::StripType::Buss || t->folderCompact != 2) continue;
                auto args = json::Value::object({{"track", id->str()}, {"collapsed", false}});
                SUPPLE_TRY(commands.tryRun("track.set", std::move(args)));
            }
        }
        auto index = after ? position(*after) + 1 : 0;
        for (auto id : tracks) {
            const auto* track = s.tracks.find(id);
            if (!track)
                return Error("track.unknown", "The selected track no longer exists.", "/track",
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
            SUPPLE_TRY(commands.tryRun("track.move", std::move(args)));
        }
        return {};
    });
    if (moved) selection.selectTracks(newName ? std::vector{target} : std::move(tracks));
    return moved;
}

void TrackMenu::show(std::string id, std::vector<ui::MenuItem> items,
                     const ui::Rect& anchor) const {
    root.openMenu(std::move(id), std::move(items), anchor,
                  anchor.w > 0 ? ui::Placement::Below : ui::Placement::Center);
}

bool TrackMenu::set(model::Id track, const char* key, json::Value value) const {
    auto args = json::Value::object({{"track", track.str()}});
    args[key] = std::move(value);
    return commands.run("track.set", std::move(args)).has_value();
}

bool TrackMenu::setGroup(model::Id group, const char* key, json::Value value) const {
    auto args = json::Value::object({{"group", group.str()}});
    args[key] = std::move(value);
    return commands.run("group.set", std::move(args)).has_value();
}

void TrackMenu::bussItems(std::vector<ui::MenuItem>& items, model::Id track,
                          ui::Rect anchor) const {
    const auto& s = head();
    const auto* t = s.tracks.find(track);
    if (!t->parent) return;
    auto tracks = selectedRoots(s, chosen(track));
    if (tracks.empty()) return;
    const auto parent = *s.tracks.find(tracks.front())->parent;
    const bool siblings = std::all_of(tracks.begin(), tracks.end(),
                                      [&](auto id) { return s.tracks.find(id)->parent == parent; });
    auto group = [this, tracks, parent, anchor] {
        ui::openTextPrompt(root, {.id = "track.buss.name",
                                  .text = model::nextTrackName(head(), model::StripType::Buss),
                                  .anchor = anchor,
                                  .width = 240,
                                  .height = 28,
                                  .submit = about(commands, parent,
                                                  [this, tracks, now = noteIds(commands.app())](
                                                      model::Id into, const std::string& name) {
                                                      return moveTracks(here(now, tracks), into,
                                                                        name, {});
                                                  })});
    };
    items.push_back({.label = "Group into new buss…",
                     .run = group,
                     .enabled = siblings,
                     .icon = ui::Icon::Folder});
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
        if (p) continue;  // inside what would move
        destinations.push_back(
            {.label = path, .run = [this, tracks, id] { moveTracks(tracks, id, {}, {}); }});
    }
    if (!destinations.empty())
        items.push_back({.label = "Move to buss…",
                         .run =
                             [this, anchor, choices = std::move(destinations)] {
                                 show("track.buss.targets", choices, anchor);
                             },
                         .icon = ui::Icon::Routing});
    if (auto outer = s.tracks.find(parent)->parent; siblings && outer)
        items.push_back(
            {.label = "Move out of buss",
             .run = [this, tracks, parent, outer] { moveTracks(tracks, *outer, {}, parent); },
             .icon = ui::Icon::Previous});
    if (t->children.empty()) return;
    const bool folded = t->folderCompact == 2;
    items.push_back({.label = folded ? "Expand buss" : "Collapse buss",
                     .run = [this, track, folded] { set(track, "collapsed", !folded); },
                     .icon = folded ? ui::Icon::Next : ui::Icon::Down});
    items.push_back({.label = "Ungroup tracks",
                     .run =
                         [this, track] {
                             const auto* buss = head().tracks.find(track);
                             if (buss && buss->parent)
                                 moveTracks(buss->children, *buss->parent, {}, track);
                         },
                     .icon = ui::Icon::Split});
}

void TrackMenu::open(const model::Id& track, const ui::Rect& anchor,
                     std::function<void()> rename) const {
    const model::Track* t = head().tracks.find(track);
    if (!t) return;
    const bool channel = t->type == model::StripType::Channel;
    std::vector<ui::MenuItem> items;
    auto add = [&](std::string label, ui::Icon icon, std::function<void()> run,
                   bool enabled = true) {
        items.push_back(
            {.label = std::move(label), .run = std::move(run), .enabled = enabled, .icon = icon});
    };
    if (!rename) rename = [this, track, anchor] { openRename(track, anchor); };
    add("Rename", ui::Icon::Edit, std::move(rename));
    add("Color…", ui::Icon::Theme, [this, track, anchor] { (void)openColors(track, anchor); });
    if (channel) {
        add("Timebase…", ui::Icon::Clock, [this, track, anchor] { openTimebase(track, anchor); });
        const bool frozen = t->freeze.has_value();
        add(frozen ? "Unfreeze" : "Freeze", ui::Icon::Freeze, [this, track, frozen] {
            auto args = json::Value::object({{"track", track.str()}});
            if (!frozen) args["job"] = true;
            commands.run(frozen ? "track.unfreeze" : "track.freeze", std::move(args));
        });
    }
    add("Channels…", ui::Icon::Routing, [this, track, anchor] { openChannels(track, anchor); });
    add("Groups…", ui::Icon::Group, [this, track, anchor] { openGroups(chosen(track), anchor); });
    bussItems(items, track, anchor);
    // A channel's racks (ADR-0062): the window on its first, or a new one.
    if (action && channel) {
        bool hasRack = false;
        for (const auto& e : head().racks) hasRack = hasRack || e.value->track == track;
        items.push_back(ui::MenuItem::divider());
        if (hasRack)
            add("Show rack", ui::Icon::Rack, [this, track] { action("ui.rack.show", track); });
        add(hasRack ? "Add another rack" : "Add rack", ui::Icon::Plus,
            [this, track] { action("ui.rack.add", track); });
    }
    items.push_back(ui::MenuItem::divider());
    std::vector<model::Id> doomed = chosen(track), copied = doomed;
    std::erase_if(copied, [&](model::Id id) {
        const model::Track* c = head().tracks.find(id);
        return !c || c->type == model::StripType::Master;  // masters are not duplicated
    });
    std::erase(doomed, model::kMaster);  // the main master stays
    auto counted = [](const char* verb, std::size_t n) {
        return n > 1 ? verb + (" " + std::to_string(n) + " tracks") : std::string(verb);
    };
    add(
        counted("Duplicate", copied.size()), ui::Icon::Copy,
        [this, copied] {
            auto r = duplicateTracks(commands, copied);
            if (!r) return commands.notices().error(r.error());
            if (!r->empty()) selection.selectTracks(std::move(*r));
        },
        !copied.empty());
    add(
        counted("Delete", doomed.size()), ui::Icon::Trash,
        [this, doomed] {
            if (auto r = removeTracks(commands, doomed); !r) commands.notices().error(r.error());
        },
        !doomed.empty());
    show("track.menu." + track.str(), std::move(items), anchor);
}

void TrackMenu::openGroups(std::vector<model::Id> tracks, const ui::Rect& anchor) const {
    std::vector<ui::MenuItem> items;
    auto create = [this, tracks, now = noteIds(commands.app())](const std::string& name) {
        auto members = json::Value::array();
        for (model::Id id : here(now, tracks)) members.push_back(id.str());
        auto args = json::Value::object({{"name", name}, {"color", "teal"}});
        args["members"] = std::move(members);
        return commands.run("group.add", std::move(args)).has_value();
    };
    items.push_back({.label = "Create group from selected tracks…", .run = [this, create, anchor] {
                         ui::openTextPrompt(root, {.id = "group.name",
                                                   .text = "Group",
                                                   .anchor = anchor,
                                                   .width = 240,
                                                   .submit = create});
                     }});
    for (const auto& entry : head().groups)
        items.push_back(
            {.label = views::objectName(head(), entry.id),
             .run = [this, id = entry.id, tracks, anchor] { openGroup(id, tracks, anchor); }});
    show("track.groups", std::move(items), anchor);
}

void TrackMenu::openGroup(model::Id id, std::vector<model::Id> tracks,
                          const ui::Rect& anchor) const {
    const auto* group = head().groups.find(id);
    if (!group) return;
    const auto value = *group;
    std::vector<ui::MenuItem> items;
    auto add = [&](std::string label, std::function<void()> run) {
        items.push_back({.label = std::move(label), .run = std::move(run)});
    };
    add(value.active ? "Suspend links" : "Resume links",
        [this, id, active = value.active] { setGroup(id, "active", !active); });
    auto setMembers = [this, id](const std::vector<model::Id>& members) {
        auto list = json::Value::array();
        for (auto track : members) list.push_back(track.str());
        auto args = json::Value::object({{"group", id.str()}});
        args["members"] = std::move(list);
        commands.run("group.members.set", std::move(args));
    };
    auto without = value.members;
    std::erase_if(without, [&](model::Id m) { return std::ranges::count(tracks, m) > 0; });
    auto with = without;
    with.insert(with.end(), tracks.begin(), tracks.end());
    add("Assign selected tracks", [setMembers, with] { setMembers(with); });
    add("Remove selected tracks", [setMembers, without] { setMembers(without); });
    add(value.vca ? "Remove VCA fader" : "Add VCA fader",
        [this, id, present = value.vca.has_value()] {
            commands.run(present ? "vca.remove" : "vca.add",
                         json::Value::object({{"group", id.str()}}));
        });
    add("Rename…", [this, id, name = value.name, anchor] {
        ui::openTextPrompt(
            root, {.id = "group.rename",
                   .text = name,
                   .anchor = anchor,
                   .width = 240,
                   .submit = about(commands, id, [this](model::Id to, const std::string& text) {
                       return setGroup(to, "name", text);
                   })});
    });
    add("Color…", [this, id, anchor] {
        std::vector<ui::MenuItem> colors;
        for (auto color : model::kTrackColors)
            colors.push_back({.label = std::string(color), .run = [this, id, color] {
                                  setGroup(id, "color", std::string(color));
                              }});
        show("group.colors", std::move(colors), anchor);
    });
    add("Linked attributes…", [this, id, value, anchor] {
        std::vector<ui::MenuItem> links;
        for (const char* name :
             {"volume", "pan", "mute", "solo", "armed", "monitor", "selection", "edit"}) {
            const bool on = std::ranges::find(value.links, name) != value.links.end();
            auto next = value.links;
            if (std::erase(next, name) == 0) next.emplace_back(name);
            links.push_back({.label = name,
                             .run =
                                 [this, id, next] {
                                     auto list = json::Value::array();
                                     for (const auto& link : next) list.push_back(link);
                                     setGroup(id, "links", std::move(list));
                                 },
                             .checked = on});
        }
        show("group.links", std::move(links), anchor);
    });
    add("Delete group",
        [this, id] { commands.run("group.remove", json::Value::object({{"group", id.str()}})); });
    show("group.menu." + id.str(), std::move(items), anchor);
}

Status TrackMenu::openColors(const model::Id& track, const ui::Rect& anchor) const {
    const model::Track* tr = head().tracks.find(track);
    if (!tr) return Error("track.unknown", "no track " + track.str(), "/track", "use track.list");
    std::vector<ui::MenuItem> items;
    auto pick = [this, tracks = chosen(track)](const std::string& color) {
        commands.transact("Track color", [&]() -> Status {  // one undo step
            for (model::Id id : tracks) {
                if (!head().tracks.find(id)) continue;  // gone meanwhile
                auto args = json::Value::object({{"track", id.str()}, {"color", color}});
                SUPPLE_TRY(commands.tryRun("track.set", std::move(args)));
            }
            return {};
        });
    };
    for (std::string_view name : model::kTrackColors) {
        std::string label(name);
        label[0] = static_cast<char>(std::toupper(static_cast<unsigned char>(label[0])));
        items.push_back({.label = std::move(label),
                         .run = [pick, color = std::string(name)] { pick(color); },
                         .checked = tr->color == name,
                         .swatch = root.theme().trackColor(name)});
    }
    items.push_back(ui::MenuItem::divider());
    items.push_back({.label = "None", .run = [pick] { pick(""); }, .checked = tr->color.empty()});
    show("track.color." + track.str(), std::move(items), anchor);
    return {};
}

void TrackMenu::openChannels(const model::Id& track, const ui::Rect& anchor) const {
    const model::Track* tr = head().tracks.find(track);
    if (!tr) return;
    std::vector<ui::MenuItem> items;
    std::vector<std::pair<std::string, int>> counts = {
        {"Mono (1)", 1},      {"Stereo (2)", 2},    {"4: aux 3/4", 4},
        {"6: aux 3-6", 6},    {"8: aux 3-8", 8},    {"16: aux 3-16", 16},
        {"32: aux 3-32", 32}, {"64: aux 3-64", 64}, {"128: aux 3-128", 128}};
    // A count set elsewhere (a multi-out instrument's, ADR-0020) shows too.
    if (std::none_of(counts.begin(), counts.end(),
                     [&](const auto& c) { return c.second == tr->channels; })) {
        counts.emplace_back(
            std::to_string(tr->channels) + ": aux 3-" + std::to_string(tr->channels), tr->channels);
        std::sort(counts.begin(), counts.end(),
                  [](const auto& x, const auto& y) { return x.second < y.second; });
    }
    for (const auto& [label, count] : counts)
        items.push_back(
            {.label = label,
             .run = [this, track,
                     n = static_cast<std::int64_t>(count)] { set(track, "channels", n); },
             .enabled = count >= 2 || tr->type == model::StripType::Channel,
             .checked = tr->channels == count});
    show("track.channels." + track.str(), std::move(items), anchor);
}

void TrackMenu::openTimebase(const model::Id& track, const ui::Rect& anchor) const {
    const model::Track* tr = head().tracks.find(track);
    if (!tr) return;
    std::vector<ui::MenuItem> items;
    for (auto [label, value, name] :
         {std::tuple{"Follow the project", model::TrackTimebase::Project, "project"},
          {"Follow the beat", model::TrackTimebase::Beats, "beats"},
          {"Follow time", model::TrackTimebase::Time, "time"},
          {"Follow the beat (start only)", model::TrackTimebase::BeatsPosition, "beats_position"}})
        items.push_back(
            {.label = label,
             .run = [this, track, base = std::string(name)] { set(track, "timebase", base); },
             .checked = tr->timebase == value});
    show("track.timebase." + track.str(), std::move(items), anchor);
}

void TrackMenu::openRename(const model::Id& track, const ui::Rect& anchor) const {
    const model::Track* tr = head().tracks.find(track);
    if (!tr) return;
    ui::openTextPrompt(
        root, {.id = "track.rename." + track.str(),
               .text = tr->name,
               .anchor = anchor,
               .width = 180,
               .height = 24,
               .submit = about(commands, track, [this](model::Id to, const std::string& text) {
                   return set(to, "name", text);
               })});
}

}  // namespace supple::gui
