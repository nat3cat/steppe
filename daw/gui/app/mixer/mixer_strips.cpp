// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// The mixer's strips: made from the session, and kept on it (docs/specs/gui-arrange.md#mixer).
#include <algorithm>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "mixer/mixer.h"
#include "mixer/mixer_widgets.h"
#include "mixer/pan_menu.h"
#include "mixer/strip_learn.h"
#include "plugins/param_menu.h"
#include "rack/rack_controls.h"
#include "supple/model/env_curve.h"
#include "supple/model/groups.h"
#include "supple/model/schemas.h"
#include "supple/ui/forms.h"
#include "supple/views/control_names.h"
#include "supple/views/envelope_lane.h"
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
    std::map<std::string, float> scrolls;
    std::optional<std::pair<model::Id, std::optional<std::string>>> renaming;  // a name being typed
    if (keepLists)
        for (const Strip& st : strips_) {
            scrolls[st.track] = static_cast<FxList*>(st.chain)->scroll();
            if (const auto* name = static_cast<NameEdit*>(st.rename); name->editing())
                renaming = {st.id, name->typed()};
        }
    for (const Strip& s : strips_) meters_.detach(s.meter);
    strips_.clear();
    vcaStrips_.clear();
    sendRows_.clear();
    static_cast<StripRow*>(row_)->clear();
    const model::Session& s = app_.head();
    // Track tree in panel order, with masters pinned at the end.
    for (model::Id id : views::stripOrder(s, true)) addTrackStrip(id, *s.tracks.find(id));
    for (const Strip& st : strips_)
        if (const auto at = scrolls.find(st.track); at != scrolls.end())
            static_cast<FxList*>(st.chain)->setScroll(at->second);
    for (const auto& e : s.groups)
        if (e.value->vca) addVcaStrip(e.id, *e.value);
    root_.relayout();
    root_.damageAll();
    for (const Strip& st : strips_)
        if (renaming && st.id == renaming->first)
            static_cast<NameEdit*>(st.rename)->resume(renaming->second);
}

// The strips' controls hold the ids, so they are made again, before anything reaches one.
void Mixer::idsMoved(const NotedIds& ids) {
    if (!panel_) return;
    root_.cancelWithin(panel_);
    for (Strip& st : strips_) {
        ids.follow(st.id);
        st.track = st.id.str();
    }
    displayed_.reset();
    follow();
}

std::unique_ptr<StripFrame> Mixer::makeFrame(Strip& st, const std::string& nodeId,
                                             std::function<void(ui::Point)> menu) {
    auto frame = std::make_unique<StripFrame>(
        nodeId, static_cast<StripRow*>(row_)->viewport(),
        [this, id = st.id, menu = std::move(menu)](ui::Point p) {
            // On a control: the parameter menu (MIDI learn, lane, reset; a
            // pan's mode and law), as in the track panel.
            if (const char* param = learnableAt(id.str(), p))
                openParamMenu(root_, actions_, id, param, {p.x, p.y, 1, 1});
            else
                menu(p);
        });
    st.node = frame.get();
    return frame;
}

void Mixer::addTrackStrip(model::Id id, const model::Track& t) {
    Strip st;
    st.id = id;
    st.track = id.str();
    st.type = model::stripTypeName(t.type);
    const std::string& tid = st.track;
    auto frame = makeFrame(st, "mixer.strip." + tid,
                           [this, id](ui::Point p) { trackMenu_.open(id, {p.x, p.y, 1, 1}, {}); });
    frame->master = t.type == model::StripType::Master;
    frame->color = t.color;
    frame->select = [this, id](unsigned mods) { selectStrip(id, mods); };
    frame->selected = [this, id] { return actions_.selection().hasTrack(id); };
    // Everything but the first master can be dragged: tr_0 stays first.
    if (id != model::kMaster)
        frame->drag.notify = [this, tid](DragPhase phase, ui::Point p) {
            dragStrip(tid, phase, p);
        };
    frame->emplace<ColorStripe>("mixer.color." + tid, t.color);
    addNameRow(st, *frame, t);
    ui::Node& body = frame->addBody();
    addFxRow(st, body, t);
    addChain(st, body, t);
    addGroupTabs(st, body);
    addSends(st, body);
    addRouting(st, body, t);
    addPosition(st, body, t);
    addStateRow(st, body, t);
    addFader(st, *frame, body, t);
    meters_.attach(tid, st.meter);
    static_cast<StripRow*>(row_)->addStrip(std::move(frame), t.type == model::StripType::Master);
    strips_.push_back(std::move(st));
}

// A press on a strip: the strips picked, and the tracks linked to them.
void Mixer::selectStrip(model::Id id, unsigned mods) {
    std::vector<model::Id> shown;
    for (const Strip& strip : strips_) shown.push_back(strip.id);
    actions_.selection().clickTrack(app_.head(), id, mods, shown);
    showSelection();
}

// The type's mark (a buss or a master), a frozen track's snowflake and the
// name, which has the strip's width to itself.
void Mixer::addNameRow(Strip& st, ui::Node& frame, const model::Track& t) {
    const std::string& tid = st.track;
    const bool buss = t.type == model::StripType::Buss;
    auto& row = ui::addRow(frame, "mixer.namerow." + tid, kNameH, buss ? 2.f : 4.f);
    if (trackNumber && t.type != model::StripType::Master)
        row.emplace<ChannelNumber>(st.id, t.color, trackNumber);
    if (t.type != model::StripType::Channel)
        row.emplace<TypeMark>("mixer.type." + tid,
                              buss ? ui::TrackGlyph::Buss : ui::TrackGlyph::Master);
    if (t.freeze) row.emplace<FrozenMark>("mixer.frozen." + tid);
    auto& name = row.emplace<NameEdit>(
        tid, model::trackLabel(app_.head(), st.id),
        [this, tid](const std::string& text) { (void)set(tid, "name", text); });
    if (buss && !t.children.empty()) {
        const bool folded = t.folderCompact == 2;
        auto& fold =
            row.emplace<ui::Button>("mixer.fold." + tid, folded ? "Expand buss" : "Collapse buss",
                                    [this, tid, folded] { (void)set(tid, "collapsed", !folded); });
        fold.symbol(folded ? ui::Icon::Next : ui::Icon::Down);
        fold.layout.width = fold.layout.height = ui::SizeRule::fixed(18);
    }
    st.name = name.label();
    st.rename = &name;
}

// The plug-in list's own line: "fx" (the chain window) at its left and "+"
// (the plug-in browser) at its right, a rule between them.
void Mixer::addFxRow(Strip& st, ui::Node& body, const model::Track& t) {
    const std::string& tid = st.track;
    auto& row = ui::addRow(body, "mixer.fxrow." + tid, kFxRowH, 4);
    const auto button = [&](const char* id, const char* label, const char* action, float width) {
        auto& b = row.emplace<ui::Button>(id + tid, label, [this, tid, action] {
            actions_.run(action, json::Value::object({{"track", tid}}));
        });
        b.layout.width = ui::SizeRule::fixed(width);
        b.layout.height = ui::SizeRule::fixed(kFxRowH);
        b.quiet = true;
        return &b;
    };
    st.fx = button("mixer.fxadd.", "FX", "ui.fx.chain", 28);
    row.emplace<RuleLine>("mixer.fxrule." + tid);
    st.addFx = button("mixer.addfx.", "+", "ui.fx.add", 22);
    st.addFx->icon = ui::Icon::Plus;
    st.addFx->iconOnly = true;
    st.fx->hint = views::names::kChain;
    st.addFx->hint = views::names::kAddFx;
    // "fx" is in the warning colour where the chain holds a plug-in that is
    // disabled or failed, as in the track list.
    st.fx->setTextColor(attention_.chainNeeds(app_.head(), t) ? "meter-hot" : "");
}

// The one section that takes the room the panel's height gives: the racks
// that feed the strip, its modulator racks, then its plug-ins.
void Mixer::addChain(Strip& st, ui::Node& body, const model::Track& t) {
    const model::Session& s = app_.head();
    const std::string& tid = st.track;
    auto& chain = body.emplace<FxList>("mixer.fx." + tid);
    st.chain = &chain;
    chain.onDoubleClick = [this, tid] {
        actions_.run("ui.fx.add", json::Value::object({{"track", tid}}));
    };
    // A modulator that also feeds the strip shows once, where it feeds, as a
    // mod slot.
    const std::vector<model::Id> modulators = racks::modRacks(s, st.id);
    std::vector<model::Id> slots;
    if (t.type == model::StripType::Channel) slots = racks::racksFeeding(s, st.id);
    for (model::Id rack : modulators)
        if (std::ranges::find(slots, rack) == slots.end()) slots.push_back(rack);
    for (model::Id rack : slots) {
        const bool mod = std::ranges::find(modulators, rack) != modulators.end();
        auto slot = std::make_unique<RackSlot>(
            (mod ? "mixer.mod." : "mixer.rack.") + tid + "." + rack.str(),
            model::rackLabel(s, rack),
            [this, rack] {
                if (openRack) openRack(rack);
            },
            mod);
        st.racks.push_back(&chain.addRack(std::move(slot)));
    }
    for (std::size_t at = 0; at < t.chain.size(); ++at)
        if (const model::FxInstance* f = s.fx.find(t.chain[at]))
            chain.addSlot(makeSlot(st, t, *f, at));
}

// A bypass that a curve plays shows what it plays, as the effect's row in the effects window does.
void Mixer::showState(FxSlot& slot, model::Id fx, const model::FxInstance& f) const {
    using Mark = FxAttention::Mark;
    const Mark mark = attention_.markOf(fx, f);
    const bool bypassed = views::automated(automated_, fx, model::kBypassParam)
                              ? automated_.at(fx).find(model::kBypassParam)->second >= 0.5
                              : f.bypass;
    const auto state = mark == Mark::Disabled ? FxSlot::State::Disabled
                       : mark == Mark::Failed ? FxSlot::State::Failed
                       : f.offline            ? FxSlot::State::Offline
                       : bypassed             ? FxSlot::State::Bypassed
                                              : FxSlot::State::On;
    if (std::exchange(slot.state, state) != state) slot.invalidate();
}

std::unique_ptr<FxSlot> Mixer::makeSlot(const Strip& st, const model::Track& t,
                                        const model::FxInstance& f, std::size_t at) {
    using Mark = FxAttention::Mark;
    const model::Session& s = app_.head();
    const model::Id fx = t.chain[at];
    const std::string label = views::objectName(s, fx);
    auto slot = std::make_unique<FxSlot>(
        "mixer.fx." + fx.str(), label,
        [this, fx, label] {
            // Disabled or failed plug-ins have no editor to open.
            const model::FxInstance* now = app_.head().fx.find(fx);
            const Mark mark = now ? attention_.markOf(fx, *now) : Mark::None;
            if (mark == Mark::Disabled)
                commands_.notices().error(
                    label +
                    " is disabled for this run and not loaded. Right-click it to enable it.");
            else if (mark == Mark::Failed)
                commands_.notices().error(attention_.failureMessage(fx, label));
            else
                actions_.run("ui.fx.editor", json::Value::object({{"fx", fx.str()}}));
        },
        at);
    slot->drag.notify = [this, tid = st.track, fx, s = slot.get()](DragPhase phase, ui::Point p) {
        dragFx(tid, fx, phase, p, s->drag.mods);
    };
    slot->menu = [this, fx, s = slot.get()](ui::Point p) { openFxMenu(fx, s->bounds(), p); };
    slot->remove = [this, fx] { removeFx(fx); };
    slot->enabled = !t.freeze;
    slot->modulated = views::fxModulated(s, fx);
    slot->modulationOn = views::fxModulationOn(s, fx);
    showState(*slot, fx, f);
    return slot;
}

void Mixer::addGroupTabs(Strip& st, ui::Node& body) {
    const model::Session& s = app_.head();
    if (s.groups.empty()) return;
    constexpr float kTabH = 14;
    const std::string& tid = st.track;
    auto& tabs = ui::addRow(body, "mixer.groups." + tid, kTabH, 0);
    for (model::Id gid : model::trackGroups(s, st.id)) {
        const auto& group = *s.groups.find(gid);
        const std::string name = views::objectName(s, gid), off = group.active ? "" : "· ";
        auto& color =
            tabs.emplace<ColorStripe>("mixer.group.color." + tid + "." + gid.str(), group.color);
        color.layout.width = ui::SizeRule::fixed(3);
        color.layout.height = ui::SizeRule::fixed(kTabH);
        auto& tab = tabs.emplace<ui::Button>("mixer.group." + tid + "." + gid.str(), off + name);
        tab.onClick = [this, gid, id = st.id, b = &tab] {
            trackMenu_.openGroup(gid, {id}, b->bounds());
        };
        // An unnamed group's tab too narrow for "Group N" says the number
        // alone; a named one elides.
        if (constexpr std::string_view kGroup = "Group ";
            group.name.empty() && name.starts_with(kGroup))
            tab.setNarrowText(off + name.substr(kGroup.size()));
        tab.layout.width = ui::SizeRule::fraction();
        tab.layout.height = ui::SizeRule::fixed(kTabH);
    }
}

void Mixer::addSends(Strip& st, ui::Node& body) {
    const model::Session& s = app_.head();
    auto& sends = body.emplace<SendList>("mixer.sends." + st.track);
    for (const auto& e : s.routes) {
        if (e.value->from.track != st.id) continue;
        const model::Id route = e.id;
        auto row = std::make_unique<SendRow>(
            "mixer.send." + route.str(), sendText(s, *e.value), e.value->mute,
            [this, tid = st.track] {
                actions_.run("ui.routing", json::Value::object({{"track", tid}}));
            });
        row->remove = [this, route] { removeSend(route); };
        row->menu = [this, route](ui::Point p) { openSendMenu(route, p); };
        sendRows_.emplace_back(route, row.get());
        sends.addRow(std::move(row));
    }
    sends.visible = sends.count() > 0;
}

// Where the signal enters and leaves: a channel's record input, and "out",
// where a click opens the routing matrix and a drag onto a buss or master
// makes a send. A master's picks the device outputs it plays to.
void Mixer::addRouting(Strip& st, ui::Node& body, const model::Track& t) {
    const model::Id id = st.id;
    const std::string& tid = st.track;
    const bool channel = t.type == model::StripType::Channel;
    auto& row = ui::addRow(body, "mixer.io." + tid, kRoutingH, kCellGap);
    if (channel) {
        st.input = &row.emplace<ui::Button>("mixer.input." + tid, "in —");
        st.input->onClick = [this, id, button = st.input] {
            if (pickInput) pickInput(id, button->bounds());
        };
        st.input->layout.width = ui::SizeRule::fraction();
        st.input->layout.height = ui::SizeRule::fixed(kRoutingH);
        st.input->quiet = true;
        st.input->hint = views::names::kInput;
    }
    if (t.type == model::StripType::Master) {
        st.out = &row.emplace<ui::Button>("mixer.out." + tid, "out");
        st.out->onClick = [this, id, button = st.out] {
            if (pickOutput) pickOutput(id, button->bounds());
        };
        st.out->hint = views::names::kHardwareOutput;
    } else {
        auto& out = row.emplace<DragButton>("mixer.out." + tid, "out", [this, tid] {
            actions_.run("ui.routing", json::Value::object({{"track", tid}}));
        });
        out.drag.notify = [this, tid](DragPhase phase, ui::Point p) { dragSend(tid, phase, p); };
        st.out = &out;
        st.out->hint = views::names::kRouting;
    }
    st.out->layout.width = channel ? ui::SizeRule::fixed(30) : ui::SizeRule::fraction();
    st.out->layout.height = ui::SizeRule::fixed(kRoutingH);
    st.out->quiet = true;
    if (!channel) st.out->icon = ui::Icon::Routing;
}

// The pan, with the polarity and mono switches on either side of it. Dual pan
// and width each get their own dial.
void Mixer::addPosition(Strip& st, ui::Node& body, const model::Track& t) {
    const model::Id id = st.id;
    const std::string& tid = st.track;
    auto& row = ui::addRow(body, "mixer.util." + tid, kPositionH, 1);
    const auto toggle = [&](const char* node, const char* text, const char* look, const char* field,
                            ui::Icon icon) {
        auto& b = row.emplace<ui::Toggle>(
            node + tid, text, look, [this, tid, field](bool on) { (void)set(tid, field, on); });
        b.layout.width = ui::SizeRule::fixed(22);
        b.layout.height = ui::SizeRule::fixed(kRoutingH);
        b.icon = icon;
        b.quiet = b.cell = true;
        return &b;
    };
    st.polarity = toggle("mixer.polarity.", "Ø", "polarity", "phase_invert", ui::Icon::Polarity);
    st.pan = &row.emplace<ui::PanControl>("mixer.pan." + tid);
    st.mono = toggle("mixer.mono.", "mono", "mono", "mono", ui::Icon::Mono);
    st.polarity->hint = views::names::kPolarity;
    st.pan->hint = views::names::kPan;
    st.mono->hint = views::names::kMono;
    st.pan->rotary = true;
    st.pan->layout.height = ui::SizeRule::fixed(kPositionH);
    // Each bar sets what the strip's pan mode gives it.
    const auto bar = [this, tid, id, control = st.pan](int part) {
        return [this, tid, id, control, part](double value, ui::Gesture g) {
            const model::Track* now = app_.head().tracks.find(id);
            if (const auto gesture = changing(tid, g); gesture && now)
                (void)set(tid, panField(*now, part), value, *gesture,
                          (control->gestureModifiers() & ui::kAlt) != 0);
        };
    };
    st.pan->onChange = bar(0);
    st.pan->onSecondChange = bar(1);
    // A drag on a modulated bar edits its route's depth.
    st.pan->onDepth = [this, id](int part, double depth, ui::Gesture g) {
        if (const model::Track* now = app_.head().tracks.find(id))
            setDepth({id, panField(*now, part)}, depth, g);
    };
    showPan(*st.pan, t);
}

// Over the fader: arm, monitor, mute, solo, one cell each and always in that
// place. A buss has no arm or monitor and a master no monitor (a master
// records its output): their cells stay empty, so M and S line up across
// every strip.
void Mixer::addStateRow(Strip& st, ui::Node& body, const model::Track& t) {
    const std::string& tid = st.track;
    auto& row = ui::addRow(body, "mixer.state." + tid, kStateH, kCellGap);
    if (t.type != model::StripType::Buss)
        st.arm = &row.emplace<ui::ArmButton>("mixer.arm." + tid,
                                             [this, tid](bool on) { (void)set(tid, "armed", on); });
    else
        row.emplace<ui::Node>("mixer.state.1." + tid);
    if (t.type == model::StripType::Channel)
        st.monitor = &row.emplace<ui::MonitorButton>("mixer.monitor." + tid, [this, id = st.id] {
            const model::Track* now = app_.head().tracks.find(id);
            if (!now) return;
            const char* next = now->record.monitor == model::Monitor::Off  ? "on"
                               : now->record.monitor == model::Monitor::On ? "auto"
                                                                           : "off";
            (void)set(id.str(), "monitor", next);
        });
    else
        row.emplace<ui::Node>("mixer.state.2." + tid);
    st.mute = &row.emplace<ui::Toggle>("mixer.mute." + tid, "M", "mute",
                                       [this, tid](bool on) { (void)set(tid, "mute", on); });
    st.solo = &row.emplace<ui::Toggle>("mixer.solo." + tid, "S", "solo", [this, tid](bool on) {
        (void)set(tid, "solo", on ? "on" : "off");
    });
    shareCells(st, row);
}

// The fader, then the meter with its scale: the scale's ticks end where the
// meter starts, so its numbers belong to the meter. Under the fader its
// value; under the meter the highest peak shown.
void Mixer::addFader(Strip& st, StripFrame& frame, ui::Node& body, const model::Track& t) {
    constexpr float kMeterWidth = 22, kFaderWidth = 36;
    const std::string& tid = st.track;
    auto& row = ui::addRow(body, "mixer.faderrow." + tid, kFaderH, 0);
    row.layout.align = ui::Layout::Align::Stretch;
    frame.controls = &row;
    row.emplace<ui::Node>("mixer.spacer." + tid).layout.width = ui::SizeRule::fraction();
    st.fader = &row.emplace<ui::Fader>("mixer.fader." + tid);
    st.fader->layout.width = ui::SizeRule::fixed(kFaderWidth);
    st.fader->hint = views::names::kVolume;
    auto& pair = row.emplace<ui::Node>("mixer.meterpair." + tid);
    frame.meterPair = &pair;
    pair.layout.dir = ui::Layout::Dir::Row;
    pair.layout.width = ui::SizeRule::fixed(MeterScale::kWidth + kMeterWidth);
    pair.emplace<MeterScale>("mixer.scale." + tid);
    st.meter = &pair.emplace<ui::Meter>("mixer.meter." + tid);
    st.meter->layout.width = ui::SizeRule::fixed(kMeterWidth);
    st.meter->setMarks(MeterScale::marks());
    row.emplace<ui::Node>("mixer.spacer2." + tid).layout.width = ui::SizeRule::fraction();
    auto& values = body.emplace<ui::Node>("mixer.values." + tid);
    values.layout.dir = ui::Layout::Dir::Row;
    values.layout.height = ui::SizeRule::fixed(kReadoutH);
    frame.values = &values;
    st.value = &values.emplace<ui::Label>("mixer.value." + tid, ui::dbText(t.volumeDb),
                                          ui::Font::MonoBold, "small", "ink");
    st.value->align = ui::kCenter | ui::kMiddle;
    st.peak = &values.emplace<PeakReadout>("mixer.peak." + tid, *st.meter);
    st.value->layout.width = st.peak->layout.width = ui::SizeRule::fraction();
    st.fader->onChange = [this, tid, control = st.fader, label = st.value](double db,
                                                                           ui::Gesture g) {
        label->setText(ui::dbText(db));
        if (const auto gesture = changing(tid, g))
            (void)set(tid, "volume_db", db, *gesture,
                      (control->gestureModifiers() & ui::kAlt) != 0);
    };
    st.fader->onDepth = [this, id = st.id](double depth, ui::Gesture g) {
        setDepth({id, "volume"}, depth, g);
    };
}

void Mixer::addVcaStrip(model::Id gid, const model::TrackGroup& group) {
    Strip st;
    st.id = gid;
    st.track = gid.str();
    st.type = "vca";
    const std::string& tid = st.track;
    auto frame = makeFrame(st, "mixer.vca." + tid, [this, gid](ui::Point p) {
        trackMenu_.openGroup(gid, {}, {p.x, p.y, 1, 1});
    });
    frame->emplace<ColorStripe>("mixer.vca.color." + tid, group.color);
    frame->emplace<ui::Label>("mixer.vca.name." + tid, views::objectName(app_.head(), gid),
                              ui::Font::UiBold, "small", "ink");
    auto& body = frame->addBody();
    body.emplace<ui::Label>("mixer.vca.badge." + tid, "VCA", ui::Font::Ui, "caption", "ink-quiet");
    body.emplace<ui::Node>("mixer.vca.space." + tid).layout.height = ui::SizeRule::fraction();
    // Their menus open at the button.
    const std::size_t n = group.members.size();
    auto& members = body.emplace<ui::Button>("mixer.vca.members." + tid,
                                             std::to_string(n) + (n == 1 ? " member" : " members"));
    members.hint = {"The group's tracks", {}};
    members.onClick = [this, gid, b = &members] {
        trackMenu_.openGroup(gid, actions_.selection().tracks(), b->bounds());
    };
    auto& env = body.emplace<ui::Button>("mixer.vca.env." + tid, "env");
    env.hint = views::names::kEnvelopes;
    env.onClick = [this, gid, b = &env] {
        if (envelopes) envelopes(gid, b->bounds());
    };
    // M and S in the cells they have on every strip, over the fader.
    auto& row = ui::addRow(body, "mixer.vca.ms." + tid, kStateH, kCellGap);
    row.emplace<ui::Node>("mixer.vca.ms.1." + tid);
    row.emplace<ui::Node>("mixer.vca.ms.2." + tid);
    st.mute = &row.emplace<ui::Toggle>("mixer.vca.mute." + tid, "M", "mute",
                                       [this, gid](bool on) { setVca(gid, "mute", on); });
    st.solo = &row.emplace<ui::Toggle>("mixer.vca.solo." + tid, "S", "solo",
                                       [this, gid](bool on) { setVca(gid, "solo", on); });
    shareCells(st, row);
    st.fader = &body.emplace<ui::Fader>("mixer.vca.fader." + tid);
    frame->controls = st.fader;
    st.fader->hint = views::names::kVolume;
    st.fader->layout.height = ui::SizeRule::fixed(kFaderH);
    st.fader->setValue(group.vca->volumeDb);
    st.value = &body.emplace<ui::Label>("mixer.vca.value." + tid, ui::dbText(group.vca->volumeDb),
                                        ui::Font::Mono, "caption", "ink-quiet");
    st.fader->onChange = [this, gid, label = st.value](double db, ui::Gesture g) {
        label->setText(ui::dbText(db));
        if (const auto gesture = changing(gid.str(), g)) setVca(gid, "volume_db", db, *gesture);
    };
    static_cast<StripRow*>(row_)->addStrip(std::move(frame), false);
    vcaStrips_.push_back(std::move(st));
}

// The state row's cells share its width.
void Mixer::shareCells(Strip& st, ui::Node& row) {
    st.mute->cell = st.solo->cell = true;
    st.mute->hint = views::names::kMute;
    st.solo->hint = views::names::kSolo;
    for (const auto& cell : row.children()) {
        cell->layout.width = ui::SizeRule::fraction();
        cell->layout.height = ui::SizeRule::fixed(kStateH);
    }
}

// A control's gesture: what set() takes for it (the drag's undo step, or
// none for a single change); nothing at its ends.
std::optional<std::string> Mixer::changing(const std::string& control, ui::Gesture g) {
    if (g == ui::Gesture::End) edited_.insert(control);
    if (g == ui::Gesture::Begin) ++gesture_;
    if (g == ui::Gesture::Begin || g == ui::Gesture::End) return std::nullopt;
    return g == ui::Gesture::Move ? "mixer:" + control + ":" + std::to_string(gesture_)
                                  : std::string();
}

void Mixer::setVca(model::Id group, const char* field, json::Value value,
                   const std::string& gesture) {
    if (!editing(group.str())) return;
    auto args = json::Value::object({{"group", group.str()}});
    args[field] = std::move(value);
    edit("vca.set", std::move(args), gesture);
}

const char* Mixer::learnableAt(const std::string& track, ui::Point p) const {
    for (const auto* strips : {&strips_, &vcaStrips_})
        for (const Strip& st : *strips) {
            if (st.track != track) continue;
            if (!static_cast<const StripFrame*>(st.node)->overBody(p)) return nullptr;
            const std::pair<const ui::Node*, const char*> controls[] = {
                {st.fader, "volume"}, {st.pan, "pan"},        {st.mute, "mute"},
                {st.solo, "solo"},    {st.arm, "armed"},      {st.polarity, "phase_invert"},
                {st.mono, "mono"},    {st.monitor, "monitor"}};
            for (const auto& [node, param] : controls)
                if (node && node->visible && node->bounds().contains(p)) return param;
        }
    return nullptr;
}

void Mixer::setDepth(const model::EnvTarget& target, double depth, ui::Gesture g) {
    if (!editing(target.object.str())) return;
    const auto gesture = changing(target.object.str(), g);
    const auto mod = gesture ? racks::controlModulation(app_, target) : std::nullopt;
    if (mod)
        edit("modulation.set",
             json::Value::object({{"modulation", mod->route.str()}, {"depth", depth}}), *gesture);
}

// The fader's and each pan bar's modulation: a bar beside it, and a drag on
// the bar for depth (ui::ModulationView). A dual pan's bars take none.
void Mixer::showModulation(Strip& st, const model::Track& t) {
    const model::Session& s = app_.head();
    const model::Id id = st.id;
    auto view = [&](const char* param) -> std::optional<ui::ModulationView> {
        if (!views::stripModulatable(s, id, param)) return std::nullopt;
        const auto mod = racks::controlModulation(app_, {id, param}, &live_);
        return mod ? std::optional(mod->view) : std::nullopt;
    };
    st.fader->setModulation(view("volume"));
    const bool dual = t.type != model::StripType::Master && t.panMode == model::PanMode::Dual;
    st.pan->setModulation(0, dual ? std::nullopt : view("pan"));
    st.pan->setModulation(
        1, !dual && t.type != model::StripType::Master ? view("width") : std::nullopt);
}

void Mixer::showLevels(Strip& st) {
    const model::Session& s = app_.head();
    const auto show = [&](double db, bool mute, const char* quiet) {
        namespace names = views::names;
        const bool level = views::automated(automated_, st.id, "volume");
        if (!st.fader->dragging() && st.fader->value() != db) {
            st.fader->setValue(db);
            st.value->setText(ui::dbText(db));
        }
        st.fader->hint = level ? names::kVolumeAutomated : names::kVolume;
        st.value->setColor(level ? "accent" : quiet);
        st.mute->setOn(mute);
        st.mute->hint =
            views::automated(automated_, st.id, "mute") ? names::kMuteAutomated : names::kMute;
    };
    if (const model::TrackGroup* group = s.groups.find(st.id); group && group->vca) {
        const auto value = [&](const char* param) {
            return views::automated(automated_, st.id, param)
                       ? automated_.at(st.id).at(param)
                       : model::mixerValue(s, {st.id, param});
        };
        return show(value("volume"), value("mute") >= 0.5, "ink-quiet");
    }
    const model::Track* own = s.tracks.find(st.id);
    if (!own) return;
    model::Track room;
    const model::Track& t = views::shownTrack(automated_, st.id, *own, room);
    show(t.volumeDb, t.mute, "ink");
    showPan(*st.pan, t);
    st.pan->hint =
        views::panAutomated(automated_, st.id) ? views::names::kPanAutomated : views::names::kPan;
    for (FxSlot* slot : static_cast<FxList*>(st.chain)->slots()) {
        if (slot->chainIndex >= t.chain.size()) continue;
        const model::Id fx = t.chain[slot->chainIndex];
        if (const model::FxInstance* f = s.fx.find(fx)) showState(*slot, fx, *f);
    }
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
        showLevels(st);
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
        showLevels(st);
        if (sameModulation && t == displayed_->tracks.find(id) && !edited_.contains(st.track))
            continue;
        showModulation(st, *t);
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
