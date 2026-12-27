// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// The app: the engine, the main window with its panels, the floating windows
// and dialogs, and what joins them (docs/specs/gui.md). Everything is built
// once, in the order of the members, and goes in the reverse order. Tests
// build it as main() does, so its parts are public.
//
//   application.cpp          construction, and what joins the parts
//   application_actions.cpp  the actions that need more than one part
//   application_state.cpp    the project's UI file and screensets
#pragma once

#include <array>
#include <atomic>
#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "arrange/audio_edit.h"
#include "arrange/clip_clipboard.h"
#include "help/help_actions.h"
#include "midi/midi_editor.h"
#include "mixer/meter_feed.h"
#include "mixer/mixer.h"
#include "mixer/routing_matrix.h"
#include "music/music_editor.h"
#include "panels/browser_drag.h"
#include "panels/floating_panel.h"
#include "panels/history_panel.h"
#include "panels/inspector.h"
#include "panels/side_browser.h"
#include "panels/side_panel.h"
#include "plugins/fx_window.h"
#include "plugins/plugin_browser.h"
#include "plugins/plugin_windows.h"
#include "rack/rack_window.h"
#include "render/render_dialog.h"
#include "settings/appearance.h"
#include "settings/audio_device.h"
#include "settings/mouse_dialog.h"
#include "settings/preferences.h"
#include "settings/preferences_dialog.h"
#include "shell/app_actions.h"
#include "shell/bench.h"
#include "shell/chrome.h"
#include "shell/file_actions.h"
#include "shell/frame_loop.h"
#include "shell/native_dialogs.h"
#include "shell/options.h"
#include "shell/safe_load.h"
#include "shell/screensets.h"
#include "shell/shell.h"
#include "shell/ui_commands.h"
#include "shell/ui_persistence.h"
#include "supple/cmd/bus.h"
#include "supple/engine/app.h"
#include "supple/gui/window.h"
#include "supple/peaks/peaks.h"
#include "supple/rpc/model_loop.h"
#include "supple/rpc/protocol.h"
#include "supple/ui/root.h"
#include "supple/views/selection.h"
#include "transport/sync_dialog.h"
#include "transport/timecode_dialog.h"

namespace supple::gui {

class Application {
  public:
    // The main window, hidden offscreen, with the app's fonts.
    struct MainWindow {
        std::unique_ptr<Platform> platform;
        std::unique_ptr<Window> window;
        Fonts fonts;
        std::filesystem::path fontFolder;
        static Result<MainWindow> open(const Options& options);
    };
    // What the engine starts with: the user's folders, or all under --workdir.
    static engine::AppOptions engineOptions(const Options& options);

    // Opens the window, the engine, the project and the socket. An error
    // means that nothing can run; a project that an interactive run cannot
    // open is said in the window (run()).
    static Result<std::unique_ptr<Application>> create(Options options);
    Application(Options options, MainWindow window, std::unique_ptr<engine::EngineApp> engine);
    ~Application();
    Application(const Application&) = delete;
    Application& operator=(const Application&) = delete;

    // Until the app quits or its counted frames are drawn: the exit status.
    int run();
    // Says once that the project given at the start did not open, or what opening
    // it changed: its first window is there only after it (run()).
    void sayOpened();

    void setDesign(ui::Design design);  // shown at once, and kept

    views::ArrangeView& arrange() { return *shell.arrange(); }
    views::ItemGestures& gestures() { return arrange().gestures(); }
    // A settings file to save to: none in a run that saves no settings.
    std::filesystem::path saved(std::filesystem::path file) const {
        return options.saveSettings ? std::move(file) : std::filesystem::path();
    }

    // --- the engine and the bus ---
    Options options;
    MainWindow mainWindow;
    std::unique_ptr<engine::EngineApp> app;
    // Leaving an unsaved project discards it: its recordings go with it.
    struct ClearScratch {
        engine::EngineApp& app;
        ~ClearScratch() { app.clearScratch(); }
    } clearScratch{*app};
    views::Selection selection;
    ClipClipboard clipboard;  // the launcher's
    cmd::Registry registry;
    cmd::Dispatcher dispatcher{registry, *app};
    rpc::ModelLoop modelLoop;  // runs inside the frame loop
    std::unique_ptr<rpc::Server> server;
    peaks::PeakService peaks;
    // The engine asks `peaks` to let go of a scratch folder's files while it is there.
    struct Alive {
        std::shared_ptr<std::atomic<bool>> flag = std::make_shared<std::atomic<bool>>(true);
        ~Alive() { flag->store(false); }
    } peaksAlive;
    MeterFeed meters;  // one for the track panel and the mixer
    // What a window tells the person using it goes to the status line; refusals
    // to stderr as well, which nobody sees from Finder or a desktop entry.
    Notices notices = statusLineNotices();
    UiCommands commands{*app, dispatcher, notices};

    // --- the main window and the floating ones ---
    Shell shell;
    const std::filesystem::path appearanceFile;
    Appearance look;  // as saved: --theme changes the running theme alone
    PreferencesStore preferences;
    ui::Root root;
    FloatingPanel fxPanel, routingPanel, rackPanel, musicPanel;
    std::array<FloatingPanel*, 4> panels() {
        return {&fxPanel, &routingPanel, &rackPanel, &musicPanel};
    }
    AppActions actions;
    RackWindow racks{rackPanel, actions};
    MusicEditor music{musicPanel, actions, selection};
    Chrome chrome;
    PluginWindows editors;
    MidiEditor midi{root, actions};
    RoutingMatrix routing{routingPanel, actions};
    Mixer mixer{root, actions, meters};
    HistoryPanel history{root, commands};
    SidePanel side{root};
    Inspector inspector{root, actions};
    const NativeDialogs::Post later = [this](auto work) { modelLoop.post(std::move(work)); };
    NativeDialogs dialogs{mainWindow.window->sdl(), later, notices};
    FileActions files{root, actions, dialogs, later};
    HelpActions help;
    const std::filesystem::path favouritesFile;
    FxWindow fx;
    BrowserDrag browserDrag{root};
    SideBrowser browser{root, commands, selection, fx, browserDrag};
    RenderDialog render{root, commands, dialogs, preferences};
    AudioEdit audioEdit{commands};
    Workspace& workspace;  // buildWindow: from here on the panels are in the root's tree

    // --- settings and their dialogs ---
    const std::filesystem::path mouseFile;
    MouseDialog mouseDialog{root, gestures().mouse, notices, saved(mouseFile)};
    PreferencesDialog preferencesDialog{root, preferences, mouseDialog, notices};
    SafeLoad safeLoad;
    AudioDeviceDialog audioDevice;
    TimecodeDialog timecode{root, commands};
    SyncDialog sync;

    // --- the loop and what it keeps ---
    UiPersistence state{[this] { modelLoop.post([] {}); }};
    Screensets screensets;
    FrameLoop loop{*mainWindow.platform,
                   *mainWindow.window,
                   root,
                   modelLoop,
                   *app,
                   dispatcher,
                   editors,
                   state};
    BenchRun bench{options, loop, arrange()};

  private:
    // application.cpp
    Notices statusLineNotices();
    Status serve();
    void publish();
    Workspace& buildWindow();
    void joinWindows();
    void joinArrange();
    void joinMusic();
    void joinMixer();
    void joinSettings();
    void joinLearn();
    void joinLoop();
    bool windowEvent(const SDL_Event& event);
    void saveLook();
    void startAudio();
    bool runStartActions();
    Status writeSnapshot(const std::filesystem::path& file);
    // application_actions.cpp
    void addActions();
    void addWindowActions();
    void addTrackActions();
    void addItemActions();
    void addNavigationActions();
    void addScreensetActions();
    Status newMidiItem();
    void exportItem(model::Id item);
    Status pasteClips();
    Status jumpToMark(bool forward);
    double playheadBeat();
    // application_state.cpp
    void addStateSections();
    json::Value savePanels();
    void loadPanels(const json::Value& saved);
    json::Value saveWindows();
    void loadWindows(const json::Value& saved);

    // A project given on the command line that did not open: said once the
    // window is there (a file manager's double-click shows no stderr).
    std::optional<Error> notOpened_;
    std::vector<schema::Warning> openWarnings_;   // of one that did
    std::vector<std::filesystem::path> dropped_;  // the files of a drop in progress
    ui::Point dropAt_{};
    std::shared_ptr<void> editorsFollow_;  // the plug-ins' windows, with their effects
    bool quit_ = false;
};

}  // namespace supple::gui
