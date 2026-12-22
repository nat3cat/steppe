// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#pragma once

#include <supple/engine/music_results.h>
#include <chrono>
#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <vector>
#include "app_actions.h"
#include "floating_panel.h"
#include "music_draft.h"
#include "music_inspector.h"
#include "music_jobs.h"
#include "music_lanes.h"
#include "music_voice_files.h"
#include "music_words.h"
#include "supple/views/selection.h"

namespace supple::ui {
class TextArea;
class TextField;
class Toggle;
class Label;
class Button;
class ScrollView;
struct MenuItem;
}  // namespace supple::ui

namespace supple::gui {
namespace music_results = engine::music_results;
class MusicPhrase;
class MusicKeyboard;
class MusicInside;
class MusicScores;
class MusicTransfer;

// One pinned draft. It outlives the panel's widget tree. A project, branch or
// active-take change never silently retargets a draft, even if ids are reused.
class MusicEditor {
  public:
    MusicEditor(FloatingPanel& panel, AppActions& actions, cmd::Dispatcher& bus,
                engine::EngineApp& app, const views::Selection& selection);
    ~MusicEditor();
    Status open(const std::string& item, std::optional<double> at = {});
    Status fromInstrument(model::Id fx);
    // Return false for a media drop so the arrangement can handle it.
    bool dropInstrument(const std::vector<std::filesystem::path>& files);
    Status fromAudio(model::Id item);
    Status fromPart(model::Id item);
    Status draw(model::Id target, double position, double length);
    Status create(std::optional<model::Id> track, double position, double length);
    void sync(std::chrono::steady_clock::time_point now);
    std::optional<std::chrono::steady_clock::time_point> nextDeadline() const;
    std::string draftKey() const;
    std::function<Status(model::Id fx)> openEditor;
    // Shows a rack module (the rack window, the module selected and in
    // view): an instrument just installed in a rack.
    std::function<Status(model::Id module)> showModule;
    // A nonempty name asks to save. FileActions guards delivery on the UI thread.
    using InstrumentPath = std::function<void(std::string)>;
    std::function<void(std::string name, InstrumentPath)> chooseInstrument;
    // The playhead (or loop start), in quarter beats, and the length of the loop or bar.
    std::function<std::pair<double, double>()> range;
    std::function<double()> playhead;
    std::string jobId() const;

  private:
    friend class MusicScores;
    friend class MusicTransfer;
    using Clock = std::chrono::steady_clock;
    using Value = json::Value;
    using Sources = music_draft::Sources;
    using Content = music_draft::Content;
    using LibraryFile = music_draft::LibraryFile;
    using Instrument = music_draft::Instrument;
    using Draft = music_draft::Draft;
    struct Opening {
        std::optional<Instrument> target;  // absent for a file opened in its own draft
        std::uint64_t project;
        std::string branch;
    };
    enum class Action {
        Check,
        Preview,
        Write,
        Library,
        Keyboard,
        Phrase,
        OpenFile,
        SaveFile,
        OpenFx,
        Revise,
        Rack
    };
    struct Request {
        Action action = Action::Check;
        int event = 0;
        int key = -1;
        double velocity = 1;
        std::string tap = {}, without = {};
        bool followStrike = false, tuning = false;
        int eventLine = 0;
        std::string path = {};
        std::optional<model::Id> rack = {};  // Action::Rack: the rack it joins
        bool locate = false;
        std::optional<Opening> opening = {};
        std::optional<std::string> noteWord = {};  // absent means as written, empty means plain
        std::string stage = {}, operation = {};    // original stage ID and proposed operation
        bool compareWord = false;  // commit the trial to the picker only after playback starts
        Value levels = {};         // sparse harmonic changes on the written stage
    };
    struct Widgets {
        ui::Label *title = nullptr, *info = nullptr, *status = nullptr, *summary = nullptr;
        ui::Button *target = nullptr, *preview = nullptr, *write = nullptr, *voice = nullptr,
                   *live = nullptr, *hold = nullptr, *pressure = nullptr, *examples = nullptr,
                   *library = nullptr, *menu = nullptr, *cost = nullptr, *material = nullptr,
                   *part = nullptr, *report = nullptr, *addPhrase = nullptr;
        ui::TextArea *code = nullptr, *readings = nullptr;
        ui::TextField *length = nullptr, *seed = nullptr;
        ui::Node *voiceRow = nullptr, *liveRow = nullptr;
        ui::ScrollView* controls = nullptr;
        ui::Toggle *loop = nullptr, *mix = nullptr, *keep = nullptr;
        ui::Label *liveLabel = nullptr, *editInfo = nullptr;
        MusicPhrase* phrase = nullptr;
        MusicKeyboard* keys = nullptr;
    } w_;
    // What the editor asked for. The runner stamps the job ID, draft
    // revision and audition ticket on it.
    struct Work {
        Request request;
        std::optional<Request> preview = {};  // an audition waiting on this check
        Sources sources = {};
    };
    using Jobs = MusicJobs<Work>;
    using Job = Jobs::Job;
    // A measurement for the inspector. A trial measures a proposed stage.
    struct Measurement {
        bool trial = false;
    };

    Status show();
    void enterSheet(ui::Node& sheet, ui::Node& draft, ui::Node& focus);
    void leaveSheet(ui::Node& sheet, ui::Node& draft);
    void closed();
    void load(Draft draft, bool keepFile = false);
    void setSource(std::string text, std::string title);
    void replace(std::function<void()> change);
    void fresh();
    std::optional<model::Id> selectedTrack() const;
    music_draft::Song song() const;
    Result<Draft> read(const std::string& item);
    bool followLane();
    void moveDrawing(model::Id env, double position);
    void copyDrawing();
    void laneMenu();
    void laneActions(std::vector<ui::MenuItem>& items);
    std::string laneName(model::Id env) const;
    bool valid() const;
    void follow();
    void refresh();
    bool instrumentOnly() const;
    bool auditioning(bool phraseOnly = false) const;
    void controls(const std::vector<music_results::Control>& list);
    void jump(int line, int column = 1);
    void markPlayhead(const music_results::Check& report);
    void popup(ui::Node& anchor, std::vector<ui::MenuItem> items);
    void destination();
    // A new draft's notes for a rack's Notes module (music-rack-destination.md):
    // music.write {rack} on the channel it plays, or on a new routed track.
    struct RackNotes {
        model::Id module;
        bool newTrack = false;
    };
    // The chosen module while it is still a Notes module in this draft's song.
    const model::RackModule* rackNotes() const;
    enum class Material { Recording, Part };
    void midiMenu();
    void midiSelect();
    void midiWidgets(ui::Node& right);
    void midiDisplay(bool ready);
    void sourceActions();
    Status fromItem(model::Id item, Material kind);
    void material(Material kind);
    bool followSources();
    void sourceLabels(bool ready);
    Status readExamples();
    void examples();
    void library();
    void saveProgram();
    void openProgram(Value program, bool keepLength);
    void insertFunctions(std::string text);
    void menu();
    // Whether a full-score preview plays in the arrangement, as a lane always does.
    bool mixing() const;
    void voices();
    void holdMenu();
    bool readsPressure() const;
    void pressKey(int level);
    void pressureMenu();
    const MusicWords::Table* wordsOf(const std::string& voice) const;
    const MusicWords::Table* words() const;
    void wordWidgets(ui::Node& right);
    void wordDisplay(bool enabled);
    using WordTarget = MusicWords::Target;
    const music_results::Event* writtenNote(int event) const;
    const MusicWords::Table* noteWords() const;
    // The selected note's word in the code, empty for a plain one.
    std::string writtenWord() const;
    void noteWordWidgets(ui::Node& bar);
    void noteWordDisplay(bool enabled);
    std::string selectedWord() const;
    void chooseWord(std::string name, WordTarget target);
    void stepWord(int amount, WordTarget target);
    void wordMenu(WordTarget target);
    void clearWordEdit();
    void heardWord(const Job& job, const music_results::WordEdit& edit, std::string& info);
    void useWord();
    void live();
    // Make playable's rack choice: each rack, then music.instrument with
    // target "rack" installs the voice as a new Plugin module there.
    void rackMenu();
    void installedInRack(const Value& result);
    void showProgram();
    enum class VoiceDialog { Open, Save, Locate, NewDraft };
    Status prepareOpening();
    void chooseNewInstrument();
    void openInstrumentFile(std::string path);
    void chooseVoiceFile(VoiceDialog dialog);
    void instrumentAction();
    bool matches(const Instrument& target) const;
    // Where an instrument plays: a track's chain or a rack's Plugin module.
    bool placed(model::Id fx) const;
    Status readInstrument(model::Id fx);
    void openedInstrument(const Job& job, const music_results::Check& result);
    void revised(const Job& job, const Value& result);
    void addTestPhrase();
    void saveVoiceFile();
    void readVoiceFile(std::string path, VoiceDialog mode);
    void importVoice(const Job& job, const music_results::Check& result);
    void costs();
    void showReport();

    bool publishing() const;
    bool shortcut(const ui::KeyEvent& e);
    int eventLine(int event) const;
    void replayTune(Request strike);
    void remember();
    void restore(bool redo);
    void changed();
    void schedule(Clock::time_point when);
    void resumeCheck();
    bool adjustingControls() const;
    void request(Request request);
    std::optional<Value> arguments();
    void addStrike(Value& args, const Request& request) const;
    void wireInspector();
    bool inspecting() const;
    bool measuringTrial() const {
        const auto* measurement = trace_.active();
        return measurement && measurement->trial;
    }
    void showCode();
    void inspect(Request strike);
    void cancelTrace();
    void trace(bool sameStrike = false);
    void pollTrace();
    // With a trial, the note as that edit would change it.
    void measurePath(const music_results::StageEdit* trial = nullptr);
    void useStage(const music_results::StageEdit& edit);
    void heardStage(const Job& job, const music_results::Preview& heard, std::string& info);
    void hearChange();
    void run(Request request);
    void stop();
    void cancel();
    void poll();
    void checked(music_results::Check report);
    void unreadable(const Job& job, const Error& error);
    void completed(const Job& job, const Value& result);
    void fail(const Value& error, Action action);
    void status(std::string message);

    FloatingPanel& panel_;
    AppActions& actions_;
    cmd::Dispatcher& bus_;
    engine::EngineApp& app_;
    const views::Selection& selection_;
    std::unique_ptr<MusicScores> scores_;
    std::unique_ptr<MusicTransfer> transfer_;
    // Each view owns its widget pointers and clears them when the panel closes.
    MusicWords words_;
    MusicLanes lanes_;
    MusicVoiceFiles voiceFiles_{panel_};
    MusicInspector inspector_;
    Draft draft_;
    std::shared_ptr<LibraryFile> file_ = std::make_shared<LibraryFile>();
    music_draft::History<Request> history_;
    std::string alert_;
    bool checkAlert_ = false, pendingControls_ = false;
    bool emptyWrite_ = false;
    // Set only on an unpinned, non-lane draft; load() and a write clear it.
    std::optional<RackNotes> rackNotes_;
    Request audition_, strike_{Action::Preview}, tuning_{Action::Preview};
    struct WordEdit {
        std::uint64_t check;
        int event;
        std::string word, before, after;
        std::size_t start, count;
    };
    std::optional<WordEdit> wordEdit_;
    std::string wordEditReason_;
    std::string checkedSource_;
    std::uint64_t takeRev_ = 0, itemRev_ = 0, sourceRev_ = 0;
    music_draft::SourceWatch sources_;
    std::uint64_t revision_ = 0, checkRevision_ = 0;
    bool conflict_ = false, checked_ = false, dragging_ = false, loop_ = false;
    bool mix_ = false, cover_ = false, laneLocked_ = false;
    model::IdMap<model::AutomationItem> drawings_;
    std::shared_ptr<const model::Envelope> lane_;
    Jobs jobs_;
    MusicJobs<Measurement> trace_;
    std::optional<Clock::time_point> due_, animation_;
    std::shared_ptr<const model::SessionTimeMap> tempo_;
    std::shared_ptr<const model::ContextView> harmony_;
    std::uint64_t version_ = 0;
    std::optional<double> locate_;
    double sampleRate_ = 0, holdSeconds_ = .35;
    int pressure_ = 0;
    struct Example {
        std::string name, about, source;
    };
    std::vector<Example> examples_, gestures_;
    // What the controls on screen were built for. A new value moves a slider;
    // anything here that changes builds them again.
    struct Knob {
        std::string name;
        double minimum = 0, maximum = 0, initial = 0;
        bool signal = false;
        bool operator==(const Knob&) const = default;
    };
    std::optional<std::vector<Knob>> knobs_;
    music_results::Check check_;
    std::string status_, voice_, word_, playing_;
};
}  // namespace supple::gui
