// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// The app's actions: every command, the built-ins the default keymap names,
// the user's keymap, and key routing (gui.md §6).
#pragma once

#include <concepts>
#include <filesystem>
#include <functional>
#include <optional>
#include <string>
#include <type_traits>
#include <vector>

#include "action_controls.h"
#include "supple/actions/actions.h"
#include "supple/engine/app.h"
#include "supple/views/selection.h"
#include "ui_commands.h"

namespace supple::ui {
class Root;
}  // namespace supple::ui

namespace supple::gui {

// The keymap's sections for a key on `root`, innermost first: "text" in a
// text field, the MIDI editor or the mixer when the pointer is over it (else
// when the focus is inside it: the pointer is elsewhere, over the bars or out
// of the window), then the arrange view (its defaults edit the selection,
// shared by every panel) and global bindings. So Delete over the arrange view
// removes items even while the MIDI editor has the focus, and over the editor
// removes notes.
std::vector<std::string> keySections(const ui::Root& root);

// GUI-only commands: `gui.selection` (read-only selection for agents, §1.2).
void registerGuiCommands(cmd::Registry& registry, const views::Selection& selection);

class AppActions {
  public:
    AppActions(const cmd::Registry& registry, UiCommands& commands, views::Selection& selection,
               std::filesystem::path keymapFile, std::filesystem::path controlsFile = {});

    actions::ActionRegistry& registry() { return registry_; }
    const actions::ActionRegistry& registry() const { return registry_; }
    actions::Keymap& keymap() { return keymap_; }
    // Every binding back to the defaults; the keymap file then holds no changes.
    Status resetKeymap();
    views::Selection& selection() { return selection_; }
    UiCommands& commands() { return commands_; }
    engine::EngineApp& app() { return app_; }
    cmd::Dispatcher& dispatcher() { return commands_.dispatcher(); }
    const std::filesystem::path& keymapFile() const { return keymapFile_; }
    actions::Context context(std::vector<std::string> sections = {"arrange", "global"}) const;
    // Runs an action; false when it was refused, which the status line then
    // says. `args`: its prompted arguments, or what an addUiFor action acts on.
    bool run(const actions::Action& action, const json::Value& args = json::Value::object());
    bool run(std::string_view id, const json::Value& args = json::Value::object());
    // The same, with the refusal left to the caller.
    Result<json::Value> tryRun(std::string_view id,
                               const json::Value& args = json::Value::object());
    // From a menu, the toolbar or a key: runs the action, or, when it still
    // needs typed arguments the selection does not give, asks for them
    // (onPrompt opens the same form as the actions list).
    void invoke(const actions::Action& action);
    void invoke(std::string_view id);
    std::function<void(const actions::Action&)> onPrompt;
    // Where the arrange view shows the playhead, in seconds: the playhead of
    // context() while no engine runs.
    std::function<double()> stoppedPlayhead;
    // A key the focused widget did not use: true when it ran (or started) a
    // binding. `typing` (a text field has focus) lets only modified chords
    // through; `sections` are the keymap's, innermost first.
    bool key(int keycode, unsigned mods, bool typing,
             const std::vector<std::string>& sections = {"arrange", "global"});
    // Built-in UI actions the app provides (open the actions list, …). `run`
    // returns nothing, or a Status.
    template <class Run>
        requires std::invocable<Run&>
    void addUi(std::string id, std::string name, Run run) {
        addBuiltin(std::move(id), std::move(name), [run = std::move(run)]() mutable -> Status {
            if constexpr (std::is_void_v<std::invoke_result_t<Run&>>) {
                run();
                return {};
            } else {
                return run();
            }
        });
    }
    // Menus grey the action while `when` is false (Action::enabled).
    void setEnabled(std::string_view id, std::function<bool(const actions::Context&)> when);
    // Ticks the action in menus while `when` holds (a View toggle).
    void setChecked(std::string_view id, std::function<bool(const actions::Context&)> when);
    // A built-in with one prompted argument (the actions list asks for it).
    void addUi(std::string id, std::string name, std::string prompt,
               std::function<Status(const json::Value& value)> run);
    // A built-in that acts on the selection and is never prompted: a caller
    // (a strip's own button) may aim it elsewhere with a value under `key`,
    // which `run` receives (null when none was given).
    void addUiFor(std::string id, std::string name, std::string key,
                  std::function<Status(const json::Value& value)> run);
    // The status line, for windows that do not use commands() yet:
    // Notices::onError and onSay.
    std::function<void(const std::string&)>& onError;
    std::function<void(const std::string&)>& onNotice;
    // The action's first key binding ("Ctrl+Z", or ""), for menus; with
    // all, every binding ("Ctrl+Shift+Z, Ctrl+Y"), for the actions list.
    std::string keysFor(std::string_view action, bool all = false) const;

    ActionControls& controls() { return controls_; }

  private:
    void addBuiltin(std::string id, std::string name, std::function<Status()> run);
    actions::ActionRegistry registry_;
    std::filesystem::path keymapFile_;
    actions::Keymap keymap_;
    UiCommands& commands_;
    engine::EngineApp& app_;
    views::Selection& selection_;
    actions::Runner runner_;
    ActionControls controls_;
};

}  // namespace supple::gui
