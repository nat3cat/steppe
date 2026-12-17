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
                engine::EngineApp& app, UiState& state);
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
    struct Sources {
        std::string input = "none", part = "none";
        // The "file" selector is draft-local. The take gets a project recording.
        std::string voicePath = {}, voiceHash = {};
        // An installed recording can also be borrowed by a new score.
        std::string sampleInput = {};
        bool sameInput(const Sources& other) const {
            return input == other.input &&
                   (input != "installed" || sampleInput == other.sampleInput) &&
                   (input != "file" ||
                    (voicePath == other.voicePath && voiceHash == other.voiceHash));
        }
        bool operator==(const Sources&) const = default;
    };
    struct Content : Sources {
        std::string source, length = "4", seed = "1", name;
        std::map<std::string, double> values;
        bool operator==(const Content&) const = default;
    };
    // Editing a program and undoing a keystroke keep its last saved revision.
    // Opening another program starts a new association. No take depends on it.
    struct LibraryFile {
        std::string name, hash, about, length;
        bool material = false, usesPart = false;
        std::string voiceProgram = {};
    };
    struct Instrument {
        model::Id fx;
        // Cache the model representation last verified against hash.
        mutable std::shared_ptr<const model::FxInstance> base;
        std::string hash, preferred = {};
    };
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
        Revise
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
        bool locate = false;
        std::optional<Opening> opening = {};
        std::optional<std::string> noteWord = {};  // absent means as written, empty means plain
        std::string stage = {}, operation = {};    // original stage ID and proposed operation
        bool compareWord = false;  // commit the trial to the picker only after playback starts
        Value levels = {};         // sparse harmonic changes on the written stage
    };
    struct Change {
        Content content;
        std::shared_ptr<LibraryFile> file;
        std::size_t caret = 0;
        std::optional<Request> tune = {};
    };
    struct Draft : Content {
        std::uint64_t project = 0;
        std::string branch;
        std::optional<model::Id> track, item, take;
        std::optional<model::Id> env, drawing;
        std::optional<Instrument> instrument;
        std::shared_ptr<const model::AutomationItem> base;
        std::string recipeHash, midiHash;
        std::set<std::string> codeLanes;
        bool canKeep = false, keepEdits = false;
        bool pinned() const { return item || drawing || instrument; }
        double position = 0;
        bool dirty = false, modified = false;
    };
    struct Widgets {
        ui::Label *title = nullptr, *info = nullptr, *status = nullptr, *summary = nullptr;
        ui::Button *target = nullptr, *preview = nullptr, *write = nullptr, *voice = nullptr,
                   *live = nullptr, *hold = nullptr, *pressure = nullptr, *examples = nullptr,
                   *library = nullptr, *menu = nullptr, *cost = nullptr, *material = nullptr,
                   *part = nullptr, *report = nullptr, *inspect = nullptr, *midiLane = nullptr,
                   *addPhrase = nullptr;
        ui::TextArea *code = nullptr, *readings = nullptr;
        ui::TextField *length = nullptr, *seed = nullptr;
        ui::Node *voiceRow = nullptr, *words = nullptr, *noteWords = nullptr, *liveRow = nullptr;
        ui::Button *noteWord = nullptr, *previousNoteWord = nullptr, *nextNoteWord = nullptr,
                   *useWord = nullptr, *doneWord = nullptr;
        ui::Button *word = nullptr, *previousWord = nullptr, *nextWord = nullptr;
        ui::ScrollView* controls = nullptr;
        ui::Toggle *loop = nullptr, *mix = nullptr, *cover = nullptr, *keep = nullptr;
        ui::Label *liveLabel = nullptr, *laneInfo = nullptr, *editInfo = nullptr;
        ui::Button* copy = nullptr;
        ui::Toggle* codeLane = nullptr;
        ui::Label* midiInfo = nullptr;
        MusicPhrase* phrase = nullptr;
        MusicKeyboard* keys = nullptr;
        MusicInside* inside = nullptr;
    } w_;
    struct Job {
        std::string id;
        Request request;
        std::uint64_t revision;
        std::optional<Request> preview;
        Sources sources;
        std::uint64_t ticket = 0;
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
    void keepSources(Draft& next) const;
    void pinSources(const Sources& written, const Sources& saved);
    void moveToProject(Draft& draft) const;
    Status readExamples();
    void examples();
    void library();
    void saveProgram();
    void openProgram(Value program, bool keepLength);
    void insertFunctions(std::string text);
    void menu();
    void voices();
    void holdMenu();
    bool readsPressure() const;
    void pressKey(int level);
    void pressureMenu();
    const Value* words() const;
    void wordWidgets(ui::Node& right);
    void wordDisplay(bool enabled);
    enum class WordTarget { Key, Note };
    const Value* writtenNote(int event) const;
    const Value* noteWords() const;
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
    void showProgram();
    enum class VoiceDialog { Open, Save, Locate, NewDraft };
    Status prepareOpening();
    void chooseNewInstrument();
    void openInstrumentFile(std::string path);
    void chooseVoiceFile(VoiceDialog dialog);
    void instrumentAction();
    bool matches(const Instrument& target) const;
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
    void showCode();
    void inspect(Request strike);
    void cancelTrace();
    void trace(bool sameStrike = false);
    void pollTrace();
    void measurePath(const Value* patch = nullptr);
    void useStage(Value edit);
    void heardStage(const Job& job, const music_results::Preview& heard, const Value& result,
                    std::string& info);
    void hearChange();
    void run(Request request);
    void stop();
    void cancel();
    void poll();
    // The latest check, decoded through its schema. result_ keeps the same
    // reply for the views that draw it.
    void checked(const music_results::Check& report, const Value& raw);
    void unreadable(const Job& job, const Error& error);
    void completed(const Job& job, const Value& result);
    void fail(const Value& error, Action action);
    void status(std::string message);

    FloatingPanel& panel_;
    AppActions& actions_;
    cmd::Dispatcher& bus_;
    engine::EngineApp& app_;
    UiState& state_;
    std::unique_ptr<MusicScores> scores_;
    std::unique_ptr<MusicTransfer> transfer_;
    Draft draft_;
    std::shared_ptr<LibraryFile> file_ = std::make_shared<LibraryFile>();
    std::optional<Content> clean_;
    std::vector<Change> undo_, redo_;
    std::string alert_;
    bool checkAlert_ = false, pendingControls_ = false;
    bool emptyWrite_ = false;
    Request audition_, strike_{Action::Preview}, tuning_{Action::Preview};
    struct WordEdit {
        std::uint64_t check;
        int event;
        std::string word, before, after;
        std::size_t start, count;
    };
    std::optional<WordEdit> wordEdit_;
    std::string wordEditReason_;
    std::string traceJob_;
    bool measuringTrial_ = false;
    std::string checkedSource_;
    std::uint64_t takeRev_ = 0, itemRev_ = 0, sourceRev_ = 0;
    struct SourceVersion {
        std::uint64_t binding = 0, item = 0, take = 0, midi = 0;
        bool operator==(const SourceVersion&) const = default;
    } recordingRev_, partRev_;
    std::uint64_t revision_ = 0, instrumentDialog_ = 0, checkRevision_ = 0;
    bool conflict_ = false, checked_ = false, dragging_ = false, loop_ = false;
    bool mix_ = false, cover_ = false, laneLocked_ = false;
    model::IdMap<model::AutomationItem> drawings_;
    std::shared_ptr<const model::Envelope> lane_;
    std::optional<Job> job_;
    std::optional<Clock::time_point> due_, animation_;
    std::shared_ptr<const model::SessionTimeMap> tempo_;
    std::shared_ptr<const model::ContextView> harmony_;
    std::uint64_t version_ = 0;
    std::optional<double> locate_;
    double sampleRate_ = 0, holdSeconds_ = .35;
    int pressure_ = 0;
    Value examples_, gestures_, result_, knobs_;
    music_results::Check check_;
    std::string status_, voice_, word_, playing_, midiLane_;
    bool canResetLane_ = false;
};
}  // namespace supple::gui
