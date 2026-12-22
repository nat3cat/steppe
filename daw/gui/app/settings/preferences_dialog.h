// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// Edit > Preferences…: a form over the PreferencesStore, which saves and
// applies each choice at once, with buttons into the audio device and mouse
// modifiers dialogs.
#pragma once

#include <array>
#include <functional>
#include <optional>
#include <string>
#include <vector>

#include "settings/preferences.h"
#include "supple/ui/forms.h"
#include "supple/ui/root.h"
#include "supple/ui/widgets.h"

namespace supple::gui {

class MouseDialog;
class Workspace;
struct Notices;

class PreferencesDialog {
  public:
    // Settings files that were not wholly used (Notices::settingsNotice) are
    // named above the form.
    PreferencesDialog(ui::Root& root, PreferencesStore& store, MouseDialog& mouse,
                      const Notices& notices);
    ~PreferencesDialog();
    PreferencesDialog(const PreferencesDialog&) = delete;
    PreferencesDialog& operator=(const PreferencesDialog&) = delete;
    // With a workspace, the transport bar's place is a setting too.
    void open(Workspace* workspace = nullptr);
    bool isOpen() const;
    // The open dialog from the store and the engine; also called by the frame loop.
    void refresh();

    // The lines under Lock memory and under Keep CPUs out of deep idle: on
    // Linux the cautions and how to allow each; elsewhere that it is
    // Linux's alone.
    static std::vector<std::string> memoryNotes(bool onLinux);
    static std::vector<std::string> idleNotes(bool onLinux);
    // Whether one of those two rows is shown: always on Linux; elsewhere
    // only while its setting is on (it can then be turned off).
    static bool showsLinuxOnly(bool onLinux, bool on);
    // Whether this is Linux, for those two rows (tests set it to see the
    // dialog either way on any platform).
#if defined(__linux__)
    bool onLinux = true;
#else
    bool onLinux = false;
#endif
    // The most room the settings under the header may take before they
    // scroll, in design units. 0: what the window leaves (tests set it).
    float bodyLimit = 0;
    // Opens the audio device dialog (the Audio device row's button).
    std::function<void()> onAudioDevice;
    std::function<std::string()> audioSummary;  // the row's text
    // The host saves the transport bar's place with the appearance.
    std::function<void(bool)> onTransportPosition;

  private:
    void change(const PreferencesStore::Edit& edit);
    // A row whose button opens a menu of `values`, the current() one ticked.
    template <class Values, class Label, class Current, class Set>
    ui::Button& choiceRow(ui::Node& form, const std::string& id, const std::string& label,
                          const Values& values, Label name, Current current, Set set);
    template <class Values, class Label, class T>
    ui::Button& choiceRow(ui::Node& form, const std::string& id, const std::string& label,
                          const Values& values, Label name, T Preferences::* member);
    ui::SwitchButton& switchRow(ui::Node& form, const std::string& id, const std::string& label,
                                bool Preferences::* member);
    void rebuildRemembered();

    ui::Root& root_;
    PreferencesStore& store_;
    MouseDialog& mouse_;
    const Notices& notices_;
    bool advancedOpen_ = false;  // kept while the app runs
    // The open dialog's controls that follow a setting or the engine.
    struct Shown {
        ui::Button *monitor = nullptr, *threads = nullptr, *hybrid = nullptr, *stack = nullptr,
                   *isolation = nullptr, *audio = nullptr;
        ui::SwitchButton *memory = nullptr, *latency = nullptr, *imports = nullptr;
        ui::Label* threadsNote = nullptr;
        std::array<ui::Label*, 4> memoryNote{}, latencyNote{};
        ui::Node* advanced = nullptr;  // the low-level settings, under their heading
        ui::Button* advancedToggle = nullptr;
        ui::Node* remembered = nullptr;                    // the plug-in choices' section
        std::optional<std::vector<RememberedLoad>> loads;  // what it was built from
    } shown_;
};

}  // namespace supple::gui
