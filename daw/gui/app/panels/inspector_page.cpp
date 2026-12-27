// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "panels/inspector_page.h"

#include <SDL3/SDL_keycode.h>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <tuple>
#include <utility>

#include "arrange/typed_values.h"
#include "rack/mod_source.h"
#include "supple/ui/popup.h"
#include "supple/views/envelope_lane.h"

namespace supple::gui {
namespace {

constexpr float kSwatch = 18, kSwatchGap = 4;
constexpr std::size_t kColors = model::kTrackColors.size() + 1;  // and "none"

std::string colorName(std::size_t i) {
    return i < model::kTrackColors.size() ? std::string(model::kTrackColors[i]) : std::string();
}

ui::Rect swatchRect(const ui::Rect& b, std::size_t i) {
    const float step = std::min(kSwatch + kSwatchGap, b.w / static_cast<float>(kColors));
    const float size = std::min(kSwatch, std::max(1.f, step - 1));
    return {b.x + static_cast<float>(i) * step, b.y + (b.h - size) / 2, size, size};
}

}  // namespace

InspectorSection::InspectorSection(std::string id, std::string name)
    : Label(std::move(id), std::move(name), ui::Font::UiBold, "caption", "ink-quiet") {
    layout.height = ui::SizeRule::fixed(24);
    layout.width = ui::SizeRule::fraction();
}

void InspectorSection::paint(ui::Canvas& c) {
    Label::paint(c);
    const auto b = bounds();
    const float left = b.x + c.textWidth(text(), ui::Font::UiBold, c.theme().type("caption")) + 10;
    if (left < b.right())
        c.fillRect({left, std::floor(b.y + b.h / 2), b.right() - left, 1}, c.theme().color("rule"));
}

InspectorColors::InspectorColors(std::string id) : Node(std::move(id), ui::Role::Button) {
    interactive = true;
    focusable = true;
    layout.width = ui::SizeRule::fraction();
    layout.height = ui::SizeRule::fixed(kSwatch);
}

void InspectorColors::show(std::optional<std::string> color) {
    current_ = std::move(color);
    invalidate();
}

std::string InspectorColors::valueText() const {
    return !current_ ? "mixed" : current_->empty() ? "none" : *current_;
}

void InspectorColors::onFocus(bool focused) {
    if (focused) {  // on the colour they have, else on the first
        cursor_ = 0;
        for (std::size_t i = 0; current_ && i < kColors; ++i)
            if (colorName(i) == *current_) cursor_ = i;
    }
    invalidate();
}

bool InspectorColors::onKey(const ui::KeyEvent& e) {
    if (!enabled) return false;
    switch (e.key) {
        case SDLK_LEFT:
            cursor_ = cursor_ == 0 ? 0 : cursor_ - 1;
            break;
        case SDLK_RIGHT:
            cursor_ = std::min(kColors - 1, cursor_ + 1);
            break;
        case SDLK_HOME:
            cursor_ = 0;
            break;
        case SDLK_END:
            cursor_ = kColors - 1;
            break;
        case SDLK_RETURN:
        case SDLK_KP_ENTER:
        case SDLK_SPACE:
            if (pick) pick(colorName(cursor_));
            return true;
        default:
            return false;
    }
    invalidate();
    return true;
}

bool InspectorColors::onPointer(const ui::PointerEvent& e) {
    if (e.type != ui::PointerEvent::Type::Down || e.button != 1)
        return e.type == ui::PointerEvent::Type::Up;
    for (std::size_t i = 0; i < kColors; ++i)
        if (swatchRect(bounds(), i).contains(e.pos)) {
            cursor_ = i;
            if (pick) pick(colorName(i));
            break;
        }
    return true;
}

void InspectorColors::paint(ui::Canvas& c) {
    const ui::Theme& t = c.theme();
    for (std::size_t i = 0; i < kColors; ++i) {
        const ui::Rect r = swatchRect(bounds(), i);
        const bool none = i == model::kTrackColors.size();
        const std::string name = colorName(i);
        const float radius = std::min(r.w / 2, t.design() == ui::Design::Linen ? 1.f : r.w / 2);
        auto colour = t.trackColor(name);
        if (none) {
            c.strokeRound(r.inset(1), radius, t.color("ink-faint"));
            c.line({r.x + 3, r.bottom() - 3}, {r.right() - 3, r.y + 3}, t.color("ink-faint"));
        } else if (colour)
            c.fillRound(r.inset(1), radius, *colour);
        if (current_ && *current_ == name) {
            if (colour)
                ui::drawIcon(c, ui::Icon::Check, r, t.on(*colour), std::min(14.f, r.w));
            else
                c.strokeRound(r, radius, t.color("ink"), 2);
        }
        if (focused() && i == cursor_) c.strokeRound(r.inset(-1), radius, t.color("focus"), 1.5f);
    }
}

namespace {

// A line of the Modulation row: boxed as a field is, its words at the left
// and the source after them (ui::Button's mark, in signal-cv); a click shows
// the source.
class ModLine : public ui::Button {
  public:
    using Button::Button;
    void paint(ui::Canvas& c) override {
        const ui::Theme& t = c.theme();
        const ui::Rect b = bounds();
        c.fillRound(b, t.radius("s"),
                    pressed() || hovered() ? t.color("selection") : t.color("raised"));
        c.strokeRound(b, t.radius("s"), focused() ? t.color("focus") : t.color("rule"));
        const float size = t.type("small");
        const float markW = mark().empty() ? 0.0f : c.textWidth(mark(), ui::Font::Ui, size) + 6;
        const float room = std::max(0.0f, b.w - 12 - markW);
        const std::string words = c.elide(valueText(), ui::Font::Ui, size, room);
        const float wordsW = c.textWidth(words, ui::Font::Ui, size);
        c.text({b.x + 6, b.y, wordsW + 1, b.h}, words, ui::Font::Ui, size, t.color("ink"),
               ui::kLeft | ui::kMiddle);
        if (!mark().empty())
            c.text({b.x + 6 + wordsW + 6, b.y, markW, b.h}, mark(), ui::Font::Ui, size,
                   t.color(markColor().empty() ? "signal-cv" : markColor().c_str()),
                   ui::kLeft | ui::kMiddle);
    }
};

}  // namespace

InspectorPage::InspectorPage(ui::Root& root, AppActions& actions, std::string name)
    : root_(root),
      actions_(actions),
      commands_(actions.commands()),
      app_(actions.app()),
      name_(std::move(name)) {}

ui::Node& InspectorPage::build(ui::Node& form) {
    box_ = &column(form, "inspector." + name_, 4);
    box_->visible = false;
    addFields(*box_);
    return *box_;
}

void InspectorPage::show(std::vector<model::Id> ids, bool force) {
    ids_ = std::move(ids);
    box_->visible = true;
    read(force);
}

void InspectorPage::hide() {
    ids_.clear();
    box_->visible = false;
}

ui::Node& InspectorPage::column(ui::Node& parent, const std::string& id, float gap) {
    auto& node = parent.emplace<ui::Node>(id);
    node.layout.dir = ui::Layout::Dir::Column;
    node.layout.height = ui::SizeRule::content();
    node.layout.gap = gap;
    return node;
}

ui::Node& InspectorPage::row(ui::Node& parent, const std::string& key, const std::string& label) {
    auto& row = parent.emplace<ui::Node>("inspector.row." + key);
    row.layout.dir = ui::Layout::Dir::Row;
    row.layout.height = ui::SizeRule::fixed(29);
    row.layout.gap = 8;
    row.layout.align = ui::Layout::Align::Center;
    row.emplace<ui::Label>("inspector.label." + key, label, ui::Font::Ui, "small", "ink-quiet")
        .layout.width = ui::SizeRule::fixed(72);
    rows_[key] = &row;
    return row;
}

ui::TextField& InspectorPage::text(ui::Node& parent, const std::string& key,
                                   const std::string& label, Apply apply) {
    auto& f = row(parent, key, label).emplace<ui::TextField>("inspector." + key);
    f.layout.width = ui::SizeRule::fraction();
    f.layout.height = ui::SizeRule::fixed(27);
    Field& field = fields_[key];
    field.node = &f;
    auto enter = [this, &field, apply = std::move(apply)](const std::string& text) {
        if (!ids_.empty() && text != field.shown) apply(text);
    };
    f.onSubmit = enter;
    f.onBlur = [enter](const std::string& text, bool typed) {
        if (typed) enter(text);
    };
    f.onCancel = [&field] { field.node->setText(field.shown); };
    return f;
}

ui::TextField& InspectorPage::number(ui::Node& parent, const std::string& key,
                                     const std::string& label, const char* unit,
                                     ApplyNumber apply) {
    return text(parent, key, label, [this, unit, apply = std::move(apply)](const std::string& t) {
        typed(parseAmount(t, unit), apply);
    });
}

ui::Dropdown& InspectorPage::dropdown(ui::Node& row, const std::string& key,
                                      std::vector<ui::Choice> choices, Apply apply) {
    auto& d = row.emplace<ui::Dropdown>("inspector." + key, std::move(choices));
    d.layout.width = ui::SizeRule::fraction();
    d.layout.height = ui::SizeRule::fixed(27);
    d.onChange = std::move(apply);
    return d;
}

ui::Toggle& InspectorPage::cell(ui::Node& row, const std::string& key, const std::string& label,
                                const char* color, std::function<void(bool on)> apply) {
    auto& t = row.emplace<ui::Toggle>("inspector." + key, label, color, std::move(apply));
    t.cell = true;
    t.layout.width = ui::SizeRule::fraction();
    t.layout.height = ui::SizeRule::fixed(24);
    return t;
}

void InspectorPage::showText(const std::string& key, const std::optional<std::string>& text,
                             bool force) {
    Field& f = fields_.at(key);
    f.shown = text.value_or(std::string());
    // Several values: an empty field that says so.
    if (!text) f.node->setPlaceholder("mixed");
    if (!force && f.node->typed()) return;  // what is being typed stays
    if (f.node->text() != f.shown) f.node->setText(f.shown);
}

void InspectorPage::done(const Status& result) {
    if (!result) commands_.notices().error(result.error());
    if (onEdited) onEdited(result.ok());
    read(true);
    root_.relayout();
    box_->invalidate();
}

void InspectorPage::typed(const Result<double>& value, const ApplyNumber& apply) {
    if (value)
        apply(*value);
    else
        done(value.error());
}

void InspectorPage::run(const char* command, json::Value args) {
    const auto r = commands_.tryRun(command, std::move(args));
    done(r ? Status{} : Status{r.error()});
}

bool InspectorPage::takes(const model::Id&, const std::string&, const json::Value&) { return true; }

void InspectorPage::set(const std::string& member, json::Value value, const char* what) {
    if (ids_.empty()) return;
    auto args = [&](const model::Id& id) {
        return json::Value::object({{name_, id.str()}, {member, value}});
    };
    const std::string command = name_ + ".set";
    if (ids_.size() == 1) return run(command.c_str(), args(ids_.front()));
    // Several: all of them or none, as one undo step.
    std::string label = name_ + " " + (what ? what : member);
    label[0] = static_cast<char>(std::toupper(static_cast<unsigned char>(label[0])));
    const std::vector<model::Id> ids = ids_;
    done(commands_.tryTransact(label, [&]() -> Status {
        for (const model::Id& id : ids)
            if (takes(id, member, value)) SUPPLE_TRY(commands_.tryRun(command, args(id)));
        return {};
    }));
}

void InspectorPage::addModulation(ui::Node& parent) {
    auto& row = this->row(parent, name_ + ".modulation", "Modulation");
    row.layout.height = ui::SizeRule::content();
    row.layout.align = ui::Layout::Align::Stretch;
    row.visible = false;
    row.children().front()->layout.height = ui::SizeRule::fixed(22);
    modulation_ = &column(row, "inspector." + name_ + ".modulation", 4);
    modulation_->layout.width = ui::SizeRule::fraction();
}

void InspectorPage::readModulation(const std::vector<model::Id>& routes) {
    const model::Session& s = app_.head();
    showRow(name_ + ".modulation", !routes.empty());
    if (routes.empty() && modulationShown_.empty()) return;
    if (!scales_) scales_ = std::make_unique<PluginScales>(commands_);
    const auto catalog = app_.modules();
    // Each route: its parameter as its lane names it, and its source.
    std::vector<std::tuple<model::Id, std::string, std::string>> shown;
    for (model::Id route : routes) {
        const model::Modulation& m = *s.modulations.find(route);
        model::Envelope probe;
        probe.target = m.target;
        const auto scale = probe.target.object.kind == model::Kind::Fx ? (*scales_)(probe)
                                                                       : views::envScale(probe);
        std::string what = views::envTitle(probe, s, scale ? &*scale : nullptr);
        std::string source = std::string(views::kModMark) + " " +
                             modSourceName(s, catalog.get(), route) + (m.enabled ? "" : " (off)");
        shown.emplace_back(route, std::move(what), std::move(source));
    }
    std::string key;
    for (const auto& [route, what, source] : shown) key += route.str() + what + source + ";";
    if (key == modulationShown_) return;
    modulationShown_ = key;
    modulation_->clear();
    AppActions* a = &actions_;
    ui::Root* r = &root_;
    // A source mark dims where its route is off (all of them, on "N routes").
    auto on = [&](model::Id route) { return s.modulations.find(route)->enabled; };
    auto line = [&](const std::string& nodeId, const std::string& text, const std::string& mark,
                    bool lit, std::function<void()> click) {
        auto& b = modulation_->emplace<ModLine>(nodeId, text, std::move(click));
        b.setMark(mark, lit ? "signal-cv" : "ink-faint");
        b.layout.width = ui::SizeRule::fraction();
        b.layout.height = ui::SizeRule::fixed(22);
        return &b;
    };
    if (shown.size() <= 4) {
        for (const auto& [route, what, source] : shown)
            line("inspector." + name_ + ".modulation." + route.str(), what, source, on(route),
                 [a, route] { showModSource(*a, route); });
    } else {
        // Past four: one line, its menu listing them all.
        std::vector<ui::MenuItem> items;
        for (const auto& [route, what, source] : shown)
            items.push_back(
                {.label = what + " " + source, .run = [a, route] { showModSource(*a, route); }});
        const bool any = std::any_of(shown.begin(), shown.end(),
                                     [&](const auto& entry) { return on(std::get<0>(entry)); });
        const std::string all = "inspector." + name_ + ".modulation.all";
        line(all, std::to_string(shown.size()) + " routes", std::string(views::kModMark), any,
             [r, items, all] {
                 if (ui::Node* at = r->find(all))
                     ui::openMenu(*at, "inspector.modulation.menu", items, at->bounds());
             });
    }
    root_.relayout();
}

}  // namespace supple::gui
