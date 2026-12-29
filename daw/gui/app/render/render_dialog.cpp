// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "render/render_dialog.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <tuple>
#include <utility>

#include "render/render_nodes.h"
#include "render/render_replies.h"
#include "supple/base/paths.h"
#include "supple/json/get.h"
#include "supple/ui/dialog.h"
#include "supple/ui/forms.h"
#include "supple/ui/popup.h"
#include "supple/ui/root.h"
#include "supple/ui/text_field.h"
#include "supple/ui/widgets.h"
#include "supple/views/object_name.h"
#include "transport/transport_bar.h"

namespace supple::gui {
namespace {

using State = CommandJob::Progress::State;

constexpr const char* kBusy = "A render is already running: wait for it to finish.";

std::string percent(double fraction) {
    char text[16];
    std::snprintf(text, sizeof text, " %3.0f%%", 100 * fraction);
    return text;
}

}  // namespace

RenderDialog::RenderDialog(ui::Root& root, UiCommands& commands, NativeDialogs& dialogs,
                           PreferencesStore& preferences)
    : app_(commands.app()),
      commands_(commands),
      dialogs_(dialogs),
      preferences_(preferences),
      root_(root) {}

RenderDialog::~RenderDialog() = default;

void RenderDialog::open() {
    if (page_) return;
    begin();
    followed_ = Clock::now();
    root_.openPopup(buildPage(), {}, ui::Placement::Center, [this] {
        page_ = body_ = resultsRow_ = nullptr;
        scroll_ = nullptr;
        status_ = diagnostic_ = asHeard_ = captureRange_ = clipsNote_ = folder_ = nullptr;
        previewBlock_ = resultsBlock_ = nullptr;
        queueButton_ = renderButton_ = nullptr;
        patternField_ = nullptr;
        version_.close();
        resultsOf_.clear();
    });
    edited();
    refreshPreview();
}

void RenderDialog::begin() {
    project_ = app_.projectGeneration();
    version_.open();
    performance_.open();
    (void)load(json::Value::object());  // a refusal is on the red line
    presetName_.clear();
    performancePattern_.reset();
    ask_ = false;
}

void RenderDialog::close() {
    if (page_) root_.closePopup();
}

void RenderDialog::tick() {
    if (job_.running()) pollJob();
    if (!page_) return;
    follow();
    // The note follows the launcher; the page stays, with the field being typed in.
    if (const bool held = performance_.clipsHeld() && !performs();
        clipsNote_ && clipsNote_->visible != held) {
        clipsNote_->visible = held;
        root_.relayout();
    }
    const auto now = Clock::now();
    if (now - followed_ >= std::chrono::seconds(1)) {
        followed_ = now;
        followCapture();
    }
    // A running capture grows, and its lines with it (the render takes the
    // frames at the moment it starts).
    if (performs() && performance_.captured() && performance_.growing() &&
        now - previewed_ >= std::chrono::seconds(1))
        edited();
    if (dirty_ && now - edited_ >= debounce_) refreshPreview();
}

std::optional<std::chrono::steady_clock::time_point> RenderDialog::nextDeadline() const {
    // A running job (File → Mix, with the dialog closed too) is polled.
    if (job_.running()) return Clock::now() + std::chrono::milliseconds(100);
    if (!page_ || !dirty_) return std::nullopt;
    return edited_ + debounce_;
}

void RenderDialog::followCapture() {
    if (performance_.follow()) edited(true);
}

// ------------------------------------------------------------------ settings

Status RenderDialog::load(const json::Value& args, bool show) {
    auto answer = commands_.tryRun("render.settings", args);
    if (!answer) {
        if (show) showRefusal(words(answer.error(), "The render settings could not be read."));
        return std::move(answer).error();
    }
    settings_.load(*answer, args.size() > 0);
    settingsOf_ = app_.head().project;
    // The launcher's fields lost what was wrong in them with the others.
    if (plays() == Plays::Launcher) performance_.settle();
    return {};
}

void RenderDialog::edited(bool controls) {
    dirty_ = true;
    aside_ = false;
    edited_ = Clock::now();
    if (controls) rebuild();
}

void RenderDialog::idsMoved(const NotedIds& ids) {
    if (!page_) return;  // opening reads the settings again
    const auto now = [&ids](model::Id id) { return ids.now(id); };
    version_.rename(now);
    (void)version_.follow();
    restate(true, now);
}

void RenderDialog::follow() {
    if (app_.projectGeneration() != project_) {
        begin();
        clearResults();  // their versions are the other project's
        while (root_.find("render.matrix.panel")) root_.closePopup();
        return relist();
    }
    const RenderVersion::Moved moved = version_.follow();
    bool settings = false;
    if (const auto before = std::exchange(settingsOf_, app_.head().project);
        before != settingsOf_ && before->render != settingsOf_->render)
        if (const auto answer = commands_.tryRun("render.settings"))
            settings = settings_.follow(*answer);
    if (settings || moved == RenderVersion::Moved::Outline) return restate(true);
    if (moved == RenderVersion::Moved::No) return;
    if (auto* overview = dynamic_cast<RangeStrip*>(root_.find("render.overview")))
        overview->show(shown());
    restate(false);
}

void RenderDialog::restate(bool lists, const views::Selection::Renamed& now) {
    const bool edits = dirty_ && !aside_;
    if (lists)
        relist(now);
    else
        edited();
    aside_ = !edits;
}

void RenderDialog::relist(const views::Selection::Renamed& now) {
    edited(true);
    relistMatrix(now);
}

void RenderDialog::setVersion(const std::string& choice) {
    version_.choose(choice);
    edited(true);
}

void RenderDialog::setSource(Source source) {
    settings_.setSource(source);
    edited(true);
}

void RenderDialog::setPlays(Plays plays) {
    performance_.choose(plays);
    showPlayed();  // whose bars the range is in
    if (plays == Plays::Launcher) performance_.settle();
    edited(true);
}

void RenderDialog::showPlayed() {
    version_.play(performs() ? performance_.playedOn() : std::nullopt);
}

bool RenderDialog::addToProject() const { return json::flag(settings(), "add_to_project"); }

void RenderDialog::setAddToProject(bool on) {
    settings_.set("add_to_project", on);
    edited(true);
}

void RenderDialog::setCover(const std::string& relative) {
    settings_.set("metadata", "cover", relative.empty() ? json::Value() : json::Value(relative));
    edited(true);
}

void RenderDialog::setField(const std::string& id, const std::string& typed) {
    if (id == "render.perf.start" || id == "render.perf.end") {
        performance_.type(id, typed);
        return edited();
    }
    if (id == "render.pattern" && performs()) {
        // Typed, it is kept across sources; cleared, it follows the source.
        if (typed.empty())
            performancePattern_.reset();
        else
            performancePattern_ = typed;
        edited();
    } else {
        edited(settings_.type(id, typed, shown()));
    }
    if (id == "render.pattern" && patternField_ && !typed.empty() && patternField_->text() != typed)
        patternField_->setText(typed);
}

std::string RenderDialog::performancePattern() const {
    return performancePattern_.value_or(settings_.pattern() + " performance");
}

std::optional<std::string> RenderDialog::problem() const {
    if (performs())
        if (auto wrong = performance_.problem()) return wrong;
    return settings_.problem();
}

const char* RenderDialog::command() const {
    switch (source()) {
        case Source::Stems:
            return "render.stems";
        case Source::Regions:
            return "render.regions";
        case Source::Master:
            break;
    }
    return "render.mix";
}

json::Value RenderDialog::renderArguments() const {
    using Ticks = RenderVersion::Ticks;
    json::Value args = settings();
    const std::string& version = version_.choice();
    if (version.starts_with("branch:"))
        args["branch"] = version.substr(7);
    else if (version.starts_with("version:"))
        args["version"] = static_cast<std::int64_t>(std::stoll(version.substr(8)));
    if (!version_.wasBranch().empty()) args["branch_name"] = version_.wasBranch();
    // What is left out the engine takes from the settings of the version that it renders. Those
    // are others than the dialog's in another version, and once a member was taken out here.
    const auto say = [&](const char* member, json::Value value) {
        if (!args.find(member) &&
            (!version_.isHead() || settings_.owns(member) || settings_.defaults().find(member)))
            args[member] = std::move(value);
    };
    // Nor may a default that was saved elsewhere since say otherwise than the page does.
    if (settings_.defaults().isObject())
        for (const auto& [member, value] : settings_.defaults().asObject())
            if (const json::Value* here = settings_.effective().find(member);
                here && *here != value && !args.find(member))
                args[member] = *here;
    const auto ticks = [&](json::Value& in, const char* member, Ticks of) {
        in.asObject().erase(member);
        if (json::Value ticked = version_.ticked(of); !ticked.isNull())
            in[member] = std::move(ticked);
    };
    ticks(args, "masters", Ticks::Masters);
    say("masters", json::Array{model::kMaster.str()});
    ticks(args, "matrix", Ticks::Matrix);
    say("matrix", json::Value::object());
    if (json::Value* stems = args.asObject().find("stems")) ticks(*stems, "tracks", Ticks::Stems);
    if (source() == Source::Regions) ticks(args, "regions", Ticks::Regions);
    say("metadata", json::Value::object());
    say("limit_true_peak_db", json::Value());
    args["sample_rate"] = settings_.sampleRate().value_or(
        static_cast<std::int64_t>(std::llround(shown().project->sampleRate)));
    if (json::text(args, "bounds") == "custom") {
        const RenderSpan span = renderSpan(app_, shown(), args);
        say("start_beat", span.first);
        if (span.last > 0) say("end_beat", span.last);
    }
    if (performs()) {
        // It renders a range of its own, once: the commands refuse bounds and
        // a seamless loop with it. The last capture renders on the version it
        // played on, which is their default.
        for (const char* key : {"bounds", "start_beat", "end_beat"}) args.asObject().erase(key);
        args["seamless_loop"] = false;
        if (performance_.captured())
            for (const char* key : {"version", "branch", "branch_name"}) args.asObject().erase(key);
        args["performance"] = performance_.argument();
        args["pattern"] = performancePattern();
    }
    // A mix carries no per-file analysis unless it is asked for; the dialog
    // lists its loudness.
    if (source() == Source::Master) args["analyze"] = "summary";
    return args;
}

json::Value RenderDialog::dryRunArguments() const {
    json::Value args = renderArguments();
    args.asObject().erase("analyze");
    args["operation"] = settings_.sourceName();
    return args;
}

void RenderDialog::readDefault() {
    if (const auto answer = commands_.tryRun("render.settings")) settings_.usual(*answer);
}

Status RenderDialog::writeSettings() {
    readDefault();  // somebody else may have saved one
    if (!settings_.changed()) return {};
    SUPPLE_TRY(commands_.tryTransact("Render settings", [&]() -> Status {
        auto set =
            commands_.tryRun("project.set", json::Value::object({{"render", settings_.project()}}));
        if (!set) return set.error();
        return {};
    }));
    settings_.written();
    return {};
}

bool RenderDialog::ready() {
    follow();
    if (const auto wrong = problem()) {
        showRefusal(*wrong);
        return false;
    }
    if (auto written = writeSettings(); !written) {
        showRefusal(words(written.error(), "The render settings could not be saved."));
        return false;
    }
    return true;
}

json::Value RenderDialog::presetSettings() const {
    json::Value out = settings();
    if (!settings_.sampleRate()) out.asObject().erase("sample_rate");
    return out;
}

// ------------------------------------------------------------------ the lines

std::string RenderDialog::words(const Error& refusal, std::string_view fallback,
                                RenderAction action) const {
    if (auto known = refusalWords(refusal, {.action = action,
                                            .performance = performs(),
                                            .captured = performance_.captured(),
                                            .regions = source() == Source::Regions}))
        return *known;
    if (const auto& log = commands_.notices().onLog) log("render: " + refusal.toString());
    return std::string(fallback);
}

void RenderDialog::showRefusal(std::string text, bool ofPreview) {
    // Once, on the red line: the status line keeps to what an action did, and
    // the files stay unless the render they describe was refused. The
    // preview's refusal changes only when a preview answers ("" is its
    // success); an action's shows over it and leaves it as it was.
    if (ofPreview || text.empty()) previewRefusal_ = text;
    refusalText_ = std::move(text);
    refusalOfPreview_ = ofPreview && !refusalText_.empty();
    if (diagnostic_) diagnostic_->setText(refusalText_);
    if (refusalText_.empty()) return;
    if (ofPreview) {
        previewText_.clear();
        if (previewBlock_) previewBlock_->setText("");
    }
    setStatus("");
}

void RenderDialog::setStatus(std::string text) {
    statusOfPreview_ = false;
    statusText_ = views::objectNames(shown(), text);
    if (status_) status_->setText(statusText_);
}

void RenderDialog::actionDone(std::string text) {
    setStatus(std::move(text));
    // The red line goes back to the preview's refusal, if any: Render is still
    // refused until a preview succeeds.
    if (refusalText_.empty() || refusalOfPreview_) return;
    refusalText_ = previewRefusal_;
    refusalOfPreview_ = !previewRefusal_.empty();
    if (diagnostic_) diagnostic_->setText(refusalText_);
}

void RenderDialog::showFolder() {
    std::string path = app_.rendersDir().generic_string();
    if (const auto home = paths::home(); !home.empty()) {
        const std::string prefix = home.generic_string() + "/";
        if (path.starts_with(prefix)) path = "~/" + path.substr(prefix.size());
    }
    folderText_ = path;
    if (folder_) folder_->setText(path);
    root_.damageAll();
    edited();  // the preview's paths change with it
}

// ------------------------------------------------------------------ presets

Status RenderDialog::loadPreset(const std::string& name) {
    auto list = commands_.tryRun("render.preset.list");
    if (!list) return std::move(list).error();
    for (const auto& preset : json::items(*list, "presets")) {
        if (json::text(preset, "name") != name) continue;
        if (const json::Value* damaged = preset.find("damaged")) {
            // Refused as render.preset.load {name} would refuse it, and in
            // use, so that the dropdown shows it and Delete preset removes it.
            presetName_ = name;
            const std::string path = json::text(*damaged, "path");
            return Error(json::text(*damaged, "code"), "the preset file cannot be read",
                         path.empty() ? "/args/name" : path,
                         "delete it, or save a preset under its name");
        }
        json::Value args = *preset.find("settings");
        if (!args.size()) args["source"] = settings_.sourceName();
        // One the settings refuse (a file edited by hand) leaves them as they were.
        if (Status loaded = load(args, false); !loaded) return loaded;
        presetName_ = name;
        edited(true);
        // Done first: a refusal of the list, below, outlasts it.
        actionDone("loaded preset " + name + "; Render writes it to the project");
        refreshPresets();
        return {};
    }
    return Error("render.preset_unknown", "no preset " + name, "/name",
                 "choose one from the Preset list");
}

Status RenderDialog::savePreset(const std::string& name) {
    SUPPLE_TRY(
        commands_.tryRun("render.preset.save",
                         json::Value::object({{"name", name}, {"settings", presetSettings()}})));
    presetName_ = name;
    rebuild();
    actionDone("saved preset " + name);
    refreshPresets();
    return {};
}

Status RenderDialog::saveAsDefault() {
    SUPPLE_TRY(
        commands_.tryRun("render.preset.save",
                         json::Value::object({{"default", true}, {"settings", presetSettings()}})));
    readDefault();
    actionDone("saved as your default");
    // It repairs a default that could not be read, which every other render
    // command reads: the presets are listed again, and so is the preview.
    refreshPresets();
    if (previewOfDefault_) edited();
    return {};
}

// By value: the caller passes presetName_, which this clears.
Status RenderDialog::deletePreset(std::string name) {
    SUPPLE_TRY(commands_.tryRun("render.preset.delete", json::Value::object({{"name", name}})));
    presetName_.clear();
    rebuild();
    actionDone("deleted preset " + name);
    refreshPresets();
    return {};
}

std::vector<ui::Choice> RenderDialog::presetChoices(std::optional<Error>& refused) const {
    std::vector<ui::Choice> presets{{"", "—"}};
    auto list = commands_.tryRun("render.preset.list");
    if (!list) {
        refused = std::move(list).error();
        return presets;
    }
    for (const auto& preset : json::items(*list, "presets")) {
        const std::string name = json::text(preset, "name");
        // One whose file cannot be read is offered too, so that it can be
        // deleted or saved over.
        presets.push_back({name, name + (preset.find("damaged")          ? " (damaged)"
                                         : json::flag(preset, "factory") ? ""
                                                                         : " (yours)")});
    }
    return presets;
}

void RenderDialog::refreshPresets() {
    std::optional<Error> refused;
    auto choices = presetChoices(refused);
    if (std::ranges::find(choices, presetName_, &ui::Choice::value) == choices.end())
        presetName_.clear();
    if (auto* shown = dynamic_cast<ui::Dropdown*>(root_.find("render.preset"))) {
        shown->setChoices(std::move(choices));
        shown->setValue(presetName_);
    }
    if (!refused) return;
    // Said unless the red line says it already (the preview reads the default
    // too), so that an empty dropdown is never unexplained.
    std::string text = words(*refused, "The presets could not be listed.", RenderAction::Preset);
    if (text != refusalText_) showRefusal(std::move(text));
}

void RenderDialog::choosePreset(const std::string& name) {
    if (name.empty()) {  // "—": none in use, so Delete preset has nothing to delete
        presetName_.clear();
        return refreshPresets();
    }
    if (auto loaded = loadPreset(name); !loaded) {
        showRefusal(words(loaded.error(), "The preset could not be loaded.", RenderAction::Preset));
        refreshPresets();  // the choice did not take
    }
}

void RenderDialog::openPresetName() {
    auto panel = std::make_unique<ui::Dialog>("render.preset.panel", ui::Icon::Save,
                                              "Save render preset", 412, "render.preset.title");
    auto& name =
        panel->body().emplace<ui::TextField>("render.preset.name", presetName_, "Preset name");
    name.layout.height = ui::SizeRule::fixed(36);
    auto save = [this, &name] {
        const std::string chosen = name.text();
        root_.closePopup();
        if (auto saved = savePreset(chosen); !saved)
            showRefusal(
                words(saved.error(), "The preset could not be saved.", RenderAction::Preset));
    };
    name.onSubmit = [save](const std::string&) { save(); };
    panel->confirm(
        "render.preset", [this] { root_.closePopup(); }, "render.preset.ok", "Save", save,
        ui::Icon::Save);
    root_.openPopup(std::move(panel), {}, ui::Placement::Center);
    root_.focus(&name);
    name.selectAll();
}

// ------------------------------------------------------------------ the preview

void RenderDialog::refreshPreview() {
    dirty_ = false;
    previewOfDefault_ = false;
    if (const auto wrong = problem()) return showRefusal(*wrong, true);
    if (aside_ && !refusalOfPreview_)
        previewRefusal_.clear();
    else
        showRefusal("");
    auto reply = commands_.tryRun("render.dry-run", dryRunArguments());
    previewed_ = Clock::now();
    if (reply) return showPreview(*reply);
    const Error& refused = reply.error();
    previewOfDefault_ =
        refused.path == "/args/default" || refused.path.starts_with("/args/default/");
    performance_.refused();
    if (asHeard_) asHeard_->setText("");
    if (renderButton_) renderButton_->setText("Render");
    showRefusal(words(refused), true);
}

void RenderDialog::showPreview(const json::Value& reply) {
    const RenderPreview files = renderPreview(reply);
    previewText_ = files.lines;
    if (previewBlock_) previewBlock_->setText(previewText_);
    if (performs()) performance_.answered(reply);
    if (captureRange_) captureRange_->setText(performance_.rangeLine());
    if (asHeard_) asHeard_->setText(performance_.asHeard());
    if (root_.find("render.length")) {
        const RenderSpan span = renderSpan(app_, shown(), settings());
        if (auto* overview = dynamic_cast<RangeStrip*>(root_.find("render.overview")))
            overview->setRange(span.startSec, span.endSec);
        for (const auto& [id, text] : {std::pair{"render.start.time", timeText(span.startSec)},
                                       {"render.end.time", timeText(span.endSec)},
                                       {"render.length", span.duration()}})
            if (auto* label = dynamic_cast<ui::Label*>(root_.find(id))) label->setText(text);
    }
    if (!aside_ || statusOfPreview_ || (statusText_.empty() && refusalText_.empty())) {
        setStatus(filesText(files.files));
        statusOfPreview_ = true;
    }
    if (renderButton_) renderButton_->setText("Render " + filesText(files.files));
    root_.damageAll();
}

// ------------------------------------------------------------------ rendering

void RenderDialog::run() {
    if (job_.running()) return showRefusal(kBusy);
    follow();
    if (ask_) {
        if (const auto wrong = problem()) return showRefusal(*wrong);
        json::Value args = dryRunArguments();
        args["if_exists"] = "overwrite";
        auto reply = commands_.tryRun("render.dry-run", std::move(args));
        if (!reply) return showRefusal(words(reply.error()), true);
        std::vector<std::string> existing;
        for (const auto& file : json::items(*reply, "files"))
            if (json::flag(file, "exists")) existing.push_back(fileName(json::text(file, "path")));
        if (!existing.empty()) return openExisting(existing);
    }
    if (ready()) start(command(), renderArguments());
}

void RenderDialog::openExisting(const std::vector<std::string>& existing) {
    const bool one = existing.size() == 1;
    auto panel = std::make_unique<ui::Dialog>(
        "render.exists.panel", ui::Icon::Warning,
        one ? "This file already exists" : "These files already exist", 504, "render.exists.title");
    panel->bodyLimit = 320;
    std::string names;
    for (const auto& name : existing) names += (names.empty() ? "" : "\n") + name;
    panel->body().emplace<ui::TextBlock>("render.exists.list", names, ui::Font::Mono, "small",
                                         "ink");
    auto& buttons = panel->actions();
    auto& cancel = buttons.emplace<ui::Button>("render.exists.cancel", "Cancel",
                                               [this] { root_.closePopup(); });
    buttons.emplace<ui::Node>("render.exists.space").layout.width = ui::SizeRule::fraction();
    for (const auto& [id, label, ifExists] :
         {std::tuple{"render.exists.skip", one ? "Skip file" : "Skip files", "skip"},
          std::tuple{"render.exists.overwrite", "Overwrite", "overwrite"}})
        buttons.emplace<ui::Button>(id, label, [this, choice = std::string(ifExists)] {
            root_.closePopup();
            if (!ready()) return;
            json::Value args = renderArguments();
            args["if_exists"] = choice;
            start(command(), std::move(args));
        });
    root_.openPopup(std::move(panel), {}, ui::Placement::Center);
    root_.focus(&cancel);
}

void RenderDialog::start(const std::string& command, json::Value args) {
    mixing_ = false;
    auto reply = job_.start(command, std::move(args));
    if (!reply) return showRefusal(words(reply.error()), true);
    resultsOf_.clear();
    if (page_) resultsOf_.push_back(app_.versions().pin(shown().version));
    if (*reply) return showResults(**reply, false);
    resultFiles_.clear();
    setStatus("rendering…");
    if (resultsBlock_) resultsBlock_->setText("");
}

void RenderDialog::mixJob() {
    const Notices& notices = commands_.notices();
    if (job_.running()) return notices.error(kBusy);
    auto reply = job_.start("render.mix", json::Value::object());
    if (!reply) return notices.error("Mix: " + words(reply.error()));
    mixing_ = job_.running();
    if (mixing_) notices.say("Mixing…");
}

void RenderDialog::pollJob() {
    const CommandJob::Progress progress = job_.poll();
    const Notices& notices = commands_.notices();
    if (progress.state == State::Running) {
        if (!progress.fraction) return;
        if (mixing_)
            notices.say("Mixing…" + percent(*progress.fraction));
        else
            setStatus("rendering…" + percent(*progress.fraction));
        return;
    }
    const bool mixed = std::exchange(mixing_, false);
    if (progress.state == State::Failed) {
        const std::string text = words(*progress.error);
        return mixed ? notices.error("Mix failed: " + text) : showRefusal(text);
    }
    const bool cancelled = progress.state == State::Cancelled;
    showResults(progress.result, cancelled);
    if (mixed)
        notices.say(resultFiles_.empty() ? "Mix: no file written"
                                         : "Mixed → " + resultFiles_.front());
    if (!cancelled && !resultFiles_.empty() && preferences_.values().renderOpenFolder)
        dialogs_.reveal(std::filesystem::path(resultFiles_.front()).parent_path());
}

void RenderDialog::showResults(const json::Value& reply, bool cancelled) {
    RenderedFiles rendered = renderedFiles(reply);
    resultFiles_ = std::move(rendered.paths);
    results_ = std::move(rendered.files);
    std::string status =
        (cancelled ? "cancelled; " : "") + filesText(resultFiles_.size()) + " rendered";
    // Last capture: from the render's own reply, whose range can differ from
    // the dry run's while the capture runs.
    if (performs())
        if (const auto heard = performance_.heard(reply)) {
            status += heard->all ? ", as heard" : ", not as heard";
            rendered.lines = heard->line + "\n" + rendered.lines;
        }
    setStatus(status);
    refreshQueueButton();
    if (resultsBlock_) resultsBlock_->setText(rendered.lines);
    if (resultsRow_) {
        root_.releaseWithin(resultsRow_);
        resultsRow_->clear();
        // One file picker and its actions, however many files there are.
        if (!resultFiles_.empty()) {
            std::vector<ui::Choice> files;
            for (std::size_t i = 0; i < resultFiles_.size(); ++i)
                files.push_back({std::to_string(i), fileName(resultFiles_[i])});
            auto& pick =
                resultsRow_->emplace<ui::Dropdown>("render.result.file", std::move(files), "0");
            pick.layout.width = ui::SizeRule::fraction();
            auto& actions =
                resultsRow_->emplace<ui::Button>("render.result.actions", "File actions…");
            actions.onClick = [this, &pick, &actions] {
                openResultMenu(std::stoul(pick.value()), actions.bounds());
            };
        }
        root_.relayout();
    }
    root_.damageAll();
    edited();  // the next preview finds the files there
    aside_ = true;
}

void RenderDialog::clearResults() {
    resultFiles_.clear();
    results_.clear();
    resultsOf_.clear();
    if (resultsBlock_) resultsBlock_->setText("");
    if (!resultsRow_) return;
    root_.releaseWithin(resultsRow_);
    resultsRow_->clear();
}

void RenderDialog::openResultMenu(std::size_t index, const ui::Rect& anchor) {
    if (index >= results_.size()) return;
    const json::Value file = results_[index];
    const std::filesystem::path folder =
        std::filesystem::path(json::text(file, "path")).parent_path();
    const std::int64_t version = json::integer(file, "version");
    const auto* kept =
        version > 0 ? app_.versions().version(static_cast<std::uint64_t>(version)) : nullptr;
    root_.openMenu("render.result.menu",
                   {{.label = "Open folder", .run = [this, folder] { dialogs_.reveal(folder); }},
                    {.label = "Add to project", .run = [this, file] { addResult(file); }},
                    {.label = "Branch from this version",
                     .run = [this, version] { branchFrom(version); },
                     .enabled = kept && !kept->replaced}},
                   anchor);
}

void RenderDialog::addResult(const json::Value& file) {
    if (!onImport) return;
    onImport(
        {json::text(file, "path")}, {}, json::number(file, "start_beat"),
        [this](const Status& added) {
            if (added)
                actionDone("added to the project");
            else
                showRefusal(words(added.error(), "The render could not be added to the project.",
                                  RenderAction::AddToProject));
        });
}

void RenderDialog::branchFrom(std::int64_t version) {
    const std::string stem = "from-v" + std::to_string(version);
    for (int n = 1; n < 100; ++n) {
        const std::string name = n > 1 ? stem + "-" + std::to_string(n) : stem;
        auto made = commands_.tryRun("branch.create",
                                     json::Value::object({{"name", name}, {"version", version}}));
        if (made) return actionDone("switched to branch " + name);
        if (made.error().code != "branch.exists")
            return showRefusal(words(made.error(), "The branch could not be made."));
    }
}

// ------------------------------------------------------------------ the queue

void RenderDialog::addToQueue() {
    if (!ready()) return;
    json::Value args = renderArguments();
    args.asObject().erase("analyze");
    auto entry = json::Value::object({{"command", command()}, {"args", std::move(args)}});
    // A performance says what it plays in the list; the engine stores what it
    // resolves to now, so later launches do not change it.
    if (performs())
        entry["label"] = std::string(settings_.sourceName()) + " · " + performance_.queueName();
    auto queued = commands_.tryRun("render.queue.add", std::move(entry));
    if (!queued) return showRefusal(words(queued.error(), "The render could not be queued."));
    actionDone("queued " + json::text(*queued, "label"));
    refreshQueueButton();
}

void RenderDialog::refreshQueueButton() {
    if (!queueButton_) return;
    const std::size_t n = app_.renders().queue().size();
    queueButton_->setText(n ? "Queue (" + std::to_string(n) + ")" : "Queue");
}

void RenderDialog::runQueue() {
    if (job_.running()) return showRefusal(kBusy);
    std::vector<std::shared_ptr<const model::Session>> queued;
    for (const auto& q : app_.renders().queue()) queued.push_back(q.pin);
    start("render.queue.run", json::Value::object());
    if (!job_.running()) return;
    if (page_) resultsOf_ = std::move(queued);
    setStatus("rendering the queue…");
}

void RenderDialog::removeFromQueue(json::Value args, bool all) {
    auto removed = commands_.tryRun("render.queue.remove", std::move(args));
    root_.closePopup();
    refreshQueueButton();
    if (!removed)
        showRefusal(words(removed.error()));
    else if (all)
        actionDone("queue cleared");
    else
        openQueue();
}

void RenderDialog::openQueue() {
    auto panel = std::make_unique<ui::Dialog>("render.queue.panel", ui::Icon::Layers,
                                              "Render queue", 562, "render.queue.title");
    panel->bodyLimit = 388;
    panel->header()
        .emplace<ui::Button>("render.queue.close", "Close", [this] { root_.closePopup(); })
        .symbol(ui::Icon::Close);
    auto& list = panel->body().emplace<QueueList>();
    const auto& queue = app_.renders().queue();
    if (queue.empty()) {
        list.emplace<ui::Section>("render.queue.empty", "No renders queued", ui::Icon::Export);
        list.emplace<ui::TextBlock>(
            "render.queue.info",
            "Use Add to queue to save a render with the current settings and project version.",
            ui::Font::Ui, "small", "ink-quiet");
    }
    std::size_t count = 0;
    for (const auto& q : queue) {
        const std::string prefix = "render.queue." + q.id;
        auto& head = list.emplace<ui::CommandRow>(prefix, 32);
        head.emplace<ui::Label>(prefix + ".id", q.id, ui::Font::Mono, "small", "accent")
            .layout.width = ui::SizeRule::fixed(36);
        auto& name = head.emplace<ui::Label>(prefix + ".title", q.label, ui::Font::UiBold);
        name.layout.width = ui::SizeRule::fraction();
        name.hint.name = q.label;
        if (const std::string version = "v" + std::to_string(q.version);
            q.label.find(version) == std::string::npos)
            head.emplace<ui::Label>(prefix + ".version", version, ui::Font::Mono, "small",
                                    "ink-quiet");
        if (q.branch != app_.versions().branch())
            head.emplace<ui::Label>(prefix + ".branch", "Branch " + q.branch, ui::Font::Ui,
                                    "caption", "ink-quiet");
        head.emplace<ui::Button>(
                prefix + ".remove", "Remove " + q.id,
                [this, id = q.id] { removeFromQueue(json::Value::object({{"id", id}}), false); })
            .symbol(ui::Icon::Trash);
        std::string names;
        if (q.files.isArray())
            for (const json::Value& file : q.files.asArray())
                if (file.isString()) {
                    names += (names.empty() ? "" : "\n") + fileName(file.asString());
                    ++count;
                }
        if (!names.empty())
            list.emplace<ui::TextBlock>(prefix + ".files", names, ui::Font::Mono, "small",
                                        "ink-quiet")
                .layout.padding = {42, 0, 4, 8};
    }
    auto& buttons = panel->actions();
    auto& clear = buttons.emplace<ui::Button>("render.queue.clear", "Clear queue", [this] {
        removeFromQueue(json::Value::object({{"all", true}}), true);
    });
    clear.quiet = true;
    clear.enabled = !queue.empty();
    auto& total = buttons.emplace<ui::Label>("render.queue.total", filesText(count), ui::Font::Ui,
                                             "small", "ink-quiet");
    total.align = ui::kRight | ui::kMiddle;
    total.layout.width = ui::SizeRule::fraction();
    auto& go = buttons.emplace<ui::Button>("render.queue.run", "Render all", [this] {
        root_.closePopup();
        runQueue();
    });
    go.enabled = !queue.empty();
    go.icon = ui::Icon::Export;
    go.primary = true;
    root_.openPopup(std::move(panel), {}, ui::Placement::Center);
}

}  // namespace supple::gui
