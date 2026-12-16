// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// One offset per strike. A drag keeps the distance between selected
// notes and a typed value sets them all to the same offset.
#include "midi_editor_internal.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <map>
#include "music_widgets.h"
#include "supple/engine/app.h"
#include "supple/model/schemas.h"
#include "supple/ui/popup.h"
#include "supple/ui/text_field.h"

namespace supple::gui {
namespace {
using music_ui::number;
using Value = json::Value;

Value turnOp(const RollState& s) {
    auto notes = Value::array();
    for (auto i : s.selected) notes.push_back(static_cast<std::int64_t>(i));
    auto op = Value::object({{"op", "turn"}, {"notes", std::move(notes)}});
    if (s.turn) op["knob"] = model::toJson(s.turn->knob);
    return op;
}

double offsetFor(const RollNote& n, const midi::Knob& knob) {
    if (n.turns)
        for (const auto& offset : *n.turns)
            if (*offset.knob == knob) return offset.amount;
    return 0;
}

std::string signedTurn(double value) { return (value > 0 ? "+" : "") + number(value, 6); }
}  // namespace

void MidiEditor::collectKnobs(const Value& result) {
    // Keep dormant turns visible, including ranges that differ from
    // the current instrument. A matching layer supplies the saved base.
    std::map<midi::Knob, std::optional<double>> found;
    if (const auto* options = result.find("knobs")) {
        for (const auto& row : options->asArray()) {
            auto knob = model::schemaOf<midi::Knob>().decode(*row.find("knob"));
            if (knob) found.emplace(*knob, row.find("base")->asDouble());
        }
    }
    if (laneOwner_ != state_.item) {
        laneOwner_ = state_.item;
        state_.turn.reset();
        pickedVelocity_ = false;
    }
    const midi::Knob* first = nullptr;
    for (const auto& note : state_.notes)
        if (note.turns)
            for (const auto& offset : *note.turns) {
                found.try_emplace(*offset.knob);
                if (!first) first = offset.knob.get();
            }
    state_.knobs.clear();
    for (const auto& [knob, base] : found) state_.knobs.push_back({knob, base});
    if (state_.turn) {
        auto choice = found.find(state_.turn->knob);
        if (choice == found.end())
            state_.turn.reset();
        else
            state_.turn->base = choice->second;
    }
    if (!state_.turn && first && !pickedVelocity_) state_.turn = RollKnob{*first, found.at(*first)};
}

void MidiEditor::pickLane(const midi::Knob* knob) {
    if (!isOpen() || state_.audio) return;
    if (knob) {
        auto it = std::find_if(state_.knobs.begin(), state_.knobs.end(),
                               [&](const RollKnob& lane) { return lane.knob == *knob; });
        if (it == state_.knobs.end()) return;
        state_.turn = *it;
    } else
        state_.turn.reset();
    pickedVelocity_ = !knob;
    state_.velocityShown = true;
    state_.cancelGesture();
    applyLanes();
    root_.damageAll();
}

void MidiEditor::openTurnMenu(ui::Point at) {
    if (!isOpen() || state_.audio || state_.knobs.empty()) return;
    const auto version = beginGesture();
    const auto current = [this, version, item = state_.item,
                          generation = app_.projectGeneration()] {
        return version == app_.head().version && state_.item == item &&
               app_.projectGeneration() == generation;
    };
    std::vector<ui::MenuItem> menu;
    ui::MenuItem velocity;
    velocity.label = "Velocity";
    velocity.checked = !state_.turn;
    velocity.run = [this, current] {
        if (current()) pickLane(nullptr);
    };
    menu.push_back(std::move(velocity));
    for (const auto& lane : state_.knobs) {
        ui::MenuItem choice;
        const auto& knob = lane.knob;
        choice.label = "Turn · " + knob.name;
        choice.shortcut = (lane.base ? "" : "Inactive · ") + number(knob.minimum, 6) + " to " +
                          number(knob.maximum, 6);
        choice.checked = state_.turn && state_.turn->knob == knob;
        choice.run = [this, knob, current] {
            if (current()) pickLane(&knob);
        };
        menu.push_back(std::move(choice));
    }
    if (!state_.selected.empty() && state_.turnedNotes) {
        ui::MenuItem rule;
        rule.separator = true;
        menu.push_back(std::move(rule));
        auto clear = [&](std::string title, bool all) {
            ui::MenuItem item;
            item.label = std::move(title);
            item.enabled = std::any_of(state_.selected.begin(), state_.selected.end(), [&](auto i) {
                const auto& n = state_.notes[i];
                return all ? bool(n.turns) : offsetFor(n, state_.turn->knob) != 0;
            });
            auto op = turnOp(state_);
            if (all) op.asObject().erase("knob");
            op["clear"] = true;
            item.run = [this, op, current, version] {
                if (current()) (void)edit(json::Array{op}, version);
            };
            menu.push_back(std::move(item));
        };
        if (state_.turn) clear("Clear " + state_.turn->knob.name + " on selection", false);
        clear("Clear all turns on selection", true);
    }
    root_.openPopup(ui::makeMenu("midi.turn.menu", std::move(menu), [this] { root_.closePopup(); }),
                    {at.x, at.y, 1, 1});
}

void MidiEditor::enterTurn(ui::Point at, double amount) {
    if (!state_.turn || state_.selected.empty()) return;
    auto field = std::make_unique<ui::TextField>("midi.turn.value", number(amount));
    field->layout.width = ui::SizeRule::fixed(148);
    field->selectAll();
    field->onSubmit = [this, op = turnOp(state_), version = state_.gestureVersion,
                       owner = state_.item, generation = app_.projectGeneration(),
                       knob = state_.turn->knob](const std::string& typed) mutable {
        double value = 0;
        const auto span = knob.maximum - knob.minimum;
        if (typed.starts_with("+-") ||
            !music_ui::parse(typed.starts_with('+') ? typed.substr(1) : typed, value) ||
            std::abs(value) > span) {
            if (actions_.onError)
                actions_.onError(knob.name + " · enter an offset from " + number(-span, 6) +
                                 " to " + number(span, 6));
            return;
        }
        if (state_.item != owner || generation != app_.projectGeneration() ||
            app_.head().version != version) {
            root_.closePopup();
            notice("The notes changed. Select the turn again.");
            return;
        }
        op["amount"] = value;
        if (edit(json::Array{op}, version)) root_.closePopup();
    };
    root_.openPopup(std::move(field), {at.x, at.y, 1, 1});
}

namespace midi_editor_detail {
namespace {
constexpr float kCaption = 19;
}

void drawLanePicker(ui::Canvas& c, ui::Point p, std::string_view label) {
    const auto& t = c.theme();
    const auto ink = t.color("ink");
    c.fillRound({p.x + 2, p.y - 8, kKeysWidth - 5, 16}, 3, t.color("well"));
    c.strokeRound({p.x + 2, p.y - 8, kKeysWidth - 5, 16}, 3, t.color("rule"));
    c.text({p.x + 5, p.y - 8, 27, 16}, label, ui::Font::Ui, t.type("caption"), ink);
    c.line({p.x + 32, p.y - 1}, {p.x + 35, p.y + 2}, ink, 1.4f);
    c.line({p.x + 35, p.y + 2}, {p.x + 38, p.y - 1}, ink, 1.4f);
}
TurnLane::TurnLane(RollState& state, MidiEditor& editor, ui::Node*& roll)
    : Node("midi.turn"), s_(state), editor_(editor), roll_(roll) {
    interactive = true;
    layout.height = ui::SizeRule::fixed(76);
}

ui::Rect TurnLane::area() const {
    const auto b = bounds();
    return {b.x + kKeysWidth, b.y + kCaption + 4, std::max(0.f, b.w - kKeysWidth),
            std::max(1.f, b.h - kCaption - 9)};
}

double TurnLane::amount(std::size_t i) const {
    const auto& knob = s_.turn->knob;
    const double value = offsetFor(s_.notes[i], knob);
    if (s_.drag != RollState::Drag::Turn || !s_.selected.contains(i)) return value;
    const double range = knob.maximum - knob.minimum;
    return std::clamp(value + delta_, -range, range);
}

ui::Point TurnLane::handle(std::size_t i) const {
    const auto a = area();
    const Geometry g{s_, roll_ ? roll_->bounds() : a};
    const auto& knob = s_.turn->knob;
    const float u = static_cast<float>(amount(i) / (knob.maximum - knob.minimum));
    // Keep coincident notes independently reachable, even at zero.
    const auto note = g.shown(i);
    return {g.xOf(note.start) + static_cast<float>(note.chordIndex) * 8, a.y + a.h * .5f * (1 - u)};
}

std::optional<std::size_t> TurnLane::noteAt(ui::Point pos) const {
    if (!s_.turn || pos.x < area().x || pos.y < bounds().y + kCaption) return {};
    std::optional<std::size_t> best;
    float closest = 1e6f;
    for (std::size_t i = 0; i < s_.notes.size(); ++i) {
        const auto h = handle(i);
        const auto dx = std::abs(pos.x - h.x);
        if (dx > 6) continue;
        const auto d = dx + std::min(6.f, std::abs(pos.y - h.y) * .3f) -
                       (s_.selected.contains(i) ? .25f : 0.f);
        if (d < closest) {
            best = i;
            closest = d;
        }
    }
    return best;
}

std::string TurnLane::readout(std::size_t i) const {
    const auto& lane = *s_.turn;
    const auto offset = amount(i);
    const auto& n = s_.notes[i];
    auto name = harmony::spell(s_.drawnPitch(i, n), s_.namePlace(i, n));
    if (n.chordIndex > 0 || (i + 1 < s_.notes.size() && s_.notes[i + 1].chordIndex > 0))
        name += " · " + std::to_string(n.chordIndex + 1);
    if (!lane.base) return name + "    " + signedTurn(offset) + "    Inactive";
    const auto total = *lane.base + offset;
    const auto value = std::clamp(total, lane.knob.minimum, lane.knob.maximum);
    const auto epsilon = 4 * std::numeric_limits<double>::epsilon() *
                         std::max({std::abs(*lane.base), std::abs(offset), std::abs(value)});
    const bool stopped = std::abs(total - value) > epsilon;
    const auto delta = offset < 0 ? " - " : " + ";
    return name + "    " + number(*lane.base, 6) + delta + number(std::abs(offset), 6) +
           (stopped ? "    At limit " : " = ") + number(value, 6);
}

void TurnLane::paint(ui::Canvas& c) {
    if (!s_.turn) return;
    const auto& t = c.theme();
    const auto b = bounds();
    const auto a = area();
    const float zero = a.y + a.h * .5f;
    const auto quiet = t.color("ink-quiet");
    const auto ink = t.color("ink");
    const auto size = t.type("caption");
    const auto& lane = *s_.turn;
    c.fillRect(b, t.color("panel"));
    c.fillRect({b.x, b.y, b.w, 1}, t.color("rule"));
    drawLanePicker(c, {b.x, b.y + kCaption * .5f}, "Turn");
    const auto line = std::min(a.w, a.w * .38f + 36);
    c.text({a.x, b.y, line, kCaption}, lane.knob.name, ui::Font::UiBold, size, ink);
    std::string caption;
    if (s_.drag == RollState::Drag::Turn && anchor_ < s_.notes.size())
        caption = readout(anchor_);
    else if (!s_.selected.empty())
        caption = readout(*s_.selected.begin());
    else if (lane.base)
        caption = "Base " + number(*lane.base, 6) + "    Drag a point";
    else
        caption = "Inactive · no matching knob";
    c.text({a.x + line, b.y, std::max(0.f, a.w - line - 7), kCaption}, caption, ui::Font::Ui, size,
           s_.drag == RollState::Drag::Turn ? ink : quiet, ui::kRight | ui::kMiddle);
    const auto limit = lane.knob.maximum - lane.knob.minimum;
    for (const auto side : {-1, 0, 1}) {
        const float y = zero - static_cast<float>(side) * (a.h * .5f - 3);
        c.text({b.x + 2, y - 7, kKeysWidth - 7, 14}, signedTurn(limit * side), ui::Font::Ui,
               size - 1, quiet, ui::kRight | ui::kMiddle);
    }
    c.save();
    c.clip({a.x, b.y + kCaption, a.w, b.h - kCaption});
    c.fillRect({a.x, zero, a.w, 1}, t.color("rule"));
    const auto col = lane.base ? velocityColor(t, s_, 127, false) : quiet;
    for (std::size_t i = 0; i < s_.notes.size(); ++i) {
        const auto p = handle(i);
        if (p.x < a.x - 4 || p.x > a.right() + 4) continue;
        const bool selected = s_.selected.contains(i);
        const auto mark = selected ? ink : col;
        if (s_.notes[i].chordIndex) c.fillRect({p.x - 8, zero, 8, 1}, quiet.withAlpha(.65f));
        if (p.y != zero) {
            c.fillRect({p.x - 1, std::min(zero, p.y), 2, std::abs(p.y - zero)}, mark);
        }
        const float w = selected ? 7.f : 6.f;
        const ui::Rect point{p.x - .5f * w, p.y - .5f * w, w, w};
        if (p.y == zero && !selected)
            c.strokeRound(point, w * .5f, quiet);
        else
            c.fillRound(point, w * .5f, mark);
    }
    c.restore();
}

ui::Hint TurnLane::hintAt(ui::Point p) const {
    if (!s_.turn) return {};
    if (p.x < area().x || p.y < bounds().y + kCaption)
        return {"Choose velocity or a knob. Clear turns on selected notes.", {}};
    const auto i = noteAt(p);
    if (!i) return {"Drag a point to change this knob for one strike", {}};
    return {s_.turn->knob.name + "    " + readout(*i) +
                "    Shift for fine steps    Right-click to type    Double-click to clear",
            {}};
}

ui::Cursor TurnLane::cursorAt(ui::Point p) const {
    return noteAt(p) ? ui::Cursor::ResizeVertical : ui::Cursor::Arrow;
}

bool TurnLane::onPointer(const ui::PointerEvent& e) {
    using T = ui::PointerEvent::Type;
    if (e.type == T::Cancel) {
        s_.cancelGesture();
        repaintAll();
        return true;
    }
    if (e.type == T::Down) {
        s_.gestureVersion = editor_.beginGesture();
        if (!s_.turn || !visible) return true;
        if (e.pos.x < area().x || e.pos.y < bounds().y + kCaption) {
            editor_.openTurnMenu(e.pos);
            return true;
        }
        const auto hit = noteAt(e.pos);
        if (!hit || (e.button != 1 && e.button != 3)) return true;
        anchor_ = *hit;
        if (!s_.selected.contains(*hit)) s_.selected = {*hit};
        repaintAll();
        if (e.button == 3) {
            editor_.enterTurn(e.pos, amount(*hit));
        } else if (e.clicks >= 2) {
            auto op = turnOp(s_);
            op["clear"] = true;
            (void)editor_.edit(json::Array{op}, s_.gestureVersion);
        } else {
            s_.drag = RollState::Drag::Turn;
            lastY_ = e.pos.y;
            delta_ = 0;
            if (root()) root()->capture(this);
        }
        return true;
    }
    if (s_.drag != RollState::Drag::Turn || !s_.turn) return false;
    if (e.type == T::Move) {
        const auto& knob = s_.turn->knob;
        const auto range = knob.maximum - knob.minimum;
        // Relative motion keeps the first click still. Apply Shift to
        // each new interval so pressing it never changes the current turn.
        const double sensitivity = e.mods & ui::kShift ? .1 : 1.;
        delta_ += static_cast<double>(lastY_ - e.pos.y) *
                  (2. * sensitivity / static_cast<double>(area().h)) * range;
        lastY_ = e.pos.y;
        const double initial = offsetFor(s_.notes[anchor_], knob);
        delta_ = std::clamp(delta_, -range - initial, range - initial);
        repaintAll();
        return true;
    }
    if (e.type == T::Up) {
        if (root()) root()->capture(nullptr);
        s_.drag = RollState::Drag::None;
        if (delta_ != 0) {
            auto op = turnOp(s_);
            op["delta"] = delta_;
            (void)editor_.edit(json::Array{op}, s_.gestureVersion);
        }
        repaintAll();
        return true;
    }
    return false;
}
}  // namespace midi_editor_detail
}  // namespace supple::gui
