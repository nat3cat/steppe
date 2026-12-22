// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
//
// Ui: menus, tooltips and file slots.

#include "gui/Ui.h"

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <system_error>
#include <utility>

#include "core/Assets.h"
#include "core/Files.h"

namespace supple::gui {

void Ui::openMenu(int i) {
    const ParamDef* p = def(i);
    if (!p) return;
    const int current = static_cast<int>(std::lround(currentValue(i) - p->hostMin()));
    std::vector<MenuItem> items;
    for (int k = 0; k < p->optionCount(); ++k) {
        char scratch[32];
        items.push_back(MenuItem::item(p->optionText(k, scratch, sizeof(scratch)), k == current));
    }
    const Rect& r = control(i).bounds;
    popup(r, std::move(items), [this, i, first = p->hostMin()](int row) { oneShot(i, first + row); },
          std::max(r.w, 120.0f), i);
}

void Ui::popup(Rect anchor, std::vector<MenuItem> items, std::function<void(int)> chosen, float minWidth,
               int control) {
    endGesture();
    cancelText();
    hideTooltip();
    menu_ = Menu{};
    menu_.open = true;
    menu_.control = control;
    menu_.items = std::move(items);
    menu_.chosen = std::move(chosen);
    const int n = menu_.count();
    const int fit = std::max(1, static_cast<int>((designH_ - 16.0f) / menu_.rowHeight));
    menu_.visible = std::min(n, fit);
    const float height = menu_.rowHeight * static_cast<float>(menu_.visible) + 8.0f;
    const float width = std::min(std::max(anchor.w, minWidth), designW_ - 8.0f);
    float y = anchor.bottom() + 4.0f;
    if (y + height > designH_ - 4.0f) y = anchor.y - 4.0f - height;
    y = std::clamp(y, 4.0f, std::max(4.0f, designH_ - 4.0f - height));
    const float x = std::clamp(anchor.x, 4.0f, std::max(4.0f, designW_ - width - 4.0f));
    menu_.bounds = {x, y, width, height};
    menu_.hover = -1;
    for (int r = 0; r < n && menu_.hover < 0; ++r)
        if (selectableRow(r) && menu_.items[static_cast<size_t>(r)].checked) menu_.hover = r;
    revealMenuHover();
    if (control >= 0) focus_ = control;
    dirty_ = true;
}

void Ui::popup(Rect anchor, MenuRows rows, float minWidth, int control) {
    popup(anchor, std::move(rows.items),
          [actions = std::move(rows.actions)](int row) {
              if (const auto& action = actions[static_cast<size_t>(row)]) action();
          },
          minWidth, control);
}

void Ui::openContextMenu(int i, float x, float y) {
    // Each of the control's parameters: one, or a pad's two, an envelope's four.
    std::vector<int> owned;
    for (int k = 0; k < Control::kSlots; ++k)
        if (const ParamDef* p = def(i, k); p && !p->isOutput()) owned.push_back(k);
    if (owned.empty()) return;
    const bool several = owned.size() > 1;
    // A host that can show its own menu does, with ours in it: for a
    // control with one parameter, since it can show only one's.
    if (!several && host_.hostPopup(paramOf(i, owned[0]), x, y)) return;

    MenuRows rows;
    for (int k : owned) {
        const ParamDef& p = *def(i, k);
        if (several) {
            if (!rows.items.empty()) rows.add(MenuItem::separator());
            rows.add(MenuItem::header(p.name));
        }
        char text[64];
        formatValue(p, hostDefault(p), text, sizeof(text));
        rows.add(MenuItem::item(std::string("Reset to ") + text, false, currentValue(i, k) != hostDefault(p)),
                 [this, i, k] { resetSlot(i, k); });
        if (!several && textEditable(i))
            rows.add(MenuItem::item("Enter Value\xE2\x80\xA6"), [this, i] { openTextEdit(i); });
        addHostRows(rows, paramOf(i, k));
    }
    popup(Rect{x, y, 0.0f, 0.0f}, std::move(rows), 180.0f, i);
    // Nothing is preselected: a checked host item is a state, not a choice.
    menu_.hover = -1;
}

// The host's own rows for a parameter, set apart from those above. None of
// its separators leads, follows another or ends the menu.
void Ui::addHostRows(MenuRows& rows, uint32_t param) {
    HostMenu host;
    if (!host_.hostMenu(param, host)) return;
    bool separate = true;
    for (size_t k = 0; k < host.items.size(); ++k) {
        const MenuItem& item = host.items[k];
        if (item.kind == MenuItem::Kind::Separator) {
            separate = true;
            continue;
        }
        if (separate) rows.add(MenuItem::separator());
        separate = false;
        std::function<void()> action;
        if (item.kind == MenuItem::Kind::Item && k < host.actions.size())
            action = [this, param, id = host.actions[k]] { host_.performHostMenu(param, id); };
        rows.add(item, std::move(action));
    }
}

void Ui::openFileMenu(int i, float x, float y) {
    const uint32_t id = control(i).param;
    const std::string current(host_.property(id));
    const auto choose = [this, id](std::string path) {
        return [this, id, path = std::move(path)] { host_.setProperty(id, path); };
    };
    MenuRows rows;
    rows.add(MenuItem::item("Choose\xE2\x80\xA6", false, files_ != nullptr), [this, i] { chooseFile(i); });
    rows.add(MenuItem::item("Clear", false, !current.empty()), choose(""));
    // The product's own files the slot takes.
    bool headed = false;
    for (size_t k = 0; k < assets::count(); ++k) {
        const std::string name(assets::at(k).name);
        if (!files::hasExtension(name, fileProperty(id)->extensions)) continue;
        if (!headed) {
            rows.add(MenuItem::separator());
            rows.add(MenuItem::header("Factory"));
        }
        headed = true;
        const std::string path = std::string(files::kFactoryPrefix) + name;
        rows.add(MenuItem::item(name, current == path), choose(path));
    }
    popup(Rect{x, y, 0.0f, 0.0f}, std::move(rows), 140.0f, i);
}

void Ui::closeMenu() {
    if (!menu_.open) return;
    menu_.open = false;
    menu_.chosen = nullptr;
    dirty_ = true;
}

bool Ui::menuKey(uint32_t code) {
    switch (code) {
        case key::kUp: moveMenuHover(-1); break;
        case key::kDown: moveMenuHover(1); break;
        case key::kHome:
            menu_.hover = -1;
            moveMenuHover(1);
            break;
        case key::kEnd:
            menu_.hover = menu_.count();
            moveMenuHover(-1);
            break;
        case key::kEnter:
        case key::kPadEnter:
            if (selectableRow(menu_.hover)) chooseMenu(menu_.hover);
            return true;
        case key::kEscape:
        case key::kTab: closeMenu(); return true;
        default: return true;
    }
    dirty_ = true;
    return true;
}

bool Ui::selectableRow(int row) const {
    return row >= 0 && row < menu_.count() && menu_.items[static_cast<size_t>(row)].selectable();
}

void Ui::moveMenuHover(int direction) {
    for (int row = menu_.hover + direction; row >= 0 && row < menu_.count(); row += direction) {
        if (selectableRow(row)) {
            menu_.hover = row;
            revealMenuHover();
            return;
        }
    }
}

void Ui::revealMenuHover() {
    if (menu_.hover < 0) return;
    if (menu_.hover < menu_.first) menu_.first = menu_.hover;
    if (menu_.hover >= menu_.first + menu_.visible) menu_.first = menu_.hover - menu_.visible + 1;
}

int Ui::menuRowAt(float x, float y) const {
    if (!menu_.open || !menu_.bounds.contains(x, y)) return -1;
    const int row = menu_.first + static_cast<int>(std::floor((y - menu_.bounds.y - 4.0f) / menu_.rowHeight));
    return row >= menu_.first && row < menu_.first + menu_.visible && row < menu_.count() ? row : -1;
}

void Ui::chooseMenu(int row) {
    std::function<void(int)> chosen = std::move(menu_.chosen);
    closeMenu();
    if (chosen) chosen(row);
}

// Closes it, or stops waiting to open it.
void Ui::hideTooltip() {
    tooltipArmed_ = false;
    if (!tooltip_.open) return;
    tooltip_.open = false;
    dirty_ = true;
}

void Ui::openTooltip() {
    if (hover_ < 0) return;
    const Control& c = control(hover_);
    const ParamDef* p = def(hover_);
    Tooltip t;
    if (c.tooltip) {
        t.text = c.tooltip;
    } else if (c.widget == Widget::File) {
        t.text = host_.property(c.param);  // the whole path, which the slot shortens to its name
    } else if (p && p->description) {
        t.title = p->name;
        t.text = p->description;
    }
    if (t.text.empty()) return;
    t.open = true;
    t.control = hover_;
    t.anchor = c.bounds;
    tooltip_ = std::move(t);
    dirty_ = true;
}

const PropertyDef* Ui::fileProperty(uint32_t id) const {
    const PropertyList& properties = host_.pluginDefinition().properties();
    const int k = properties.indexOf(id);
    return k >= 0 && properties.at(static_cast<size_t>(k)).isFile() ? &properties.at(static_cast<size_t>(k)) : nullptr;
}

int Ui::fileSlotAt(float x, float y, const std::vector<std::string>& paths) const {
    const int i = controlAt(x, y);
    if (i < 0 || control(i).widget != Widget::File || !interactive(i)) return -1;
    const PropertyDef* p = fileProperty(control(i).param);
    if (paths.empty()) return i;  // still being dragged: what it holds is not known yet
    for (const std::string& path : paths)
        if (files::hasExtension(path, p->extensions)) return i;
    return -1;
}

bool Ui::dropFiles(float x, float y, const std::vector<std::string>& paths) {
    if (paths.empty()) return false;
    const int i = fileSlotAt(x, y, paths);
    if (i < 0) return false;
    const Control& c = control(i);
    for (const std::string& path : paths) {
        if (!files::hasExtension(path, fileProperty(c.param)->extensions)) continue;
        setFocus(i);
        host_.setProperty(c.param, path);
        dirty_ = true;
        return true;
    }
    return false;
}

void Ui::chooseFile(int i) {
    if (i < 0 || i >= count() || !files_ || !interactive(i)) return;
    const Control& c = control(i);
    const PropertyDef* p = fileProperty(c.param);
    if (!p) return;
    FileDialogs::Options o;
    o.title = std::string("Choose ") + (c.label ? c.label : p->name);
    for (std::string_view types = p->extensions; !types.empty();) {
        const size_t space = types.find(' ');
        const std::string_view type = types.substr(0, space);
        if (!type.empty()) o.extensions.push_back("." + std::string(type));
        types = space == std::string_view::npos ? std::string_view() : types.substr(space + 1);
    }
    // Where the present file is, if it is anywhere.
    const std::string current(host_.property(c.param));
    if (!current.empty()) {
        const std::string folder = files::folderOf(current);
        std::error_code ec;
        if (std::filesystem::is_directory(files::fromUtf8(folder), ec)) o.folder = folder;
    }
    const uint32_t id = c.param;
    files_->open(o, [this, id](const std::vector<std::string>& paths) {
        if (!paths.empty()) host_.setProperty(id, paths.front());
        dirty_ = true;
    });
}

}  // namespace supple::gui
