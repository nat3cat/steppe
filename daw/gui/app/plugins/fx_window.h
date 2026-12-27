// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// The FX chain window (docs/specs/gui-editors.md#fx-window): a floating panel for one track's
// chain — per-effect name, bypass and offline (distinct, fx.set), wet/dry,
// latency, editor, reorder and remove — plus the input chain, the plugin
// browser and a semantic parameter tab. Every change is a command on the bus.
#pragma once

#include <chrono>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <vector>

#include "mixer/live_automation.h"
#include "panels/floating_panel.h"
#include "plugins/fx_attention.h"
#include "plugins/fx_params.h"
#include "plugins/plugin_browser.h"
#include "plugins/plugin_ports.h"
#include "rack/rack_controls.h"
#include "rack/rack_device.h"
#include "rack/rack_plugin_params.h"
#include "shell/noted_ids.h"
#include "shell/ui_commands.h"
#include "supple/engine/app.h"
#include "supple/model/ids.h"
#include "supple/ui/list.h"
#include "supple/ui/node.h"
#include "supple/views/selection.h"

namespace supple::ui {
class Root;
class Label;
class Button;
}  // namespace supple::ui

namespace supple::gui {

namespace fx_detail {
class PresetPicker;
class SavePrompt;
}  // namespace fx_detail

class FxWindow {
  public:
    struct Hooks {
        // Open (or close, when open) a plugin's own editor (PluginWindows in the app);
        // errors are shown.
        std::function<Status(model::Id)> openEditor;
        // The MIDI learn dialog, for the parameter panel's "MIDI" buttons.
        std::function<void(LearnRequest)> openLearn = {};
        // The rack window on a rack (a channel's Rack device's Open).
        std::function<void(model::Id rack)> openRack = {};
        // Enable a plug-in this run has disabled (plugin.override normal), given one of its fx.
        std::function<void(model::Id fx)> enableFx = {};
        // The crash viewer on a report, for a failed effect whose bridge's death left one.
        std::function<void(const std::string& incident)> showCrashReport = {};
        // The parameter menu's "Show modulation source" and "Remove
        // modulation" rows for a target (gui::modRouteItems; none without a
        // route).
        std::function<std::vector<ui::MenuItem>(const model::EnvTarget&)> sourceItems = {};
        // Reopen the selected player's generated voice in Music code.
        std::function<Status(model::Id)> editVoice = {};
    };

    // `commands` is the app's: the main window's browsers add effects through
    // it, and what they are refused shows in the main window's status line.
    FxWindow(UiCommands& commands, ui::Root& mainRoot, FloatingPanel& panel, Hooks hooks,
             std::filesystem::path favouritesFile);
    ~FxWindow();

    Status open(model::Id track);
    // A take's own chain (take FX): an item's take plays through it before its
    // track's input, a launcher clip's when the clip plays.
    Status openTake(model::Id take);
    std::optional<model::Id> take() const { return take_; }
    // The `ui.fx.chain` action: a track id in `prompt`, else the selected track.
    Status openFor(const views::Selection& selection, const json::Value& prompt);
    // The plugin browser alone, adding to that track's chain, or with no
    // track given to every selected track's (ui.fx.add).
    Status openToAdd(const views::Selection& selection, const json::Value& prompt);
    // The side panel's Browser tab: the plugin browser as a panel's content,
    // node ids under `side.browser`. What is chosen goes on every selected
    // track (`selection` must outlive the window) as one undo step, the browser
    // stays, and its status line says what happened. Built once. `drag`, when
    // given, hears a row dragged out of its list.
    std::unique_ptr<ui::Node> buildSideBrowser(
        const views::Selection& selection,
        std::function<void(const std::string& plugin, const std::string& name, ui::DragPhase,
                           ui::Point)>
            drag = {});
    PluginBrowser& sideBrowser() { return *sideBrowser_; }
    // Adds a plugin to every selected track, as one undo step. Says which
    // tracks it went on.
    Result<std::vector<model::Id>> addToSelection(const views::Selection& selection,
                                                  const std::string& pluginId);
    void close();
    bool isOpen() const { return page_ != nullptr; }

    // Frame pass: refresh after changes made elsewhere (agents, undo).
    void tick();
    // When the Rack devices' knobs next read their Macros' telemetry.
    std::optional<std::chrono::steady_clock::time_point> nextDeadline() const;
    // Tests: the chain's Rack devices (racks that feed the track).
    std::vector<RackDevice*> rackDevices() const { return devices_; }
    // Before dispatching floating input: commands may have replaced the
    // project or an effect's plug-in earlier in the same SDL event batch,
    // before the next frame's regular tick.
    void syncProject() {
        if (app_.projectGeneration() != projectGeneration_) return tick();
        followPlugins();
    }
    void refresh();
    void setStatus(std::string message);

    // MIDI learn's "enable only when": the window shows `fx` (its track's or
    // take's chain), and has the keyboard focus.
    bool shows(model::Id fx) const;
    bool hasFocus() const;

    // State the tests read back.
    model::Id track() const { return track_; }
    model::Id selected() const { return selected_; }
    // The badge a row shows: how the effect runs (in-process / shared bridge /
    // isolated; `effective` is where an fx on inherit runs, marked
    // "(default)", ADR-0081), offline, and failed. Pure, so the composition
    // is testable without an engine that can crash a bridge.
    static std::string badgeText(const model::FxInstance& fx, model::Isolation effective,
                                 bool failed);
    // The pins button's text: "pins 1/2", "3/4 → 1/2", "key 3/4".
    static std::string pinsText(const model::PinMap& pins);
    // The pins menu of an effect in a chain: input pair, output pair, key.
    void openPinsMenu(model::Id fx, const ui::Rect& anchor);
    void connectAll(model::Id fx, model::Id track, int channels, const model::PinMap& pins);
    // A note-output plug-in's place on the track's MIDI bus.
    void openMidiOutputMenu(model::Id fx, const ui::Rect& anchor);
    // Where an effect runs (as the preference says, in the app or on a bridge), oversampled or not,
    // always or not in silence, and beside the one above it or after it.
    void openIsolationMenu(model::Id fx, const ui::Rect& anchor);
    void openChainMidiMenu(const ui::Rect& anchor);  // the track's chain_midi
    FxAttention& attention() { return attention_; }
    void select(model::Id fx);  // alone: any multi-selection ends
    // The selected effect, `delta` places along the track's chain (fx.move;
    // ui.fx.move_up/down, Alt+Up/Down).
    void moveSelected(int delta);
    // Every selected effect, top to bottom (Ctrl/Shift+click select several;
    // their bypass, offline and remove act on all of them).
    std::vector<model::Id> selection() const;
    // A left press on an effect's row (a double click opens its editor).
    void press(model::Id fx, unsigned mods, int clicks = 1);
    void showParamsTab();
    void showChainTab();
    std::vector<model::Id> chain() const;
    std::vector<model::Id> inputChain() const;
    PluginBrowser& browser() {
        return mainBrowser_->isOpen() || !browser_ ? *mainBrowser_ : *browser_;
    }

  private:
    enum class Tab { Chain, Params };
    // --- the page
    std::unique_ptr<ui::Node> buildPage();
    void buildHeader(ui::Node& page);
    void buildTabs(ui::Node& page);
    void showTitle();
    void showTouched();  // the last touched parameter
    void showLatencies();
    void projectReplaced();  // its ids are other things now
    void idsMoved(const NotedIds& ids);
    void followPlugins();  // drops what was made for a plug-in its effect no longer holds
    void followRacks();    // the Rack devices' knobs follow their Macros
    // --- the chain page
    void buildChain(ui::Node& body);
    void buildRacks(ui::Node& body);
    void buildInputChain(ui::Node& body, const model::Track& track);
    void buildChainHeader(ui::Node& body, const model::Track& track);
    void buildRow(ui::Node& body, model::Id fx, std::size_t index, bool input);
    void buildRowKeys(ui::Node& keys, const std::string& prefix, model::Id fx,
                      const model::FxInstance& inst, bool input);
    void buildRowState(ui::Node& state, const std::string& prefix, model::Id fx,
                       const model::FxInstance& inst);
    void buildWet(ui::Node& state, const std::string& prefix, model::Id fx, double wet);
    // What a drawn curve plays now for the effect's wet level or bypass.
    std::optional<double> playedLevel(model::Id fx, std::string_view param) const;
    void followAutomation();
    void dragRow(model::Id fx, ui::DragPhase phase, ui::Point p);
    void showPicked();
    // --- the parameter page
    void buildParams(ui::Node& body);
    void stepEffect(int delta);
    // --- the chain
    bool hasSelected() const { return selected_.n != 0; }
    bool isInput(model::Id fx) const;  // in the input chain
    std::string nameOf(model::Id fx) const;
    bool picked(model::Id fx) const;
    std::vector<model::Id> rowOrder() const;
    // The effects a row's bypass/offline/remove act on: the selection when
    // the row is part of a multi-selection, else the row's alone.
    std::vector<model::Id> targets(model::Id fx) const;
    std::string latencyOf(model::Id fx);
    bool disabledFx(model::Id fx) const;  // its plug-in is one this run has disabled
    // --- edits; a refusal goes to the status line
    bool run(const char* command, json::Value args);
    void change(const char* command, json::Value args);  // and shows it
    void setEach(model::Id fx, const char* field, bool value);
    void moveTo(model::Id fx, std::size_t index);
    void remove(model::Id fx);
    void restart(model::Id fx);
    void openEditor(model::Id fx);
    void openBrowser(bool input = false);
    void addFx(const std::string& pluginId, bool input);
    Status addFxTo(const std::vector<model::Id>& tracks, const std::string& pluginId);
    // --- saved chains and presets
    void choosePresetChain(bool input);
    const char* presetChain() const { return presetInput_ ? "input" : "main"; }
    void toggleSaveChain();
    bool saveChain(const std::string& name);
    void loadChainMenu(bool replace);
    // A plugin's presets (fx.preset.*): the row's "presets" menu, and the name
    // field its "Save preset…" shows.
    void presetMenu(model::Id fx);
    void followPresets();
    void promptSavePreset(model::Id fx);
    bool savePreset(const std::string& name);
    // The header's track switch: the arrows step `delta` strips along the
    // mixer's order (wrapping), the title's menu lists every strip.
    void showTrack(model::Id track);
    void stepTrack(int delta);
    void trackMenu();
    // A menu its button toggles: true, and closed, when it was open.
    bool closed(bool& isOpen);

    UiCommands& main_;
    engine::EngineApp& app_;
    Notices notices_;  // this window's own status line
    UiCommands commands_;
    LiveAutomation liveAutomation_;
    views::AutomatedControls automated_;
    ui::Root& root() const { return panel_.root(); }
    FloatingPanel& panel_;
    std::filesystem::path favouritesFile_;
    Hooks hooks_;
    std::unique_ptr<PluginBrowser> browser_;
    std::unique_ptr<PluginBrowser> mainBrowser_;
    std::unique_ptr<PluginBrowser> sideBrowser_;
    std::unique_ptr<ParamPanel> params_;

    model::Id track_, selected_;
    model::Id anchor_;               // Shift+click extends from here
    std::set<model::Id> picked_;     // a multi-selection (with selected_), else empty
    std::optional<model::Id> take_;  // set: the window shows that take's chain
    Tab tab_ = Tab::Chain;
    std::string gesture_;  // the wet drag's undo step
    std::uint64_t gestureSerial_ = 0;
    struct Latency {
        const model::FxInstance* model = nullptr;
        host::Instance* live = nullptr;
        double rate = 0;
        std::optional<std::uint32_t> samples;
        std::string text;
    };
    std::map<model::Id, Latency> latency_;
    PluginPortsCache ports_{app_};
    FxAttention attention_{app_};
    bool presetInput_ = false;  // Save and Load chain act on the input chain
    bool chainMenuOpen_ = false, trackMenuOpen_ = false, presetMenuOpen_ = false;
    model::Id menuFx_;                                 // the effect an open menu of a row is for
    fx_detail::PresetPicker* presetPicker_ = nullptr;  // while its popup is open
    std::string presetJob_;                            // the search it waits for
    model::Id presetFx_;                               // the effect the preset prompt saves
    std::string presetReplace_;  // a name that exists: saving it again replaces it
    // The page's nodes, while it is open.
    ui::Node* page_ = nullptr;
    ui::Node* body_ = nullptr;
    ui::Button* title_ = nullptr;
    ui::Button* presetChainButton_ = nullptr;
    fx_detail::SavePrompt* chainPrompt_ = nullptr;
    fx_detail::SavePrompt* presetPrompt_ = nullptr;
    ui::Label* status_ = nullptr;
    ui::Label* touched_ = nullptr;
    std::vector<RackDevice*> devices_;      // in body_
    racks::Watchers watchers_;              // their Macro modules
    racks::PluginParamCache pluginParams_;  // the names of plug-in parameters they drive
    std::optional<std::chrono::steady_clock::time_point> nextFollow_;
    std::uint64_t touchedSerial_ = 0;
    model::IdMap<model::FxInstance> followed_;  // the effects from the last refresh
    std::uint64_t shownVersion_ = ~std::uint64_t{0};
    std::uint64_t projectGeneration_ = ~std::uint64_t{0};
    std::shared_ptr<void> follows_ =
        commands_.heldIds().add([this](const NotedIds& ids) { idsMoved(ids); });
};

}  // namespace supple::gui
