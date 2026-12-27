// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "music/music_controls.h"

#include <SDL3/SDL_keycode.h>
#include <algorithm>
#include <cmath>
#include <utility>

#include "music/music_widgets.h"
#include "supple/ui/controls.h"
#include "supple/ui/root.h"
#include "supple/ui/scroll_view.h"
#include "supple/ui/text_field.h"

namespace supple::gui {
using namespace music_ui;

// Resetting a tuned control releases its setting even if the program
// now declares exactly the value the musician picked.
class MusicControls::Slider final : public ui::Slider {
  public:
    using ui::Slider::Slider;
    std::function<void()> menu;
    bool retained = false;
    bool onKey(const ui::KeyEvent& e) override {
        if (menu && !e.repeat &&
            (e.key == SDLK_APPLICATION || (e.key == SDLK_F10 && e.mods == ui::kShift))) {
            auto context = menu;
            context();
            return true;
        }
        return ui::Slider::onKey(e);
    }
    bool onPointer(const ui::PointerEvent& e) override {
        if (menu && e.type == ui::PointerEvent::Type::Down && e.button == 3) {
            auto context = menu;
            context();
            return true;
        }
        if (retained && e.type == ui::PointerEvent::Type::Down && e.button == 1 && e.clicks >= 2 &&
            value() == defaultValue()) {
            auto reset = onChange;
            if (reset) reset(defaultValue(), ui::Gesture::Set);
            return true;
        }
        return ui::Slider::onPointer(e);
    }
};

bool MusicControls::Row::declaredAs(const music_results::Control& c) const {
    return name == c.name && minimum == c.minimum && maximum == c.maximum && initial == c.initial &&
           signal == c.signal;
}

double MusicControls::Row::normalized(double x) const {
    if (std::isfinite(maximum - minimum)) return (x - minimum) / (maximum - minimum);
    return (x * .5 - minimum * .5) / (maximum * .5 - minimum * .5);
}

void MusicControls::build(ui::Node& right) {
    view_ = &right.emplace<ui::ScrollView>("music.controls");
    view_->content().layout.gap = 5;
}

void MusicControls::clear() {
    view_ = nullptr;
    rows_.clear();
    built_ = waiting_ = dragging_ = false;
}

bool MusicControls::adjusting() const {
    if (dragging_) return true;
    const auto* focus = view_ && view_->root() ? view_->root()->focused() : nullptr;
    return focus && std::any_of(rows_.begin(), rows_.end(),
                                [&](const Row& row) { return row.field == focus; });
}

bool MusicControls::declares(std::string_view name) const {
    return std::any_of(rows_.begin(), rows_.end(), [&](const Row& r) { return r.name == name; });
}

void MusicControls::show(const std::vector<music_results::Control>& list,
                         const std::map<std::string, double>& kept, bool inSong) {
    if (!view_) return;
    const bool changed =
        !built_ || !std::equal(rows_.begin(), rows_.end(), list.begin(), list.end(),
                               [](const Row& row, const auto& c) { return row.declaredAs(c); });
    waiting_ = changed && adjusting();
    if (waiting_) return;
    if (changed) rebuild(list);
    for (std::size_t i = 0; i < list.size(); ++i) update(rows_[i], list[i].value, kept, inSong);
    if (changed) view_->content().relayout();
}

void MusicControls::rebuild(const std::vector<music_results::Control>& list) {
    auto& group = view_->content();
    group.clear();
    rows_.clear();
    built_ = true;
    if (list.empty()) {
        auto& text = group.emplace<ui::TextBlock>(
            "music.knobs.help", "Declare a knob or control in the score to adjust it here.",
            ui::Font::Ui, "small", "ink-quiet");
        text.layout.height = SizeRule::content();
    }
    for (const auto& c : list) add(c);
}

void MusicControls::add(const music_results::Control& c) {
    auto& group = view_->content();
    const auto id = "music.ctrl." + std::to_string(rows_.size() + 1);
    auto& caption = music_ui::row(group, (id + ".row").c_str(), 23);
    label(caption, id + ".label", c.name, true).layout.width = SizeRule::fraction();
    auto& field = caption.emplace<ui::TextField>(id + ".value");
    field.layout.width = SizeRule::fixed(86);
    auto& slider = group.emplace<Slider>(id);
    slider.layout.height = SizeRule::fixed(22);
    slider.wheel = false;
    const Row row{c.name, c.minimum, c.maximum, c.initial, c.signal, &caption, &field, &slider};
    rows_.push_back(row);
    slider.setDefault(row.normalized(c.initial));
    slider.menu = [this, row] { onMenu(*row.slider, row.name, row.initial); };
    slider.onChange = [this, row](double v, ui::Gesture g) {
        if (g == ui::Gesture::Begin) {
            dragging_ = false;
            return;
        }
        if (g != ui::Gesture::End) {
            if (!dragging_) onStart();
            dragging_ = true;
            const double value = v == row.slider->defaultValue()
                                     ? row.initial
                                     : std::lerp(row.minimum, row.maximum, v);
            row.field->setText(number(value, 5));
            onSet(row.name, value, row.initial);
        }
        if ((g == ui::Gesture::End || g == ui::Gesture::Set) && std::exchange(dragging_, false))
            onRest();
    };
    auto enter = [this, row](const std::string& text) {
        const auto shown = number(std::lerp(row.minimum, row.maximum, row.slider->value()), 5);
        if (text == shown) return;
        double value = 0;
        if (!parse(text, value) || value < row.minimum || value > row.maximum) {
            row.field->setText(shown);
            return onRefused("Choose a number from " + number(row.minimum) + " to " +
                             number(row.maximum));
        }
        onStart();
        row.slider->setValue(row.normalized(value));
        row.field->setText(number(value, 5));
        onSet(row.name, value, row.initial);
    };
    field.onSubmit = enter;
    field.onBlur = [enter](const std::string& text, bool typed) {
        if (typed) enter(text);
    };
}

void MusicControls::update(const Row& row, double value, const std::map<std::string, double>& kept,
                           bool inSong) {
    const auto set = kept.find(row.name);
    auto& slider = *row.slider;
    slider.retained = value == row.initial && set != kept.end() && set->second == value;
    slider.hint.name = row.name + "    " + number(row.minimum) + " to " + number(row.maximum);
    if (slider.retained)
        slider.hint.name += "    •    Kept at the default. Double-click to follow the code.";
    if (inSong) slider.hint.name += "    •    Right-click to set in other scores";
    if (!slider.dragging()) slider.setValue(row.normalized(value));
    if (!row.field->typed()) row.field->setText(number(value, 5));
}

void MusicControls::reveal(std::string_view name) {
    for (const auto& row : rows_) {
        if (row.name != name) continue;
        const auto shown = view_->bounds();
        const auto top = row.caption->bounds().y;
        if (top < shown.y || row.slider->bounds().bottom() > shown.bottom())
            view_->scrollTo(view_->scroll() + top - shown.y);
        view_->root()->focus(row.slider);
        return;
    }
}
}  // namespace supple::gui
