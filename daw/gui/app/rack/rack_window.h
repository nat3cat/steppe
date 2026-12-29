// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// The rack window (docs/specs/gui-editors.md#racks): a separate,
// resizable utility window, as the routing matrix's. Racks are tabs along
// its top, with "+" for a new one on the selected channel; the space below
// shows the open rack (RackSpace); a module browser on its left lists the
// module types to add, host first, then stock, library and project. Every
// edit is a command (rack.*, module.*, cable.*); a drag is one undo step.
#pragma once

#include <chrono>
#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "mixer/live_automation.h"
#include "panels/floating_panel.h"
#include "plugins/fx_attention.h"
#include "plugins/plugin_ports.h"
#include "rack/rack_controls.h"
#include "rack/rack_plugin_params.h"
#include "rack/rack_space.h"
#include "shell/app_actions.h"
#include "shell/noted_ids.h"
#include "shell/ui_commands.h"
#include "supple/ui/root.h"
#include "supple/views/selection.h"

namespace supple::ui {
class Label;
class Button;
class TextArea;
}  // namespace supple::ui

namespace supple::gui {

class RackTabs;
class RackBrowser;
class PluginBrowser;

class RackWindow final : private RackSpace::Host {
  public:
    RackWindow(FloatingPanel& panel, AppActions& actions);
    ~RackWindow();
    // Opens on `rack` (else the last one shown, else the first).
    void open(std::optional<model::Id> rack = std::nullopt);
    // A modulation route's source: opens on the rack of its Mod
    // Out with the Mod Out and the modules cabled into the route's input
    // selected and in view. An error when the route is gone.
    Status showModulationSource(model::Id route);
    // Opens on `module`'s rack with the module selected and in view (an
    // instrument the music editor just added). An error when it is gone.
    Status showModule(model::Id module);
    void close() { panel_.close(); }
    bool isOpen() const { return space_ != nullptr; }
    void sync();  // reload when the session changed while open
    // Telemetry: reads what the visible modules show; true when it changed.
    // `now` is the pass's time, which the caller gives (the app the clock's,
    // a test its own); it steps the space's edge scroll.
    bool tick(std::chrono::steady_clock::time_point now);
    std::optional<std::chrono::steady_clock::time_point> nextDeadline() const;
    // A new rack on `track` (a channel; none: the selected channel, else a
    // new one), shown.
    Status addRack(std::optional<model::Id> track = std::nullopt);
    std::optional<model::Id> rack() const { return rack_; }
    // Opens a plug-in's editor window (the app's PluginWindows).
    std::function<Status(model::Id fx)> openEditor;
    // Opens a Plugin module's generated voice in the music editor (its
    // module menu's "Edit in music code"), given the module's fx.
    std::function<Status(model::Id fx)> editVoice;
    // Enable a plug-in this run has disabled (plugin.override normal), given one of its fx.
    std::function<void(model::Id fx)> enableFx;
    // Space pressed and released in the space: the transport, as elsewhere.
    std::function<void()> spaceTap;
    // The plug-in browser's favourites (empty: none saved; tests).
    std::filesystem::path favouritesFile;

    // The UI sidecar's part: each rack's view, the rack shown, the browser.
    json::Value saveLayout() const;
    void loadLayout(const json::Value& layout);

    // Tests; the space and the browser are null while the window is closed.
    RackSpace* space() const { return space_; }
    RackBrowser* browser() const { return browser_; }
    std::string status() const;
    // `type`: a module type, or "preset:<name>".
    Status addModule(const std::string& type, std::optional<ui::Point> at = std::nullopt);
    // The browser (shown if hidden) on its Patches view, or its Modules
    // view, with the search focused.
    void showPatches(bool patches);
    // Tests: a capture job is under way.
    bool capturing() const { return capture_.has_value(); }
    // The plugin modules' disabled and failed marks (tests set its reports).
    FxAttention& attention() { return attention_; }

    // Pastes the module clipboard into this rack with `space` its top-left
    // (rack.paste: one undo step), in any rack, after a cut or a copy.
    Status paste(ui::Point space);
    // A right-click on a browser row (a type, or "preset:<name>").
    void browserMenu(const std::string& type, ui::Point at);
    // Loads a saved preset into the rack shown (at a space point, else
    // beside its modules), selected and in view.
    Status loadPreset(const std::string& name, std::optional<ui::Point> at = std::nullopt);
    // Asks a name and saves the rack, or `modules` of it, as a preset.
    void savePreset(std::optional<std::vector<model::Id>> modules);
    // A type's source in a code view: a library module's saves and compiles
    // (module.write); a stock one offers an editable copy (module.fork).
    void showSource(const std::string& type);

  private:
    void compile(const std::string& name, ui::TextArea& code, ui::Label& note);
    void fork(const std::string& type, const std::string& title);

    // --- the window
    void addHeader(ui::Node& content);
    void addBrowser(ui::Node& body);
    void addStatusBar(ui::Node& content);
    void showBrowser(bool on);
    void show(std::optional<model::Id> rack);
    void reload();   // while open
    void refresh();  // reload even when the session's version stands
    void refreshLatencies();
    RackScene makeScene();
    void refreshTabs();
    bool readTelemetry(std::chrono::steady_clock::time_point now);
    bool followCurves();  // whether some knob or bypass moved
    const RackScene::Module* moduleShown(model::Id module) const;
    // The rack shown holds only its own Outs and Ins.
    bool rackEmpty() const;

    // --- what an edit comes to, in the status bar
    Result<json::Value> exec(const std::string& command, json::Value args,
                             const std::string& step = {});
    void report(const Error& e);
    void say(std::string text);  // shown until the project changes

    // --- the space's gestures (RackSpace::Host)
    void moveModules(const std::vector<RackSpace::Move>& moves) override;
    void setParams(model::Id module, const std::vector<ModuleFace::Edit>& edits,
                   const std::string& step) override;
    void setAmount(model::Id cable, double amount, const std::string& step) override;
    void connect(const model::CableEnd& from, const model::CableEnd& to,
                 std::optional<model::Id> replace) override;
    void disconnect(model::Id cable) override;
    void pickParam(const model::CableEnd& from, model::Id module, std::optional<model::Id> replace,
                   ui::Point at) override;
    void quickAdd(ui::Point at, ui::Point space, const std::string& text,
                  std::optional<RackSpace::LooseEnd> cable) override;
    void openModule(model::Id module) override;
    void moduleMenu(model::Id module, ui::Point at) override;
    void apartMenu(model::Id module, ui::Point at) override;
    void paramMenu(model::Id module, int index, ui::Point at) override;
    void cableMenu(model::Id cable, ui::Point at) override;
    void spaceMenu(ui::Point at, ui::Point space) override;
    void copySelected() override;
    void cutSelected() override;
    void duplicateSelected() override;
    void deleteSelected() override;
    void pasteAt(ui::Point space) override;
    void selectionChanged() override;
    void viewChanged(const RackSpace::View& view) override;
    void spaceTapped() override;
    void start(bool patch) override { showPatches(patch); }

    // --- edits
    Status addTo(json::Value args, std::optional<ui::Point> at, float halfWidth);
    // Adds `type` at `space` and plugs `cable` into its first port of the same
    // signal (else its first): one undo step.
    Status addWired(const std::string& type, ui::Point space,
                    const std::optional<RackSpace::LooseEnd>& cable);
    void showMade(const json::Value& result);
    // `amount`: a parameter cable's (else the command's default).
    void addCable(const model::CableEnd& from, const model::CableEnd& to,
                  std::optional<model::Id> replace, std::optional<double> amount);
    // Copies the selection to the engine's module clipboard (module.copy):
    // its modules as they are now, plug-in state and learn included, and
    // the cables among them. False when nothing was copied.
    bool copy();
    // rack.arrange: the selection when it holds several modules, else the
    // whole rack; then shows what moved.
    void tidyUp();
    void rename(model::Id module);
    void renameRack(model::Id rack);
    void setModule(model::Id module, const char* field, json::Value value);
    void bypass(const std::set<model::Id>& modules, bool on);
    void askAmount(model::Id cable, const std::string& shown, double scale, ui::Point at);
    ui::MenuItem alignItem(model::Id module);  // before `module`, where signals meet apart
    void addPluginItems(std::vector<ui::MenuItem>& items, model::Id module,
                        const model::RackModule& m, bool one);
    void presetsMenu(model::Id module, ui::Point at);  // the type's factory patches
    void tabMenu(model::Id rack, ui::Point at);
    // MIDI learn for a knob: the learn dialog listens, then module.learn.set.
    void learn(model::Id module, int index);
    // Rack presets (rack.preset.*): listed in the browser after the types.
    void readPresets();
    void presetsSaved();
    // A Notes module's live MIDI input (`device`: None, Any or a device from
    // engine.inputs) and the track whose MIDI it plays (`source`: Home or a
    // channel), each `module.set`, null for the default (rack.md#in-the-project).
    void notesInputMenu(model::Id module, ui::Point at);
    void notesSourceMenu(model::Id module, ui::Point at);

    // --- captures
    // rack.capture: the notes `module`'s first pitch and gate outputs play
    // (its velocity output too, when it has one) for `bars` from the
    // playhead's bar, as a MIDI item on `track` there. One undo step. It
    // runs as a job (async): the status bar shows its progress and a Stop
    // button, then what it caught, that it stopped or why it failed.
    void captureNotes(model::Id module, model::Id track, int bars);
    // Its menus: a channel, then a length; and Linked captures…
    void captureMenu(model::Id module, ui::Point at);
    // The takes captures of `rack` keep linked (rack.capture.links, read
    // when the menu opens; docs/specs/gui-editors.md#captures): each says
    // whether it is current, what changed, that its notes were edited by
    // hand or what is missing. A current or changed one refreshes
    // (refreshLink); edited, missing and unsupported ones are shown, not
    // offered, so the window never discards hand edits.
    void linksMenu(model::Id rack, ui::Point at);
    // rack.capture.refresh {take, expect_hash, async}: renders the link
    // again as a job, the same Stop and status line as a capture. Refused
    // when the take's state no longer hashes to `stateHash` (the listing's).
    void refreshLink(const std::string& take, const std::string& stateHash,
                     std::optional<model::Id> track);
    void followJob(const json::Value& started, std::optional<model::Id> track, bool refresh);
    // Follows the capture job (job.get); true when what is shown changed.
    bool pollCapture();
    void captureEnded(const json::Value& job, std::optional<model::Id> track, bool refresh);
    void stopCapture();  // job.cancel
    void showCapture();  // the Stop button and the status line
    // Stopped, with a module in the rack that follows the song: a Transport
    // module, or a type tagged sequencer or clock (they play the song's beats
    // with nothing in their clock input). The status bar says to press play.
    bool waitsForPlay() const;

    ui::Root& root() const { return panel_.root(); }

    FloatingPanel& panel_;
    AppActions& actions_;
    engine::EngineApp& app_;
    Notices notices_;  // what this window's edits say
    UiCommands commands_;
    const views::Selection& selection_;
    std::shared_ptr<const rack::Catalog> catalog_;
    std::uint64_t version_ = ~std::uint64_t{0};
    std::uint64_t planGeneration_ = ~std::uint64_t{0};
    double latencyRate_ = 0.0;
    LiveCurves liveCurves_{commands_};
    LiveAutomation liveAutomation_{commands_};  // of plug-ins' bypasses
    FxAttention attention_{app_};               // disabled and failed plug-ins, as drawn
    std::uint64_t projectGeneration_ = ~std::uint64_t{0};
    void idsMoved(const NotedIds& ids);
    std::shared_ptr<void> follows_ =
        commands_.heldIds().add([this](const NotedIds& ids) { idsMoved(ids); });
    std::optional<model::Id> rack_;
    std::map<model::Id, RackSpace::View> views_;
    bool browserVisible_ = true;
    std::optional<std::chrono::steady_clock::time_point> nextTelemetry_;
    ui::EdgeScrollClock edgeClock_;  // the time tick steps the edge scroll by
    racks::Watchers watchers_;       // the modules in view (telemetry)
    RackSpace* space_ = nullptr;
    RackTabs* tabs_ = nullptr;
    RackBrowser* browser_ = nullptr;
    ui::Label* status_ = nullptr;
    std::unique_ptr<PluginBrowser> plugins_;  // picks a plugin module's plug-in
    ui::Button* zoom_ = nullptr;
    std::string error_;
    // A result to show in the status bar while the project stays at the
    // version it was set at.
    std::string notice_;
    std::uint64_t noticeVersion_ = 0;
    // The capture job under way (rack.capture async): polled from tick(),
    // shown or not.
    struct Capturing {
        std::string job;
        std::optional<model::Id> track;  // none: a refreshed clip take
        std::string progress;            // "Capturing notes… 40 %"
        bool refresh = false;            // rack.capture.refresh, not rack.capture
    };
    std::optional<Capturing> capture_;
    ui::Button* stop_ = nullptr;
    bool waiting_ = false;  // waitsForPlay() as the status line last showed it
    json::Value presets_ = json::Value::object();  // rack.preset.list's
    bool presetsRead_ = false;
    bool browserStale_ = false;  // the catalogue or the presets changed since it was filled
    racks::PluginParamCache pluginParams_;  // asked once per fx and plug-in
    PluginPortsCache ports_{app_};
};

}  // namespace supple::gui
