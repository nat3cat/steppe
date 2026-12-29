// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// The render dialog (docs/specs/gui-dialogs.md#render-dialog, ADR-0055): a
// front end to the project's render settings and
// render.mix/stems/regions/dry-run. It opens on render.settings, edits a copy
// (RenderSettings), and writes it to the project with one "Render settings"
// step only when Render or Add to queue runs and something changed. What it
// lists is of the version that is chosen (RenderVersion). The preview
// is a live dry run (coalesced per frame); renders run as jobs that the dialog
// polls. File → Mix runs through mixJob() and reports in the status bar.
#pragma once

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "render/render_performance.h"
#include "render/render_settings.h"
#include "render/render_version.h"
#include "render/render_words.h"
#include "settings/preferences.h"
#include "shell/command_job.h"
#include "shell/native_dialogs.h"
#include "shell/ui_commands.h"
#include "supple/engine/app.h"
#include "supple/ui/node.h"

namespace supple::ui {
struct Choice;
class Root;
class Button;
class Label;
class TextBlock;
class TextField;
class ScrollView;
}  // namespace supple::ui

namespace supple::gui {

class RenderDialog {
  public:
    using Source = RenderSettings::Source;
    using Plays = RenderPerformance::Plays;

    RenderDialog(ui::Root& root, UiCommands& commands, NativeDialogs& dialogs,
                 PreferencesStore& preferences);
    ~RenderDialog();

    void open();
    void close();
    bool isOpen() const { return page_ != nullptr; }

    // Frame pass: debounced preview refresh and job polling (also while closed,
    // for File → Mix).
    void tick();
    std::optional<std::chrono::steady_clock::time_point> nextDeadline() const;
    // Last capture follows the capture: tick() runs this once a second; a test
    // calls it directly.
    void followCapture();
    // For tests: 0 runs the preview on the next tick without a wait.
    void setDebounceMs(int ms) { debounce_ = std::chrono::milliseconds(std::max(0, ms)); }
    // What is rendered: "current", "branch:<name>" or "version:<n>".
    void setVersion(const std::string& choice);

    void setSource(Source source);
    Source source() const { return settings_.source(); }
    // What a mix or stems render plays: a one-off choice, never written to the
    // project or a preset. Regions always play the arrangement.
    void setPlays(Plays plays);
    Plays plays() const { return performance_.plays(); }
    const std::string& asHeardText() const { return performance_.asHeard(); }
    // Edits a field as typing would. Ids: render.pattern, .start, .end,
    // .perf.start, .perf.end (the launcher's range), and those RenderSettings
    // takes; another id does nothing.
    void setField(const std::string& id, const std::string& text);
    void setAddToProject(bool on);
    bool addToProject() const;
    // The Cover row's image, relative to the project folder; "" for none.
    void setCover(const std::string& relative);
    std::string pattern() const { return settings_.pattern(); }

    // The settings the dialog would render with, those of them it would write
    // to the project, and the arguments Render would pass (the settings with
    // the one-off choices: version, what is checked there, what plays).
    const json::Value& settings() const { return settings_.effective(); }
    json::Value projectSettings() const { return settings_.project(); }
    json::Value renderArguments() const;

    void refreshPreview();  // run render.dry-run now
    const std::string& preview() const { return previewText_; }
    const std::string& statusText() const { return statusText_; }
    // The red line: a refusal, shown there only; "" when there is none.
    const std::string& refusal() const { return refusalText_; }

    // An engine refusal as the red line says it. One the dialog has no words
    // for reads `fallback`, and goes to the log in full.
    std::string words(const Error& refusal,
                      std::string_view fallback = "The render could not be made.",
                      RenderAction action = RenderAction::Render) const;

    void run();
    // The render's job; empty when none runs.
    const std::string& job() const { return job_.id(); }
    std::vector<std::string> resultFiles() const { return resultFiles_; }
    // File → Mix: render.mix with no other arguments, reported in the status
    // bar.
    void mixJob();

    // The render queue: queue what the dialog would render now (pinned to this
    // version and these settings), show the queue, run it as one job.
    void addToQueue();
    void openQueue();
    void runQueue();

    // Regions: the grid of regions (and a Project row) by tracks and masters
    // that edits `matrix`.
    void openMatrix();

    // Presets (render.preset.*): load one into the dialog (not the project),
    // save the dialog's settings under a name or as the user default. Each
    // says what it did on the status line and returns its own refusal
    // unshown.
    Status loadPreset(const std::string& name);
    Status savePreset(const std::string& name);
    Status saveAsDefault();
    Status deletePreset(std::string name);

    // The Folder row's Choose folder…: the app opens the system's folder
    // dialog and, once the renders folder changed, calls showFolder().
    std::function<void()> onChooseFolder;
    // The Cover row's Choose…: the app picks an image and calls setCover.
    std::function<void()> onChooseCover;
    // A result's Add to project: the file as an item on a new track (AudioEdit::import).
    std::function<void(const std::vector<std::filesystem::path>& files,
                       std::optional<model::Id> track, double beat,
                       std::function<void(const Status&)> ended)>
        onImport;
    void showFolder();  // the renders folder, as the dialog shows it
    const std::string& folderText() const { return folderText_; }

  private:
    // render_page.cpp
    std::unique_ptr<ui::Node> buildPage();
    void rebuild();  // the settings, on the page
    void buildHeader(ui::Node& page);
    void buildFooter(ui::Node& page);
    void buildSource(ui::Node& body);
    void buildVersion(ui::Node& row);
    void buildPlays(ui::Node& body);
    void buildMasters(ui::Node& body);
    void buildStems(ui::Node& body);
    void buildRegions(ui::Node& body);
    void buildRange(ui::Node& body);
    void buildBounds(ui::Node& body);
    void buildPerformanceRange(ui::Node& body);
    void buildOutput(ui::Node& body);
    void openTokens();
    void buildFormat(ui::Node& body);
    void buildOutputTabs(ui::Node& body);
    void buildRates(ui::Node& body);
    void buildMp3(ui::Node& body);
    void buildLoudness(ui::Node& body);
    void buildProcessing(ui::Node& body);
    void buildMetadata(ui::Node& body);
    void buildAfter(ui::Node& body);
    void chooseVersion();

    void begin();  // the project as it is, with nothing edited
    // render.settings with `args` into the dialog; a refusal shows on the
    // red line unless `show` is false (the caller words it).
    Status load(const json::Value& args, bool show = true);
    // An edit of the settings: the preview runs again, and the page is built
    // again when controls come or go with it.
    void edited(bool controls = false);
    // The version that is shown.
    const model::Session& shown() const { return version_.session(); }
    // Goes on with a project that has moved: what is shown, and the settings that were not edited.
    void follow();
    // The preview again for what moved in the project, and what the page `lists`.
    void restate(bool lists, const views::Selection::Renamed& now = {});
    // The page, and the matrix if it is open, for other objects to choose from. The head's are
    // called what `now` says.
    void relist(const views::Selection::Renamed& now = {});
    void relistMatrix(const views::Selection::Renamed& now);
    // The tracks and regions chosen, in the page and an open matrix, go on under their new ids.
    void idsMoved(const NotedIds& ids);
    void showPlayed();  // the version that what plays was played on
    // A performance applies: Last capture or Launcher, and not Regions.
    bool performs() const { return plays() != Plays::Arrangement && source() != Source::Regions; }
    // The file name a performance renders under: the one typed, or the
    // source's own plus " performance".
    std::string performancePattern() const;
    // What a field, or the launcher's range, holds that cannot be used.
    std::optional<std::string> problem() const;
    const char* command() const;
    json::Value dryRunArguments() const;
    void readDefault();                  // the user's, which may be another by now
    Status writeSettings();              // to the project, when something changed
    json::Value presetSettings() const;  // the settings, as a preset keeps them
    bool ready();  // the fields are in order and the settings written; else says why
    void start(const std::string& command, json::Value args);
    void pollJob();
    void showResults(const json::Value& reply, bool cancelled);
    void clearResults();
    void showPreview(const json::Value& reply);
    void refreshQueueButton();
    void removeFromQueue(json::Value args, bool all);
    void openExisting(const std::vector<std::string>& existing);
    void openResultMenu(std::size_t index, const ui::Rect& anchor);
    void addResult(const json::Value& file);
    void branchFrom(std::int64_t version);

    // The Preset dropdown as the presets are now, showing the one in use
    // (cleared when it is no longer listed): what it shows is what Delete
    // preset deletes.
    void refreshPresets();
    // "—" and render.preset.list's presets; a refused list gives "—" only and
    // its error in `refused`.
    std::vector<ui::Choice> presetChoices(std::optional<Error>& refused) const;
    void openPresetName();
    void choosePreset(const std::string& name);

    void setStatus(std::string text);  // what an action did, or a job's progress
    // An action that succeeded: its status, and an action's refusal is over.
    void actionDone(std::string text);
    // The red line ("" clears it); `ofPreview`: the render the files
    // describe was refused, so they go too.
    void showRefusal(std::string words, bool ofPreview = false);

    engine::EngineApp& app_;
    UiCommands& commands_;
    NativeDialogs& dialogs_;
    PreferencesStore& preferences_;
    ui::Root& root_;
    RenderSettings settings_;
    RenderVersion version_{app_, settings_};
    RenderPerformance performance_{app_, version_};
    CommandJob job_{commands_};
    bool mixing_ = false;  // the job is File → Mix

    // The one-off choices.
    bool ask_ = false;                               // if_exists "Ask"
    std::optional<std::string> performancePattern_;  // as typed

    // The project that is open in it, its settings as they were read, and the map of the bars it
    // shows.
    std::uint64_t project_ = 0;
    std::shared_ptr<const model::Project> settingsOf_;
    std::shared_ptr<const time::TimeMap> bars_;

    std::string presetName_;
    std::string previewText_, statusText_, refusalText_, folderText_;
    bool refusalOfPreview_ = false;  // the red line refuses the render the files describe
    std::string previewRefusal_;     // the preview's refusal, kept under an action's
    bool previewOfDefault_ = false;  // the preview refused: the default cannot be read
    std::vector<std::string> resultFiles_;
    std::vector<json::Value> results_;
    // The versions they are of, for a branch from one: while the dialog is open.
    std::vector<std::shared_ptr<const model::Session>> resultsOf_;
    std::uint64_t matrixOf_ = 0;  // the version that the matrix lists

    using Clock = std::chrono::steady_clock;
    bool dirty_ = true;
    // The next preview is for what moved in the project and not for an edit here: what an action
    // said stays.
    bool aside_ = false;
    bool statusOfPreview_ = false;  // the status line counts the preview's files
    std::chrono::milliseconds debounce_{40};
    Clock::time_point edited_{}, previewed_{}, followed_{};

    ui::Node* page_ = nullptr;
    ui::Node* body_ = nullptr;
    ui::ScrollView* scroll_ = nullptr;
    ui::Label* status_ = nullptr;
    ui::Label* diagnostic_ = nullptr;
    ui::Label* asHeard_ = nullptr;
    ui::Label* captureRange_ = nullptr;
    ui::Label* clipsNote_ = nullptr;
    ui::TextBlock* previewBlock_ = nullptr;
    ui::TextBlock* resultsBlock_ = nullptr;
    ui::Node* resultsRow_ = nullptr;
    ui::Button* queueButton_ = nullptr;
    ui::Button* renderButton_ = nullptr;
    ui::Label* folder_ = nullptr;
    ui::TextField* patternField_ = nullptr;
    std::shared_ptr<void> follows_ =
        commands_.heldIds().add([this](const NotedIds& ids) { idsMoved(ids); });
};

}  // namespace supple::gui
