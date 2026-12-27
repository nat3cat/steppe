// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "shell/application.h"

#include <algorithm>
#include <cstdio>
#include <ctime>
#include <utility>

#include "arrange/take_follow.h"
#include "help/help_support.h"
#include "panels/actions_list.h"
#include "plugins/learn_dialog.h"
#include "rack/mod_source.h"
#include "shell/edit_runner.h"
#include "shell/generate.h"
#include "supple/base/paths.h"
#include "supple/diagnostics/reports.h"
#include "supple/engine/music.h"
#include "supple/gui/png.h"
#include "supple/gui/process.h"
#include "supple/host/app_paths.h"
#include "supple/host/bridge.h"
#include "supple/json/parse.h"
#include "supple/product.h"
#include "supple/views/follow_words.h"
#include "supple/views/launcher.h"
#include "supple/views/modulation_words.h"
#include "transport/transport_bar.h"

namespace supple::gui {
namespace {

namespace fs = std::filesystem;

// The user's data folder: <XDG_DATA_HOME or ~/.local/share>/<slug>.
fs::path dataFolder() {
    if (const auto root = paths::data(); !root.empty()) return root / std::string(product::kSlug);
    return fs::temp_directory_path() / std::string(product::kSlug);
}

// An unsaved project's own folder, one per run (crashed runs' folders stay,
// with their recordings): <data>/<slug>/unsaved/<start time>-<pid>.
fs::path scratchFolder(const fs::path& base) {
    char stamp[32] = {};
    const std::tm local = localTime(std::time(nullptr));
    std::strftime(stamp, sizeof stamp, "%Y%m%d-%H%M%S", &local);
    return base / "unsaved" / (std::string(stamp) + "-" + std::to_string(processId()));
}

fs::path socketFor(const Options& options) {
    return options.socket.empty() ? rpc::socketPath(options.instance) : options.socket;
}

cmd::Registry guiCommands(const views::Selection& selection) {
    auto registry = engine::engineCommands();
    registerGuiCommands(registry, selection);
    return registry;
}

std::vector<StripReading> heard(engine::EngineApp& app) {
    std::vector<StripReading> out;
    for (const engine::MeterReading& m : app.meters()) {
        StripReading& r = out.emplace_back();
        r.track = m.track.str();
        for (int ch = 0; ch < 2; ++ch) {
            r.peak[ch] = m.peak[ch];
            r.rms[ch] = m.rms[ch];
        }
    }
    return out;
}

// MIDI learn's "enable only when selected": the effect's track is selected
// (its chain or input chain), or, for take FX, the take's item or its track.
bool fxSelected(const model::Session& s, const views::Selection& selection, model::Id fx) {
    auto holds = [&](const std::vector<model::Id>& chain) {
        return std::ranges::find(chain, fx) != chain.end();
    };
    auto owner = model::trackOfFx(s, fx);
    for (const auto& t : s.tracks)
        if (!owner && holds(t.value->inputChain)) owner = t.id;
    if (owner) return selection.hasTrack(*owner);
    for (const auto& item : s.items)
        for (const model::Id& id : item.value->takes)
            if (const model::Take* take = s.takes.find(id); take && holds(take->chain))
                return selection.hasTrack(item.value->track) ||
                       std::ranges::find(selection.items(), item.id) != selection.items().end();
    return false;
}

json::Value fxArgument(model::Id fx) { return json::Value::object({{"fx", fx.str()}}); }

}  // namespace

Result<Application::MainWindow> Application::MainWindow::open(const Options& options) {
    MainWindow out;
    auto platform =
        Platform::start(options.offscreen ? Platform::Driver::Offscreen : Platform::Driver::Native);
    if (!platform) return std::move(platform).error();
    out.platform = std::move(*platform);
    auto window = Window::open(*out.platform, {std::string(product::kName), options.width,
                                               options.height, options.offscreen});
    if (!window) return std::move(window).error();
    out.window = std::move(*window);
    out.fontFolder = host::fontsDir().value_or(fs::path());
    auto fonts = loadFonts(out.window->vg(), out.fontFolder);
    if (!fonts) return std::move(fonts).error();
    out.fonts = *fonts;
    return out;
}

engine::AppOptions Application::engineOptions(const Options& o) {
    engine::AppOptions out;
    if (!o.offscreen) out.midiPortsFile = engine::defaultMidiPortsFile(product::kSlug);
    if (o.dummyMidi) {
        out.dummyMidiInputs = {"Keyboard", "Pads"};
        out.dummyMidiOutputs = {"Hardware synth", "Drum machine"};
    }
    out.identity.name = std::string(product::kName);
    out.identity.vendor = std::string(product::kVendor);
    out.identity.version = std::string(product::kVersion);
    // --plugin-path replaces the search path, including the bundled plugins.
    out.pluginPath = o.pluginPath;
    if (out.pluginPath.empty()) host::appendAppPluginPaths(out.pluginPath);
    if (!o.workdir.empty()) {  // tests: nothing lands in the user's folders
        out.workdir = o.workdir;
        out.scratchDir = scratchFolder(o.workdir);
        return out;
    }
    // Without a project, the user's data folder, never the launch directory:
    // Finder starts apps in the read-only "/", and a launcher's choice (the
    // home or installation folder) would collect a stray renders/ folder.
    const fs::path data = dataFolder();
    out.workdir = o.project.empty() ? data : o.project.parent_path();
    out.scratchDir = scratchFolder(data);
    out.rendersDir = mediaHome();  // or the folder chosen in the render dialog
    engine::useUserLibrary(out);
    out.diagnosticsDir = diagnostics::defaultDirectory();  // earlier runs' crash reports
    return out;
}

Result<std::unique_ptr<Application>> Application::create(Options options) {
    auto window = MainWindow::open(options);
    if (!window) return std::move(window).error();
    // Before the engine or a project can start a plug-in scan, which the
    // bridge runs too.
    if (!host::locateBridgeExecutable(std::string(product::kSlug) + "-bridge"))
        std::fprintf(stderr, "no plugin bridge found: isolated fx will not start\n");
    auto engine = engine::EngineApp::create(engineOptions(options));
    if (!engine) return std::move(engine).error();

    std::optional<Error> notOpened;
    std::vector<schema::Warning> warnings;
    if (!options.project.empty()) {
        std::error_code ec;
        const bool there = fs::exists(options.project, ec);
        if (!there)
            notOpened = Error("project.open", "there is no such file");
        else if (auto opened = (*engine)->open(options.project, &warnings); !opened)
            notOpened = opened.error();
        if (notOpened && there && !options.interactive()) {
            notOpened->message = options.project.string() + ": " + notOpened->message;
            return std::move(*notOpened);
        }
        if (notOpened)
            std::fprintf(stderr, "%s: %s\n", options.project.string().c_str(),
                         notOpened->toString().c_str());
    }
    auto out =
        std::make_unique<Application>(std::move(options), std::move(*window), std::move(*engine));
    out->notOpened_ = std::move(notOpened);
    out->openWarnings_ = std::move(warnings);
    if (out->options.generate > 0) {
        SUPPLE_TRY(generateSession(out->dispatcher, out->app->mediaDir(), out->options.generate));
        out->files.unsaved.markNew();  // nobody's work: leaving it asks nothing
    }
    if (out->options.serve) SUPPLE_TRY(out->serve());
    return out;
}

Application::Application(Options given, MainWindow window,
                         std::unique_ptr<engine::EngineApp> engine)
    : options(std::move(given)),
      mainWindow(std::move(window)),
      app(std::move(engine)),
      registry(guiCommands(selection)),
      peaks(peaks::defaultCacheDir(product::kSlug),
            [this](std::function<void()> f) { modelLoop.post(std::move(f)); }),
      meters([this] { return heard(*app); }),
      shell(commands, selection,
            options.serve ? "agents: " + socketFor(options).string() : std::string("offscreen"),
            peaks, meters),
      appearanceFile(Appearance::defaultFile(product::kSlug)),
      look(notices.settings(Appearance::load(appearanceFile))),
      // Offscreen runs neither read nor save the user's preferences.
      preferences(
          *app,
          notices.settings(Preferences::load(saved(Preferences::defaultFile(product::kSlug)))),
          saved(Preferences::defaultFile(product::kSlug))),
      root(*mainWindow.window, mainWindow.fonts,
           ui::Theme::builtIn(options.design.value_or(look.design))),
      fxPanel(*mainWindow.platform, *mainWindow.window, root, mainWindow.fontFolder, "FX", 840, 560,
              800, 360),
      routingPanel(*mainWindow.platform, *mainWindow.window, root, mainWindow.fontFolder, "Routing",
                   860, 560, 800, 360),
      rackPanel(*mainWindow.platform, *mainWindow.window, root, mainWindow.fontFolder, "Racks",
                1180, 720, 640, 400),
      musicPanel(*mainWindow.platform, *mainWindow.window, root, mainWindow.fontFolder,
                 "Music code", 1040, 680, 820, 480),
      actions(registry, commands, selection, actions::Keymap::defaultFile(product::kSlug),
              ControlMap::defaultFile(product::kSlug)),
      chrome(root, actions,
             notices.settings(ChromeLayout::load(ChromeLayout::defaultFile(product::kSlug))),
             saved(ChromeLayout::defaultFile(product::kSlug))),
      editors(*mainWindow.platform, *app, [this] { mainWindow.platform->wake(); }),
      help(root, actions, dialogs, later, help::ownExecutable(), app->diagnosticsDir()),
      favouritesFile(Favourites::defaultFile(product::kSlug)),
      fx(commands, root, fxPanel,
         FxWindow::Hooks{
             [this](model::Id id) { return editors.toggle(id); },
             [this](LearnRequest request) {
                 openLearnDialog(fxPanel.root(), actions, *app, std::move(request));
             },
             [this](model::Id rack) { racks.open(rack); },
             [this](model::Id id) { actions.run("ui.fx.enable", fxArgument(id)); },
             [this](const std::string& incident) {
                 SDL_RaiseWindow(mainWindow.window->sdl());  // the viewer is a popup of it
                 help.crashReports().open(incident);
             },
             [this](const model::EnvTarget& target) {
                 return modRouteItems(actions, app->head(), app->modules().get(), target);
             },
             [this](model::Id id) { return music.fromInstrument(id); }},
         favouritesFile),
      workspace(buildWindow()),
      mouseFile(views::MouseMap::defaultFile(product::kSlug)),
      safeLoad(root, commands, app->diagnosticsDir()),
      audioDevice(root, commands, preferences.values().audio,
                  [this](const AudioDeviceSettings& audio) {
                      return preferences.change([&](Preferences& p) { p.audio = audio; });
                  }),
      sync(root, commands,
           [this](const engine::SyncSettings& s) {
               return preferences.change([&](Preferences& p) { p.sync = s; });
           }),
      screensets(
          [this] {
              auto v = json::Value::object({{"panels", savePanels()}});
              // The scene menu's checks are a project choice, not layout: a
              // screenset neither stores nor restores them.
              v["arrange"] = arrange().saveScreenLayout();
              return v;
          },
          [this](const json::Value& v) {
              if (const json::Value* p = v.find("panels")) loadPanels(*p);
              if (const json::Value* a = v.find("arrange")) {
                  // A layout's row heights replace the current ones entirely.
                  arrange().trackLayout().clearTrackHeights();
                  arrange().loadScreenLayout(*a);
              }
              root.damageAll();
          }) {
    (void)notices.settings(Favourites::load(favouritesFile));  // each browser reads them again
    app->attachCommands(dispatcher);
    app->addScratchReader([this, alive = peaksAlive.flag](const fs::path& folder, const fs::path&) {
        return alive->load() ? peaks.holdUnder(folder) : std::function<void()>{};
    });
    peaks.onReady = [this](const std::string&) {
        arrange().lanes().invalidate();
        midi.peaksReady();
    };
    joinWindows();
    joinArrange();
    joinMusic();
    joinMixer();
    joinSettings();
    joinLearn();
    joinLoop();
    addStateSections();
}

Application::~Application() {
    app->onControl = nullptr;
    app->learnGate = nullptr;
}

Notices Application::statusLineNotices() {
    Notices out;
    out.onSay = out.onError = [this](const std::string& text) { shell.setStatus(text); };
    out.onLog = [](const std::string& text) { std::fprintf(stderr, "%s\n", text.c_str()); };
    return out;
}

// --- the socket ----------------------------------------------------------------

Status Application::serve() {
    server = std::make_unique<rpc::Server>(registry, dispatcher, [this](auto task) {
        modelLoop.post([this, task = std::move(task)] {
            task();
            publish();
        });
    });
    return server->start(socketFor(options));
}

// The engine's events since the last batch, to the window and to agents.
void Application::publish() {
    const auto events = app->takeEvents();
    shell.engineEvents(events);
    for (const auto& [topic, payload] : events) {
        if (topic == "audition.error") browser.auditionFailed(payload);
        if (topic == "media.located") browser.mediaLocated();
        if (server) server->publish(topic, payload);
    }
}

// --- the window ----------------------------------------------------------------

Workspace& Application::buildWindow() {
    addActions();  // before anything that shows a key for one
    side.addTab("inspector", "Inspector", ui::Icon::Inspector, inspector.build(),
                [this](bool on) { inspector.setVisible(on); });
    side.addTab("browser", "Browser", ui::Icon::Browser, browser.build(),
                [this](bool on) { browser.setVisible(on); });
    side.addTab("history", "History", ui::Icon::History, history.build(),
                [this](bool on) { history.setVisible(on); });
    auto body = shell.build(root, actions, {midi.build(), mixer.build(), side.build()});
    Workspace& out = *body;
    out.setTransportAtBottom(look.transportAtBottom);
    chrome.setMenuSource("Item", [this] { return gestures().itemBarMenu(); });
    auto frame = std::make_unique<ui::Node>("window");
    frame->layout.dir = ui::Layout::Dir::Column;
    frame->add(chrome.build());
    frame->add(std::move(body));
    root.setContent(std::move(frame));
    shell.installOverlay(root);  // the playhead paints over the whole window
    return out;
}

void Application::joinWindows() {
    auto unhandledKey = [this](const ui::KeyEvent& e, ui::Root& source) {
        const bool typing = source.focused() && source.focused()->role() == ui::Role::TextField;
        return actions.key(e.key, e.mods, typing, keySections(source));
    };
    root.onUnhandledKey = [this, unhandledKey](const ui::KeyEvent& e) {
        return unhandledKey(e, root);
    };
    for (FloatingPanel* panel : panels()) panel->onUnhandledKey = unhandledKey;
    actions.onPrompt = [this](const actions::Action& action) {
        openActionPrompt(root, actions, action);
    };
    // The transport bar reads the engine readout; the top bar shows it.
    shell.onEngineReadout = [this](const EngineReadout& readout) {
        chrome.setEngineReadout(readout.format, readout.problems);
    };
    shell.onClickLevel = [this](double db) {
        if (auto kept = preferences.change([&](Preferences& p) { p.clickVolumeDb = db; }); !kept)
            notices.error(kept.error(), "Metronome");
    };
    shell.onRouting = [this](const model::Id&, const ui::Rect& anchor) { routing.open(anchor); };
    // The restart notice's "Show report".
    shell.showCrashReport = [this](const std::string& incident) {
        help.crashReports().open(incident);
    };
    editorsFollow_ =
        commands.heldIds().add([this](const NotedIds& ids) { editors.followIds(ids); });
    editors.setModelWake(modelLoop.waitable());
    editors.setOwner(mainWindow.window.get());
    editors.onError = [this](const Error& error) { notices.error(error); };
    // Never a key of the arrangement's: Delete over a plug-in would take the items selected
    // behind it.
    editors.onKey = [this](const ui::KeyEvent& e) {
        actions.key(e.key, e.mods, false, {"global"});
    };
    racks.openEditor = [this](model::Id id) { return editors.toggle(id); };
    racks.enableFx = [this](model::Id id) { actions.run("ui.fx.enable", fxArgument(id)); };
    racks.spaceTap = [this] { actions.run("transport.toggle"); };
    racks.favouritesFile = favouritesFile;

    // A plug-in dragged out of the browser lands on the strip or the track row
    // under the pointer; a file lands as one dropped from outside the app does,
    // and its Add is File > Import's own path.
    browserDrag.addTracks([this](ui::Point p) { return mixer.trackTargetAt(p); });
    browserDrag.addTracks([this](ui::Point p) { return shell.trackTargetAt(p); });
    browser.files.add = [this](const fs::path& file, auto ended) {
        files.import({file}, std::move(ended));
    };
    browser.files.find = [this](model::Id source) { files.locate.chooseFile(source); };
    browser.files.where = [this](ui::Point p) { return shell.fileTargetAt(p); };
    browser.files.drop = [this](const fs::path& file, ui::Point at, auto ended) {
        gestures().drop({file}, at, std::move(ended));
    };
    const auto refuse = [this](const AudioEdit::Ended& ended) {  // the question was closed
        const Error cancelled("import.cancelled", "Import cancelled");
        ended ? ended(cancelled) : notices.say(cancelled.message);
    };
    // What it was for isn't here any more.
    const auto homeless = [this](const AudioEdit::Ended& ended) {
        const Error error("import.target", views::Selection::kNotHere);
        ended ? ended(error) : notices.say(error.message);
    };
    const auto import = [this, refuse, homeless](const auto& paths, std::optional<model::Id> track,
                                                 double beat, auto ended) {
        askImport(root, commands, paths, beat == 0 ? ImportPlace::Start : ImportPlace::Later,
                  [this, refuse, homeless, paths, track, beat, ended,
                   now = noteIds(*app)](std::optional<ImportChoice> choice) {
                      if (!choice) return refuse(ended);
                      const auto onto = track ? now(*track) : std::nullopt;
                      if (track && !onto) return homeless(ended);
                      audioEdit.import(paths, onto, beat, ended, *choice);
                  });
    };
    gestures().onImportClips = [this, refuse, homeless](const auto& paths, model::Id track,
                                                        model::Id scene, auto ended) {
        askImport(root, commands, paths, ImportPlace::Launcher,
                  [this, refuse, homeless, paths, track, scene, ended,
                   now = noteIds(*app)](std::optional<ImportChoice> choice) {
                      if (!choice) return refuse(ended);
                      const auto onto = now(track), into = now(scene);
                      if (!onto || !into) return homeless(ended);
                      audioEdit.importClips(paths, *onto, *into, ended, *choice);
                  });
    };
    files.startImport = import;
    gestures().onImport = import;
    render.onImport = import;

    // The unsaved-work question finalizes and counts the launcher's take.
    files.unsaved.setCapture(&shell.capture());
    files.unsaved.setMusicDraft([this] { return music.draftKey(); });
    files.setSafeLoad(&safeLoad);
}

// The arrange view's gestures, launcher and ruler: their edits on the bus,
// their refusals in the status line, and the windows they open.
void Application::joinArrange() {
    auto refused = [this](const Status& status, const char* what) {
        if (!status) notices.error(status.error(), what);
    };
    views::ItemGestures& g = gestures();
    g.mouse = notices.settings(views::MouseMap::load(mouseFile));
    g.run = [this](const std::string& label, const std::vector<views::EditStep>& steps) {
        return runEditSteps(commands, label, steps);
    };
    g.pinVersion = [this](std::uint64_t version) { return app->versions().pin(version); };
    g.automationFollows = preferences.values().automationFollowsItems;
    inspector.placeItem = [&g](model::Id item, double beat) { return g.placeItem(item, beat); };
    g.keysFor = [this](std::string_view action) { return actions.keysFor(action); };
    g.onSeek = [this](double seconds) {
        (void)commands.tryRun("transport.seek", json::Value::object({{"seconds", seconds}}));
    };
    shell.note.underway = [this]() -> StatusNote::Work {
        if (std::string saving = files.progress(); !saving.empty())
            return {std::move(saving), "ui.file.save_cancel"};
        if (std::string collecting = files.collect.underway(); !collecting.empty())
            return {std::move(collecting), "ui.file.collect_cancel"};
        if (std::string looking = files.locate.underway(); !looking.empty())
            return {std::move(looking), "ui.file.find_cancel"};
        if (std::string editing = audioEdit.underway(); !editing.empty())
            return {std::move(editing), "ui.item.cancel"};
        return {};
    };
    g.onAudioEdit = [this](const auto& items, const auto& operation, double grid) {
        audioEdit.run(items, operation, grid);
    };
    g.onConsolidate = [this](const auto& items) { audioEdit.consolidate(items); };
    g.onMixToTrack = [this](const auto& items) { audioEdit.mixToTrack(items); };
    g.onRenderFx = [this](const auto& items, auto take, const auto& mode, bool deleteFx) {
        audioEdit.renderFx(items, take, mode, deleteFx);
    };
    g.onExport = [this](model::Id item) { exportItem(item); };
    g.onOpenMidi = [this, refused](model::Id item) { refused(midi.open(item.str()), "MIDI"); };
    g.onToggleMidiEditor = [this] { actions.invoke("ui.midi.toggle"); };
    g.onTakeFx = [this, refused](model::Id take) { refused(fx.openTake(take), "Take FX"); };
    // A MIDI take's Follow and Bake, as the inspector sends them.
    g.followRefusal = [this](model::Id item) { return followRefusal(app->head(), item); };
    g.onFollow = [this](model::Id item, model::ClipFollow follow) {
        auto args = takeFollowArgs(app->head(), item, follow);
        if (!args) return notices.error(args.error(), "Follow");
        commands.run("take.set", std::move(*args), "Follow");
    };
    g.onBake = [this](const std::vector<model::Id>& items) {
        auto baked = bakeItems(commands, items);
        if (!baked) return notices.error(baked.error(), "Bake");
        notices.say(*baked);
    };

    // The clip launcher.
    views::LauncherCallbacks launcher;
    launcher.run = [this](const std::string& command, json::Value args) {
        return commands.tryRun(command, std::move(args));
    };
    launcher.onError = [this](const Error& e) { notices.error(e, "Clip launcher"); };
    launcher.onNotice = [this](const std::string& notice) { notices.say(notice); };
    launcher.open = [this, refused](model::Id id) {
        // A MIDI clip's roll, or an audio clip's waveform and lanes.
        if (const model::Clip* clip = app->head().clips.find(id))
            refused(midi.open(id.str()), clip->kind == model::ClipKind::Midi ? "MIDI" : "Audio");
    };
    launcher.remove = [this, refused](const std::vector<model::Id>& clips) {
        refused(removeClips(commands, clips), "Clip launcher");
    };
    launcher.capture = [this, refused](bool on) { refused(shell.capture().set(on), "Capture"); };
    launcher.takeFx = [this, refused](model::Id take) { refused(fx.openTake(take), "Take FX"); };
    arrange().setLauncherCallbacks(std::move(launcher));
    // A capture's commit at stop, or the next one's arming, refused; and what
    // a commit copied under another key.
    shell.capture().onError = [this](const Error& e) { notices.error(e, "Capture"); };
    shell.capture().onNotice = [this](const std::string& notice) { notices.say(notice); };

    views::RulerCallbacks ruler;
    ruler.run = [this](const std::string& command, json::Value args) {
        // A key or chord edit says what it moved of the items that follow the song.
        const bool context = command == "key.set" || command == "key.remove" ||
                             command == "chord.set" || command == "chord.remove";
        const auto before = context ? std::optional(app->head()) : std::nullopt;
        auto r = commands.tryRun(command, std::move(args));
        if (r && before)
            if (const auto notice = views::contextFollowNotice(*before, app->head(), command))
                notices.say(*notice);
        return r;
    };
    ruler.onError = [this](const Error& e) { notices.error(e, "Ruler"); };
    arrange().setRulerCallbacks(std::move(ruler));

    midi.setMouseMap(&g.mouse);  // its wheel bindings
    midi.setPeaks(&peaks);
    midi.audioEdits = [&g](model::Id clip) { return g.clipAudioEdits({clip}); };
    // The clip-time lanes' bands and live values are the timeline's.
    midi.setModulation(&arrange().trackLayout().unipolarSource,
                       &arrange().trackLayout().liveOffsets);
}

void Application::joinMusic() {
    music.playhead = [this] { return std::max(0.0, playheadBeat()); };
    // The loop range when it is on, else the bar at the playhead.
    music.range = [this] {
        const views::ArrangeView& view = arrange();
        const auto& map = *app->head().timeMap;
        if (view.loopEnabled() && view.loopEnd() > view.loopStart()) {
            const double from = std::max(0.0, map.beatAt(view.loopStart()));
            return std::pair{from, map.beatAt(view.loopEnd()) - from};
        }
        const double from = std::max(0.0, playheadBeat());
        const int bar = map.barBeat(from).bar;
        return std::pair{from, map.beatOfBar(bar + 1) - map.beatOfBar(bar)};
    };
    music.openEditor = [this](model::Id id) { return editors.open(id); };
    // A voice installed in a rack, and a rack's generated voice opened as code.
    music.showModule = [this](model::Id id) { return racks.showModule(id); };
    racks.editVoice = [this](model::Id id) { return music.fromInstrument(id); };
    music.chooseInstrument = [this](std::string name, std::function<void(std::string)> done) {
        files.chooseInstrument(std::move(name), std::move(done));
    };

    auto refused = [this](const Status& status) {
        if (!status) notices.error(status.error(), "Music code");
    };
    auto barAt = [this](double beat) {  // its length in beats
        const auto& map = *app->head().timeMap;
        const int bar = map.barBeat(beat).bar;
        return map.beatOfBar(bar + 1) - map.beatOfBar(bar);
    };
    views::ItemGestures& g = gestures();
    g.onOpenMusic = [this, refused](model::Id item) { refused(music.open(item.str())); };
    g.onSampleMusic = [this, refused](model::Id item) { refused(music.fromAudio(item)); };
    g.onAnswerMusic = [this, refused](model::Id item) { refused(music.fromPart(item)); };
    g.onDrawMusic = [this, refused, barAt](model::Id target, double beat) {
        refused(music.draw(target, beat, barAt(beat)));
    };
    g.onNewMusic = [this, refused, barAt](std::optional<model::Id> track, double beat) {
        if (!track) return actions.invoke("ui.music.new");
        refused(music.create(track, beat, barAt(beat)));
    };
    g.onUpdateMusic = [this](model::Id item) {
        actions.run("ui.music.update", json::Value::object({{"item", item.str()}}));
    };
    g.recordingReaders = [this](model::Id item) {
        return engine::music_code::recordingReaders(app->head(), item);
    };
}

void Application::joinMixer() {
    mixer.onAddStrip = [this](const std::string& type) { shell.addStrip(type); };
    mixer.trackNumber = [this](model::Id id) -> std::size_t {
        const auto& layout = arrange().trackLayout();
        const auto row = layout.indexOf(id);
        return row ? layout.rows()[*row].number : 0;
    };
    mixer.inputText = [this](const model::Id& track) { return shell.menus().inputLabel(track); };
    mixer.outputText = [this](const model::Id& track) { return shell.menus().outputLabel(track); };
    mixer.pickInput = [this](const model::Id& track, const ui::Rect& anchor) {
        shell.menus().openInputs(track, anchor);
    };
    mixer.pickOutput = [this](const model::Id& track, const ui::Rect& anchor) {
        shell.menus().openOutputs(track, anchor);
    };
    mixer.envelopes = [this](const model::Id& id, const ui::Rect& anchor) {
        shell.menus().openEnvelopes(id, anchor);
    };
    mixer.openRack = [this](const model::Id& rack) { racks.open(rack); };
}

// The dialogs whose choices are preferences or project files.
void Application::joinSettings() {
    preferencesDialog.onTransportPosition = [this](bool bottom) {
        look.transportAtBottom = bottom;
        saveLook();
    };
    // An engine stop would cut a capture short, the toggle's own or another caller's.
    audioDevice.captureHeld = [this] { return shell.capture().lit(); };
    preferencesDialog.onAudioDevice = [this] { audioDevice.open(); };
    preferencesDialog.audioSummary = [this] { return audioDevice.summary(); };
    safeLoad.remembered = [this] { return preferences.values().rememberedLoads; };
    safeLoad.setRemembered = [this](std::vector<RememberedLoad> loads) {
        return preferences.change([&](Preferences& p) { p.rememberedLoads = std::move(loads); });
    };
    safeLoad.onStatus = [this](const std::string& message) { notices.say(message); };
    // External sync (ADR-0070): the saved wiring reaches the engine; the
    // dialog saves every change, an agent's sync.set included.
    if (auto applied = app->sync().set(preferences.values().sync); !applied)
        notices.error(applied.error(), "Sync");
    sync.onTimecode = [this] { timecode.open(); };

    render.onChooseFolder = [this] {
        files.chooseFolder(app->rendersDir(), [this](const fs::path& dir) {
            if (auto set = preferences.change([&](Preferences& p) { p.renderDirectory = dir; });
                !set)
                notices.error(set.error(), "Render folder");
            render.showFolder();
        });
    };
    render.onChooseCover = [this] {
        if (app->projectPath().empty())
            return notices.error("Cover: save the project first; the cover lives in its folder");
        files.chooseImage(app->projectDir(), [this](const fs::path& image) {
            const fs::path relative = image.lexically_relative(app->projectDir());
            if (relative.empty() || *relative.begin() == "..")
                return notices.error("Cover: choose an image inside the project folder");
            render.setCover(relative.generic_string());
        });
    };
}

// MIDI learn (ADR-0027): the devices' messages reach the actions bound to
// them, or a learn dialog that listens; "enable only when" asks the selection
// and the windows.
void Application::joinLearn() {
    app->onControl = [this](const std::vector<engine::EngineApp::ControlEvent>& events) {
        loop.beforeInput();
        actions.controls().hear(events);
    };
    app->learnGate = [this](model::Id id, const model::ParamLearn& learn) {
        if (learn.whenSelected && !fxSelected(app->head(), selection, id)) return false;
        if (learn.whenVisible && !fx.shows(id) && !editors.isOpen(id)) return false;
        return !learn.whenFocused || (fx.shows(id) && fx.hasFocus()) || editors.hasFocus(id);
    };
}

void Application::joinLoop() {
    using Pass = FrameLoop::Pass;
    modelLoop.setWaker([this] { mainWindow.platform->wake(); });
    for (FloatingPanel* panel : panels()) loop.add(*panel);
    loop.onPumped = [this] { publish(); };
    app->automation().handDown = [this] {
        return root.captures() || std::ranges::any_of(panels(), [](FloatingPanel* panel) {
                   return panel->isOpen() && panel->root().captures();
               });
    };
    // Events wait while a merge runs. The pointer is then on a picture whose ids are other
    // objects' by now, so the windows show the project as it is before one reaches them.
    loop.beforeInput = [this] {
        if (commands.heldIds().check()) loop.sync(false);
        fx.syncProject();
    };
    loop.onEvent = [this](const SDL_Event& event) { return windowEvent(event); };

    loop.add(
        {[this](const Pass& p) { shell.sync(p.event); }, [this] { return shell.nextDeadline(); }});
    loop.add({[this](const Pass& p) { midi.sync(p.now); }, [this] { return midi.nextDeadline(); }});
    loop.add({[this](const Pass&) { routing.sync(); }});
    loop.add({[this](const Pass& p) {
                  racks.sync();
                  racks.tick(p.now);
              },
              [this] { return racks.nextDeadline(); }});
    loop.add(
        {[this](const Pass& p) { music.sync(p.now); }, [this] { return music.nextDeadline(); }});
    loop.add({[this](const Pass& p) { mixer.sync(p.now); }});
    loop.add({[this](const Pass&) { history.sync(); }});
    loop.add({[this](const Pass&) { inspector.sync(); }});
    loop.add({[this](const Pass&) { browser.sync(); }, [this] { return browser.nextDeadline(); }});
    meters.activity = [this] { return app->meterActivitySequence(); };
    meters.arm = [this](std::uint64_t seen) { app->armMeterActivity(seen); };
    loop.add({[this](const Pass& p) { meters.sync(p.event, p.now); },
              [this] { return meters.nextDeadline(); }});
    loop.add({[this](const Pass&) { fx.tick(); }, [this] { return fx.nextDeadline(); }});
    loop.add({[this](const Pass&) { render.tick(); }, [this] { return render.nextDeadline(); }});
    loop.add({[this](const Pass&) { audioEdit.poll(); }});
    loop.add({[this](const Pass&) { files.poll(); }});
    loop.add({[this](const Pass&) {  // the dialogs that show the engine or the session
        if (preferencesDialog.isOpen()) preferencesDialog.refresh();
        audioDevice.tick();
        if (timecode.isOpen()) timecode.refresh();
        sync.refresh();
    }});
    // The playhead moves on every frame, but only during playback and recording.
    loop.add({[this](const Pass& p) {
                  if (arrange().poll(p.event, p.now)) root.requestAnimationFrame();
              },
              [this]() -> std::optional<FrameLoop::Clock::time_point> {
                  if (!arrange().playing()) return std::nullopt;
                  return FrameLoop::Clock::now() + std::chrono::milliseconds(16);
              }});
}

bool Application::windowEvent(const SDL_Event& event) {
    Window& window = *mainWindow.window;
    switch (event.type) {
        case SDL_EVENT_WINDOW_CLOSE_REQUESTED:
            if (SDL_GetWindowFromEvent(&event) != window.sdl()) return false;
            [[fallthrough]];
        case SDL_EVENT_QUIT:
            actions.run("ui.quit");
            return true;
        case SDL_EVENT_DROP_FILE:
            if (!event.drop.data) return false;
            dropped_.emplace_back(event.drop.data);
            dropAt_ = {event.drop.x / window.inputScale(), event.drop.y / window.inputScale()};
            return true;
        case SDL_EVENT_DROP_COMPLETE: {
            const auto paths = std::exchange(dropped_, {});
            if (paths.empty() || music.dropInstrument(paths)) return true;
            const auto strip = mixer.trackTargetAt(dropAt_);
            const model::Track* channel = strip ? app->head().tracks.find(strip->track) : nullptr;
            if (channel && channel->type == model::StripType::Channel)
                files.startImport(paths, strip->track, playheadBeat(), {});
            else if (!arrange().visibleInTree())
                notices.error("Open Arrange to drop audio or MIDI files.");
            else
                gestures().drop(paths, dropAt_);
            return true;
        }
        default:
            return false;
    }
}

// --- the look ------------------------------------------------------------------

void Application::setDesign(ui::Design design) {
    look.design = design;
    root.setTheme(look.theme());
    for (FloatingPanel* panel : panels()) panel->setTheme(root.theme());
    saveLook();
}

void Application::saveLook() {
    if (!options.saveSettings) return;
    if (auto written = look.save(appearanceFile); !written)
        notices.error(written.error(), "Could not save appearance");
}

// --- a run ---------------------------------------------------------------------

// The saved device for interactive use (Edit > Audio device), nothing
// offscreen; --audio picks a backend with its defaults.
void Application::startAudio() {
    if (!options.audio.empty() && options.audio != "none") {
        commands.run("engine.start", json::Value::object({{"backend", options.audio}}), "Audio");
    } else if (options.audio.empty() && options.interactive()) {
        (void)audioDevice.start(true);
        // Launched from Finder or a desktop entry, stderr goes nowhere: a
        // refused device (or the fallback to the default) opens the dialog,
        // which says why and offers the others.
        if (!audioDevice.lastError().empty()) audioDevice.open();
    }
}

bool Application::runStartActions() {
    auto specs = std::exchange(options.actions, {});
    // Unsaved projects that earlier runs left behind: offered, never opened
    // unasked (ADR-0078).
    const bool projectLeftovers =
        !app->projectPath().empty() &&
        (!app->newerAutosave(app->projectPath()).empty() || !app->recoverable().empty());
    if ((options.project.empty() && app->recoverableSessionCount() > 0) || projectLeftovers)
        specs.insert(specs.begin(), "ui.file.recover");
    for (const std::string& spec : specs) {
        const auto space = spec.find(' ');
        const std::string id = spec.substr(0, space);
        Result<json::Value> r = json::Value::object();
        if (space != std::string::npos) r = json::parse(spec.substr(space + 1));
        if (r) loop.input([&] { r = actions.tryRun(id, *r); });
        if (!r) {
            notices.onLog("action " + id + ": " + r.error().toString());
            return false;
        }
    }
    return true;
}

void Application::sayOpened() {
    if (const auto error = std::exchange(notOpened_, std::nullopt))
        files.showOpenFailed(options.project, *error);
    auto opened = json::Value::object();
    cmd::appendWarnings(opened, std::exchange(openWarnings_, {}));
    files.showOpened(opened);
}

int Application::run() {
    startAudio();
    if (!notices.settingsNotice().empty()) notices.say(notices.settingsNotice());
    loop.pass();  // reads the project's UI state
    if (options.viewStart >= 0) {
        views::Viewport v;
        v.startSeconds = options.viewStart;
        v.pixelsPerSecond = options.viewPps;
        arrange().setViewport(v);
    }
    if (!runStartActions()) return 1;
    if (options.interactive()) sayOpened();  // over what the start actions opened
    int status = loop.run();
    const double idleCpu = options.idleSeconds > 0 && !quit_ ? loop.idle(options.idleSeconds) : -1;
    editors.suspendFdWatches();
    if (server) server->stop();
    (void)state.flush(app->projectPath());
    if (!options.snapshot.empty())
        if (auto written = writeSnapshot(options.snapshot); !written) {
            notices.onLog(written.error().toString());
            return 1;
        }
    if (options.bench)
        std::printf("%s\n", bench.report(peaks, *mainWindow.window, idleCpu).c_str());
    return status;
}

// The final state, for tests and bug reports: `file`, and one beside it for
// each floating window that is open (<stem>.fx.png).
Status Application::writeSnapshot(const fs::path& file) {
    loop.sync(true);
    root.damageAll();
    root.frame(false);
    for (const auto& [name, panel] : {std::pair{".fx", &fxPanel},
                                      {".routing", &routingPanel},
                                      {".rack", &rackPanel},
                                      {".music", &musicPanel}}) {
        fs::path beside = file.parent_path() / file.stem();
        beside += name + file.extension().string();
        SUPPLE_TRY(panel->snapshot(beside));
    }
    mainWindow.window->forceCurrent();
    return writePng(file, opaque(root.readBack()));
}

}  // namespace supple::gui
