// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
//
// Ui: the preset bar and its menu.

#include "gui/Ui.h"

#include <algorithm>
#include <utility>

#include "core/PresetLibrary.h"

namespace supple::gui {

Rect Ui::presetPart(const Rect& bar, int part) {
    const float arrow = std::min(26.0f, bar.h + 2.0f), compare = 48.0f, gap = 6.0f;
    const Rect previous{bar.x, bar.y, arrow, bar.h};
    const Rect ab{bar.right() - compare, bar.y, compare, bar.h};
    const Rect next{ab.x - gap - arrow, bar.y, arrow, bar.h};
    switch (part) {
        case presetbar::kPrevious: return previous;
        case presetbar::kNext: return next;
        case presetbar::kCompare: return ab;
        default: return {previous.right() + 2.0f, bar.y, next.x - 2.0f - (previous.right() + 2.0f), bar.h};
    }
}

int Ui::presetPartAt(int i, float x) const {
    const Rect& bar = control(i).bounds;
    for (int part : {presetbar::kPrevious, presetbar::kNext, presetbar::kCompare})
        if (x >= presetPart(bar, part).x && x < presetPart(bar, part).right()) return part;
    return presetbar::kName;
}

void Ui::syncPresets(bool force) {
    PresetLibrary* library = host_.presetLibrary();
    if (!library) return;
    bool shown = false;
    for (int i = 0; i < count(); ++i)
        shown = shown || (control(i).widget == Widget::PresetBar && this->shown(i));
    if (!shown && !force) return;
    presetPoll_ = 0.0;
    const bool modified = library->modified();
    if (library->currentName() != presetName_ || modified != presetModified_ || library->slot() != presetSlot_ ||
        library->revision() != presetRevision_) {
        presetName_ = library->currentName();
        presetModified_ = modified;
        presetSlot_ = library->slot();
        presetRevision_ = library->revision();
        dirty_ = true;
    }
}

void Ui::presetAction(int i, int part) {
    PresetLibrary* library = host_.presetLibrary();
    if (!library) return;
    switch (part) {
        case presetbar::kPrevious: library->step(-1); break;
        case presetbar::kNext: library->step(1); break;
        case presetbar::kCompare: library->compare(1 - library->slot()); break;
        default: openPresetMenu(i); return;
    }
    syncPresets(true);
}

void Ui::openPresetMenu(int i) {
    PresetLibrary* library = host_.presetLibrary();
    if (!library) return;
    library->refresh();
    const int current = library->current();
    // The host may load a state while Rename or Delete asks, so they keep
    // the preset they are about.
    PresetLibrary::Entry preset;
    if (current >= 0) preset = library->entries()[static_cast<size_t>(current)];
    const bool user = current >= 0 && preset.user();
    const std::string name = library->currentName();
    const bool dialogs = files_ != nullptr, clipboard = clipboard_ != nullptr;

    MenuRows rows;
    const auto add = [&](MenuItem item, std::function<void()> action) {
        rows.add(std::move(item), [this, action = std::move(action)] {
            action();
            syncPresets(true);
        });
    };
    const auto section = [&](const std::string& header, const auto& belongs) {
        bool headed = false;
        int k = -1;
        for (const PresetLibrary::Entry& entry : library->entries()) {
            ++k;
            if (!belongs(entry)) continue;
            if (!headed) rows.add(MenuItem::header(header));
            headed = true;
            add(MenuItem::item(entry.name, k == current), [library, entry] { library->load(library->find(entry)); });
        }
    };
    // Factory presets under their categories, in table order; then the user's.
    std::vector<std::string> categories;
    for (const PresetLibrary::Entry& e : library->entries())
        if (!e.user() && std::find(categories.begin(), categories.end(), e.category) == categories.end())
            categories.push_back(e.category);
    for (const std::string& category : categories)
        section(category.empty() ? "Factory" : category,
                [&](const PresetLibrary::Entry& e) { return !e.user() && e.category == category; });
    section("User", [](const PresetLibrary::Entry& e) { return e.user(); });
    if (!rows.items.empty()) rows.add(MenuItem::separator());

    add(MenuItem::item("Save", false, user && library->modified()), [library, name] { library->save(name, true); });
    add(MenuItem::item("Save As…", false, library->canSave()), [this, i] { savePresetAs(i); });
    add(MenuItem::item("Rename…", false, user), [this, i, library, preset] {
        prompt(presetName(i), preset.name, static_cast<int>(PresetLibrary::kMaxName),
               [this, library, preset](std::string_view text) {
                   const bool ok = library->rename(library->find(preset), text);
                   syncPresets(true);
                   return ok;
               },
               i);
    });
    add(MenuItem::item("Delete…", false, user), [this, i, library, preset] {
        confirmPreset(i, "Delete “" + preset.name + "”?", "Delete",
                      [library, preset] { library->remove(library->find(preset)); });
    });
    rows.add(MenuItem::separator());
    add(MenuItem::item("Import…", false, dialogs), [this] { importPreset(); });
    add(MenuItem::item("Export…", false, dialogs), [this] { exportPreset(); });
    add(MenuItem::item("Copy Settings", false, clipboard), [this, library] { clipboard_->copy(library->copyText()); });
    add(MenuItem::item("Paste Settings", false, clipboard), [this, library] {
        clipboard_->paste([this, library](std::string_view text) {
            library->pasteText(text);
            syncPresets(true);
        });
    });
    add(MenuItem::item(library->slot() == 0 ? "Copy A to B" : "Copy B to A"), [library] { library->copyToOther(); });
    add(MenuItem::item("Default Settings"), [library] { library->loadDefaults(); });
    popup(presetName(i), std::move(rows), 220.0f, i);
}

Rect Ui::presetName(int i) const { return presetPart(control(i).bounds, presetbar::kName); }

// Asks before an action that cannot be undone.
void Ui::confirmPreset(int i, const std::string& question, const char* yes, std::function<void()> action) {
    popup(presetName(i), {MenuItem::header(question), MenuItem::item(yes), MenuItem::item("Cancel")},
          [this, action = std::move(action)](int row) {
              if (row == 1) action();
              syncPresets(true);
          },
          220.0f, i);
}

void Ui::savePresetAs(int i) {
    PresetLibrary* library = host_.presetLibrary();
    prompt(presetName(i), library->currentName(), static_cast<int>(PresetLibrary::kMaxName),
           [this, i, library](std::string_view text) {
               const PresetLibrary::SaveResult result = library->save(text, false);
               syncPresets(true);
               if (result != PresetLibrary::SaveResult::Exists) return result == PresetLibrary::SaveResult::Ok;
               const std::string name(text);
               confirmPreset(i, "Replace “" + name + "”?", "Replace", [library, name] { library->save(name, true); });
               return true;
           },
           i);
}

// Files anywhere, through the system's own dialogs.
void Ui::importPreset() {
    FileDialogs::Options options;
    options.title = "Import Preset";
    options.extensions = {PresetLibrary::kExtension};
    files_->open(options, [this](const std::vector<std::string>& paths) {
        if (!paths.empty()) host_.presetLibrary()->loadFile(PresetLibrary::fromUtf8(paths.front()));
        syncPresets(true);
    });
}

void Ui::exportPreset() {
    PresetLibrary* library = host_.presetLibrary();
    const std::string name = library->currentName();
    FileDialogs::Options options;
    options.title = "Export Preset";
    options.extensions = {PresetLibrary::kExtension};
    options.name = (name.empty() ? "Preset" : name) + PresetLibrary::kExtension;
    files_->save(options, [library](const std::vector<std::string>& paths) {
        if (!paths.empty()) library->exportFile(PresetLibrary::fromUtf8(paths.front()));
    });
}

}  // namespace supple::gui
