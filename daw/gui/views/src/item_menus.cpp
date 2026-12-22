// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// The menus of the lanes: an item's, the menu bar's Item menu, empty space's
// and an automation lane's.
#include "item_gestures_internal.h"

#include <algorithm>

#include "supple/model/follow.h"
#include "supple/model/audio_warp.h"
#include "supple/model/freeze.h"
#include "supple/ui/root.h"
#include "supple/views/object_name.h"

namespace supple::views {

ItemGestures::MenuPlace ItemGestures::placeAt(ui::Point at) const {
    MenuPlace place;
    place.at = at;
    // Paste lands where the menu was opened: that beat (on the grid), that channel.
    if (const auto row = rowAt(at.y);
        row && holdsItem(view_.session(), view_.trackLayout().rows()[*row], nullptr))
        place.track = view_.trackLayout().rows()[*row].track;
    place.beat = std::max(0.0, snap(beatAtX(at.x), false));
    return place;
}

std::optional<model::Id> ItemGestures::menuTarget() const {
    if (selection_.empty()) return {};
    if (state_.anchor.kind == model::Kind::Item && isSelected(state_.anchor)) return state_.anchor;
    return selection_.front();
}

void ItemGestures::addEditItems(std::vector<ui::MenuItem>& items, const MenuPlace& place,
                                bool onItem) {
    auto add = [&](std::string label, const char* action, bool enabled,
                   std::function<Status()> act) {
        ui::MenuItem m;
        m.label = std::move(label);
        m.icon = ui::actionIcon(action);
        if (keysFor) m.shortcut = keysFor(action);
        m.enabled = enabled;
        m.run = [this, act = std::move(act)] {
            if (auto r = act(); !r && onError) onError(r.error());
        };
        items.push_back(std::move(m));
    };
    const double beat = place.beat;
    const std::optional<model::Id> track = place.track;
    const std::size_t n = selection_.size();
    const bool any = n > 0;
    const std::string count = n <= 1 ? "" : " " + std::to_string(n) + " items";
    if (onItem) {
        add("Cut" + count, "ui.item.cut", any, [this] { return cutSelection(); });
        add("Copy" + count, "ui.item.copy", any, [this] {
            copySelection();
            return Status{};
        });
    }
    add("Paste", "ui.item.paste", canPaste(), [this, beat, track] { return paste(beat, track); });
    if (!onItem) {
        if (onNewMusic && track)
            add("New music code…", "ui.music.new", true, [this, track, beat] {
                onNewMusic(track, beat);
                return Status{};
            });
        return;
    }
    add("Duplicate" + count, "ui.item.duplicate", any, [this] { return duplicateSelection(); });
    add("Delete" + count, "edit.delete", any, [this] { return deleteSelection(); });
    // Always listed (greyed when it does not apply), so the rows keep their places.
    add("Consolidate items", "ui.item.consolidate", canConsolidate(), [this] {
        consolidateSelection();
        return Status{};
    });
    add("Heal splits", "ui.item.heal", canHeal(), [this] { return healSelection(); });
    add("Split item at cursor", "item.split:playhead", any, [this] { return splitSelection(); });
    const auto& s = view_.session();
    const bool audio = std::any_of(selection_.begin(), selection_.end(), [&](auto id) {
        const auto* item = s.items.find(id);
        const auto* take = item && item->activeTake ? s.takes.find(*item->activeTake) : nullptr;
        return take && take->source && take->source->kind == model::Kind::Media;
    });
    add("Split item at prior zero crossing", "ui.item.split-zero", audio,
        [this] { return splitSelection(true); });
    const std::optional<model::Id> target = menuTarget();
    const model::Item* item = target ? itemOf(s, *target) : nullptr;
    const model::Take* heard = item && item->activeTake ? s.takes.find(*item->activeTake) : nullptr;
    add("Mix to new track", "ui.item.mix-to-track", any && onMixToTrack, [this] {
        onMixToTrack(selection_);
        return Status{};
    });
    items.push_back(ui::MenuItem::divider());
    if (onOpenMusic && heard && heard->music)
        add("Edit music code…", "ui.music.edit", true, [this, target] {
            onOpenMusic(*target);
            return Status{};
        });
    if (onSampleMusic && heard && heard->source && heard->source->kind == model::Kind::Media)
        add("Make music from audio…", "ui.music.sample", true, [this, target] {
            onSampleMusic(*target);
            return Status{};
        });
    addRecordingUpdate(items, target, heard);
    if (onAnswerMusic && isMidi(heard))
        add("Answer with music code…", "ui.music.part", true, [this, target] {
            onAnswerMusic(*target);
            return Status{};
        });
    add("Edit MIDI", "ui.midi.edit", isMidi(heard) && onOpenMidi, [this, target] {
        onOpenMidi(*target);
        return Status{};
    });
    add("Show or hide the MIDI editor", "ui.midi.toggle", static_cast<bool>(onToggleMidiEditor),
        [this] {
            onToggleMidiEditor();
            return Status{};
        });
}

void ItemGestures::openSpaceMenu(ui::Point at) {
    if (!root_) return;
    std::vector<ui::MenuItem> items;
    addEditItems(items, placeAt(at), false);
    root_->openMenu("arrange.space.menu", std::move(items), {at.x, at.y, 0, 0});
}

void ItemGestures::openItemMenu(ui::Point at) {
    if (!root_ || selection_.empty()) return;
    root_->openMenu("item.menu", itemMenu(placeAt(at)), {at.x, at.y, 1, 1});
}

void ItemGestures::addRecordingUpdate(std::vector<ui::MenuItem>& items,
                                      std::optional<model::Id> target, const model::Take* heard) {
    if (!recordingReaders || !onUpdateMusic || !target || !heard || !heard->source ||
        heard->source->kind != model::Kind::Media)
        return;
    const auto count = recordingReaders(*target);
    if (!count) return;
    ui::MenuItem music;
    music.label = "Scores using this recording (" + std::to_string(count) + ")…";
    if (keysFor) music.shortcut = keysFor("ui.music.update");
    music.run = [this, id = *target] { onUpdateMusic(id); };
    items.push_back(std::move(music));
}

std::vector<ui::MenuItem> ItemGestures::itemMenu(const MenuPlace& place) {
    return buildItemMenu(place, false);
}

std::vector<ui::MenuItem> ItemGestures::itemBarMenu() { return buildItemMenu({}, true); }

std::vector<ui::MenuItem> ItemGestures::buildItemMenu(const MenuPlace& place, bool bar) {
    std::vector<ui::MenuItem> items;
    const ui::MenuItem rule = ui::MenuItem::divider();
    const model::Session& s = view_.session();
    const std::optional<model::Id> target = menuTarget();
    const model::Item* item = target ? itemOf(s, *target) : nullptr;
    const model::Id itemId = target.value_or(model::Id{});
    // The take under the pointer (a take lane), else the heard one.
    std::optional<model::Id> pointed;
    if (item && item->activeTake) {
        pointed = *item->activeTake;
        if (const auto h = place.at ? hit(*place.at) : std::nullopt;
            h && h->item == itemId && h->takeLane)
            pointed = item->takes[*h->takeLane];
    }
    if (!bar) {
        addEditItems(items, place, true);
        if (!pointed) return items;
        const model::Id take = *pointed;
        items.push_back(rule);
        // Render every selected item through its FX (MIDI through the track's
        // instrument), the clicked one's take under the pointer (heard first
        // when it is not); items without material or locked are left alone.
        // Deleting FX removes the FX the renders went through after them: the
        // replaced takes' go with them, then the tracks' chains.
        std::vector<model::Id> render;
        for (model::Id id : selection_) {
            const model::Item* it = itemOf(s, id);
            if (!it || it->locked) continue;
            const model::Take* tk =
                id == itemId ? s.takes.find(take)
                             : (it->activeTake ? s.takes.find(*it->activeTake) : nullptr);
            if (tk && tk->source) render.push_back(id);
        }
        for (auto [label, mode, dropFx] :
             {std::tuple{"Render with FX, replacing the audio", "replace", false},
              {"Render with FX, deleting FX", "replace", true},
              {"Render with FX as a new take", "take", false}}) {
            ui::MenuItem m;
            m.label = label;
            m.icon = ui::Icon::Export;
            m.enabled = !render.empty();
            m.run = [this, render, itemId, take, heard = *item->activeTake,
                     modeName = std::string(mode), drop = dropFx] {
                if (!run) return;
                const model::Session& now = view_.session();
                std::vector<EditStep> steps;
                if (take != heard && std::count(render.begin(), render.end(), itemId)) {
                    auto pick = json::Value::object({{"item", itemId.str()}, {"take", take.str()}});
                    steps.push_back({"take.activate", std::move(pick)});
                }
                std::vector<model::Id> tracks;
                for (model::Id id : render) {
                    auto args = json::Value::object({{"item", id.str()}, {"mode", modeName}});
                    steps.push_back({"item.apply-fx", std::move(args)});
                    if (const model::Item* it = itemOf(now, id);
                        it && std::find(tracks.begin(), tracks.end(), it->track) == tracks.end())
                        tracks.push_back(it->track);
                }
                if (drop)
                    for (model::Id tr : tracks)
                        if (const model::Track* t = now.tracks.find(tr))
                            for (model::Id fx : t->chain) {
                                auto args = json::Value::object({{"fx", fx.str()}});
                                steps.push_back({"fx.remove", std::move(args)});
                            }
                if (auto r = run(render.size() == 1 ? "Render item" : "Render items", steps);
                    !r && onError)
                    onError(r.error());
            };
            items.push_back(std::move(m));
        }
        return items;
    }
    if (onNewMusic) {
        ui::MenuItem music;
        music.label = "New music code…";
        if (keysFor) music.shortcut = keysFor("ui.music.new");
        music.run = [this] { onNewMusic({}, 0); };
        items.push_back(std::move(music));
    }
    if (onOpenMusic) {
        ui::MenuItem music;
        music.label = "Edit music code…";
        const auto* active = item ? activeTake(s, *item) : nullptr;
        music.enabled = active && active->music;
        if (keysFor) music.shortcut = keysFor("ui.music.edit");
        music.run = [this, target] {
            if (target) onOpenMusic(*target);
        };
        items.push_back(std::move(music));
    }
    // The clicked item's heard take, raw (item.export); greyed for an empty take.
    const model::Take* heard = item && item->activeTake ? s.takes.find(*item->activeTake) : nullptr;
    addRecordingUpdate(items, target, heard);
    if (onAnswerMusic && isMidi(heard)) {
        ui::MenuItem music;
        music.label = "Answer with music code…";
        if (keysFor) music.shortcut = keysFor("ui.music.part");
        music.run = [this, target] {
            if (target) onAnswerMusic(*target);
        };
        items.push_back(std::move(music));
    } else if (onSampleMusic) {
        ui::MenuItem music;
        music.label = "Make music from audio…";
        music.enabled = heard && heard->source && heard->source->kind == model::Kind::Media;
        if (keysFor) music.shortcut = keysFor("ui.music.sample");
        music.run = [this, target] {
            if (target) onSampleMusic(*target);
        };
        items.push_back(std::move(music));
    }
    ui::MenuItem save;
    save.label = "Export\u2026";
    if (keysFor) save.shortcut = keysFor("ui.item.export");
    save.enabled = heard && heard->source;
    save.run = [this, target] {
        if (onExport && target) onExport(*target);
    };
    items.push_back(std::move(save));
    // Timebase: what the selection follows when the tempo changes (item.set
    // timebase, one step; the items keep their place now).
    items.push_back(rule);
    const model::Item* first = selection_.empty() ? nullptr : itemOf(s, selection_.front());
    for (auto [label, value, name] :
         {std::tuple{"Follow the beat", model::ItemTimebase::Beats, "beats"},
          {"Follow time", model::ItemTimebase::Time, "time"},
          {"Follow the beat (start only)", model::ItemTimebase::BeatsPosition, "beats_position"},
          {"Follow the track", model::ItemTimebase::Track, "track"}}) {
        ui::MenuItem m;
        m.label = label;
        m.checked = first && first->timebase == value;
        m.enabled = first != nullptr;
        m.run = [this, timebase = std::string(name)] {
            if (!run) return;
            std::vector<EditStep> steps;
            for (model::Id id : selection_) {
                auto args = json::Value::object({{"item", id.str()}, {"timebase", timebase}});
                steps.push_back({"item.set", std::move(args)});
            }
            if (auto r = run("Item timebase", steps); !r && onError) onError(r.error());
        };
        items.push_back(std::move(m));
    }
    for (const auto& [label, op] : {std::pair{"Detect hits", "detect"},
                                    {"Add stretch marker at cursor", "marker"},
                                    {"Quantize audio", "warp"},
                                    {"Slice at hits", "slice"},
                                    {"Remove warping", "reset"}}) {
        ui::MenuItem menu;
        menu.label = label;
        menu.run = [this, operation = std::string(op)] {
            if (operation == "marker") {
                if (auto result = addStretchMarkerAtCursor(); !result && onError)
                    onError(result.error());
            } else if (onAudioEdit)
                onAudioEdit(selection_, operation, gridBeats());
        };
        menu.enabled = std::any_of(selection_.begin(), selection_.end(), [&](auto id) {
            const auto* it = s.items.find(id);
            const auto* tk = it && it->activeTake ? s.takes.find(*it->activeTake) : nullptr;
            if (!tk || !tk->source || !s.media.contains(*tk->source)) return false;
            if (std::string_view(op) != "marker") return true;
            const auto span = model::itemSpan(s, *it);
            if (it->locked || model::frozenOwner(s, id) || it->loop || !tk->preservePitch ||
                tk->pitchMode != "signalsmith" || !model::validateWarpMap(*tk) ||
                view_.playhead() <= span.startSec || view_.playhead() >= span.endSec)
                return false;
            for (auto peer : tk->warpPeers)
                for (const auto& owner : s.items)
                    if (std::find(owner.value->takes.begin(), owner.value->takes.end(), peer) !=
                            owner.value->takes.end() &&
                        (owner.value->locked || model::frozenOwner(s, owner.id)))
                        return false;
            return true;
        });
        items.push_back(std::move(menu));
    }
    // The active take's own chain and envelopes (gap log #22).
    if (item && item->activeTake) {
        const model::Id take = *item->activeTake;
        items.push_back(rule);
        ui::MenuItem fx;
        fx.label = "Take FX\u2026";
        fx.run = [this, take] {
            if (onTakeFx) onTakeFx(take);
        };
        items.push_back(std::move(fx));
        for (auto [label, param] : {std::pair{"Take volume envelope", "volume"},
                                    {"Take pan envelope", "pan"},
                                    {"Take mute envelope", "mute"}}) {
            std::optional<model::Id> env;
            bool shown = false;
            for (const auto& e : s.envelopes)
                if (e.value->target.object == take && e.value->target.param == param) {
                    env = e.id;
                    shown = e.value->visible;
                }
            ui::MenuItem m;
            m.label = label;
            m.checked = env && shown;
            m.run = [this, take, env, shown, paramName = std::string(param)] {
                if (!run) return;
                json::Value args = json::Value::object();
                std::string command;
                if (env) {  // show or hide it
                    command = "env.set";
                    args["env"] = env->str();
                    args["visible"] = !shown;
                } else {  // a new one, flat at its neutral value from the item's start
                    command = "env.add";
                    args["take"] = take.str();
                    args["param"] = paramName;
                    json::Value points = json::Value::array(), start = json::Value::object();
                    start["beat"] = 0.0;
                    start["value"] = 0.0;
                    points.push_back(std::move(start));
                    args["points"] = std::move(points);
                }
                if (auto r = run(env ? "Take envelope" : "Add take envelope",
                                 {{command, std::move(args)}});
                    !r && onError)
                    onError(r.error());
            };
            items.push_back(std::move(m));
        }
    }
    // How the heard MIDI take sounds against the song (ADR-0098 amended,
    // gui.md §6): as written, or following its key or chords; Bake writes
    // what it sounds as into the notes. The bar's menu only, as the
    // inspector's Follow row.
    if (heard && model::takeIsMidi(*heard)) {
        items.push_back(rule);
        const auto why = followRefusal ? followRefusal(itemId) : std::nullopt;
        for (auto [label, value] : {std::pair{"Play as written", model::ClipFollow::None},
                                    {"Follow the song's key", model::ClipFollow::Key},
                                    {"Follow the song's chords", model::ClipFollow::Chords}}) {
            ui::MenuItem m;
            m.label = label;
            if (value != model::ClipFollow::None && why) {
                m.label += " (" + *why + ")";
                m.enabled = false;
            }
            m.checked = heard->follow == value;
            m.run = [this, itemId, value] {
                if (onFollow) onFollow(itemId, value);
            };
            items.push_back(std::move(m));
        }
        // The selection when the item is in it, else the item.
        std::vector<model::Id> targets =
            isSelected(itemId) ? selection_ : std::vector<model::Id>{itemId};
        std::erase_if(targets, [&](model::Id id) {
            const model::Item* it = itemOf(s, id);
            const model::Take* tk = it && it->activeTake ? s.takes.find(*it->activeTake) : nullptr;
            return !tk || tk->follow == model::ClipFollow::None;
        });
        ui::MenuItem bake;
        bake.label = "Bake into notes";
        if (keysFor) bake.shortcut = keysFor("ui.take.bake");
        bake.enabled = !targets.empty();
        bake.run = [this, targets] {
            if (onBake) onBake(targets);
        };
        items.push_back(std::move(bake));
    }
    if (!pointed) return items;
    const model::Id take = *pointed;
    const std::string name = objectName(s, take);
    // Every selected item with several takes keeps only its heard one.
    std::vector<EditStep> crop;
    for (model::Id id : selection_)
        if (const model::Item* it = itemOf(s, id); it && it->activeTake)
            for (model::Id other : it->takes)
                if (other != *it->activeTake) {
                    auto args = json::Value::object({{"take", other.str()}});
                    crop.push_back({"take.remove", std::move(args)});
                }
    if (item->takes.size() < 2 && crop.empty()) return items;
    items.push_back(rule);
    if (item->takes.size() > 1) {
        ui::MenuItem all;
        all.label = "Show all takes";
        all.checked = view_.trackLayout().takesExpanded(itemId);
        all.run = [this, itemId, on = !all.checked] {
            view_.trackLayout().setTakesExpanded(itemId, on);
        };
        items.push_back(std::move(all));
        for (auto [label, mode] : {std::pair{"Explode takes onto new tracks", "tracks"},
                                   {"Explode takes in sequence on this track", "serial"}}) {
            ui::MenuItem m;
            m.label = label;
            m.run = [this, itemId, modeName = std::string(mode)] {
                if (!run) return;
                auto args = json::Value::object({{"item", itemId.str()}, {"mode", modeName}});
                if (auto r = run("Explode takes", {{"item.explode-takes", std::move(args)}});
                    !r && onError)
                    onError(r.error());
            };
            items.push_back(std::move(m));
        }
        ui::MenuItem drop;
        drop.label = "Delete take \u201c" + name + "\u201d";
        drop.run = [this, take] {
            if (!run) return;
            auto args = json::Value::object({{"take", take.str()}});
            if (auto r = run("Delete take", {{"take.remove", std::move(args)}}); !r && onError)
                onError(r.error());
        };
        items.push_back(std::move(drop));
    }
    ui::MenuItem keep;
    keep.label = "Keep only the selected take";
    keep.enabled = !crop.empty();
    keep.run = [this, crop] {
        if (!run) return;
        if (auto r = run("Keep only the selected take", crop); !r && onError) onError(r.error());
    };
    items.push_back(std::move(keep));
    return items;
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
    const double beat = std::max(0.0, snap(beatAtX(at.x), free_));
    EnvPointMenu points;
    points.anyPoints = !en->points.empty();
    points.anySelected = !selectedPoints().empty();  // in any lane
    points.canPaste = canPastePoints();
    points.insert = [this, env, at] {  // a press there adds one (the same as a click)
        ui::PointerEvent e;
        e.type = ui::PointerEvent::Type::Down;
        e.pos = at;
        e.button = 1;
        pressAt(at);
        moved_ = false;
        envPress(env, e, std::nullopt);
        if (state_.drag == Drag::EnvPoint) commit(e);
        state_ = State{};
        if (root_) root_->capture(nullptr);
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
        if (onDrawMusic && model::mixerEnvelope(en->target) && en->target.param != "mute" &&
            en->target.param != "pan_boost")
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
