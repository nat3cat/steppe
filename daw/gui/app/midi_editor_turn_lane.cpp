// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// One offset per strike. A drag keeps the distance between selected
// notes and a typed value sets them all to the same offset.
#include "midi_editor_internal.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <map>
#include <tuple>
#include "music_widgets.h"
#include "supple/engine/app.h"
#include "supple/model/schemas.h"
#include "supple/ui/popup.h"
#include "supple/ui/text_field.h"

namespace supple::gui {
namespace {
using music_ui::number;
using Value = json::Value;

bool incompatible(const RollNote& n, const midi::Knob& knob) {
    if (n.turns)
        for (const auto& t : *n.turns)
            if (t.knob->key == knob.key) return *t.knob != knob;
    return false;
}

double offsetFor(const RollNote& n, const midi::Knob& knob) {
    if (n.turns)
        for (const auto& offset : *n.turns)
            if (*offset.knob == knob) return offset.amount;
    return 0;
}

enum class Change { Amount, Delta, Clear };
// A mixed selection can include a dormant, earlier version of this knob.
// Keep it untouched. The command deliberately rejects that mismatch.
bool applyTurn(MidiEditor& editor, const std::set<std::size_t>& rows, const midi::Knob* knob,
               Change change, double value, std::uint64_t version) {
    auto notes = Value::array();
    std::size_t skipped = 0;
    const auto& s = editor.state();
    for (auto i : rows) {
        if (i >= s.notes.size()) return false;
        const auto& note = s.notes[i];
        if (knob && incompatible(note, *knob)) {
            ++skipped;
            continue;
        }
        if (change == Change::Clear && (!note.turns || (knob && offsetFor(note, *knob) == 0)))
            continue;
        notes.push_back(static_cast<std::int64_t>(i));
    }
    if (notes.size()) {
        auto op = Value::object({{"op", "turn"}, {"notes", std::move(notes)}});
        if (knob) op["knob"] = model::toJson(*knob);
        switch (change) {
            case Change::Amount:
                op["amount"] = value;
                break;
            case Change::Delta:
                op["delta"] = value;
                break;
            case Change::Clear:
                op["clear"] = true;
                break;
        }
        if (!editor.edit(json::Array{op}, version)) return false;
    }
    if (skipped)
        editor.notice("Different knob or range · skipped " + std::to_string(skipped) +
                      (skipped == 1 ? " note" : " notes"));
    return true;
}

std::string signedTurn(double value) { return (value > 0 ? "+" : "") + number(value, 6); }
}  // namespace

void MidiEditor::collectKnobs(const Value& result) {
    wordLayers_.clear();
    wordPathIssue_ = music_ui::str(result, "turn_warning");
    loadVersion_ = app_.loadOverridesVersion();
    if (const auto* players = result.find("turn_players"))
        for (const auto& p : players->asArray())
            wordLayers_.push_back({music_ui::str(p, "fx"), music_ui::str(p, "name")});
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
    if (turnLane_) static_cast<midi_editor_detail::TurnLane*>(turnLane_)->forgetClick();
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
    if (!wordLayers_.empty() || !wordPathIssue_.empty()) {
        ui::MenuItem words;
        words.label = "Try a word…";
        words.enabled = !state_.selected.empty();
        words.run = [this, current] {
            if (current()) openWords();
        };
        menu.push_back(std::move(words));
    }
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
            item.run = [this, all, selection = state_.selected, lane = state_.turn, current,
                        version] {
                if (current())
                    applyTurn(*this, selection, all ? nullptr : &lane->knob, Change::Clear, 0,
                              version);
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
    field->onSubmit = [this, selection = state_.selected, version = state_.gestureVersion,
                       owner = state_.item, generation = app_.projectGeneration(),
                       knob = state_.turn->knob](const std::string& typed) {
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
        if (applyTurn(*this, selection, &knob, value == 0 ? Change::Clear : Change::Amount, value,
                      version))
            root_.closePopup();
    };
    root_.openPopup(std::move(field), {at.x, at.y, 1, 1});
}

namespace midi_editor_detail {
namespace {
constexpr float kCaption = 19;

float pointSpacing(const RollNote& n, double pixelsPerBeat) {
    if (n.nextOnset <= 0) return 8.f;
    return std::min(
        8.f, static_cast<float>(n.nextOnset * pixelsPerBeat / static_cast<double>(n.chordSize)));
}

auto address(const RollNote& n) {
    return std::tie(n.start, n.pitch, n.channel, n.length, n.velocity, n.releaseVelocity);
}
}  // namespace

// The source sorts two otherwise identical notes by their turns. Keep
// the handles of unchanged neighbours in place across that sort (and
// across undo), leaving the vacated slots for the notes being shaped.
void placeTurnHandles(const std::vector<RollNote>& before, std::vector<RollNote>& notes) {
    const auto less = [](const RollNote& a, const RollNote& b) {
        if (!a.turns || !b.turns) return !a.turns && b.turns;
        return *a.turns < *b.turns;
    };
    std::vector<std::size_t> free, changed;
    for (std::size_t first = 0, end; first < notes.size(); first = end) {
        end = first + 1;
        while (end < notes.size() && notes[end].start == notes[first].start) ++end;
        const double gap = end == notes.size() ? 0 : notes[end].start - notes[first].start;
        for (auto i = first; i < end; ++i) {
            notes[i].chordIndex = i - first;
            notes[i].chordSize = end - first;
            notes[i].nextOnset = gap;
        }
        if (end == first + 1 || before.size() < end || before[first].chordSize != end - first)
            continue;
        // A changed chord gets a fresh layout. A turn edit keeps the
        // addresses and chord size, so each old slot is used exactly once.
        if (!std::equal(notes.begin() + static_cast<std::ptrdiff_t>(first),
                        notes.begin() + static_cast<std::ptrdiff_t>(end),
                        before.begin() + static_cast<std::ptrdiff_t>(first),
                        [&](const auto& a, const auto& b) { return address(a) == address(b); }))
            continue;
        for (std::size_t a = first, z; a < end; a = z) {
            z = a + 1;
            while (z < end && address(notes[a]) == address(notes[z])) ++z;
            if (z == a + 1) continue;
            free.clear();
            changed.clear();
            auto i = a, j = a;
            while (i < z || j < z) {
                if (j == z || (i < z && less(before[i], notes[j]))) {
                    free.push_back(before[i++].chordIndex);
                } else if (i == z || less(notes[j], before[i])) {
                    changed.push_back(j++);
                } else {
                    notes[j++].chordIndex = before[i++].chordIndex;
                }
            }
            for (i = 0; i < changed.size(); ++i) notes[changed[i]].chordIndex = free[i];
        }
    }
}

void drawLanePicker(ui::Canvas& c, ui::Point p, std::string_view label) {
    const auto& t = c.theme();
    const auto ink = t.color("ink");
    const ui::Rect key{p.x + 4, p.y - 8, kKeysWidth - 8, 16};
    c.fillRound(key, t.radius("s"), t.color("key"));
    c.strokeRound(key.inset(.5f), t.radius("s"), t.color("key-edge"));
    c.text({key.x + 6, key.y, key.w - 18, key.h}, label, ui::Font::UiBold, t.type("caption"), ink);
    ui::drawIcon(c, ui::Icon::Down, {key.right() - 17, key.y, 15, key.h}, t.color("ink-quiet"), 13);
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
    if (s_.drag != RollState::Drag::Turn || !selection_.contains(i) ||
        incompatible(s_.notes[i], knob))
        return value;
    const double range = knob.maximum - knob.minimum;
    const double sum = value + delta_;
    const double roundoff =
        4 * std::numeric_limits<double>::epsilon() * std::max(std::abs(value), std::abs(delta_));
    return std::abs(sum) <= roundoff ? 0 : std::clamp(sum, -range, range);
}

ui::Point TurnLane::handle(std::size_t i) const {
    const auto a = area();
    const Geometry g{s_, roll_ ? roll_->bounds() : a};
    const auto& knob = s_.turn->knob;
    const float u = static_cast<float>(amount(i) / (knob.maximum - knob.minimum));
    // Keep coincident notes independently reachable, even at zero.
    const auto note = g.shown(i);
    const auto spacing = pointSpacing(note, s_.pixelsPerBeat);
    return {g.xOf(note.start) + static_cast<float>(note.chordIndex) * spacing,
            a.y + a.h * .5f * (1 - u)};
}

std::optional<std::size_t> TurnLane::noteAt(ui::Point pos, bool* crowded) const {
    if (!s_.turn || pos.x < area().x || pos.y < bounds().y + kCaption) return {};
    std::optional<std::size_t> best;
    float closest = 1e6f, second = 1e6f;
    for (std::size_t i = 0; i < s_.notes.size(); ++i) {
        const auto h = handle(i);
        const auto dx = std::abs(pos.x - h.x);
        if (dx > 6) continue;
        const auto d = dx + std::min(6.f, std::abs(pos.y - h.y) * .5f) -
                       (s_.selected.contains(i) ? .25f : 0.f);
        if (d < closest) {
            second = closest;
            best = i;
            closest = d;
        } else
            second = std::min(d, second);
    }
    if (best && second - closest < .2f) {
        if (crowded) *crowded = true;
        return {};
    }
    return best;
}

std::string TurnLane::readout(std::size_t i) const {
    const auto& lane = *s_.turn;
    const auto offset = amount(i);
    const auto& n = s_.notes[i];
    auto name = harmony::spell(s_.drawnPitch(i, n), s_.namePlace(i, n));
    if (n.chordSize > 1) name += " · " + std::to_string(n.chordIndex + 1);
    // The editor combines exact duplicates on release. Warn before
    // releasing if the note under the pointer would become one.
    if (s_.drag == RollState::Drag::Turn && delta_ != 0 && n.chordSize > 1) {
        const auto sameTurn = [&](std::size_t j) {
            const auto& other = s_.notes[j];
            if (i == j || address(n) != address(other) || offset != amount(j)) return false;
            if (incompatible(n, lane.knob) || incompatible(other, lane.knob)) return false;
            const auto agrees = [&](const auto& a, const auto& b) {
                if (a.turns)
                    for (const auto& t : *a.turns)
                        if (*t.knob != lane.knob && offsetFor(b, *t.knob) != t.amount) return false;
                return true;
            };
            return agrees(n, other) && agrees(other, n);
        };
        auto first = i;
        while (first > 0 && address(s_.notes[first - 1]) == address(n)) --first;
        for (auto j = first; j < s_.notes.size() && address(n) == address(s_.notes[j]); ++j) {
            if (sameTurn(j)) {
                name = "Combines notes · " + name;
                break;
            }
        }
    }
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
    paintLane(c, b, s_, {});
    c.fillRect({a.x, b.y + 1, a.w, kCaption}, t.color("panel"));
    drawLanePicker(c, {b.x, b.y + kCaption * .5f}, "Turn");
    const auto line = std::min(a.w, a.w * .38f + 36);
    c.text({a.x + 5, b.y + 1, line - 5, kCaption}, lane.knob.name, ui::Font::UiBold, size, ink);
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
        const bool selected =
            (s_.drag == RollState::Drag::Turn ? selection_ : s_.selected).contains(i);
        const auto mark = selected ? ink : col;
        if (s_.notes[i].chordIndex) {
            const auto width = pointSpacing(s_.notes[i], s_.pixelsPerBeat);
            c.fillRect({p.x - width, zero, width, 1}, quiet.withAlpha(.65f));
        }
        if (p.y != zero) {
            c.fillRect({p.x - 1, std::min(zero, p.y), 2, std::abs(p.y - zero)}, mark);
        }
        const float w = selected ? 8.f : 6.f;
        if (selected) c.fillCircle(p, 5.5f, t.color("lane"));
        const ui::Rect point{p.x - .5f * w, p.y - .5f * w, w, w};
        if (p.y == zero && !selected)
            c.strokeRound(point, w * .5f, quiet);
        else
            c.fillRound(point, w * .5f, mark);
    }
    c.restore();
    Geometry{s_, a}.paintPassage(c);
}

ui::Hint TurnLane::hintAt(ui::Point p) const {
    if (!s_.turn) return {};
    if (p.x < area().x || p.y < bounds().y + kCaption)
        return {"Choose velocity or a knob. Clear turns on selected notes.", {}};
    bool crowded = false;
    const auto i = noteAt(p, &crowded);
    if (crowded) return {"Zoom in or select the note in the roll first", {}};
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
    if (e.type == T::Cancel || (e.type == T::Down && s_.drag == RollState::Drag::Turn)) {
        forgetClick();
        s_.cancelGesture();
        if (root() && e.type != T::Cancel) root()->capture(nullptr);
        repaintAll();
        return true;
    }
    if (e.type == T::Down) {
        s_.gestureVersion = editor_.beginGesture();
        const auto previous = previous_;
        forgetClick();
        if (!s_.turn || !visible) return true;
        if (e.pos.x < area().x || e.pos.y < bounds().y + kCaption) {
            editor_.openTurnMenu(e.pos);
            return true;
        }
        bool crowded = false;
        const auto hit = noteAt(e.pos, &crowded);
        if (crowded) editor_.notice("Zoom in or select the note in the roll first");
        if (!hit || (e.button != 1 && e.button != 3)) return true;
        anchor_ = *hit;
        if (!s_.selected.contains(*hit)) s_.selected = {*hit};
        repaintAll();
        if (e.button == 3) {
            editor_.enterTurn(e.pos, amount(*hit));
        } else {
            // Window-system click counts span nearby points and drags.
            // Only two clean taps of the same point are a request to clear.
            clearOnRelease_ = e.clicks == 2 && previous == hit;
            selection_ = s_.selected;
            s_.drag = RollState::Drag::Turn;
            moved_ = false;
            lastY_ = e.pos.y;
            delta_ = 0;
            if (root()) root()->capture(this);
        }
        return true;
    }
    if (s_.drag != RollState::Drag::Turn || !s_.turn) return false;
    if (e.type == T::Move) {
        if (lastY_ != e.pos.y || noteAt(e.pos) != anchor_) moved_ = true;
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
            applyTurn(editor_, selection_, &s_.turn->knob, Change::Delta, delta_,
                      s_.gestureVersion);
        } else if (!moved_ && noteAt(e.pos) == anchor_) {
            if (clearOnRelease_)
                applyTurn(editor_, selection_, &s_.turn->knob, Change::Clear, 0, s_.gestureVersion);
            else
                previous_ = anchor_;
        }
        repaintAll();
        return true;
    }
    return false;
}
}  // namespace midi_editor_detail
}  // namespace supple::gui
