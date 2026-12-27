// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "music/music_editor.h"

#include <SDL3/SDL_keycode.h>
#include <algorithm>
#include <utility>

#include "music/music_inside.h"
#include "music/music_keyboard.h"
#include "music/music_phrase.h"
#include "music/music_scores.h"
#include "music/music_transfer.h"
#include "music/music_widgets.h"
#include "supple/ui/dialog.h"
#include "supple/ui/text_area.h"
#include "supple/ui/text_field.h"
#include "supple/ui/widgets.h"

namespace supple::gui {
namespace {
using namespace music_ui;

// Every music job is a UI-origin command run in job mode.
auto execute(UiCommands& commands) {
    return [&commands](std::string command, json::Value args) {
        return commands.tryRun(command, std::move(args), kOrigin);
    };
}
}  // namespace

MusicEditor::MusicEditor(FloatingPanel& panel, AppActions& actions,
                         const views::Selection& selection)
    : panel_(panel),
      actions_(actions),
      commands_(actions.commands()),
      app_(commands_.app()),
      selection_(selection),
      scores_(std::make_unique<MusicScores>(*this)),
      transfer_(std::make_unique<MusicTransfer>(*this)),
      jobs_(commands_.dispatcher().jobs(), execute(commands_), [this] { return revision_; },
            {[this] { return app_.audition().reserve(); },
             [this](std::uint64_t ticket) { return app_.audition().current(ticket); }}),
      trace_(commands_.dispatcher().jobs(), execute(commands_)) {
    actions.addUi("ui.music.new", "Item: new music code", [this, &actions] {
        const auto [position, length] = range ? range() : std::pair{0., 4.};
        if (auto done = create(selectedTrack(), position, length); !done)
            actions.commands().notices().error(done.error());
    });
    actions.addUi("ui.music.resume", "Item: resume music draft", [this] {
        if (draft_.dirty || publishing()) {
            if (auto s = show(); !s) actions_.commands().notices().error(s.error());
        } else
            actions_.invoke("ui.music.new");
    });
    sourceActions();
    instrumentAction();
    actions.addUi("ui.music.open_instrument", "File: open instrument…",
                  [this] { chooseNewInstrument(); });
    actions.addUiFor("ui.music.automate", "Envelope: draw with music code", "env",
                     [this](const Value& v) -> Status {
                         const auto [pos, length] = range ? range() : std::pair{0., 4.};
                         if (v.isString()) {
                             if (auto id = model::Id::parse(v.asString()))
                                 return draw(*id, pos, length);
                             return Error("gui.music", "Choose a mixer envelope or a drawing.");
                         }
                         std::optional<model::Id> first;
                         const auto selected = selectedTrack();
                         for (const auto& e : app_.head().envelopes) {
                             const auto& env = *e.value;
                             if (!model::mixerEnvelope(env.target) ||
                                 model::switchEnvelope(env.target) || env.points.empty())
                                 continue;
                             if (selected && env.target.object == selected)
                                 return draw(e.id, pos, length);
                             if (!first) first = e.id;
                         }
                         if (first) return draw(*first, pos, length);
                         return Error("gui.music", "Show a volume or pan lane with a point first.");
                     });
    actions.addUiFor("ui.music.edit", "Item: edit music code", "item",
                     [this](const Value& v) -> Status {
                         if (v.isString()) return open(v.asString());
                         for (model::Id item : selection_.items())
                             if (open(item.str())) return {};
                         if (draft_.dirty) return show();
                         return Error("gui.music", "select an item with music code to edit");
                     });
}

MusicEditor::~MusicEditor() {
    panel_.close();
    cancelTrace();
    cancel();
}

std::optional<model::Id> MusicEditor::selectedTrack() const {
    for (model::Id id : selection_.tracks()) {
        const auto* track = app_.head().tracks.find(id);
        if (track && track->type == model::StripType::Channel) return id;
    }
    return {};
}

music_draft::Song MusicEditor::song() const {
    return {app_.head(), app_.projectGeneration(), app_.versions().branch()};
}

Result<MusicEditor::Draft> MusicEditor::read(const std::string& item) {
    const auto id = model::Id::parse(item);
    const bool gesture = id && id->kind == model::Kind::AutoItem;
    auto result = commands_.tryRun(
        "music.get", Value::object({{gesture ? "automation_item" : "item", item}}), kOrigin);
    if (!result) return result.error();
    auto& recipe = (*result)["recipe"];
    Draft d;
    d.project = app_.projectGeneration();
    d.branch = app_.versions().branch();
    if (gesture) {
        d.drawing = id;
        d.recipeHash = str(*result, "recipe_hash");
        d.env = model::Id::parse(str(*result, "env"));
        d.base = app_.head().autoItems.entry(*id)->value;
    } else {
        d.track = model::Id::parse(str(*result, "track"));
        d.item = id;
        d.take = model::Id::parse(str(*result, "take"));
    }
    d.name = str(*result, "name");
    d.source = str(recipe, "source");
    if (recipe.find("input")) d.input = "saved:" + (gesture ? item : d.take->str());
    if (recipe.find("part")) d.part = "saved:" + (gesture ? item : d.take->str());
    d.length = number(recipe["length"].asDouble());
    d.seed = std::to_string(recipe["seed"].asInt());
    d.position = (*result)["position"].asDouble();
    d.modified = (*result)["modified"].asBool();
    if (const auto* keep = result->find("can_keep_edits")) {
        d.midiHash = str(*result, "midi_hash");
        d.canKeep = keep->asBool();
        d.keepEdits = d.modified && d.canKeep;
    }
    if (const auto* list = recipe.find("controls"))
        for (const auto& c : list->asArray())
            if (c.find("initial")->asDouble() != c.find("value")->asDouble() ||
                (c.find("retained") && c.find("retained")->asBool()))
                d.values.emplace(str(c, "name"), c.find("value")->asDouble());
    return d;
}

Status MusicEditor::readExamples() {
    if (!examples_.empty()) return {};
    auto result = commands_.tryRun("music.examples", Value::object(), kOrigin);
    if (!result) return result.error();
    const auto list = [&](const char* key) {
        std::vector<Example> out;
        for (const auto& e : (*result)[key].asArray())
            out.push_back({str(e, "name"), str(e, "about"), str(e, "source")});
        return out;
    };
    examples_ = list("examples");
    gestures_ = list("gestures");
    return {};
}

Status MusicEditor::create(std::optional<model::Id> track, double position, double length) {
    if (publishing()) return show();
    if (draft_.dirty) {
        SUPPLE_TRY(show());
        if (valid() && !draft_.env && !draft_.pinned() && track == draft_.track &&
            position == draft_.position)
            return {};
        auto move = [this, track, position] {
            auto copy = draft_;
            music_draft::moveToProject(copy, app_.projectGeneration(), app_.versions().branch());
            copy.track = track;
            copy.position = position;
            copy.modified = false;
            load(std::move(copy), true);
        };
        auto start = [this, track, position, length] {
            replace([this, track, position, length] {
                draft_.dirty = false;
                if (auto s = create(track, position, length); !s) status(s.error().message);
            });
        };
        popup(*w_.menu, {menuEntry("Continue original draft", [] {}),
                         menuEntry("Move draft here", std::move(move), !draft_.env),
                         menuEntry("Discard and start here…", std::move(start))});
        return {};
    }
    SUPPLE_TRY(readExamples());
    const auto& first = examples_.front();
    Draft d;
    d.track = track;
    d.project = app_.projectGeneration();
    d.branch = app_.versions().branch();
    d.position = std::max(0., position);
    d.length = number(length);
    d.source = first.source;
    d.name = first.name;
    load(std::move(d));
    return show();
}

Status MusicEditor::open(const std::string& item, std::optional<double> at) {
    auto d = read(item);
    if (!d) return d.error();
    if (publishing() ||
        (draft_.dirty && draft_.item == d->item && draft_.drawing == d->drawing && valid()))
        return show();
    if (draft_.dirty) {
        SUPPLE_TRY(show());
        const auto project = d->project;
        const auto branch = d->branch;
        replace([this, item, project, branch, at] {
            if (app_.projectGeneration() != project || app_.versions().branch() != branch)
                return status("The song changed. Choose the score again.");
            auto now = read(item);
            if (!now) return status(now.error().message);
            load(std::move(*now));
            locate_ = at;
        });
        return {};
    }
    load(std::move(*d));
    locate_ = at;
    return show();
}

void MusicEditor::load(Draft draft, bool keepFile) {
    stop();
    showCode();
    strike_ = {Action::Preview};
    ++revision_;
    draft_ = std::move(draft);
    ids_.restart();
    locate_.reset();
    lanes_.forget();
    cover_ = false;
    rackNotes_.reset();
    lane_.reset();
    drawings_ = {};
    if (draft_.env && app_.projectGeneration() == draft_.project) {
        if (auto lane = app_.head().envelopes.entry(*draft_.env)) lane_ = lane->value;
        drawings_ = app_.head().autoItems;
    }
    if (!keepFile) file_ = std::make_shared<LibraryFile>();
    checkedSource_.clear();
    history_.reset(draft_);
    alert_.clear();
    takeRev_ = itemRev_ = sourceRev_ = 0;
    voice_.clear();
    word_.clear();
    conflict_ = !valid();
    version_ = app_.head().version;
    followSources();
    tempo_ = app_.head().timeMap;
    harmony_ = app_.head().contextView;
    sampleRate_ = app_.head().project->sampleRate;
    status_.clear();
    if (!w_.code) return;
    w_.code->setText(draft_.source);
    w_.code->setCaret(0);
    w_.seed->setText(draft_.seed);
    w_.length->setText(draft_.length);
    panel_.root().focus(w_.code);
    showControls({});
    schedule(Clock::now());
}

bool MusicEditor::valid() const {
    return music_draft::valid(draft_, song(),
                              [this](const Instrument& target) { return matches(target); });
}

void MusicEditor::followIds() {
    if (!song().holds(draft_) || !ids_.moved()) return;
    const auto now = [&](model::Id id) {
        ids_.follow(id);
        return id;
    };
    music_draft::rename(draft_, now);
    history_.apply(draft_, [&](music_draft::Sources& x) { music_draft::rename(x, now); }, true);
    if (rackNotes_) ids_.follow(rackNotes_->module);
    takeRev_ = itemRev_ = sourceRev_ = 0;
    panel_.root().closeMenus();
}

void MusicEditor::follow() {
    followIds();
    const auto& s = app_.head();
    const bool invalid = !valid();
    if (invalid == conflict_ && s.version == version_) return;
    const bool changedTarget = invalid != conflict_;
    conflict_ = invalid;
    version_ = s.version;
    if (conflict_) {
        showCode();
        if (!publishing()) stop();
        return refresh();
    }
    bool recheck = changedTarget || tempo_ != s.timeMap || harmony_ != s.contextView ||
                   sampleRate_ != s.project->sampleRate;
    tempo_ = s.timeMap;
    harmony_ = s.contextView;
    sampleRate_ = s.project->sampleRate;
    if (draft_.env) recheck |= followLane();
    if (draft_.instrument) draft_.track = model::trackOfFx(s, draft_.instrument->fx);
    if (draft_.item) {
        const auto& item = *s.items.entry(*draft_.item);
        const auto& take = *s.takes.entry(*draft_.take);
        const auto* source = take.value->source ? s.midi.entry(*take.value->source) : nullptr;
        const auto sourceRev = source ? source->rev : 0;
        // Faders and unrelated edits never serialize a recipe or hash MIDI.
        if (item.rev != itemRev_ || take.rev != takeRev_ || sourceRev != sourceRev_) {
            auto info = read(draft_.item->str());
            if (info) {
                const auto followed = music_draft::followItem(draft_, *info);
                recheck |= followed.recheck || (takeRev_ && takeRev_ != take.rev);
                if (followed.midi) lanes_.withdrawReset();
            }
            itemRev_ = item.rev;
            takeRev_ = take.rev;
            sourceRev_ = sourceRev;
        }
    }
    recheck |= followSources();
    if (recheck && !publishing()) schedule(Clock::now());
    refresh();
}

std::string MusicEditor::draftKey() const {
    if (publishing()) return "writing:" + jobId() + ":" + std::to_string(revision_);
    return draft_.dirty ? (draft_.env ? "drawing-" : "music-") + std::to_string(revision_)
                        : std::string();
}
std::string MusicEditor::jobId() const {
    for (const MusicSheet* list :
         {static_cast<MusicSheet*>(scores_.get()), static_cast<MusicSheet*>(transfer_.get())})
        if (!list->jobId().empty()) return list->jobId();
    return jobs_.running() ? jobs_.id() : trace_.id();
}
bool MusicEditor::publishing() const {
    if (scores_->writing() || transfer_->writing()) return true;
    const auto* job = jobs_.active();
    return job && music_requests::publishes(job->request.action);
}

void MusicEditor::status(std::string message) {
    status_ = std::move(message);
    refresh();
}

bool MusicEditor::auditioning(bool phraseOnly) const {
    const Request* pending = nullptr;
    const auto* job = jobs_.active();
    if (job && job->preview)
        pending = &*job->preview;
    else if (job && job->request.action == Action::Preview)
        pending = &job->request;
    else if (!playing_.empty())
        pending = &audition_;
    return pending && (!phraseOnly || (pending->key < 0 && !pending->event));
}

void MusicEditor::jump(int line, int column) {
    showCode();
    const auto pos = sourceOffset(draft_.source, line, column);
    panel_.root().focus(w_.code);
    w_.code->setCaret(std::min(pos, draft_.source.size()));
}

void MusicEditor::replace(std::function<void()> change) {
    if (w_.code && !w_.code->adjusting()) panel_.root().focus(w_.code);
    if (!draft_.dirty) return change();
    auto confirm = std::make_unique<ui::Dialog>("music.confirm", ui::Icon::Warning,
                                                "Discard this draft?", 432);
    label(confirm->body(), "music.confirm.about",
          "The project does not include your draft changes.")
        .layout.height = SizeRule::fixed(30);
    auto& buttons = confirm->actions().emplace<ui::Node>("music.confirm.buttons");
    buttons.layout.dir = Dir::Row;
    buttons.layout.gap = 8;
    buttons.layout.align = ui::Layout::Align::Center;
    buttons.emplace<ui::Node>("music.confirm.gap");
    auto& keep =
        button(buttons, "music.keep", "Keep editing", [this] { panel_.root().closePopup(); });
    const auto revision = revision_;
    button(buttons, "music.discard", "Discard draft", [this, change = std::move(change), revision] {
        panel_.root().closePopup();
        if (revision == revision_ && !publishing()) change();
    }).setTextColor("armed");
    panel_.root().openPopup(std::move(confirm), w_.menu->bounds(), ui::Placement::Center);
    panel_.root().focus(&keep);
}

void MusicEditor::setSource(std::string text, std::string title) {
    if (!w_.code || publishing()) return;
    remember();
    file_ = std::make_shared<LibraryFile>();
    draft_.values.clear();
    draft_.name = std::move(title);
    draft_.source = std::move(text);
    showProgram();
}

void MusicEditor::showProgram() {
    showCode();
    w_.seed->setText(draft_.seed);
    w_.length->setText(draft_.length);
    w_.code->setText(draft_.source);
    w_.code->setCaret(0);
    panel_.root().focus(w_.code);
    voice_.clear();
    word_.clear();
    showControls({});
    changed();
    schedule(Clock::now());
}

const model::RackModule* MusicEditor::rackNotes() const {
    return conflict_ ? nullptr : music_draft::notesModule(app_.head(), draft_, rackNotes_);
}

void MusicEditor::fresh() {
    draft_.dirty = false;
    panel_.close();
    draft_ = {};
    ids_.restart();
    rackNotes_.reset();
}

bool MusicEditor::mixing() const {
    if (draft_.env) return true;
    return !draft_.instrument && mix_;
}

bool MusicEditor::readsPressure() const {
    const auto& keyboards = check_.instrumentKeyboard;
    if (!keyboards) return false;
    const auto voice = keyboards->find(voice_);
    return voice != keyboards->end() && voice->second.pressure.value_or(false);
}

void MusicEditor::pressKey(int level) {
    follow();
    if (!w_.pressure || !w_.pressure->visibleInTree() || !w_.pressure->enabled || conflict_ ||
        publishing() || !readsPressure())
        return;
    pressure_ = std::clamp(level, 0, 127);
    w_.pressure->setText("Pressure " + std::to_string(pressure_));
    // As with Hold, changing the test key never replaces a selected
    // written note or its pending draft edit.
    if (!strike_.event) w_.keys->onPlay(w_.keys->selected(), w_.keys->touch());
}

void MusicEditor::cancel() {
    auto cancelled = jobs_.cancel();
    if (!cancelled) return;
    // A completion can already be queued for this frame, including a preview
    // which won the device slot. Pick up its label so Stop still owns it.
    const auto& r = cancelled->job.request;
    if (r.action == Action::Preview) {
        if (inspecting() && !r.stage.empty()) inspector_.inside().interrupted();
        status_.clear();
        if (cancelled->result) playing_ = str(*cancelled->result, "audition");
    }
}

void MusicEditor::stop() {
    if (!publishing()) cancel();
    if (!playing_.empty() && app_.audition().status().path == playing_)
        (void)commands_.tryRun("audition.stop", Value::object(), kOrigin);
    playing_.clear();
    animation_.reset();
    if (w_.phrase) w_.phrase->setPlayhead(-1);
    if (inspecting()) inspector_.inside().playhead(-1);
    resumeCheck();
    refresh();
}

bool MusicEditor::shortcut(const ui::KeyEvent& e) {
    if (auto* list = sheet()) return list->key(e);
    if (w_.code && w_.code->adjusting()) return false;  // the area owns Escape and editing keys
    if (panel_.root().focused() == w_.readings && (e.key == SDLK_Z || e.key == SDLK_Y))
        return false;
    if (!(e.mods & ui::kCtrl) || (e.mods & ui::kAlt)) return false;
    if (e.key == SDLK_Z || e.key == SDLK_Y) {
        restore(e.key == SDLK_Y || (e.mods & ui::kShift));
        return true;
    }
    if (e.key == SDLK_RETURN || e.key == SDLK_KP_ENTER) {
        if (!e.repeat) {
            panel_.root().focus(inspecting() ? inspector_.inside().list()
                                             : w_.code);  // commit any active numeric field
            request({Action::Preview});
        }
        return true;
    }
    return false;
}

int MusicEditor::eventLine(int event) const {
    const auto* note = writtenNote(event);
    return note ? note->line : 0;
}

void MusicEditor::replayTune(Request r) {
    if ((mix_ && !draft_.instrument) || loop_ || draft_.env) r = {Action::Preview};
    strike_ = r;
    if (!app_.engine()) return;
    r.tuning = true;
    request(std::move(r));
}

void MusicEditor::remember() {
    if (w_.code) history_.remember(draft_, file_, w_.code->caret());
}
void MusicEditor::restore(bool redo) {
    if (!w_.code) return;
    panel_.root().focus(inspecting() ? inspector_.inside().list() : w_.code);
    const auto* next = history_.next(redo);
    if (!next) return;
    if (next->content.source != draft_.source) showCode();
    const auto edit = *history_.restore(redo, draft_, file_, w_.code->caret());
    if (edit.lengthChanged) cover_ = false;
    w_.code->setText(draft_.source);
    w_.code->setCaret(edit.caret);
    w_.length->setText(draft_.length);
    w_.seed->setText(draft_.seed);
    changed();
    schedule(Clock::now());
    if (edit.tune && (edit.tune->event || edit.tune->key >= 0)) replayTune(*edit.tune);
}

void MusicEditor::changed() {
    locate_.reset();
    ++revision_;
    emptyWrite_ = false;
    alert_.clear();
    draft_.dirty = history_.dirty(draft_);
    schedule(Clock::now() + std::chrono::milliseconds(180));
}
void MusicEditor::schedule(Clock::time_point when) {
    ++checkRevision_;
    clearWordEdit();
    cancelTrace();
    if (draft_.source != checkedSource_) {
        strike_ = {Action::Preview};
        showCode();
    }
    if (inspecting()) inspector_.inside().pending(true);
    // A tempo change needs another check of the score. It cannot
    // invalidate an independent instrument currently being opened.
    const auto* job = jobs_.active();
    const bool opening =
        job && (job->request.action == Action::OpenFile || job->request.action == Action::OpenFx) &&
        jobs_.current(*job);
    if (!publishing() && !opening) cancel();
    checked_ = false;
    status_.clear();
    const bool blank = draft_.source.empty();
    due_ = conflict_ || blank ? std::nullopt : std::optional(when);
    if (w_.code) {
        w_.code->setMarks({});
        if (blank || conflict_ || checkedSource_.empty())
            w_.phrase->setScore({});
        else
            w_.phrase->setPending(true);
        w_.summary->setText(conflict_ ? "Not checked" : blank ? "Start a score" : "Checking…");
        w_.cost->setText({});
        if (blank)
            status_ = draft_.env
                          ? "Try curve(0, base(0)) or choose Examples to start a drawing."
                          : "Try note(0, 'C4', 1) or choose Examples to hear a complete phrase.";
    }
    refresh();
}

void MusicEditor::resumeCheck() {
    if (w_.code && !checked_ && !conflict_ && !jobs_.running() && !draft_.source.empty() && !due_)
        due_ = Clock::now();
}

void MusicEditor::request(Request r) {
    if (publishing() || !w_.code) return;
    follow();
    if (conflict_ || draft_.source.empty()) return;
    if (!r.stage.empty()) {
        if (!checked_ || !inspecting() || !inspector_.inside().comparing(r.stage)) return;
        if (measuringTrial()) cancelTrace();
    } else if (inspecting()) {
        inspector_.inside().leave();
    }
    if (draft_.instrument && r.action == Action::Write) r.action = Action::Revise;
    // Controls, seed and song context can all switch between a report, a
    // single instrument and a phrase. Only a current check can pick a key.
    if (!checked_ && (!r.tap.empty() || !r.without.empty())) return;
    if (!checked_ && r.action == Action::Preview) {
        alert_.clear();
        due_.reset();
        if (!jobs_.running() || jobs_.active()->request.action != Action::Check) {
            cancel();
            run({Action::Check});
        }
        if (auto* check = jobs_.active()) {
            check->preview = r;
            jobs_.reserve();
            refresh();
        }
        return;
    }
    if (r.tuning) {
        const auto& kind = check_.kind;
        if (kind == "analysis") return;
        // The edit may have changed the number of notes or the key map.
        if (kind != "audio" || (r.event && (!r.eventLine || r.eventLine != eventLine(r.event))) ||
            (r.key >= 0 && (voice_.empty() || !w_.keys->mapped(r.key))))
            r = {Action::Preview};
        r.tuning = false;
        strike_ = r;
        w_.phrase->setSelectedEvent(strike_.event);
    }
    if (r.followStrike) {
        if (!inspecting()) return;
        r = strike_;
    }
    // A click may have ended an edit on a field and invalidated the
    // addresses on screen. Never apply one to the replacement graph.
    if ((!r.tap.empty() || !r.without.empty()) && !inspecting()) return;
    if (checked_ && check_.kind == "analysis") {
        if (r.action == Action::Preview) return showReport();
        if (r.action == Action::Write) return;
    }
    // A write owns its own revision immediately, even if a check was in
    // flight. A later edit schedules a new check, never cancels a write.
    if (draft_.instrument && checked_ && voice_.empty() && check_.instruments.size() > 1 &&
        (r.action == Action::Revise || (r.action == Action::Preview && !check_.events)))
        return refresh();
    if (r.action == Action::Write && !draft_.env && rackNotes_ && !rackNotes())
        return status("The rack's Notes module is gone. Choose where the notes go.");
    if (music_view::onlyKeys(facts())) {
        if (r.action == Action::Write) return;
        if (r.action == Action::Preview && r.key < 0) {
            r.key = w_.keys->selected();
            r.velocity = w_.keys->touch();
        }
    }
    if (r.action == Action::Preview && loop_ && r.event == 0 && r.key < 0)
        cancel();
    else
        stop();
    alert_.clear();
    due_.reset();
    run(r);
}

music_requests::Page MusicEditor::page() const {
    music_requests::Page p{draft_, app_.head()};
    if (checked_) p.check = &check_;
    p.voice = voice_;
    p.word = word_;
    p.holdSeconds = holdSeconds_;
    if (readsPressure()) p.pressure = pressure_ / 127.;
    p.rackNotes = rackNotes_;
    p.loop = loop_;
    p.mix = mixing();
    p.cover = cover_;
    p.playhead = locate_;
    return p;
}

bool MusicEditor::fieldsReady() {
    const auto* wrong = music_requests::fieldError(draft_);
    if (!wrong) return true;
    w_.phrase->setScore({});
    w_.summary->setText(wrong->summary);
    if (inspecting()) inspector_.inside().failed(wrong->inspector);
    status(wrong->status);
    return false;
}

void MusicEditor::run(Request r) {
    if (!valid()) return follow();
    if (!fieldsReady()) return;
    if (!r.stage.empty()) inspector_.inside().rendering(r.operation);
    const bool check = r.action == Action::Check;
    start(std::move(r));
    // The first check says where the playhead is in the score.
    if (check) locate_.reset();
}

void MusicEditor::start(Request r) {
    auto next = music_requests::command(page(), r);
    if (!next.status.empty()) status_ = std::move(next.status);
    if (auto started = jobs_.start(next.name, std::move(next.args), {r, {}, draft_}); !started) {
        if (!r.stage.empty()) inspector_.inside().interrupted(started.error().message);
        return fail(cmd::encodeError(started.error(), cmd::ErrorFormat::Rpc), r.action);
    }
    refresh();
}

void MusicEditor::poll() {
    auto finished = jobs_.poll();
    if (!finished) return;
    const auto& job = finished->job;
    const auto action = job.request.action;
    if (!job.request.stage.empty() && inspecting() && !finished->done())
        inspector_.inside().interrupted();
    if (auto error = finished->error()) return fail(*error, action);
    if (finished->done()) {
        const auto* result = finished->result();
        completed(job, result ? *result : Value());
    } else
        status("Cancelled");
    if (action != Action::Check) resumeCheck();
}

void MusicEditor::sync(Clock::time_point now) {
    transfer_->sync();
    scores_->sync();
    if (sheet()) return;
    poll();
    if (!w_.code) return;
    follow();
    if (due_ && now >= *due_ && !jobs_.running()) {
        due_.reset();
        if (!conflict_) run({Action::Check});
    }
    if (checked_ && controls_.overdue()) showControls(check_.controls);
    pollTrace();
    w_.phrase->setLine(inspecting() ? 0 : w_.code->caretLineColumn().first);
    auto* hover = panel_.root().hovered();
    if (hover && !hover->visibleInTree()) hover = nullptr;
    // Keep the just-heard sound and its level under the pointer. The
    // navigation hint is useful until the player starts comparing sounds.
    const bool comparing =
        (inspecting() && inspector_.inside().onChoice(hover) && !audition_.stage.empty()) ||
        (audition_.key >= 0 &&
         (words_.steppingKey(hover) || hover == w_.hold || hover == w_.pressure)) ||
        (audition_.event && words_.steppingNote(hover, strike_.noteWord.has_value()));
    // The pointer is still over Draft after a choice in its menu. The icon's
    // name must not replace what that choice just did.
    const auto hint = comparing || hover == w_.menu              ? std::string()
                      : (hover == w_.keys || hover == w_.phrase) ? panel_.root().hint().name
                      : hover                                    ? hover->hint.name
                                                                 : std::string();
    if (w_.code->adjusting()) {
        const auto [begin, end] = w_.code->selection();
        w_.status->setText(
            w_.code->text().substr(begin, end - begin) +
            "    •    Shift for finer steps    •    Release to apply    •    Escape to cancel");
    } else if (alert_.empty() && !conflict_)
        w_.status->setText(hint.empty() ? w_.status->hint.name : hint);
    if (playing_.empty()) return;
    const auto audition = app_.audition().status();
    if (audition.path != playing_) {
        playing_.clear();
        animation_.reset();
        w_.phrase->setPlayhead(-1);
        if (inspecting()) inspector_.inside().playhead(-1);
        return refresh();
    }
    w_.phrase->setPlayhead(audition.scoreBeat.value_or(-1.));
    if (inspecting()) {
        const bool same = audition_.event == strike_.event && audition_.key == strike_.key &&
                          audition_.noteWord == strike_.noteWord;
        inspector_.inside().playhead(
            same && audition.seconds > 0 ? audition.position / audition.seconds : -1.);
    }
    animation_ = now + std::chrono::milliseconds(25);
}
std::optional<MusicEditor::Clock::time_point> MusicEditor::nextDeadline() const {
    if (!scores_->jobId().empty() || !transfer_->jobId().empty())
        return Clock::now() + std::chrono::milliseconds(30);
    if (!w_.code || sheet()) return {};
    return jobs_.running() ? animation_ : due_ ? due_ : animation_;
}
}  // namespace supple::gui
