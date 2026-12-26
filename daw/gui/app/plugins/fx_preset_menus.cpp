// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "plugins/fx_preset_menus.h"

#include <algorithm>
#include <filesystem>

#include "supple/base/ascii.h"
#include "supple/ui/design.h"
#include "supple/ui/root.h"
#include "supple/ui/text_field.h"

namespace supple::gui::fx_detail {

LoadChainButton::LoadChainButton(std::function<void(bool)> open)
    : Button("fx.chain.load", "Load chain…") {
    onClick = [this, open = std::move(open)] { open(shift_); };
}

void TrackButton::paint(ui::Canvas& c) {
    const auto& t = c.theme();
    const auto b = bounds();
    ui::drawKey(c, b, {enabled, hovered(), pressed(), focused(), true});
    ui::drawIcon(c, ui::Icon::Effects, {b.x + 6, b.y, 20, b.h}, t.color("accent"), 19);
    const float size = t.type("title");
    const auto face = ui::titleFace(t.design());
    const auto text = valueText();
    const float width = std::max(0.f, std::min(b.w - 57, c.textWidth(text, face, size) + 2));
    c.text({b.x + 33, b.y, width, b.h}, text, face, size, t.color("ink"));
    ui::drawIcon(c, ui::Icon::Down, {b.x + 36 + width, b.y, 16, b.h}, t.color("ink-quiet"), 15);
}

SavePrompt::SavePrompt(const std::string& id, const std::string& title,
                       std::function<bool(const std::string&)> save)
    : PanelBar(id + ".prompt", 46), save_(std::move(save)) {
    layout.padding = ui::Insets::xy(14, 6);
    visible = false;
    showFrom(emplace<ui::Heading>(id + ".label", ui::Icon::Save, title), 460);
    name_ = &emplace<ui::TextField>(id + ".name", "", title + " name");
    name_->layout.width = ui::SizeRule::fraction();
    name_->layout.height = ui::SizeRule::fixed(32);
    name_->onSubmit = [this](const std::string&) { submit(); };
    name_->onCancel = [this] { close(); };
    auto& accept = emplace<ui::Button>(id + ".commit", "Save", [this] { submit(); });
    accept.primary = true;
    accept.icon = ui::Icon::Check;
    emplace<ui::Button>(id + ".cancel", "Cancel", [this] { close(); }).symbol(ui::Icon::Close);
}

void SavePrompt::ask() {
    visible = true;
    root()->relayout();
    root()->focus(name_);
}

void SavePrompt::submit() {
    if (save_(name_->text())) close();
}

void SavePrompt::close() {
    dismiss();
    if (!opener.empty()) root()->focus(root()->find(opener));
}

void SavePrompt::dismiss() {
    if (!visible) return;
    visible = false;
    name_->setText("");
    root()->releaseWithin(this);
    root()->relayout();
    root()->damageAll();
}

ChainMenu::ChainMenu(ui::Root& root, json::Value chains, bool replace,
                     std::function<void(const std::string&, bool)> load,
                     std::function<bool(const std::string&)> remove)
    : PopupRows("fx.chain.menu"),
      root_(root),
      chains_(std::move(chains)),
      replace_(replace),
      load_(std::move(load)),
      remove_(std::move(remove)) {
    rowHeight = 32;
    layout.width = ui::SizeRule::fixed(360);
    setCount(chains_.size());
    paintRow = [this](ui::Canvas& c, std::size_t i, const ui::Rect& r, bool) {
        const auto& entry = chains_.asArray()[i];
        ui::drawIcon(c, ui::Icon::Effects, {r.x + 7, r.y, 19, r.h}, c.theme().color("accent"), 16);
        c.text({r.x + 32, r.y, r.w - 110, r.h}, entry.find("name")->asString(), ui::Font::UiBold,
               c.theme().type("small"), c.theme().color("ink"));
        c.text({r.x, r.y, r.w - 10, r.h}, std::to_string(entry.find("effects")->asInt()) + " FX",
               ui::Font::Mono, c.theme().type("caption"), c.theme().color("ink-quiet"),
               ui::kRight | ui::kMiddle);
    };
    onActivate = [this](std::size_t i) {
        const std::string path = chains_.asArray()[i]["path"].asString();
        auto callback = load_;
        const bool replacing = replace_ || shift_;
        root_.closePopup();
        callback(path, replacing);
    };
    onContext = [this](std::size_t i, ui::Point at) {
        const auto& entry = chains_.asArray()[i];
        ui::MenuItem item;
        item.icon = ui::Icon::Trash;
        item.label = "Delete \"" + entry.find("name")->asString() + "\"";
        item.run = [this, i, file = std::filesystem::path(entry.find("path")->asString()).stem()] {
            if (remove_(file.string())) removeRow(i);
        };
        ui::openMenu(*this, "fx.chain.menu.context", {std::move(item)}, ui::Rect{at.x, at.y, 0, 0});
    };
}

void ChainMenu::removeRow(std::size_t i) {
    auto& rows = chains_.asArray();
    rows.erase(rows.begin() + static_cast<std::ptrdiff_t>(i));
    select(std::nullopt);
    setCount(rows.size());
    root_.relayout();
    root_.damageAll();
    if (rows.empty()) root_.closePopup();  // destroys this menu: nothing after
}

PresetMenu::PresetMenu(ui::Root& root, const json::Value& presets, Hooks hooks)
    : PopupRows("fx.preset.menu"), root_(root), hooks_(std::move(hooks)) {
    rowHeight = 28;
    layout.width = ui::SizeRule::fixed(284);
    show(presets);
    paintRow = [this](ui::Canvas& c, std::size_t i, const ui::Rect& r, bool) {
        paintEntry(c, i, r);
    };
    onActivate = [this](std::size_t i) {
        const Entry e = rows_[i];
        if (!selectable(i)) return;
        auto kept = hooks_;  // closing destroys this menu
        root_.closePopup();
        if (e.kind == Kind::Save)
            kept.save();
        else
            kept.load(e.name,
                      e.kind == Kind::User  ? "user"
                      : e.kind == Kind::Own ? "plugin"
                                            : "factory",
                      e.id);
    };
    onContext = [this](std::size_t i, ui::Point at) { offerDelete(i, at); };
}

void PresetMenu::show(const json::Value& presets) {
    std::vector<Entry> factory, user, own;
    for (const auto& p : presets.asArray()) {
        const std::string name = p.find("name")->asString();
        const std::string source = p.find("source")->asString();
        if (source == "user") {
            user.push_back({Kind::User, name});
        } else if (source == "plugin") {
            const auto *group = p.find("group"), *shipped = p.find("factory");
            own.push_back({Kind::Own, name, p.find("id")->asString(),
                           group ? group->asString() : std::string(),
                           shipped && shipped->asBool()});
        } else {
            factory.push_back({Kind::Factory, name});
        }
    }
    all_ = std::move(factory);
    all_.insert(all_.end(), user.begin(), user.end());
    all_.insert(all_.end(), own.begin(), own.end());
    updateRows();
}

void PresetMenu::filter(const std::string& text) {
    filter_ = text;
    updateRows();
}

void PresetMenu::loadFirst() {
    const auto first = std::ranges::find_if(rows_, [](const Entry& e) { return preset(e.kind); });
    if (first != rows_.end()) onActivate(static_cast<std::size_t>(first - rows_.begin()));
}

void PresetMenu::paintEntry(ui::Canvas& c, std::size_t i, const ui::Rect& r) const {
    const auto& t = c.theme();
    const Entry& e = rows_[i];
    switch (e.kind) {
        case Kind::Separator:
            c.fillRect({r.x + 8, r.y + r.h / 2, r.w - 16, 1}, t.color("rule"));
            return;
        case Kind::Heading:
            c.text({r.x + 12, r.y, r.w - 24, r.h}, e.name, ui::titleFace(t.design()),
                   t.type("small"), t.color("ink-quiet"));
            return;
        case Kind::Group:
            c.text({r.x + 12, r.y, r.w - 24, r.h}, e.name, ui::Font::UiBold, t.type("caption"),
                   t.color("ink-quiet"));
            return;
        default:
            break;
    }
    const bool shipped = e.kind == Kind::Factory || (e.kind == Kind::Own && e.factory);
    const auto icon = e.kind == Kind::Save ? ui::Icon::Save
                      : shipped            ? ui::Icon::Effects
                                           : ui::Icon::File;
    ui::drawIcon(c, icon, {r.x + 9, r.y, 17, r.h}, t.color(shipped ? "ink-faint" : "accent"), 15);
    c.text({r.x + 34, r.y, r.w - 68, r.h}, e.name, ui::Font::Ui, t.type("small"), t.color("ink"));
    if (e.kind == Kind::User) {
        const auto box = deleteMark(r);
        if (hoverDelete_ == i) c.fillRound(box, t.radius("s"), t.color("armed").withAlpha(.15f));
        ui::drawIcon(c, ui::Icon::Trash, box, t.color(hoverDelete_ == i ? "armed" : "ink-quiet"),
                     15);
    }
}

bool PresetMenu::onPointer(const ui::PointerEvent& e) {
    using Type = ui::PointerEvent::Type;
    const auto row = rowAt(e.pos);
    const auto over =
        row && rows_[*row].kind == Kind::User && deleteMark(rowBounds(*row)).contains(e.pos)
            ? row
            : std::nullopt;
    if (e.type == Type::Cancel || e.type == Type::Leave) {
        pressedDelete_.reset();
        hoverDelete_.reset();
    } else if (e.type == Type::Move && over != hoverDelete_) {
        hoverDelete_ = over;
        invalidate();
    }
    if (e.type == Type::Down && e.button == 1 && over) {
        pressedDelete_ = over;
        return true;
    }
    if (e.type == Type::Up && e.button == 1 && pressedDelete_) {
        const auto pressed = std::exchange(pressedDelete_, std::nullopt);
        if (pressed == over) offerDelete(*pressed, e.pos);
        return true;
    }
    return PopupRows::onPointer(e);
}

void PresetMenu::updateRows() {
    rows_.clear();
    const auto heading = [](Kind kind) {
        return kind == Kind::Factory ? "Factory" : kind == Kind::User ? "Saved" : "Plug-in library";
    };
    std::optional<Kind> under;
    std::string group;
    for (const Entry& e : all_) {
        if (!ascii::containsIgnoreCase(e.name, filter_) &&
            !ascii::containsIgnoreCase(e.group, filter_))
            continue;
        if (under != e.kind) {
            rows_.push_back({Kind::Heading, heading(e.kind)});
            under = e.kind;
            group.clear();
        }
        if (e.group != group) {
            rows_.push_back({Kind::Group, e.group});
            group = e.group;
        }
        rows_.push_back(e);
    }
    if (rows_.empty())
        rows_.push_back({Kind::Heading, all_.empty() ? "No presets yet" : "No match"});
    if (filter_.empty()) {
        rows_.push_back({Kind::Separator, ""});
        rows_.push_back({Kind::Save, "Save preset…"});
    }
    std::vector<float> heights;
    for (const auto& entry : rows_)
        heights.push_back(entry.kind == Kind::Separator ? 9.f
                          : entry.kind == Kind::Heading ? 26.f
                          : entry.kind == Kind::Group   ? 22.f
                                                        : rowHeight);
    hoverDelete_.reset();
    pressedDelete_.reset();
    select(std::nullopt);
    setRowHeights(heights);
}

void PresetMenu::offerDelete(std::size_t i, ui::Point at) {
    if (rows_[i].kind != Kind::User) return;
    ui::MenuItem item;
    item.icon = ui::Icon::Trash;
    item.label = "Delete \"" + rows_[i].name + "\"";
    item.run = [this, name = rows_[i].name] {
        if (!hooks_.remove(name)) return;
        std::erase_if(all_, [&](const Entry& e) { return e.kind == Kind::User && e.name == name; });
        updateRows();
        root_.relayout();
        root_.damageAll();
    };
    ui::openMenu(*this, "fx.preset.menu.context", {std::move(item)}, ui::Rect{at.x, at.y, 0, 0});
}

PresetPicker::PresetPicker(ui::Root& root, const json::Value& listed, PresetMenu::Hooks hooks)
    : Node("fx.preset.picker"), root_(root) {
    layout.dir = ui::Layout::Dir::Column;
    layout.width = ui::SizeRule::fixed(300);
    layout.height = ui::SizeRule::content();
    layout.padding = ui::Insets::all(8);
    layout.gap = 6;
    search_ = &emplace<ui::TextField>("fx.preset.search", "", "Search presets…");
    search_->search = true;
    search_->layout.height = ui::SizeRule::fixed(32);
    menu_ = &emplace<PresetMenu>(root, *listed.find("presets"), std::move(hooks));
    menu_->layout.width = ui::SizeRule::fraction();
    note_ = &emplace<ui::Label>("fx.preset.note", "", ui::Font::Ui, "caption", "ink-quiet");
    note_->layout.height = ui::SizeRule::fixed(16);
    search_->onChange = [this](const std::string& text) {
        menu_->filter(text);
        root_.damageAll();
    };
    search_->onSubmit = [this](const std::string& text) {
        if (menu_->selected())
            menu_->onActivate(*menu_->selected());
        else if (!text.empty())
            menu_->loadFirst();
    };
    search_->onCancel = [this] { root_.closePopup(); };
    search_->onOtherKey = [this](const ui::KeyEvent& e) { return menu_->onKey(e); };
    show(listed);
}

void PresetPicker::show(const json::Value& listed) {
    menu_->show(*listed.find("presets"));
    const auto* problem = listed.find("problem");
    note_->setText(listed.find("job") ? std::string("Searching the plug-in’s library…")
                   : problem          ? problem->asString()
                                      : std::string());
    note_->visible = !note_->text().empty();
    // The rows get what a tall library leaves them; one that is filtered keeps its size.
    menu_->layout.height = ui::SizeRule::fixed(
        std::min(420.f, menu_->rowBounds(menu_->count() - 1).bottom() - menu_->rowBounds(0).y));
}

bool PresetPicker::onText(std::string_view typed) {
    root_.focus(search_);
    return search_->onText(typed);
}

}  // namespace supple::gui::fx_detail
