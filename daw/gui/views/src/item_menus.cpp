// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// The menus of the lanes: an item's, the menu bar's Item menu, empty space's
// and an automation lane's.
#include "drag_tool.h"

#include <algorithm>
#include <set>

#include "supple/model/active_take.h"
#include "supple/model/audio_warp.h"
#include "supple/model/follow.h"
#include "supple/model/freeze.h"
#include "supple/model/recordings.h"
#include "supple/ui/root.h"
#include "supple/views/object_name.h"

namespace supple::views {

namespace {
// Checked where the files that these items or clips play are one recording, so that they are
// stretched together; it parts them again. One item can only leave the others of its file's.
ui::MenuItem recordedTogether(ItemGestures& g, const model::Session& s,
                              const std::vector<model::Id>& owners) {
    json::Value names = json::Value::array();
    std::set<model::Id> files;
    for (const model::Id id : owners) {
        const model::Clip* clip = s.clips.find(id);
        const model::Take* take =
            clip ? model::activeTake(s, clip) : model::activeTake(s, s.items.find(id));
        if (!take || !take->source || !s.media.contains(*take->source)) continue;
        files.insert(*take->source);
        names.push_back(id.str());
    }
    const bool one = model::recordedTogether(s, files) &&
                     (files.size() > 1 || model::recordedWith(s, *files.begin()).size() > 1);
    const bool open =
        files.size() == 1 && s.media.find(*files.begin())->recording == model::kRecordingUnknown;
    EditStep step{one ? "audio.recording.detach" : "audio.recording.join",
                  json::Value::object({{"items", std::move(names)}})};
    ui::MenuItem row;
    row.label = "Recorded together";
    row.run = [&g, one, step = std::move(step)] {
        if (!g.run) return;
        if (auto r = g.run(one ? "Not recorded together" : "Recorded together", {step});
            !r && g.onError)
            g.onError(r.error());
    };
    row.checked = one;
    row.enabled = one || open || files.size() > 1;
    return row;
}
}  // namespace

ItemGestures::MenuPlace ItemGestures::placeAt(ui::Point at) const {
    MenuPlace place;
    place.at = at;
    // Paste lands where the menu was opened: that beat (on the grid), that channel.
    if (const auto row = view_.rowAt(at.y);
        row && holdsItem(view_.session(), view_.trackLayout().rows()[*row], nullptr))
        place.track = view_.trackLayout().rows()[*row].track;
    place.beat = std::max(0.0, snap(beatAtX(at.x), false));
    return place;
}

// The rows of an item's menu, of the menu bar's Item menu and of the menu of
// the lanes' empty space, by group.
class ItemMenu {
  public:
    ItemMenu(ItemGestures& gestures, const ItemGestures::MenuPlace& place)
        : g_(gestures), s_(gestures.view_.session()), place_(place) {
        // The item it acts on: the clicked one if selected, else the first.
        if (selection().empty()) return;
        id_ = place.item && g_.isSelected(*place.item) ? *place.item : selection().front();
        item_ = s_.items.find(id_);
        heard_ = model::activeTake(s_, item_);
    }
    std::vector<ui::MenuItem> rows;

    void divide() { rows.push_back(ui::MenuItem::divider()); }
    // The clipboard, consolidate and heal, split, mix and MIDI editor rows
    // (empty space: Paste alone).
    void addEdits(bool onItem);
    void addRenders();
    void addMusic();
    void addExport();
    void addTimebases();
    void addAudioEdits();
    void addTakeFx();
    void addFollows();
    void addTakes();

  private:
    const std::vector<model::Id>& selection() const { return g_.selection(); }
    bool isAudio(const model::Take* take) const {
        return take && take->source && take->source->kind == model::Kind::Media;
    }
    ui::MenuItem& row(std::string label, std::function<void()> act) {
        ui::MenuItem m;
        m.label = std::move(label);
        m.run = std::move(act);
        return rows.emplace_back(std::move(m));
    }
    // … one of the app's actions, with its keys.
    ui::MenuItem& action(std::string label, const char* id, std::function<void()> act) {
        ui::MenuItem& m = row(std::move(label), std::move(act));
        if (g_.keysFor) m.shortcut = g_.keysFor(id);
        return m;
    }
    // … whose refusal is said, with its icon.
    void edit(std::string label, const char* id, bool enabled, std::function<Status()> act) {
        ui::MenuItem& m =
            action(std::move(label), id, [&g = g_, act = std::move(act)] { say(g, act()); });
        m.icon = ui::actionIcon(id);
        m.enabled = enabled;
    }
    static void say(ItemGestures& g, const Status& done) {
        if (!done && g.onError) g.onError(done.error());
    }
    static void run(ItemGestures& g, const std::string& label, const std::vector<EditStep>& steps) {
        if (!g.run) return;
        if (auto r = g.run(label, steps); !r && g.onError) g.onError(r.error());
    }
    void addRecordingUpdate();
    bool takesMarkerAtCursor(model::Id id) const;

    ItemGestures& g_;
    const model::Session& s_;
    const ItemGestures::MenuPlace& place_;
    model::Id id_;
    const model::Item* item_ = nullptr;
    const model::Take* heard_ = nullptr;
};

void ItemMenu::addEdits(bool onItem) {
    ItemGestures* g = &g_;
    const std::size_t n = selection().size();
    const bool any = n > 0;
    const std::string count = n <= 1 ? "" : " " + std::to_string(n) + " items";
    if (onItem) {
        edit("Cut" + count, "ui.item.cut", any, [g] { return g->cutSelection(); });
        edit("Copy" + count, "ui.item.copy", any, [g] {
            g->copySelection();
            return Status{};
        });
    }
    edit("Paste", "ui.item.paste", g_.canPaste(),
         [g, beat = place_.beat, track = place_.track] { return g->paste(beat, track); });
    if (!onItem) {
        if (g_.onNewMusic && place_.track)
            edit("New music code…", "ui.music.new", true,
                 [g, track = place_.track, beat = place_.beat] {
                     g->onNewMusic(track, beat);
                     return Status{};
                 });
        return;
    }
    edit("Duplicate" + count, "ui.item.duplicate", any, [g] { return g->duplicateSelection(); });
    edit("Delete" + count, "edit.delete", any, [g] { return g->deleteSelection(); });
    // Always listed (greyed when it does not apply), so the rows keep their places.
    edit("Consolidate items", "ui.item.consolidate", g_.canConsolidate(), [g] {
        g->consolidateSelection();
        return Status{};
    });
    edit("Heal splits", "ui.item.heal", g_.canHeal(), [g] { return g->healSelection(); });
    edit("Split item at cursor", "item.split:playhead", any, [g] { return g->splitSelection(); });
    edit("Split item at prior zero crossing", "ui.item.split-zero",
         std::ranges::any_of(
             selection(),
             [&](model::Id id) { return isAudio(model::activeTake(s_, s_.items.find(id))); }),
         [g] { return g->splitSelection(true); });
    edit("Mix to new track", "ui.item.mix-to-track", any && g_.onMixToTrack, [g] {
        g->onMixToTrack(g->selection());
        return Status{};
    });
    divide();
    if (g_.onOpenMusic && heard_ && heard_->music)
        edit("Edit music code…", "ui.music.edit", true, [g, id = id_] {
            g->onOpenMusic(id);
            return Status{};
        });
    if (g_.onSampleMusic && isAudio(heard_))
        edit("Make music from audio…", "ui.music.sample", true, [g, id = id_] {
            g->onSampleMusic(id);
            return Status{};
        });
    addRecordingUpdate();
    if (g_.onAnswerMusic && isMidi(heard_))
        edit("Answer with music code…", "ui.music.part", true, [g, id = id_] {
            g->onAnswerMusic(id);
            return Status{};
        });
    edit("Edit MIDI", "ui.midi.edit", isMidi(heard_) && g_.onOpenMidi, [g, id = id_] {
        g->onOpenMidi(id);
        return Status{};
    });
    edit("Show or hide the MIDI editor", "ui.midi.toggle", static_cast<bool>(g_.onToggleMidiEditor),
         [g] {
             g->onToggleMidiEditor();
             return Status{};
         });
}

// Render every selected item through its FX (MIDI through the track's
// instrument), the clicked one's take under the pointer (heard first when it
// is not); items without material or locked are left alone. Deleting FX removes
// the FX the renders went through after them: the replaced takes' go with
// them, then the tracks' chains.
void ItemMenu::addRenders() {
    if (!item_ || !item_->activeTake) return;
    const model::Id heard = *item_->activeTake;
    model::Id take = heard;
    if (const auto h = place_.at ? g_.hit(*place_.at) : std::nullopt;
        h && h->item == id_ && h->takeLane)
        take = item_->takes[*h->takeLane];
    std::vector<model::Id> render;
    for (model::Id id : selection()) {
        const model::Item* it = itemOf(s_, id);
        if (!it || it->locked) continue;
        const model::Take* tk = id == id_ ? s_.takes.find(take) : model::activeTake(s_, it);
        if (tk && tk->source) render.push_back(id);
    }
    divide();
    for (auto [label, mode, dropFx] :
         {std::tuple{"Render with FX, replacing the audio", "replace", false},
          {"Render with FX, deleting FX", "replace", true},
          {"Render with FX as a new take", "take", false}}) {
        // A take whose lane was clicked is rendered in place of the heard one.
        const bool other = take != heard && std::ranges::count(render, id_);
        ui::MenuItem& m =
            row(label, [&g = g_, render, take = other ? std::optional(take) : std::nullopt,
                        modeName = std::string(mode), drop = dropFx] {
                if (g.onRenderFx) g.onRenderFx(render, take, modeName, drop);
            });
        m.icon = ui::Icon::Export;
        m.enabled = !render.empty();
    }
}

void ItemMenu::addRecordingUpdate() {
    if (!g_.recordingReaders || !g_.onUpdateMusic || !isAudio(heard_)) return;
    if (const auto count = g_.recordingReaders(id_))
        action("Scores using this recording (" + std::to_string(count) + ")…", "ui.music.update",
               [&g = g_, id = id_] { g.onUpdateMusic(id); });
}

void ItemMenu::addMusic() {
    ItemGestures* g = &g_;
    if (g_.onNewMusic) action("New music code…", "ui.music.new", [g] { g->onNewMusic({}, 0); });
    if (g_.onOpenMusic)
        action("Edit music code…", "ui.music.edit", [g, id = id_] { g->onOpenMusic(id); }).enabled =
            heard_ && heard_->music;
    addRecordingUpdate();
    if (g_.onAnswerMusic && isMidi(heard_))
        action("Answer with music code…", "ui.music.part", [g, id = id_] { g->onAnswerMusic(id); });
    else if (g_.onSampleMusic)
        action("Make music from audio…", "ui.music.sample", [g, id = id_] {
            g->onSampleMusic(id);
        }).enabled = isAudio(heard_);
}

// The clicked item's heard take, raw (item.export); greyed for an empty take.
void ItemMenu::addExport() {
    action("Export…", "ui.item.export", [&g = g_, id = id_] {
        if (g.onExport) g.onExport(id);
    }).enabled = heard_ && heard_->source;
}

// What the selection follows when the tempo changes (item.set timebase, one
// step; the items keep their place now).
void ItemMenu::addTimebases() {
    divide();
    const model::Item* first = selection().empty() ? nullptr : itemOf(s_, selection().front());
    for (auto [label, value, name] :
         {std::tuple{"Follow the beat", model::ItemTimebase::Beats, "beats"},
          {"Follow time", model::ItemTimebase::Time, "time"},
          {"Follow the beat (start only)", model::ItemTimebase::BeatsPosition, "beats_position"},
          {"Follow the track", model::ItemTimebase::Track, "track"}}) {
        ui::MenuItem& m = row(label, [&g = g_, timebase = std::string(name)] {
            std::vector<EditStep> steps;
            for (model::Id id : g.selection())
                steps.push_back({"item.set", json::Value::object(
                                                 {{"item", id.str()}, {"timebase", timebase}})});
            run(g, "Item timebase", steps);
        });
        m.checked = first && first->timebase == value;
        m.enabled = first != nullptr;
    }
}

void ItemMenu::addAudioEdits() {
    const auto isStored = [&](model::Id id) {
        const auto* take = model::activeTake(s_, s_.items.find(id));
        return take && take->source && s_.media.contains(*take->source);
    };
    for (const auto& [label, op] : {std::pair{"Detect hits", "detect"},
                                    {"Add stretch marker at cursor", "marker"},
                                    {"Quantize audio…", "warp"},
                                    {"Slice at hits", "slice"},
                                    {"Remove warping", "reset"}}) {
        const bool marker = std::string_view(op) == "marker";
        row(label, [&g = g_, marker, operation = std::string(op)] {
            if (marker)
                say(g, g.addStretchMarkerAtCursor());
            else if (operation == "warp")
                g.openQuantizeMenu(g.selection());
            else if (g.onAudioEdit)
                g.onAudioEdit(g.selection(), operation, g.audioGrid);
        }).enabled = std::ranges::any_of(selection(), [&](model::Id id) {
            return isStored(id) && (!marker || takesMarkerAtCursor(id));
        });
    }
    rows.push_back(recordedTogether(g_, s_, selection()));
}

// Whether a stretch marker can go into the item's audio at the playhead.
bool ItemMenu::takesMarkerAtCursor(model::Id id) const {
    const model::Item* item = itemOf(s_, id);
    const model::Take* take = model::activeTake(s_, item);
    const auto span = model::itemSpan(s_, *item);
    const double at = g_.view_.playhead();
    if (item->locked || model::frozenOwner(s_, id) || !take->preservePitch ||
        take->pitchMode != "signalsmith" || !model::validateWarpMap(*take) || at <= span.startSec ||
        at >= span.endSec)
        return false;
    // Takes warped together change together.
    return std::ranges::none_of(take->warpPeers, [&](model::Id peer) {
        return std::ranges::any_of(s_.items, [&](const auto& owner) {
            return std::ranges::count(owner.value->takes, peer) &&
                   (owner.value->locked || model::frozenOwner(s_, owner.id));
        });
    });
}

// The heard take's own chain and envelopes.
void ItemMenu::addTakeFx() {
    if (!item_ || !item_->activeTake) return;
    const model::Id take = *item_->activeTake;
    divide();
    row("Take FX…", [&g = g_, take] {
        if (g.onTakeFx) g.onTakeFx(take);
    });
    for (auto [label, param] : {std::pair{"Take volume envelope", "volume"},
                                {"Take pan envelope", "pan"},
                                {"Take mute envelope", "mute"}}) {
        std::optional<model::Id> env;
        bool shown = false;
        for (const auto& e : s_.envelopes)
            if (e.value->target.object == take && e.value->target.param == param) {
                env = e.id;
                shown = e.value->visible;
            }
        // Shows or hides it, or makes one, flat at its neutral value from the
        // item's start.
        EditStep step{"env.set", json::Value::object({{"visible", !shown}})};
        if (env)
            step.args["env"] = env->str();
        else
            step = {"env.add",
                    json::Value::object({{"take", take.str()},
                                         {"param", param},
                                         {"points", json::Array{json::Value::object(
                                                        {{"beat", 0.0}, {"value", 0.0}})}}})};
        row(label, [&g = g_, step, made = env.has_value()] {
            run(g, made ? "Take envelope" : "Add take envelope", {step});
        }).checked = shown;
    }
}

// How the heard MIDI take sounds against the song (ADR-0098): as written, or
// following its key or chords; Bake writes what it sounds as into the notes.
// The bar's menu only, as the inspector's Follow row.
void ItemMenu::addFollows() {
    if (!heard_ || !model::takeIsMidi(*heard_)) return;
    divide();
    const auto why = g_.followRefusal ? g_.followRefusal(id_) : std::nullopt;
    for (auto [label, value] : {std::pair{"Play as written", model::ClipFollow::None},
                                {"Follow the song's key", model::ClipFollow::Key},
                                {"Follow the song's chords", model::ClipFollow::Chords}}) {
        const bool refused = value != model::ClipFollow::None && why;
        ui::MenuItem& m = row(refused ? std::string(label) + " (" + *why + ")" : label,
                              [&g = g_, id = id_, value] {
                                  if (g.onFollow) g.onFollow(id, value);
                              });
        m.enabled = !refused;
        m.checked = heard_->follow == value;
    }
    // The selection when the item is in it, else the item.
    std::vector<model::Id> targets = g_.isSelected(id_) ? selection() : std::vector{id_};
    std::erase_if(targets, [&](model::Id id) {
        const model::Take* take = model::activeTake(s_, itemOf(s_, id));
        return !take || take->follow == model::ClipFollow::None;
    });
    action("Bake into notes", "ui.take.bake", [&g = g_, targets] {
        if (g.onBake) g.onBake(targets);
    }).enabled = !targets.empty();
}

// The item's takes, and Keep only the selected take: every selected item with
// several keeps only its heard one.
void ItemMenu::addTakes() {
    if (!item_ || !item_->activeTake) return;
    std::vector<EditStep> crop;
    for (model::Id id : selection())
        if (const model::Item* it = itemOf(s_, id); it && it->activeTake)
            for (model::Id other : it->takes)
                if (other != *it->activeTake)
                    crop.push_back({"take.remove", json::Value::object({{"take", other.str()}})});
    if (item_->takes.size() < 2 && crop.empty()) return;
    divide();
    if (item_->takes.size() > 1) {
        const bool expanded = g_.view_.trackLayout().takesExpanded(id_);
        row("Show all takes", [&g = g_, id = id_, expanded] {
            g.view_.trackLayout().setTakesExpanded(id, !expanded);
        }).checked = expanded;
        for (auto [label, mode] : {std::pair{"Explode takes onto new tracks", "tracks"},
                                   {"Explode takes in sequence on this track", "serial"}})
            row(label, [&g = g_, id = id_, modeName = std::string(mode)] {
                run(g, "Explode takes",
                    {{"item.explode-takes",
                      json::Value::object({{"item", id.str()}, {"mode", modeName}})}});
            });
        const model::Id take = *item_->activeTake;
        row("Delete take “" + objectName(s_, take) + "”", [&g = g_, take] {
            run(g, "Delete take", {{"take.remove", json::Value::object({{"take", take.str()}})}});
        });
    }
    row("Keep only the selected take", [&g = g_, crop] {
        run(g, "Keep only the selected take", crop);
    }).enabled = !crop.empty();
}

void ItemGestures::openSpaceMenu(ui::Point at) {
    if (!root_) return;
    const MenuPlace place = placeAt(at);
    ItemMenu menu(*this, place);
    menu.addEdits(false);
    root_->openMenu("arrange.space.menu", std::move(menu.rows), {at.x, at.y, 0, 0});
}

void ItemGestures::openItemMenu(ui::Point at, model::Id item) {
    if (!root_ || selection().empty()) return;
    MenuPlace place = placeAt(at);
    place.item = item;
    root_->openMenu("item.menu", itemMenu(place), {at.x, at.y, 1, 1});
}

void ItemGestures::openQuantizeMenu(std::vector<model::Id> owners) {
    if (!root_) return;
    std::vector<ui::MenuItem> rows;
    for (const GridChoice& grid : kAudioGrids)
        rows.push_back({.label = grid.name,
                        .run =
                            [this, owners, beats = grid.beats] {
                                audioGrid = beats;
                                if (onAudioEdit) onAudioEdit(owners, "warp", beats);
                            },
                        .checked = grid.beats == audioGrid});
    const ui::Point at = root_->lastPointer().value_or(ui::Point{});
    root_->openMenu("item.quantize.menu", std::move(rows), {at.x, at.y, 1, 1});
}

std::vector<ui::MenuItem> ItemGestures::clipAudioEdits(const std::vector<model::Id>& clips) {
    const model::Session& s = view_.session();
    std::vector<model::Id> audio;
    bool warped = false;
    for (const model::Id id : clips) {
        const model::Clip* clip = s.clips.find(id);
        const model::Take* take = model::activeTake(s, clip);
        if (!take || clip->kind != model::ClipKind::Audio) continue;
        audio.push_back(id);
        warped |= !take->stretchMarkers.empty();
    }
    std::vector<ui::MenuItem> rows;
    if (audio.empty() || !onAudioEdit) return rows;
    rows.push_back({.label = "Detect hits",
                    .run = [this, audio] { onAudioEdit(audio, "detect", audioGrid); }});
    rows.push_back({.label = "Quantize audio…", .run = [this, audio] { openQuantizeMenu(audio); }});
    rows.push_back({.label = "Remove warping",
                    .run = [this, audio] { onAudioEdit(audio, "reset", audioGrid); },
                    .enabled = warped});
    rows.push_back(recordedTogether(*this, s, audio));
    return rows;
}

std::vector<ui::MenuItem> ItemGestures::itemMenu(const MenuPlace& place) {
    ItemMenu menu(*this, place);
    menu.addEdits(true);
    menu.addRenders();
    return std::move(menu.rows);
}

std::vector<ui::MenuItem> ItemGestures::itemBarMenu() {
    const MenuPlace place;
    ItemMenu menu(*this, place);
    menu.addMusic();
    menu.addExport();
    menu.addTimebases();
    menu.addAudioEdits();
    menu.addTakeFx();
    menu.addFollows();
    menu.addTakes();
    return std::move(menu.rows);
}

void ItemGestures::openEnvMenu(model::Id env, ui::Point at) {
    if (!root_) return;
    const model::Session& s = view_.session();
    const model::Envelope* en = s.envelopes.find(env);
    if (!en) return;
    const auto hitItem = autoItemAt(env, at);
    const model::AutomationItem* ai = hitItem ? s.autoItems.find(hitItem->item) : nullptr;
    auto report = [this](const Status& st) {
        if (!st && onError) onError(st.error());
    };
    const double beat = std::max(0.0, snap(beatAtX(at.x), false));
    EnvPointMenu points;
    points.anyPoints = !en->points.empty();
    points.anySelected = !selectedPoints().empty();  // in any lane
    points.canPaste = canPastePoints();
    points.insert = [this, env, at] {  // a press there adds one (the same as a click)
        const ui::PointerEvent press{ui::PointerEvent::Type::Down, at, 1};
        if (const auto added = pressPoints(*this, press, env, {})) added->release(press);
    };
    points.selectAll = [this, env] { selectAllPoints(env); };
    points.copy = [this] { copyPoints(); };
    points.cut = [this, report] { report(cutPoints()); };
    points.paste = [this, env, beat, report] { report(pastePoints(beat, env)); };
    points.remove = [this, report] { report(deletePoints()); };
    points.shape = [this, at] { openShapeMenu(at); };
    points.copyKeys = "Ctrl+C";
    points.cutKeys = "Ctrl+X";
    points.pasteKeys = "Ctrl+V";
    points.removeKeys = "Delete";
    std::vector<ui::MenuItem> items = envPointMenu(std::move(points));
    auto step = [this](std::string label, std::string command, json::Value args) {
        return [this, label = std::move(label), command = std::move(command),
                args = std::move(args)]() mutable {
            if (!run) return;
            if (auto r = run(label, {{command, std::move(args)}}); !r && onError)
                onError(r.error());
        };
    };
    auto add = [&](std::string label, std::function<void()> fn, bool enabled = true,
                   std::string shortcut = {}) {
        ui::MenuItem m;
        m.label = std::move(label);
        m.run = std::move(fn);
        m.enabled = enabled;
        m.shortcut = std::move(shortcut);
        items.push_back(std::move(m));
    };
    auto rule = [&] { items.push_back(ui::MenuItem::divider()); };
    rule();
    // Automation items: one under the pointer, else a new one there.
    if (ai) {
        const std::string id = hitItem->item.str();
        if (ai->music && onDrawMusic) {
            add("Edit music code…", [this, id = hitItem->item, beat] { onDrawMusic(id, beat); });
            add("Detach code and keep points",
                step("Detach music code", "music.detach",
                     json::Value::object({{"automation_item", id}})));
            rule();
        }
        auto ref = [&id] { return json::Value::object({{"item", id}}); };
        add("Duplicate automation item (pooled)",
            step("Duplicate automation item", "autoitem.duplicate", ref()));
        json::Value unpooledCopy = ref();
        unpooledCopy["pooled"] = false;
        add("Duplicate automation item (copy)",
            step("Duplicate automation item", "autoitem.duplicate", std::move(unpooledCopy)));
        if (ai->pool > 0)
            add("Unpool automation item", step("Unpool automation item", "autoitem.unpool", ref()));
        json::Value loop = ref();
        loop["loop"] = !ai->loop;
        add("Loop automation item", step("Automation item loop", "autoitem.set", std::move(loop)));
        items.back().checked = ai->loop;
        add("Delete automation item", step("Delete automation item", "autoitem.remove", ref()));
    } else {
        auto args = json::Value::object({{"env", env.str()}, {"position", beat}, {"length", 4.0}});
        add("Insert automation item",
            step("Insert automation item", "autoitem.add", std::move(args)));
        if (onDrawMusic && model::mixerEnvelope(en->target) && !model::switchEnvelope(en->target))
            add(
                "Draw with music code…", [this, env, beat] { onDrawMusic(env, beat); },
                !en->points.empty());
    }
    rule();
    // The envelope.
    auto bypass = json::Value::object({{"env", env.str()}, {"active", !en->active}});
    add("Bypass envelope",
        step(en->active ? "Bypass envelope" : "Enable envelope", "env.set", std::move(bypass)));
    items.back().checked = !en->active;
    auto hide = json::Value::object({{"env", env.str()}, {"visible", false}});
    add("Hide envelope", step("Hide envelope", "env.set", std::move(hide)));
    auto remove = json::Value::object({{"env", env.str()}});
    add("Remove envelope", step("Remove envelope", "env.remove", std::move(remove)));
    root_->openMenu("env.menu", std::move(items), {at.x, at.y, 1, 1});
}

void ItemGestures::openShapeMenu(ui::Point at) {
    if (!root_) return;
    auto items = pointShapeMenu(selectedPoints(), [this](model::PointShape shape) {
        if (auto st = shapePoints(shape); !st && onError) onError(st.error());
    });
    // Opened from the lane's menu as it closes.
    root_->openMenu("env.shape.menu", std::move(items), {at.x, at.y, 1, 1});
}

}  // namespace supple::views
