// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// The MIDI editor's docked panel (Panel). Declared in midi_editor_internal.h.
#include "midi/midi_editor_internal.h"

#include <algorithm>

namespace supple::gui::midi_editor_detail {

EditorCommands::EditorCommands() : PanelBar("midi.header", kCommandHeight) {
    layout.height = ui::SizeRule::content();
}

float EditorCommands::place(const ui::Canvas& c, const ui::Rect& b, bool placeChildren) {
    if (children().empty()) return kCommandHeight;
    struct Tool {
        ui::Node* node;
        float width;
    };
    std::vector<Tool> keys;
    const bool compact = b.w < 1050;
    const bool narrow = b.w < 490;
    const float gap = narrow ? 2.f : compact ? 3.f : 5.f;
    const float usable = std::max(1.f, b.w - 20);
    float used = 0;
    auto& title = *children().front();
    for (const auto& child : children()) {
        if (!child->visible || child.get() == &title) continue;
        auto* key = dynamic_cast<ui::Button*>(child.get());
        if (key && key->icon != ui::Icon::None)
            key->iconOnly = compact || key->icon == ui::Icon::Close;
        const bool grid = child->id().starts_with("midi.grid.");
        float width = grid ? (narrow    ? 31.f
                              : compact ? 37.f
                                        : 44.f)
                           : child->measure(c, {usable, 28}).w;
        if (compact && key && !key->iconOnly && !grid) width -= 8;
        width = std::clamp(std::ceil(width), 1.f, usable);
        keys.push_back({child.get(), width});
        used += width + gap;
    }
    float y = b.y + 9;
    float titleW = std::max(0.f, usable - used);
    const bool wrap = titleW < 130;
    if (wrap) titleW = std::max(1.f, usable - 36);
    if (placeChildren) title.arrange(c, {b.x + 10, b.y, titleW, kCommandHeight});
    // Keep Close in the outer corner. Do not discard infrequently used
    // controls when editing with the sidebar open on a small display.
    if (wrap) {
        if (!keys.empty() && keys.back().node->id() == "midi.close") {
            if (placeChildren) keys.back().node->arrange(c, {b.x + 10 + usable - 28, y, 28, 28});
            keys.pop_back();
        }
        y += 34;
    }
    float x = b.x + 10 + (wrap ? 0 : titleW + gap);
    for (const auto& key : keys) {
        if (x + key.width > b.right() - 9.5f && x > b.x + 10.5f) {
            x = b.x + 10;
            y += 32;
        }
        if (placeChildren) key.node->arrange(c, {x, y, key.width, 28});
        x += key.width + gap;
    }
    return y - b.y + 37;
}
ui::Size EditorCommands::measure(const ui::Canvas& c, ui::Size available) {
    return {available.w, place(c, {0, 0, available.w, 0}, false)};
}
void EditorCommands::arrange(const ui::Canvas& c, const ui::Rect& b) {
    setBounds(b);
    place(c, b, true);
}

EditorTitle::EditorTitle(const RollState& state) : Label("midi.title", "MIDI"), state_(state) {}
void EditorTitle::describe(const std::string& name, const std::string& details, bool shared) {
    name_ = name;
    details_ = (shared ? "Shared · " : "") + details;
    const std::string type = state_.audio ? "Audio · " : shared ? "MIDI · Shared · " : "MIDI · ";
    setText(type + name + " · " + details);
    hint.name = text();
}

void EditorTitle::paint(ui::Canvas& c) {
    const auto b = bounds();
    const auto& t = c.theme();
    const auto tint = state_.color ? state_.color(t) : t.color("accent");
    const ui::Rect tag{b.x, b.y + 7, 32, 32};
    const auto style = ui::clipStyle(t, tint);
    c.fillRound(tag, t.radius("s"), style.title);
    ui::drawIcon(c, state_.audio ? ui::Icon::Audio : ui::Icon::Piano, tag, style.label, 21);
    const float room = std::max(0.f, b.w - 43);
    c.text({b.x + 42, b.y + 4, room, 20}, name_, ui::titleFace(t.design()), t.type("heading"),
           t.color("ink"));
    c.text({b.x + 42, b.y + 23, room, 17}, details_, ui::Font::Ui, t.type("caption"),
           t.color("ink-quiet"));
}

LaneView::LaneView(ui::Node& ruler) : ScrollView("midi.lanes.view"), ruler_(ruler) {
    layout.height = ui::SizeRule::content();
    reserveScrollbar = false;
}
ui::Size LaneView::measure(const ui::Canvas& c, ui::Size room) {
    auto size = ScrollView::measure(c, room);
    const float available = std::max(0.f, room.h - ruler_.layout.height.value);
    const float minimumRoll = std::min(available * .50f, 72.f);
    size.h = std::min(size.h, available - minimumRoll);
    return size;
}
bool LaneView::onPointer(const ui::PointerEvent& e) {
    if (e.mods != 0 || contentHeight() <= bounds().h) return false;
    return ScrollView::onPointer(e);
}

EditorBody::EditorBody() : Node("midi.body") { layout.dir = ui::Layout::Dir::Row; }
void EditorBody::arrange(const ui::Canvas& c, const ui::Rect& b) {
    if (notation)
        notation->layout.width = ui::SizeRule::fixed(
            std::min(b.w * 0.46f, std::clamp(std::floor(b.w * 0.27f), 278.f, 414.f)));
    Node::arrange(c, b);
}

void paintLane(ui::Canvas& c, const ui::Rect& b, const RollState& state, std::string_view name) {
    const auto& t = c.theme();
    c.fillRect(b, t.color("lane"));
    c.fillRect({b.x, b.y, kKeysWidth, b.h}, t.color("deck"));
    c.fillRect({b.x, b.y, b.w, 1}, t.color("rule"));
    if (!name.empty())
        c.text({b.x + 2, b.y, kKeysWidth - 4, b.h}, name, ui::Font::UiBold, t.type("caption"),
               t.color("ink-quiet"), ui::kCenter | ui::kMiddle);
    const ui::Rect area{b.x + kKeysWidth, b.y, std::max(0.f, b.w - kKeysWidth), b.h};
    const Geometry g{state, area};
    for (double beat : state.barLines) {
        const float x = g.xOf(beat - state.itemPosition);
        if (x >= area.x && x < area.right())
            c.fillRect({x, b.y, 1, b.h}, t.color("rule").withAlpha(.66f));
    }
}

Panel::Panel(MidiEditor& editor) : Node("midi.editor"), editor_(editor) { interactive = true; }

void Panel::centrePitches(int low, int high, float preferred) {
    fit_ = Fit{low, high, preferred, editor_.state().topPitch};
    relayout();
}

void Panel::arrange(const ui::Canvas& c, const ui::Rect& b) {
    Node::arrange(c, b);
    const auto* roll = editor_.roll();
    if (!fit_ || !roll || !roll->visibleInTree() || roll->bounds().h <= 0) return;
    const auto [low, high, preferred, previous] = *fit_;
    fit_.reset();
    auto& state = editor_.state();
    if (state.topPitch != previous || state.audio) return;
    const auto height = roll->bounds().h;
    const float fit = height / static_cast<float>(high - low + 2);
    state.rowHeight = std::max(MidiEditor::kMinRowHeight, std::min(fit, preferred));
    const auto rows = std::min(128., static_cast<double>(height / state.rowHeight));
    const auto top = (low + high + rows - 1) / 2.;
    state.topPitch = std::clamp(top, std::max(0., rows - 1), 127.);
}

bool Panel::onPointer(const ui::PointerEvent& e) {
    if (e.type != ui::PointerEvent::Type::Wheel || editor_.wheelBehaviour(e.mods) != "zoom_rows")
        return false;
    float y = e.pos.y;
    if (const ui::Node* roll = editor_.roll())
        y = std::clamp(y, roll->bounds().y, roll->bounds().bottom());
    editor_.zoomRows(e.wheelY != 0 ? e.wheelY : e.wheelX, y);
    return true;
}

}  // namespace supple::gui::midi_editor_detail
