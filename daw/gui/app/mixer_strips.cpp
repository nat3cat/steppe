// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// The mixer's strips: made from the session, and kept on it (gui.md §4.4).
#include <algorithm>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "mixer.h"
#include "mixer_widgets.h"
#include "pan_menu.h"
#include "param_menu.h"
#include "rack_controls.h"
#include "rack_engine.h"
#include "strip_learn.h"
#include "supple/model/groups.h"
#include "supple/model/schemas.h"
#include "supple/ui/forms.h"
#include "supple/views/control_names.h"
#include "supple/views/envelope_lane.h"
#include "supple/views/modulation_words.h"
#include "supple/views/object_name.h"
#include "supple/views/track_layout.h"

namespace supple::gui {

using namespace mixer_detail;

// Shared collections and untouched entries compare by identity, including on
// undo.
bool mixer_detail::sameStripLayout(const model::Session& a, const model::Session& b) {
    if (a.project->masters != b.project->masters || !a.racks.sameStorage(b.racks)) return false;
    if (!entriesMatch(a.tracks, b.tracks, [](model::Id, const auto& x, const auto& y) {
            return x.type == y.type && x.name == y.name && x.color == y.color &&
                   x.freeze.has_value() == y.freeze.has_value() && x.chain == y.chain &&
                   x.inputChain == y.inputChain && x.children == y.children &&
                   x.folderCompact == y.folderCompact;
        }))
        return false;
    if (!entriesMatch(a.fx, b.fx, [](model::Id, const auto& x, const auto& y) {
            return x.offline == y.offline && x.bypass == y.bypass && x.label == y.label &&
                   x.plugin == y.plugin;
        }))
        return false;
    if (!entriesMatch(a.modules, b.modules, [](model::Id, const auto& x, const auto& y) {
            return x.rack == y.rack && x.type == y.type;
        }))
        return false;
    if (!entriesMatch(a.modulations, b.modulations, [](model::Id, const auto& x, const auto& y) {
            return x.target == y.target && x.enabled == y.enabled;
        }))
        return false;
    if (!entriesMatch(a.routes, b.routes, [](model::Id, const auto& x, const auto& y) {
            return x.from == y.from && x.to == y.to && x.mute == y.mute;
        }))
        return false;
    return entriesMatch(a.groups, b.groups, [](model::Id, const auto& x, const auto& y) {
        return x.name == y.name && x.color == y.color && x.active == y.active &&
               x.vca.has_value() == y.vca.has_value() && x.members == y.members &&
               x.links == y.links;
    });
}

void Mixer::rebuild(bool keepLists) {
    endDrag(false);  // the nodes it points at are about to go
    // A strip's plug-in list stays where it is scrolled to (a plug-in dropped
    // at the end of a long chain is still in view after it); a new project's
    // lists start at their tops.
    std::vector<std::pair<std::string, float>> listScroll;
    if (keepLists)
        for (const Strip& st : strips_)
            if (auto* list = dynamic_cast<FxList*>(st.chain); list && list->scroll() > 0)
                listScroll.emplace_back(st.track, list->scroll());
    for (const Strip& s : strips_) meters_.detach(s.meter);
    strips_.clear();
    vcaStrips_.clear();
    sendRows_.clear();
    // Remove the old strips (the row keeps its scroll bar).
    auto& bank = *static_cast<StripRow*>(row_);
    bank.clear();
    const model::Session& s = app_.head();
    // Track tree in panel order, with masters pinned at the end.
    for (model::Id id : views::stripOrder(s, true)) {
        const model::Track& t = *s.tracks.find(id);
        const std::string tid = id.str();
        const std::string type(model::stripTypeName(t.type));
        Strip st;
        st.id = id;
        st.track = tid;
        st.type = type;
        auto frame = std::make_unique<StripFrame>(
            "mixer.strip." + tid, bank.viewport(), [this, id](ui::Point p) {
                // Strip coordinates are the window's (the row lays them out in place).
                // On a fader, pan or button: the parameter menu (MIDI learn, lane,
                // reset; a pan's mode and law), as in the track panel.
                if (const char* param = learnableAt(id.str(), p)) {
                    openParamMenu(root_, actions_, id, param, {p.x, p.y, 1, 1});
                    return;
                }
                trackMenu_.open(id, {p.x, p.y, 1, 1}, {});
            });
        st.node = frame.get();
        frame->master = t.type == model::StripType::Master;
        frame->color = t.color;
        // The track's colour across the top, then the header: the type's mark
        // (a buss or a master), a frozen track's snowflake and the name, which
        // has the strip's width to itself (a double-click renames it).
        frame->emplace<ColorStripe>("mixer.color." + tid, t.color);
        auto& nameRow = frame->emplace<ui::Node>("mixer.namerow." + tid);
        nameRow.layout.dir = ui::Layout::Dir::Row;
        nameRow.layout.height = ui::SizeRule::fixed(kNameH);
        nameRow.layout.align = ui::Layout::Align::Center;
        nameRow.layout.gap = t.type == model::StripType::Buss ? 2.f : 4.f;
        if (trackNumber && t.type != model::StripType::Master)
            nameRow.emplace<ChannelNumber>(id, t.color, trackNumber);
        if (t.type != model::StripType::Channel)
            nameRow.emplace<TypeMark>("mixer.type." + tid, t.type == model::StripType::Buss
                                                               ? ui::TrackGlyph::Buss
                                                               : ui::TrackGlyph::Master);
        if (t.freeze) nameRow.emplace<FrozenMark>("mixer.frozen." + tid);
        auto& nameEdit = nameRow.emplace<NameEdit>(
            tid, model::trackLabel(s, id),
            [this, tid](const std::string& name) { (void)set(tid, "name", json::Value(name)); });
        if (t.type == model::StripType::Buss && !t.children.empty()) {
            const bool folded = t.folderCompact == 2;
            auto& fold = nameRow.emplace<ui::Button>(
                "mixer.fold." + tid, folded ? "Expand buss" : "Collapse buss",
                [this, tid, folded] { (void)set(tid, "collapsed", !folded); });
            fold.symbol(folded ? ui::Icon::Next : ui::Icon::Down);
            fold.layout.width = ui::SizeRule::fixed(18);
            fold.layout.height = ui::SizeRule::fixed(18);
        }
        st.name = nameEdit.label();
        st.rename = &nameEdit;
        auto& body = frame->addBody();
        // The plug-in list's own line: "fx" (the chain window) at its left
        // and "+" (the plugin browser) at its right, a rule between them.
        auto& fxRow = body.emplace<ui::Node>("mixer.fxrow." + tid);
        fxRow.layout.dir = ui::Layout::Dir::Row;
        fxRow.layout.height = ui::SizeRule::fixed(kFxRowH);
        fxRow.layout.align = ui::Layout::Align::Center;
        fxRow.layout.gap = 4;
        st.fx = &fxRow.emplace<ui::Button>("mixer.fxadd." + tid, "FX", [this, tid] {
            auto args = json::Value::object({{"track", tid}});
            actions_.run("ui.fx.chain", std::move(args));
        });
        st.fx->layout.width = ui::SizeRule::fixed(28);
        st.fx->layout.height = ui::SizeRule::fixed(kFxRowH);
        fxRow.emplace<RuleLine>("mixer.fxrule." + tid);
        st.addFx = &fxRow.emplace<ui::Button>("mixer.addfx." + tid, "+", [this, tid] {
            auto args = json::Value::object({{"track", tid}});
            actions_.run("ui.fx.add", std::move(args));
        });
        st.addFx->icon = ui::Icon::Plus;
        st.addFx->iconOnly = true;
        st.addFx->layout.width = ui::SizeRule::fixed(22);
        st.addFx->layout.height = ui::SizeRule::fixed(kFxRowH);
        // As in the TCP: text alone at rest, "fx" in full ink over a chain.
        st.fx->quiet = st.addFx->quiet = true;
        st.fx->setEmphasis(!t.chain.empty() || !t.inputChain.empty());
        // The plug-in chain (a click opens or closes the plug-in's editor); the
        // one section that takes the room the panel's height gives.
        auto& chain = body.emplace<FxList>("mixer.fx." + tid);
        st.chain = &chain;
        for (const auto& [track, scroll] : listScroll)
            if (track == tid) chain.setScroll(scroll);
        chain.onDoubleClick = [this, tid] {
            auto args = json::Value::object({{"track", tid}});
            actions_.run("ui.fx.add", std::move(args));
        };
        // The racks that feed it (their Outs route to its input), first, then
        // its modulator racks (mod slots). A modulator that also feeds it
        // shows once, where it feeds, as a mod slot.
        const std::vector<model::Id> modulators = racks::modRacks(s, id);
        auto isMod = [&](model::Id rack) {
            return std::find(modulators.begin(), modulators.end(), rack) != modulators.end();
        };
        std::vector<model::Id> slotted;
        auto addRackSlot = [&](model::Id rack) {
            const bool mod = isMod(rack);
            auto slot = std::make_unique<RackSlot>(
                std::string(mod ? "mixer.mod." : "mixer.rack.") + tid + "." + rack.str(),
                model::rackLabel(s, rack),
                [this, rack] {
                    if (openRack) openRack(rack);
                },
                mod);
            st.racks.push_back(&chain.addRack(std::move(slot)));
            slotted.push_back(rack);
        };
        if (t.type == model::StripType::Channel)
            for (model::Id rack : racks::racksFeeding(s, id)) addRackSlot(rack);
        for (model::Id rack : modulators)
            if (std::find(slotted.begin(), slotted.end(), rack) == slotted.end()) addRackSlot(rack);
        for (std::size_t at = 0; at < t.chain.size(); ++at) {
            const model::Id fx = t.chain[at];
            const model::FxInstance* f = s.fx.find(fx);
            if (!f) continue;
            std::string label = f->label.empty()
                                    ? (f->plugin.name.empty() ? f->plugin.id : f->plugin.name)
                                    : f->label;
            auto slot = std::make_unique<FxSlot>(
                "mixer.fx." + fx.str(), label,
                [this, fx, label] {
                    // Disabled or failed plug-ins have no editor to open.
                    const model::FxInstance* now = app_.head().fx.find(fx);
                    const auto mark = now ? attention_.markOf(fx, *now) : FxAttention::Mark::None;
                    if (mark == FxAttention::Mark::Disabled) {
                        if (actions_.onError)
                            actions_.onError(label +
                                             " is disabled for this run and not loaded. "
                                             "Right-click it to enable it.");
                        return;
                    }
                    if (mark == FxAttention::Mark::Failed) {
                        if (actions_.onError)
                            actions_.onError(attention_.failureMessage(fx, label));
                        return;
                    }
                    auto args = json::Value::object({{"fx", fx.str()}});
                    actions_.run("ui.fx.editor", std::move(args));
                },
                at);
            slot->drag.notify = [this, tid, fx, s = slot.get()](DragPhase phase, ui::Point p) {
                dragFx(tid, fx, phase, p, s->drag.mods);
            };
            slot->menu = [this, fx, s = slot.get()](ui::Point p) {
                openFxMenu(fx, s->bounds(), p);
            };
            slot->remove = [this, fx] { removeFx(fx); };
            slot->enabled = !t.freeze;
            slot->modulated = views::fxModulated(s, fx);
            slot->modulationOn = views::fxModulationOn(s, fx);
            switch (attention_.markOf(fx, *f)) {
                case FxAttention::Mark::Disabled:
                    slot->state = FxSlot::State::Disabled;
                    break;
                case FxAttention::Mark::Failed:
                    slot->state = FxSlot::State::Failed;
                    break;
                case FxAttention::Mark::None:
                    slot->state = f->offline  ? FxSlot::State::Offline
                                  : f->bypass ? FxSlot::State::Bypassed
                                              : FxSlot::State::On;
                    break;
            }
            chain.addSlot(std::move(slot));
        }
        // One rule for the warning colour of "fx", here and in the track list: the chain holds a
        // plug-in that is disabled or failed.
        st.fx->setTextColor(attention_.chainNeeds(s, t) ? "meter-hot" : "");
        frame->select = [this, id](unsigned mods) {
            std::vector<model::Id> shown;
            for (const Strip& x : strips_)
                if (const auto strip = model::Id::parse(x.track)) shown.push_back(*strip);
            actions_.selection().clickTrack(app_.head(), id, mods, shown);
            showSelection();
        };
        frame->selected = [this, id] { return actions_.selection().hasTrack(id); };
        // Everything but masters can be dragged (tr_0 stays first).
        if (id != model::kMaster)
            frame->drag.notify = [this, tid](DragPhase phase, ui::Point p) {
                dragStrip(tid, phase, p);
            };
        if (!s.groups.empty()) {
            const auto groups = model::trackGroups(s, id);
            auto& tabs = body.emplace<ui::Node>("mixer.groups." + tid);
            tabs.layout.dir = ui::Layout::Dir::Row;
            tabs.layout.height = ui::SizeRule::fixed(14);
            for (auto gid : groups) {
                const auto& group = *s.groups.find(gid);
                auto& color = tabs.emplace<ColorStripe>(
                    "mixer.group.color." + tid + "." + gid.str(), group.color);
                color.layout.width = ui::SizeRule::fixed(3);
                color.layout.height = ui::SizeRule::fixed(14);
                auto& tab = tabs.emplace<ui::Button>(
                    "mixer.group." + tid + "." + gid.str(),
                    (group.active ? "" : "· ") + views::objectName(s, gid));
                // The group's menu opens at its tab.
                tab.onClick = [this, gid, id, b = &tab] {
                    trackMenu_.openGroup(gid, {id}, b->bounds());
                };
                // An unnamed group's tab too narrow for "Group N" says the
                // number alone; a named one elides.
                if (group.name.empty()) {
                    const std::string words = views::objectName(s, gid);
                    if (words.starts_with("Group "))
                        tab.setNarrowText((group.active ? "" : "· ") + words.substr(6));
                }
                tab.layout.width = ui::SizeRule::fraction();
                tab.layout.height = ui::SizeRule::fixed(14);
            }
        }
        // Sends: name and level, two in view (more scroll); none leaves the
        // room to the chain. A click opens the routing matrix as "out" does,
        // Alt+click or Delete in a send's menu removes it.
        auto& sends = body.emplace<SendList>("mixer.sends." + tid);
        for (const auto& e : s.routes) {
            if (e.value->from.track != id) continue;
            const model::Id route = e.id;
            auto row = std::make_unique<SendRow>(
                "mixer.send." + route.str(), sendText(s, *e.value), e.value->mute, [this, tid] {
                    auto args = json::Value::object({{"track", tid}});
                    actions_.run("ui.routing", std::move(args));
                });
            row->remove = [this, route] { removeSend(route); };
            row->menu = [this, route](ui::Point p) { openSendMenu(route, p); };
            sendRows_.emplace_back(route, row.get());
            sends.addRow(std::move(row));
        }
        sends.visible = !sends.rows().empty();
        // Routing, where the signal enters and leaves: the record input
        // (channels) and the output ("out": a click opens the routing matrix,
        // a drag onto a buss or master makes a send), as in the TCP. A
        // master's "out" picks the device outputs it plays to (ADR-0056).
        auto& io = body.emplace<ui::Node>("mixer.io." + tid);
        io.layout.dir = ui::Layout::Dir::Row;
        io.layout.height = ui::SizeRule::fixed(kRoutingH);
        io.layout.gap = kCellGap;
        if (t.type == model::StripType::Master) {
            st.out = &io.emplace<ui::Button>("mixer.out." + tid, "out");
            st.out->onClick = [this, id, button = st.out] {
                if (pickOutput) pickOutput(id, button->bounds());
            };
            st.out->layout.width = ui::SizeRule::fraction();
        } else {
            if (t.type == model::StripType::Channel) {
                st.input = &io.emplace<ui::Button>("mixer.input." + tid, "in \u2014");
                st.input->onClick = [this, id, button = st.input] {
                    if (pickInput) pickInput(id, button->bounds());
                };
                st.input->layout.width = ui::SizeRule::fraction();
                st.input->layout.height = ui::SizeRule::fixed(kRoutingH);
            }
            auto out = std::make_unique<DragButton>("mixer.out." + tid, "out", [this, tid] {
                auto args = json::Value::object({{"track", tid}});
                actions_.run("ui.routing", std::move(args));
            });
            out->drag.notify = [this, tid](DragPhase phase, ui::Point p) {
                dragSend(tid, phase, p);
            };
            out->layout.width = t.type == model::StripType::Channel ? ui::SizeRule::fixed(30)
                                                                    : ui::SizeRule::fraction();
            st.out = static_cast<ui::Button*>(&io.add(std::move(out)));
        }
        st.out->layout.height = ui::SizeRule::fixed(kRoutingH);
        if (st.input) st.input->quiet = true;
        st.out->quiet = true;
        if (!st.input) st.out->icon = ui::Icon::Routing;
        // The pan shares the centre of the stereo row with utility switches
        // on either side. Dual pan and width each get their own dial.
        auto& util = body.emplace<ui::Node>("mixer.util." + tid);
        util.layout.dir = ui::Layout::Dir::Row;
        util.layout.height = ui::SizeRule::fixed(kPositionH);
        util.layout.gap = 1;
        util.layout.align = ui::Layout::Align::Center;
        st.polarity = &util.emplace<ui::Toggle>(
            "mixer.polarity." + tid, "\u00d8", "polarity",
            [this, tid](bool on) { (void)set(tid, "phase_invert", json::Value(on)); });
        st.pan = &util.emplace<ui::PanControl>("mixer.pan." + tid);
        st.pan->rotary = true;
        st.pan->layout.height = ui::SizeRule::fixed(kPositionH);
        st.mono = &util.emplace<ui::Toggle>(
            "mixer.mono." + tid, "mono", "mono",
            [this, tid](bool on) { (void)set(tid, "mono", json::Value(on)); });
        st.polarity->layout.width = st.mono->layout.width = ui::SizeRule::fixed(22);
        st.polarity->icon = ui::Icon::Polarity;
        st.mono->icon = ui::Icon::Mono;
        st.polarity->quiet = st.mono->quiet = true;
        st.polarity->layout.height = st.mono->layout.height = ui::SizeRule::fixed(kRoutingH);
        st.polarity->cell = st.mono->cell = true;
        // Each bar sets what the strip's pan mode gives it (ADR-0066).
        auto panBar = [this, tid, id, control = st.pan](int part) {
            return [this, tid, id, control, part](double value, ui::Gesture g) {
                if (g == ui::Gesture::End) edited_.insert(tid);
                if (g == ui::Gesture::Begin) ++gesture_;
                if (g == ui::Gesture::Begin || g == ui::Gesture::End) return;
                const model::Track* now = app_.head().tracks.find(id);
                if (!now) return;
                const char* field = panField(*now, part);
                (void)set(tid, field, json::Value(value),
                          g == ui::Gesture::Move ? "mixer." + std::string(field) + ":" + tid + ":" +
                                                       std::to_string(gesture_)
                                                 : "",
                          bool(control->gestureModifiers() & ui::kAlt));
            };
        };
        st.pan->onChange = panBar(0);
        st.pan->onSecondChange = panBar(1);
        // A drag on a modulated bar edits its route's depth (ADR-0096).
        st.pan->onDepth = [this, id](int part, double depth, ui::Gesture g) {
            const model::Track* now = app_.head().tracks.find(id);
            if (!now) return;
            const char* field = panField(*now, part);
            setDepth({id, field}, depth, g);
        };
        showPan(*st.pan, t);
        // The state row, over the fader: arm, monitor, mute, solo, one cell
        // each and always in that place. A buss has no arm or monitor and a
        // master no monitor: their cells stay empty, so M and S line up
        // across every strip (ADR-0057: a master records its output).
        auto& state = body.emplace<ui::Node>("mixer.state." + tid);
        state.layout.dir = ui::Layout::Dir::Row;
        state.layout.height = ui::SizeRule::fixed(kStateH);
        state.layout.gap = kCellGap;
        ui::Node* first = nullptr;
        ui::Node* second = nullptr;
        if (t.type != model::StripType::Buss) {
            st.arm = &state.emplace<ui::ArmButton>("mixer.arm." + tid, [this, tid](bool on) {
                (void)set(tid, "armed", json::Value(on));
            });
            first = st.arm;
        } else {
            first = &state.emplace<ui::Node>("mixer.state.1." + tid);
        }
        if (t.type == model::StripType::Channel) {
            st.monitor = &state.emplace<ui::MonitorButton>("mixer.monitor." + tid, [this, tid] {
                const auto parsed = model::Id::parse(tid);
                const model::Track* tr = parsed ? app_.head().tracks.find(*parsed) : nullptr;
                if (!tr) return;
                const char* next = tr->record.monitor == model::Monitor::Off  ? "on"
                                   : tr->record.monitor == model::Monitor::On ? "auto"
                                                                              : "off";
                (void)set(tid, "monitor", json::Value(std::string(next)));
            });
            second = st.monitor;
        } else {
            second = &state.emplace<ui::Node>("mixer.state.2." + tid);
        }
        st.mute = &state.emplace<ui::Toggle>(
            "mixer.mute." + tid, "M", "mute",
            [this, tid](bool on) { (void)set(tid, "mute", json::Value(on)); });
        st.solo =
            &state.emplace<ui::Toggle>("mixer.solo." + tid, "S", "solo", [this, tid](bool on) {
                (void)set(tid, "solo", json::Value(std::string(on ? "on" : "off")));
            });
        st.mute->cell = st.solo->cell = true;
        for (ui::Node* cell :
             {first, second, static_cast<ui::Node*>(st.mute), static_cast<ui::Node*>(st.solo)}) {
            cell->layout.width = ui::SizeRule::fraction();
            cell->layout.height = ui::SizeRule::fixed(kStateH);
        }
        auto& faderRow = body.emplace<ui::Node>("mixer.faderrow." + tid);
        frame->controls = &faderRow;
        faderRow.layout.dir = ui::Layout::Dir::Row;
        faderRow.layout.height = ui::SizeRule::fixed(kFaderH);
        // The fader, then the meter with its scale: the scale's ticks end
        // where the meter starts, so its numbers belong to the meter.
        auto& spacer = faderRow.emplace<ui::Node>("mixer.spacer." + tid);
        spacer.layout.width = ui::SizeRule::fraction();
        st.fader = &faderRow.emplace<ui::Fader>("mixer.fader." + tid);
        st.fader->layout.width = ui::SizeRule::fixed(36);
        constexpr float meterWidth = 22;
        auto& pair = faderRow.emplace<ui::Node>("mixer.meterpair." + tid);
        frame->meterPair = &pair;
        pair.layout.dir = ui::Layout::Dir::Row;
        pair.layout.width = ui::SizeRule::fixed(MeterScale::kWidth + meterWidth);
        pair.emplace<MeterScale>("mixer.scale." + tid);
        st.meter = &pair.emplace<ui::Meter>("mixer.meter." + tid);
        st.meter->layout.width = ui::SizeRule::fixed(meterWidth);
        st.meter->setMarks(MeterScale::marks());
        auto& spacer2 = faderRow.emplace<ui::Node>("mixer.spacer2." + tid);
        spacer2.layout.width = ui::SizeRule::fraction();
        st.fader->onDepth = [this, id](double depth, ui::Gesture g) {
            setDepth({id, "volume"}, depth, g);
        };
        // Under the fader its value; under the meter the highest peak shown.
        auto& values = body.emplace<ui::Node>("mixer.values." + tid);
        values.layout.dir = ui::Layout::Dir::Row;
        frame->values = &values;
        values.layout.height = ui::SizeRule::fixed(kReadoutH);
        st.value = &values.emplace<ui::Label>("mixer.value." + tid, ui::dbText(t.volumeDb),
                                              ui::Font::MonoBold, "small", "ink");
        st.fader->onChange = [this, tid, control = st.fader, label = st.value](double db,
                                                                               ui::Gesture g) {
            if (g == ui::Gesture::End) edited_.insert(tid);
            label->setText(ui::dbText(db));
            if (g == ui::Gesture::Begin) ++gesture_;
            if (g == ui::Gesture::Begin || g == ui::Gesture::End) return;
            (void)set(tid, "volume_db", json::Value(db),
                      g == ui::Gesture::Move
                          ? "mixer.volume:" + tid + ":" + std::to_string(gesture_)
                          : "",
                      bool(control->gestureModifiers() & ui::kAlt));
        };
        st.value->align = ui::kCenter | ui::kMiddle;
        st.value->layout.width = ui::SizeRule::fraction();
        st.peak = &values.emplace<PeakReadout>("mixer.peak." + tid, *st.meter);
        st.peak->layout.width = ui::SizeRule::fraction();
        // What the status line calls each control, as on the track's row.
        namespace names = views::names;
        st.fx->hint = names::kChain;
        st.addFx->hint = names::kAddFx;
        st.out->hint =
            t.type == model::StripType::Master ? names::kHardwareOutput : names::kRouting;
        if (st.input) st.input->hint = names::kInput;
        st.polarity->hint = names::kPolarity;
        st.mono->hint = names::kMono;
        st.pan->hint = names::kPan;
        st.mute->hint = names::kMute;
        st.solo->hint = names::kSolo;
        st.fader->hint = names::kVolume;
        meters_.attach(tid, st.meter);
        bank.addStrip(std::move(frame), t.type == model::StripType::Master);
        strips_.push_back(st);
    }
    for (const auto& e : s.groups) {
        if (!e.value->vca) continue;
        const auto gid = e.id;
        const auto tid = gid.str();
        Strip st;
        st.id = gid;
        st.track = tid;
        st.type = "vca";
        auto frame = std::make_unique<StripFrame>(
            "mixer.vca." + tid, bank.viewport(), [this, gid](ui::Point p) {
                // On the fader, mute or solo: the parameter menu.
                if (const char* param = learnableAt(gid.str(), p)) {
                    openParamMenu(root_, actions_, gid, param, {p.x, p.y, 1, 1});
                    return;
                }
                trackMenu_.openGroup(gid, {}, {p.x, p.y, 1, 1});
            });
        st.node = frame.get();
        frame->emplace<ColorStripe>("mixer.vca.color." + tid, e.value->color);
        frame->emplace<ui::Label>("mixer.vca.name." + tid, views::objectName(s, gid),
                                  ui::Font::UiBold, "small", "ink");
        auto& body = frame->addBody();
        body.emplace<ui::Label>("mixer.vca.badge." + tid, "VCA", ui::Font::Ui, "caption",
                                "ink-quiet");
        auto& filler = body.emplace<ui::Node>("mixer.vca.space." + tid);
        filler.layout.height = ui::SizeRule::fraction();
        // Their menus open at the button.
        auto& members =
            body.emplace<ui::Button>("mixer.vca.members." + tid,
                                     std::to_string(e.value->members.size()) +
                                         (e.value->members.size() == 1 ? " member" : " members"));
        members.onClick = [this, gid, b = &members] {
            trackMenu_.openGroup(gid, actions_.selection().tracks(), b->bounds());
        };
        auto& env = body.emplace<ui::Button>("mixer.vca.env." + tid, "env");
        env.onClick = [this, gid, b = &env] {
            if (envelopes) envelopes(gid, b->bounds());
        };
        auto setVca = [this, gid](const char* field, json::Value value,
                                  const std::string& gesture = {}) {
            if (!editing(gid.str())) return;
            auto args = json::Value::object();
            args["group"] = gid.str();
            args[field] = std::move(value);
            auto origin = kOrigin;
            origin.gesture = gesture;
            auto r = dispatcher_.execute({"vca.set", std::move(args), origin});
            if (!r && actions_.onError) actions_.onError(r.error().message);
        };
        // M and S in the cells they have on every strip, over the fader.
        auto& ms = body.emplace<ui::Node>("mixer.vca.ms." + tid);
        ms.layout.dir = ui::Layout::Dir::Row;
        ms.layout.height = ui::SizeRule::fixed(kStateH);
        ms.layout.gap = kCellGap;
        ui::Node* first = &ms.emplace<ui::Node>("mixer.vca.ms.1." + tid);
        ui::Node* second = &ms.emplace<ui::Node>("mixer.vca.ms.2." + tid);
        st.mute = &ms.emplace<ui::Toggle>("mixer.vca.mute." + tid, "M", "mute",
                                          [setVca](bool on) { setVca("mute", on); });
        st.solo = &ms.emplace<ui::Toggle>("mixer.vca.solo." + tid, "S", "solo",
                                          [setVca](bool on) { setVca("solo", on); });
        st.mute->cell = st.solo->cell = true;
        for (ui::Node* cell :
             {first, second, static_cast<ui::Node*>(st.mute), static_cast<ui::Node*>(st.solo)}) {
            cell->layout.width = ui::SizeRule::fraction();
            cell->layout.height = ui::SizeRule::fixed(kStateH);
        }
        st.fader = &body.emplace<ui::Fader>("mixer.vca.fader." + tid);
        frame->controls = st.fader;
        members.hint = {"The group's tracks", {}};
        env.hint = views::names::kEnvelopes;
        st.mute->hint = views::names::kMute;
        st.solo->hint = views::names::kSolo;
        st.fader->hint = views::names::kVolume;
        st.fader->layout.height = ui::SizeRule::fixed(kFaderH);
        st.fader->setValue(e.value->vca->volumeDb);
        st.value =
            &body.emplace<ui::Label>("mixer.vca.value." + tid, ui::dbText(e.value->vca->volumeDb),
                                     ui::Font::Mono, "caption", "ink-quiet");
        st.fader->onChange = [this, setVca, tid, label = st.value](double db, ui::Gesture g) {
            if (g == ui::Gesture::End) edited_.insert(tid);
            label->setText(ui::dbText(db));
            if (g == ui::Gesture::Begin) ++gesture_;
            if (g == ui::Gesture::Move || g == ui::Gesture::Set)
                setVca("volume_db", db,
                       g == ui::Gesture::Move ? "vca:" + tid + ":" + std::to_string(gesture_) : "");
        };
        bank.addStrip(std::move(frame), false);
        vcaStrips_.push_back(st);
    }
    root_.relayout();
    root_.damageAll();
}

const char* Mixer::learnableAt(const std::string& track, ui::Point p) const {
    for (const Strip& st : strips_) {
        if (st.track != track) continue;
        if (!static_cast<const StripFrame*>(st.node)->overBody(p)) return nullptr;
        const std::pair<const ui::Node*, const char*> controls[] = {
            {st.fader, "volume"}, {st.pan, "pan"},        {st.mute, "mute"},
            {st.solo, "solo"},    {st.arm, "armed"},      {st.polarity, "phase_invert"},
            {st.mono, "mono"},    {st.monitor, "monitor"}};
        for (const auto& [node, param] : controls)
            if (node && node->visible && node->bounds().contains(p)) return param;
    }
    for (const Strip& st : vcaStrips_) {
        if (st.track != track) continue;
        if (!static_cast<const StripFrame*>(st.node)->overBody(p)) return nullptr;
        const std::pair<const ui::Node*, const char*> controls[] = {
            {st.fader, "volume"}, {st.mute, "mute"}, {st.solo, "solo"}};
        for (const auto& [node, param] : controls)
            if (node && node->visible && node->bounds().contains(p)) return param;
    }
    return nullptr;
}

std::optional<views::ControlModulation> Mixer::modulationOf(const model::Session& s,
                                                            const model::EnvTarget& target) {
    const auto catalog = racks::catalog(app_);
    return views::controlModulation(
        s, target,
        [&catalog](const model::Session& at, const model::ModSource& source) {
            return catalog && racks::unipolarSource(at, *catalog, source);
        },
        &live_);
}

void Mixer::setDepth(const model::EnvTarget& target, double depth, ui::Gesture g) {
    if (!editing(target.object.str())) return;
    if (g == ui::Gesture::Begin) ++gesture_;
    if (g == ui::Gesture::Begin || g == ui::Gesture::End) return;
    const auto mod = modulationOf(app_.head(), target);
    if (!mod) return;
    auto args = json::Value::object({{"modulation", mod->route.str()}, {"depth", depth}});
    cmd::Origin origin = kOrigin;
    if (g == ui::Gesture::Move)
        origin.gesture = "mixer.depth:" + mod->route.str() + ":" + std::to_string(gesture_);
    if (auto r = dispatcher_.execute({"modulation.set", std::move(args), origin});
        !r && actions_.onError)
        actions_.onError(std::string("mixer: ") + r.error().message);
}

// The fader's and each pan bar's modulation: a bar beside it, and a drag on
// the bar for depth (ui::ModulationView). A dual pan's bars take none.
void Mixer::showModulation(Strip& st, const model::Track& t) {
    const model::Session& s = app_.head();
    const model::Id id = st.id;
    auto view = [&](const char* param) -> std::optional<ui::ModulationView> {
        if (!views::stripModulatable(s, id, param)) return std::nullopt;
        const auto mod = modulationOf(s, {id, param});
        return mod ? std::optional(mod->view) : std::nullopt;
    };
    st.fader->setModulation(view("volume"));
    const bool dual = t.type != model::StripType::Master && t.panMode == model::PanMode::Dual;
    st.pan->setModulation(0, dual ? std::nullopt : view("pan"));
    st.pan->setModulation(
        1, !dual && t.type != model::StripType::Master ? view("width") : std::nullopt);
}

void Mixer::update() {
    const model::Session& s = app_.head();
    if (consoleEncode_) consoleEncode_->setValue(consoleId(s.project->consoleEncode));
    if (consoleDecode_) consoleDecode_->setValue(consoleId(s.project->consoleDecode));
    if (displayed_ && !displayed_->routes.sameStorage(s.routes)) {
        for (const auto& [id, row] : sendRows_) {
            const auto* route = s.routes.find(id);
            if (route != displayed_->routes.find(id)) row->setText(sendText(s, *route));
        }
    }
    for (auto& st : vcaStrips_) {
        const auto* g = s.groups.find(st.id);
        if (!g || !g->vca) continue;
        if (!st.fader->dragging() && st.fader->value() != g->vca->volumeDb) {
            st.fader->setValue(g->vca->volumeDb);
            st.value->setText(ui::dbText(g->vca->volumeDb));
        }
        st.mute->setOn(g->vca->mute);
        st.solo->setOn(g->vca->solo);
    }
    const bool sameModulation = displayed_ && s.modulations.sameStorage(displayed_->modulations) &&
                                s.modules.sameStorage(displayed_->modules) &&
                                s.cables.sameStorage(displayed_->cables);
    for (Strip& st : strips_) {
        const model::Id id = st.id;
        const auto* t = s.tracks.find(id);
        // Port labels can change independently of the track's revision.
        if (st.input && inputText) st.input->setText(inputText(id));
        if (t->type == model::StripType::Master && st.out && outputText)
            st.out->setText(outputText(id));
        if (!st.fader->dragging() && st.fader->value() != t->volumeDb) {
            st.fader->setValue(t->volumeDb);
            st.value->setText(ui::dbText(t->volumeDb));
        }
        if (sameModulation && t == displayed_->tracks.find(id) && !edited_.contains(st.track))
            continue;
        showPan(*st.pan, *t);
        showModulation(st, *t);
        st.mute->setOn(t->mute);
        st.solo->setOn(t->solo != model::Solo::Off);
        st.polarity->enabled = st.mono->enabled = !t->freeze;
        st.addFx->enabled = !t->freeze;
        st.fx->setEmphasis(!t->chain.empty() || !t->inputChain.empty());
        st.fx->setMark(views::chainModulated(s, id) ? std::string(views::kModMark) : std::string(),
                       views::chainModulationOn(s, id) ? "signal-cv" : "ink-faint");
        if (st.arm) st.arm->enabled = !t->freeze;
        if (st.monitor) st.monitor->enabled = !t->freeze;
        st.polarity->setOn(t->phaseInvert);
        st.mono->setOn(t->mono);
        if (st.arm) st.arm->setOn(t->record.armed);
        if (st.monitor)
            st.monitor->setMode(
                t->record.monitor == model::Monitor::Off  ? ui::MonitorButton::Mode::Off
                : t->record.monitor == model::Monitor::On ? ui::MonitorButton::Mode::On
                                                          : ui::MonitorButton::Mode::Auto);
    }
}

}  // namespace supple::gui
