// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "music_editor.h"

#include <SDL3/SDL_keycode.h>
#include <supple/lua/decimal.h>
#include <supple/ui/shortcut.h>
#include <algorithm>
#include <cmath>
#include <limits>
#include <utility>

#include "music_inside.h"
#include "music_keyboard.h"
#include "music_list_widgets.h"
#include "music_phrase.h"
#include "music_report.h"
#include "music_scores.h"
#include "music_transfer.h"
#include "music_widgets.h"
#include "supple/ui/controls.h"
#include "supple/ui/dialog.h"
#include "supple/ui/popup.h"
#include "supple/ui/scroll_view.h"
#include "supple/ui/text_area.h"
#include "supple/ui/text_field.h"
#include "supple/ui/widgets.h"
#include "supple/views/lanes.h"

namespace supple::gui {
namespace {
using namespace music_ui;

class ScoreHeader final : public ui::PanelBar {
  public:
    ScoreHeader() : PanelBar("music.header", 46) {
        layout.gap = 6;
        layout.padding = ui::Insets::xy(14, 6);
    }
    void arrange(const ui::Canvas& c, const ui::Rect& r) override {
        for (auto* cmd : tools) {
            cmd->iconOnly = r.w < 935;
            cmd->layout.width = SizeRule::content();
        }
        ui::PanelBar::arrange(c, r);
    }
    std::vector<ui::Button*> tools;
};

class ScoreBody final : public ui::Node {
  public:
    ScoreBody() : Node("music.body") { layout.dir = Dir::Row; }
    ui::Node* settings = nullptr;
    void arrange(const ui::Canvas& c, const ui::Rect& r) override {
        const float width = std::clamp(r.w - 556, 270.f, 310.f);
        settings->layout.width = SizeRule::fixed(width);
        Node::arrange(c, r);
    }
    void paint(ui::Canvas& c) override { c.fillRect(bounds(), c.theme().color("ground")); }
};

// Leave one complete knob row at the minimum window size, even with
// both a piano-roll edit and a changed controller lane.
class ScoreSettings final : public ui::Node {
  public:
    ScoreSettings() : Node("music.settings") { layout.dir = Dir::Column; }
    void arrange(const ui::Canvas& c, const ui::Rect& r) override {
        // The inspector shares space with the two-octave keyboard, live
        // controls, gestures and note words. Leave at least one control visible.
        const bool small = r.h < 460;
        layout.padding = ui::Insets::xy(small ? 11 : 14, small ? 5 : 12);
        float rows = 0;
        int gaps = -1;
        for (const auto& child : children())
            if (child->visible) {
                ++gaps;
                if (child->layout.height.kind == SizeRule::Kind::Fixed)
                    rows += child->layout.height.value;
            }
        const float free = r.h - rows - (small ? 10 : 24) - 55;
        layout.gap =
            std::clamp(free / static_cast<float>(std::max(1, gaps)), 1.f, small ? 5.f : 9.f);
        Node::arrange(c, r);
    }
    void paint(ui::Canvas& c) override {
        const auto b = bounds();
        c.fillRect(b, c.theme().color("panel"));
        c.fillRect({b.x, b.y, 1, b.h}, c.theme().color("rule"));
    }
};

// Use the same scale as the piano roll. One arrow step is one
// MIDI pressure unit, with a menu for quick comparisons.
class KeyPressure final : public ui::Button {
  public:
    using Button::Button;
    std::function<void(int)> step;
    bool onKey(const ui::KeyEvent& e) override {
        if (!e.mods && (e.key == SDLK_LEFT || e.key == SDLK_RIGHT)) {
            if (step) step(e.key == SDLK_LEFT ? -1 : 1);
            return true;
        }
        return Button::onKey(e);
    }
};

// Resetting a tuned control releases its setting even if the program
// now declares exactly the value the musician picked.
class ScoreSlider final : public ui::Slider {
  public:
    using Slider::Slider;
    std::function<void()> menu;
    bool retained = false;
    bool onKey(const ui::KeyEvent& e) override {
        if (menu && !e.repeat &&
            (e.key == SDLK_APPLICATION || (e.key == SDLK_F10 && e.mods == ui::kShift))) {
            auto context = menu;
            context();
            return true;
        }
        return Slider::onKey(e);
    }
    bool onPointer(const ui::PointerEvent& e) override {
        if (menu && e.type == ui::PointerEvent::Type::Down && e.button == 3) {
            auto context = menu;
            context();
            return true;
        }
        if (retained && e.type == ui::PointerEvent::Type::Down && e.button == 1 && e.clicks >= 2 &&
            value() == defaultValue()) {
            auto reset = onChange;
            if (reset) reset(defaultValue(), ui::Gesture::Set);
            return true;
        }
        return Slider::onPointer(e);
    }
};

ui::MenuItem entry(std::string text, std::function<void()> callback, bool enabled = true) {
    ui::MenuItem result;
    result.label = std::move(text);
    result.run = std::move(callback);
    result.enabled = enabled;
    return result;
}

// The channel whose items a Notes module plays without a new track, as
// music.write {rack} picks it: its source, else its rack's home. None for
// source "none" or a source or home that is not a channel (a routed track).
std::optional<model::Id> notesChannel(const model::Session& s, const model::RackModule& m) {
    const auto channel = [&s](model::Id id) -> std::optional<model::Id> {
        const auto* track = s.tracks.find(id);
        if (!track || track->type != model::StripType::Channel) return std::nullopt;
        return id;
    };
    if (m.sourceOff) return std::nullopt;
    if (m.source) return channel(*m.source);
    const auto* rack = s.racks.find(m.rack);
    return rack ? channel(rack->track) : std::nullopt;
}

// A Notes module as a musician knows it: its rack's tab label, and, when
// the rack holds several, the module's own label or its place among them.
std::string notesName(const model::Session& s, model::Id module) {
    const auto& m = *s.modules.find(module);
    auto name = model::rackLabel(s, m.rack);
    int count = 0, index = 0;
    for (const auto& e : s.modules)
        if (e.value->rack == m.rack && e.value->type == model::kNotesModule) {
            ++count;
            if (e.id == module) index = count;
        }
    if (count > 1) name += " · " + (m.label.empty() ? "Notes " + std::to_string(index) : m.label);
    return name;
}
}  // namespace

namespace {
// Every music job is a UI-origin command run in job mode.
auto execute(cmd::Dispatcher& bus) {
    return [&bus](std::string command, json::Value args) {
        return bus.execute({std::move(command), std::move(args), kOrigin});
    };
}
}  // namespace

MusicEditor::MusicEditor(FloatingPanel& panel, AppActions& actions, cmd::Dispatcher& bus,
                         engine::EngineApp& app, UiState& state)
    : panel_(panel),
      actions_(actions),
      bus_(bus),
      app_(app),
      state_(state),
      scores_(std::make_unique<MusicScores>(*this)),
      transfer_(std::make_unique<MusicTransfer>(*this)),
      jobs_(bus.jobs(), execute(bus), [this] { return revision_; },
            {[&app] { return app.reserveAudition(); },
             [&app](std::uint64_t ticket) { return app.auditionCurrent(ticket); }}),
      trace_(bus.jobs(), execute(bus)) {
    actions.addUi("ui.music.new", "Item: new music code", [this, &actions] {
        const auto [position, length] = range ? range() : std::pair{0., 4.};
        if (auto done = create(selectedTrack(), position, length); !done && actions.onError)
            actions.onError(done.error().message);
    });
    actions.addUi("ui.music.resume", "Item: resume music draft", [this] {
        if (draft_.dirty || publishing()) {
            if (auto s = show(); !s && actions_.onError) actions_.onError(s.error().message);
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
                             if (!model::mixerEnvelope(env.target) || env.target.param == "mute" ||
                                 env.target.param == "pan_boost" || env.points.empty())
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
                         for (const auto& id : state_.selectedItems)
                             if (open(id)) return {};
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
    for (const auto& t : state_.selectedTracks)
        if (auto id = model::Id::parse(t)) {
            const auto* track = app_.head().tracks.find(*id);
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
    auto result = bus_.execute(
        {"music.get", Value::object({{gesture ? "automation_item" : "item", item}}), kOrigin});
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
    // An interactive recipe omits the member. A drawing always writes
    // interactive; music.automate refuses one saved under another profile.
    d.savedProfile =
        recipe.find("profile") ? str(recipe, "profile") : std::string(music_draft::kInteractive);
    if (!gesture) d.profile = d.savedProfile;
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
    if (!examples_.isNull()) return {};
    auto result = bus_.execute({"music.examples", Value::object(), kOrigin});
    if (!result) return result.error();
    examples_ = std::move((*result)["examples"]);
    gestures_ = std::move((*result)["gestures"]);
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
        popup(*w_.menu, {entry("Continue original draft", [] {}),
                         entry("Move draft here", std::move(move), !draft_.env),
                         entry("Discard and start here…", std::move(start))});
        return {};
    }
    SUPPLE_TRY(readExamples());
    const auto& first = examples_.asArray().front();
    Draft d;
    d.track = track;
    d.project = app_.projectGeneration();
    d.branch = app_.versions().branch();
    d.position = std::max(0., position);
    d.length = number(length);
    d.source = str(first, "source");
    d.name = str(first, "name");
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
    controls({});
    schedule(Clock::now());
}

bool MusicEditor::valid() const {
    return music_draft::valid(draft_, song(),
                              [this](const Instrument& target) { return matches(target); });
}

void MusicEditor::follow() {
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
    if (scores_->writing() || transfer_->writing())
        return "writing:" + jobId() + ":" + std::to_string(revision_);
    if (publishing()) return "writing:" + jobs_.id() + ":" + std::to_string(revision_);
    return draft_.dirty ? (draft_.env ? "drawing-" : "music-") + std::to_string(revision_)
                        : std::string();
}
std::string MusicEditor::jobId() const {
    if (!scores_->jobId().empty()) return scores_->jobId();
    if (!transfer_->jobId().empty()) return transfer_->jobId();
    return jobs_.running() ? jobs_.id() : trace_.id();
}
bool MusicEditor::publishing() const {
    if (scores_->writing() || transfer_->writing()) return true;
    const auto* job = jobs_.active();
    return job && job->request.action != Action::Check && job->request.action != Action::Preview &&
           job->request.action != Action::OpenFile && job->request.action != Action::OpenFx;
}

void MusicEditor::status(std::string message) {
    status_ = std::move(message);
    refresh();
}

Status MusicEditor::show() {
    if (panel_.isOpen()) {
        panel_.raise();
        if (scores_->writing() || transfer_->writing()) return {};
        if (transfer_->visible()) transfer_->showEditor();
        if (scores_->visible()) scores_->showEditor();
        follow();
        return {};
    }
    SUPPLE_TRY(panel_.ensure());
    auto page = std::make_unique<ui::Node>("music");
    page->layout.dir = Dir::Column;
    auto& top = page->emplace<ScoreHeader>();
    w_.title = &top.emplace<ui::Heading>("music.title", ui::Icon::Code, "");
    w_.title->layout.width = SizeRule::fraction();
    w_.examples = &button(top, "music.examples", "Examples…", [this] { examples(); }, 96);
    w_.library = &button(top, "music.library", "Library…", [this] { library(); }, 84);
    w_.library->hint.name = "Open an instrument file, save a score or borrow its functions";
    w_.menu = &button(top, "music.draft", "Draft…", [this] { menu(); }, 78);
    w_.examples->icon = ui::Icon::Notes;
    w_.library->icon = ui::Icon::Folder;
    w_.menu->icon = ui::Icon::More;
    top.tools = {w_.examples, w_.library, w_.menu};
    for (auto* command : top.tools) {
        command->quiet = true;
        if (command->hint.name.empty()) command->hint.name = command->valueText();
    }
    top.emplace<ui::Node>("music.header.divider").layout.width = SizeRule::fixed(6);
    w_.mix = &top.emplace<ui::Toggle>("music.mix", "In mix", "playing", [this](bool on) {
        if (draft_.env) return;
        mix_ = on;
        if (auditioning(true))
            request({Action::Preview});
        else
            status({});
    });
    w_.mix->layout.width = SizeRule::fixed(68);
    w_.mix->layout.height = SizeRule::fixed(28);
    w_.mix->textSize = "small";
    w_.mix->offInk = "ink";
    w_.mix->hint.name =
        "Listen in the arrangement with effects, sends and the channel's instrument";
    w_.loop = &top.emplace<ui::Toggle>("music.loop", "Loop", "playing", [this](bool on) {
        loop_ = on;
        if (auditioning(true)) request({Action::Preview});
    });
    w_.loop->icon = ui::Icon::Loop;
    w_.loop->layout.width = SizeRule::fixed(34);
    w_.loop->setOn(loop_);
    w_.loop->layout.height = SizeRule::fixed(28);
    w_.loop->textSize = "small";
    w_.loop->offInk = "ink";
    w_.loop->hint.name = "Repeat the full preview until Stop";
    w_.preview = &button(
        top, "music.preview", "Preview",
        [this] {
            if (auditioning())
                stop();
            else
                request({Action::Preview});
        },
        120);
    w_.addPhrase = &button(top, "music.add-phrase", "Add phrase", [this] { addTestPhrase(); }, 122);
    w_.addPhrase->icon = ui::Icon::Plus;
    w_.addPhrase->primary = true;
    w_.addPhrase->hint.name = "Write a short test phrase in the code using the selected key.";
    w_.write =
        &button(top, "music.write", "Create item", [this] { request({Action::Write}); }, 122);
    w_.write->primary = true;
    w_.write->layout.width = SizeRule::fixed(138);

    auto& body = page->emplace<ScoreBody>();
    auto& left = body.emplace<ui::Node>("music.source");
    left.layout.dir = Dir::Column;
    left.layout.gap = 5;
    left.layout.padding = ui::Insets::all(9);
    w_.code = &left.emplace<ui::TextArea>("music.code", draft_.source);
    w_.code->lua = true;
    w_.code->onAdjust = [this](std::string_view source,
                               std::size_t byte) -> std::optional<ui::TextArea::Adjustment> {
        if (source.size() > ui::TextArea::kLuaMaxBytes) return {};
        auto number = lua::source::decimalAt(source, byte);
        if (!number) return {};
        // An ordinary edit drops the previous selection. A tuning gesture
        // can replay the inspected strike once the revised score checks.
        tuning_ = ((mix_ && !draft_.instrument) || loop_ || draft_.env) ? Request{Action::Preview}
                                                                        : strike_;
        tuning_.noteWord.reset();  // number edits replay the written score
        if (tuning_.event && !tuning_.eventLine) tuning_.eventLine = eventLine(tuning_.event);
        return ui::TextArea::Adjustment{
            number->begin(), number->end(),
            [n = std::move(*number), origin = 0.f, previous = 0.f, fine = false, base = 0,
             current = 0](float dx, unsigned mods) mutable {
                const bool shift = (mods & ui::kShift) != 0;
                if (shift != fine) {
                    // Keep the current value when changing gears. Only
                    // movement since the last event uses the new scale.
                    base = current;
                    origin = previous;
                    fine = shift;
                }
                if (std::isfinite(dx)) previous = dx;
                const auto steps =
                    static_cast<int>(std::clamp((previous - origin) / 6.f, -10000.f, 10000.f));
                current = std::clamp(base + steps * (fine ? 1 : 10), -100000, 100000);
                return current % 10 ? n.shifted(current, true) : n.shifted(current / 10);
            }};
    };
    w_.code->onAdjusted = [this] {
        // The undo point is recorded with the original spelling before
        // onChange. Retain this target even through an invalid intermediate value.
        history_.tune(tuning_);
        replayTune(tuning_);
    };
    w_.code->onUndoPoint = [this] { remember(); };
    w_.code->onChange = [this](const std::string& code) {
        draft_.source = code;
        changed();
    };
    w_.code->onSubmit = [this](const auto&) { request({Action::Preview}); };
    w_.code->onCancel = [this] {
        if (auditioning())
            stop();
        else
            panel_.close();
    };

    inspector_.build(left);
    auto& stats = row(left, "music.stats", 26, 5);
    w_.summary = &label(stats, "music.summary", "", true);
    w_.summary->layout.width = SizeRule::fraction();
    noteWordWidgets(stats);
    inspector_.buildButton(stats);
    w_.report = &button(stats, "music.report", "Report…", [this] { showReport(); }, 82);
    w_.report->quiet = true;
    w_.report->hint.name = "Inspect the values the score sent to report().";
    w_.cost = &button(stats, "music.cost", "", [this] { costs(); }, 172);
    w_.cost->quiet = true;
    w_.phrase = &left.emplace<MusicPhrase>();

    w_.readings = &left.emplace<ui::TextArea>("music.readings");
    w_.readings->lineNumbers = false;
    w_.readings->readOnly = true;
    w_.readings->layout.height = SizeRule::fixed(122);
    w_.readings->onCancel = [this] { panel_.root().focus(w_.code); };
    w_.readings->visible = false;

    auto& right = body.emplace<ScoreSettings>();
    body.settings = &right;
    auto& target = row(right, "music.target.row", 26);
    w_.info = &label(target, "music.place", "");
    w_.info->layout.width = SizeRule::fraction();
    w_.target = &target.emplace<ui::ChoiceButton>("music.target", "", [this] { destination(); });
    w_.target->layout.width = SizeRule::fixed(158);
    auto& length = row(right, "music.length.row", 26);
    label(length, "music.length.label", "Length in beats", true).layout.width =
        SizeRule::fraction();
    w_.length = &length.emplace<ui::TextField>("music.length", draft_.length);
    w_.length->layout.width = SizeRule::fixed(100);
    w_.length->onChange = [this](const std::string& value) {
        remember();
        draft_.length = value;
        cover_ = false;
        changed();
    };
    auto& seed = row(right, "music.seed.row", 26);
    label(seed, "music.seed.label", "Seed", true).layout.width = SizeRule::fraction();
    w_.seed = &seed.emplace<ui::TextField>("music.seed", draft_.seed);
    w_.seed->layout.width = SizeRule::fixed(100);
    w_.seed->onChange = [this](const std::string& value) {
        remember();
        draft_.seed = value;
        changed();
    };
    w_.length->onSubmit = w_.seed->onSubmit = [this](const auto&) { hearChange(); };
    auto& roll = button(
        seed, "music.vary", "Vary",
        [this] {
            int n = 0;
            if (!parse(draft_.seed, n) || n < 0 || n == std::numeric_limits<int>::max()) n = 0;
            remember();
            draft_.seed = std::to_string(n + 1);
            w_.seed->setText(draft_.seed);
            changed();
            if (checkedSource_ != draft_.source || check_.kind != "analysis") hearChange();
        },
        56);
    roll.hint.name = "Try the next seed and listen";
    auto& input = row(right, "music.material.row", 26);
    label(input, "music.material.label", "Material", true).layout.width = SizeRule::fraction();
    w_.material = &input.emplace<ui::ChoiceButton>("music.material", "",
                                                   [this] { material(Material::Recording); });
    w_.material->layout.width = SizeRule::fixed(158);
    auto& part = row(right, "music.part.row", 26);
    label(part, "music.part.label", "MIDI part", true).layout.width = SizeRule::fraction();
    w_.part =
        &part.emplace<ui::ChoiceButton>("music.part", "", [this] { material(Material::Part); });
    w_.part->layout.width = SizeRule::fixed(158);
    auto& heading = row(right, "music.controls.header", 26);
    heading.emplace<ui::Section>("music.controls.label", "Controls", ui::Icon::Mixer);
    auto& scores = button(heading, "music.scores", "Scores…", [this] { scores_->browse(); }, 84);
    scores.quiet = true;
    scores.icon = ui::Icon::Notes;
    scores.hint.action = "ui.music.scores";
    scores.hint.name =
        "Find a written score in this song or update scores that use the same MIDI part";
    w_.controls = &right.emplace<ui::ScrollView>("music.controls");
    w_.controls->content().layout.gap = 5;
    w_.keep = &right.emplace<ui::Toggle>("music.keep-edits", "Keep piano-roll edits",
                                         "track-orange", [this](bool on) {
                                             draft_.keepEdits = on;
                                             alert_.clear();
                                             schedule(Clock::now());
                                             if (app_.engine()) request({Action::Preview});
                                         });
    w_.keep->layout.height = SizeRule::fixed(30);
    w_.keep->layout.width = SizeRule::fraction();
    w_.keep->offInk = "ink";
    w_.keep->hint.name =
        "Keep the notes and controllers you played. Switch off to hear just the code.";
    w_.editInfo = &label(right, "music.edits.info", "");
    w_.editInfo->layout.height = SizeRule::fixed(22);
    midiWidgets(right);
    w_.liveLabel =
        &right.emplace<ui::Section>("music.live.label", "Playable instrument", ui::Icon::Piano);
    w_.liveLabel->layout.height = SizeRule::fixed(20);
    w_.voiceRow = &row(right, "music.voice.row", 26, 6);
    w_.voice = &w_.voiceRow->emplace<ui::ChoiceButton>("music.voice", "", [this] { voices(); });
    w_.voice->layout.width = SizeRule::fraction();
    auto& pressure = w_.voiceRow->emplace<KeyPressure>(
        "music.pressure", "Pressure " + std::to_string(pressure_), [this] { pressureMenu(); });
    pressure.layout.width = SizeRule::fixed(111);
    pressure.step = [this](int delta) { pressKey(pressure_ + delta); };
    pressure.hint.name =
        "Steady finger pressure on test keys, 0–127. Left and Right change it by one.";
    w_.pressure = &pressure;
    wordWidgets(right);
    w_.keys = &right.emplace<MusicKeyboard>();
    wireInspector();
    w_.liveRow = &row(right, "music.live.row", 30, 6);
    w_.hold = &button(
        *w_.liveRow, "music.hold", "Hold " + number(holdSeconds_) + " s", [this] { holdMenu(); },
        103);
    w_.hold->hint.name =
        "How long to hold a test key before release. Written notes keep their length.";
    w_.live = &button(*w_.liveRow, "music.live", "Make playable…", [this] { live(); });
    w_.live->layout.width = SizeRule::fraction();
    lanes_.onCover = [this](bool on) {
        cover_ = on;
        status({});
    };
    lanes_.onCopy = [this] { copyDrawing(); };
    lanes_.buildDrawing(right);
    auto& info = page->emplace<ui::PanelBar>("music.footer", 28);
    info.layout.padding = ui::Insets::xy(12, 2);
    w_.status = &label(info, "music.status", "");
    w_.status->layout.width = SizeRule::fraction();
    panel_.root().onShortcut = [this](const ui::KeyEvent& e) { return shortcut(e); };
    auto pages = std::make_unique<ui::Node>("music.pages");
    pages->layout.dir = Dir::Column;
    auto& draft = pages->add(std::move(page));
    scores_->mount(*pages, draft);
    transfer_->mount(*pages, draft);
    panel_.open(std::move(pages), [this] { closed(); });
    if (draft.visible) panel_.root().focus(w_.code);
    follow();
    if (!publishing()) schedule(Clock::now());
    refresh();
    return {};
}

void MusicEditor::enterSheet(ui::Node& sheet, ui::Node& draft, ui::Node& focus) {
    auto& root = panel_.root();
    root.closePopup();
    root.releaseWithin(&draft);
    root.focus(nullptr);
    voiceFiles_.invalidate();
    if (inspecting()) inspector_.inside().leave();
    stop();
    cancelTrace();
    due_.reset();
    music_ui::show(draft, false);
    music_ui::show(sheet, true);
    root.focus(&focus);
}

void MusicEditor::leaveSheet(ui::Node& sheet, ui::Node& draft) {
    auto& root = panel_.root();
    root.releaseWithin(&sheet);
    music_ui::show(sheet, false);
    music_ui::show(draft, true);
    root.focus(w_.code);
    follow();
    resumeCheck();
    refresh();
}

void MusicEditor::closed() {
    transfer_->closed();
    scores_->closed();
    voiceFiles_.invalidate();
    cancelTrace();
    panel_.root().onShortcut = {};
    w_ = {};
    words_.clear();
    lanes_.clear();
    inspector_.clear();
    clearWordEdit();
    knobs_ = {};
    checkedSource_.clear();
    pendingControls_ = dragging_ = checked_ = false;
    due_.reset();
    if (!publishing()) stop();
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

bool MusicEditor::instrumentOnly() const {
    return checked_ && !draft_.env && !voice_.empty() && check_.events == 0;
}

void MusicEditor::refresh() {
    if (!w_.code) return;
    const bool busy = publishing();
    const bool ready = !busy && !conflict_;
    const bool gesture = draft_.env.has_value();
    const bool revising = draft_.instrument.has_value();
    const auto* blocked = gesture && checked_ && check_.blocked ? &*check_.blocked : nullptr;
    const bool varying = blocked && blocked->code == "music.cover";
    const bool writable = !blocked || (varying && cover_);
    const bool mix = mixing();
    // A mix preview keeps the interactive limits its arrangement uses.
    const bool profiled =
        music_draft::profileArgument(draft_, music_draft::ProfileUse::Preview).has_value();
    const bool playing = auditioning();
    const auto* track =
        draft_.track && !conflict_ ? app_.head().tracks.find(*draft_.track) : nullptr;
    auto title = draft_.name.empty() ? "Music code" : draft_.name;
    w_.title->setText(title);
    w_.title->setMark(revising         ? draft_.dirty ? "FX draft" : "FX"
                      : draft_.dirty   ? "Draft"
                      : draft_.drawing ? "Drawing"
                      : draft_.item    ? "Take"
                                       : "New",
                      "track-orange");
    const auto position = app_.head().timeMap->barBeat(draft_.position);
    w_.info->setText(
        conflict_ ? "Target"
                  : "Bar " + std::to_string(position.bar) + "." + std::to_string(position.beat) +
                        (position.fraction > .0001 ? "+" + number(position.fraction, 2) : "") +
                        profileInfo());
    const auto module = draft_.instrument && !conflict_
                            ? model::moduleOfFx(app_.head(), draft_.instrument->fx)
                            : std::nullopt;
    const auto* notes = gesture ? nullptr : rackNotes();
    const bool rackGone = !gesture && rackNotes_ && !notes && !conflict_;
    const auto target = gesture && !conflict_ ? laneName(*draft_.env)
                        : track ? (track->name.empty() ? draft_.track->str() : track->name)
                        : module
                            ? model::rackLabel(app_.head(), app_.head().modules.find(*module)->rack)
                        : notes    ? notesName(app_.head(), rackNotes_->module) + " rack"
                        : rackGone ? std::string("Rack removed")
                                   : "New track";
    w_.target->setText(conflict_ ? "Changed" : target + (draft_.pinned() ? "" : "…"));
    w_.target->hint.name = conflict_ ? "Choose Draft to keep the code or reload" : target;
    if (notes && !conflict_) {
        const auto channel =
            rackNotes_->newTrack ? std::nullopt : notesChannel(app_.head(), *notes);
        w_.target->hint.name = "Notes for the " + target + ", " +
                               (channel ? "on " + model::trackLabel(app_.head(), *channel)
                                        : std::string("on a new track routed to it"));
    } else if (rackGone) {
        w_.target->hint.name = "The rack's Notes module is gone. Choose where the notes go.";
    }
    enable(*w_.target, ready && !draft_.pinned());
    sourceLabels(ready);
    const bool analysis =
        (checked_ || (!draft_.source.empty() && checkedSource_ == draft_.source)) &&
        check_.kind == "analysis";
    enable(*w_.readings, checked_);
    const auto show = [](ui::Node& node, bool visible) {
        if (node.visible == visible) return;
        node.visible = visible;
        node.relayout();
    };
    // Leave the full height to the code or signal path when a player has
    // no phrase. Follow the displayed score through an in-flight knob edit.
    show(*w_.phrase, !analysis && !w_.phrase->keysOnly());
    show(*w_.readings, analysis);
    const bool inside = inspecting();
    const bool audio = !gesture && !analysis && check_.kind == "audio";
    inspector_.showButton(inside || (audio && (checked_ || draft_.source == checkedSource_)),
                          inside || (ready && checked_), instrumentOnly());
    show(*w_.report, checked_ && check_.report && !analysis);
    const bool comparingNote = audio && noteWords() && draft_.source == checkedSource_;
    show(*w_.summary, !comparingNote);
    words_.setNoteVisible(comparingNote);
    if (comparingNote) noteWordDisplay(ready && checked_);
    show(*w_.cost, !comparingNote && !analysis && !gesture && !instrumentOnly());
    show(*w_.mix, !gesture && !analysis && !revising);
    const bool onlyKeys = instrumentOnly();
    // Opening a file gives one constant key map. A field that commits
    // on blur doesn't invalidate those keys or turn Add into Write.
    const bool offerPhrase = !file_->voiceProgram.empty() && file_->voiceProgram == draft_.source;
    show(*w_.loop, !revising || !offerPhrase);
    show(*w_.write, revising || !offerPhrase);
    w_.addPhrase->layout.width = SizeRule::fixed(revising ? 95 : 122);
    show(*w_.addPhrase, offerPhrase);
    enable(*w_.addPhrase,
           ready && offerPhrase && checkedSource_ == draft_.source && !voice_.empty());
    show(*w_.keys, !gesture && !voice_.empty());
    const bool edited = draft_.modified && !draft_.midiHash.empty();
    const bool midi =
        !gesture && !checkedSource_.empty() && !draft_.source.empty() && check_.kind == "midi";
    const bool showInstrument = !midi && !gesture && (!edited || (checked_ && audio));
    midiDisplay(ready);
    show(*w_.voiceRow, showInstrument);
    show(*w_.voice, showInstrument);
    show(*w_.pressure, showInstrument && w_.keys->visible && readsPressure());
    w_.live->setText(revising ? "Make a copy…" : "Make playable…");
    show(*w_.liveRow, showInstrument);
    show(*w_.live, showInstrument);
    show(*w_.hold, showInstrument && w_.keys->visible);
    const bool hasWords = showInstrument && words();
    words_.setKeyVisible(hasWords);
    show(*w_.liveLabel, gesture || (showInstrument && !hasWords));
    show(*w_.keep, edited);
    enable(*w_.keep, ready && draft_.canKeep);
    w_.keep->setOn(draft_.keepEdits);
    show(*w_.editInfo, edited);
    if (edited) {
        std::string info = !draft_.canKeep     ? "Original notes unavailable"
                           : !draft_.keepEdits ? "Edits stay on the earlier take"
                                               : "Keep the player's notes";
        if (const auto& e = check_.edits; e && checked_ && draft_.keepEdits) {
            const auto removed = e->removed, added = e->added;
            info = removed || added ? std::to_string(removed) + " removed   ·   " +
                                          std::to_string(added) + " added"
                                    : "No note edits";
            if (const auto controls = e->controls)
                info += "    ·    " + std::to_string(controls) + " controls";
        }
        w_.editInfo->setText(info);
    }
    MusicLanes::Drawing drawing;
    drawing.visible = gesture;
    drawing.varying = varying;
    drawing.copy = draft_.drawing || (blocked && blocked->code == "music.overlap");
    drawing.info = gesture && draft_.modified  ? "Points edited by hand"
                   : gesture && draft_.drawing ? "Update replaces these points"
                   : varying                   ? "The original curve will be masked"
                                               : "Original points stay underneath";
    drawing.cover = cover_;
    drawing.ready = ready;
    lanes_.showDrawing(drawing);
    w_.liveLabel->setText(gesture ? "Automation" : "Playable instrument");
    w_.mix->setOn(mix);
    enable(*w_.mix, ready && !analysis && !gesture && !onlyKeys && !profiled);
    w_.mix->hint.name =
        profiled ? "In mix plays within interactive limits. Choose Interactive in Draft… to listen "
                   "in the arrangement."
                 : "Listen in the arrangement with effects, sends and the channel's instrument";
    if (checked_ && !voice_.empty()) {
        std::bitset<128> keys;
        const auto& maps = check_.instrumentKeys;
        const auto map = maps ? maps->find(voice_) : decltype(maps->find(voice_)){};
        if (maps && map != maps->end()) {
            for (const int k : map->second)
                if (k >= 0 && k < 128) keys.set(static_cast<std::size_t>(k));
            const auto n = keys.count();
            w_.liveLabel->setText("Playable instrument    ·    " + std::to_string(n) +
                                  (n == 1 ? " key" : " keys"));
        } else
            keys.set();
        w_.keys->setMap(voice_, keys);
    }
    if (playing_.empty()) w_.keys->setPlaying(-1);
    w_.preview->icon = playing    ? ui::Icon::Stop
                       : onlyKeys ? ui::Icon::Piano
                       : analysis ? ui::Icon::File
                                  : ui::Icon::Play;
    w_.preview->setText(playing    ? "Stop"
                        : onlyKeys ? "Try key"
                        : analysis ? "Report…"
                        : gesture  ? "Preview mix"
                                   : "Preview");
    w_.preview->hint.name =
        ui::shortcutLabel(onlyKeys   ? "Try a note on this instrument (Ctrl+Enter)"
                          : analysis ? "Open the full score report (Ctrl+Enter)"
                                     : "Preview the full score on outputs 1 and 2  (Ctrl+Enter)");
    w_.preview->setTextColor(playing ? "playing" : "");
    // A rack plays notes, so a score that renders audio cannot go there.
    const bool rackAudio = notes && checked_ && check_.kind == "audio";
    w_.write->icon = busy                         ? ui::Icon::Clock
                     : revising || draft_.drawing ? ui::Icon::Check
                                                  : ui::Icon::Plus;
    w_.write->setText(busy             ? "Working…"
                      : revising       ? "Update voice"
                      : draft_.drawing ? "Update points"
                      : gesture        ? "Draw item"
                      : draft_.item    ? "New take"
                      : rackNotes_     ? "Write notes"
                                       : "Create item");
    w_.write->hint.name =
        rackAudio  ? "A rack plays notes. Write notes with note(), or choose a channel for audio."
        : rackGone ? "Choose where the notes go first."
                   : "";
    enable(*w_.write, ready && !analysis && !draft_.source.empty() && writable && !rackGone &&
                          !rackAudio &&
                          (revising ? !voice_.empty() && draft_.source == checkedSource_
                                    : !onlyKeys && (!gesture || checked_)));
    enable(*w_.loop, ready && !analysis && !onlyKeys);
    enable(*w_.preview,
           (ready && !draft_.source.empty() && (!analysis || checked_) && (!blocked || varying)) ||
               playing);
    enable(*w_.examples, !busy);
    enable(*w_.library, !busy);
    enable(*w_.menu, !busy);
    enable(*w_.length, (revising || !draft_.pinned()) && !busy);
    enable(*w_.seed, !busy);
    const bool instrument = checked_ && !voice_.empty();
    const bool chooseVoice = revising && checked_ && !instrument && check_.instruments.size() > 1;
    const auto nodes = check_.instrumentNodes.find(voice_);
    const std::int64_t count =
        instrument && nodes != check_.instrumentNodes.end() ? nodes->second : 0;
    const std::int64_t maxNodes = instrument ? check_.liveNodeLimit : 0;
    w_.voice->setText(instrument    ? voice_ + "   ·   " + std::to_string(count) + " / " +
                                          std::to_string(maxNodes)
                      : chooseVoice ? "Choose instrument…"
                                    : "No named instrument");
    w_.voice->hint.name = "Choose a named voice. The numbers show its nodes and the live limit.";
    w_.voice->setTextColor(count > maxNodes ? "meter-hot" : "");
    enable(*w_.voice, ready && (instrument || chooseVoice));
    // A click can commit a numeric field on blur. Keep the last map
    // interactive until its replacement arrives, and validate before sound.
    enable(*w_.keys, ready && !voice_.empty() && draft_.source == checkedSource_);
    enable(*w_.hold, w_.keys->enabled);
    enable(*w_.pressure, w_.keys->enabled);
    if (hasWords) wordDisplay(w_.keys->enabled);
    if (!w_.keys->enabled || !w_.keys->visible) w_.keys->endGesture();
    enable(*w_.live, ready && instrument && count <= maxNodes);
    enable(*w_.cost, checked_ && !busy && !check_.voiceCosts.empty());
    std::string line = alert_.empty() ? status_ : alert_;
    if (conflict_)
        line =
            revising ? "This instrument has changed. Use Draft to reload it or keep your code on a "
                       "new track."
            : gesture
                ? "The project, branch or drawing changed. Keep your code with Draft or Library."
                : "The project, branch or active take changed. Use Draft to keep a copy or reload.";
    else if (chooseVoice)
        line = "Choose the instrument you want to put on this track.";
    else if (blocked && !writable && alert_.empty() && !playing)
        line = varying ? "This span contains a curve. Preview first, then choose Cover original "
                         "curve to draw over it."
                       : blocked->message + "    " + blocked->hint;
    else if (line.empty()) {
        if (inside)
            line =
                "Space to listen    •    D for the dry note    •    B to bypass    •    Enter to "
                "go to the line";
        else if (count > maxNodes)
            line = "This voice needs fewer nodes to play live. The offline score is unchanged.";
        else if (checked_ && check_.input && check_.input->notice)
            line = *check_.input->notice;
        else if (revising)
            line = "Try a key, then Update voice. This changes the sound on this track only.";
        else if (gesture)
            line =
                "Ctrl+Enter to hear the mix    •    The "
                "dotted line is the original curve";
        else if (edited && draft_.keepEdits) {
            line = checked_ && check_.edits && check_.edits->unchanged
                       ? "Same performance as the current take. The player’s edits are orange."
                       : "Your piano-roll notes are orange. Use In mix to hear the track and "
                         "controllers.";
        } else if (draft_.modified)
            line = "A new take will leave the piano-roll edits on the previous take.";
        else if (mix)
            line = check_.kind == "midi" ? "In mix uses the instrument on this channel. "
                                           "Turn it off to hear a reference voice."
                                         : "Ctrl+Enter to hear the mix    •    Includes "
                                           "effects, sends and master processing";
        else if (check_.kind == "midi")
            line =
                "The reference voice follows the pedal. Use In mix to hear the track instrument.";
        else
            line =
                "Ctrl+Enter to preview    •    Ctrl+drag a digit to tune    •    Double-click a "
                "control to reset";
    }
    w_.status->hint.name = ui::shortcutLabel(line);
    w_.status->setText(w_.status->hint.name);
}

bool MusicEditor::adjustingControls() const {
    const auto* focus = panel_.root().focused();
    return dragging_ ||
           (focus && focus->id().starts_with("music.ctrl.") && focus->id().ends_with(".value"));
}

void MusicEditor::controls(const std::vector<music_results::Control>& list) {
    if (!w_.controls) return;
    // Keeping the same widgets while a slider is down preserves mouse capture
    // across a quick check and avoids resetting the controls' scroll position.
    auto definitions = Value::array();
    for (const auto& c : list)
        definitions.push_back(Value::object({{"name", c.name},
                                             {"minimum", c.minimum},
                                             {"maximum", c.maximum},
                                             {"initial", c.initial},
                                             {"signal", c.signal}}));
    const bool rebuild = definitions != knobs_;
    // A score may add a knob when another crosses a threshold. Never
    // destroy the active slider or uncommitted text during a check.
    pendingControls_ = rebuild && adjustingControls();
    if (pendingControls_) return;
    auto& group = w_.controls->content();
    if (rebuild) {
        group.clear();
        knobs_ = std::move(definitions);
        if (list.empty()) {
            auto& text = group.emplace<ui::TextBlock>(
                "music.knobs.help", "Declare a knob or control in the score to adjust it here.",
                ui::Font::Ui, "small", "ink-quiet");
            text.layout.height = SizeRule::content();
        }
    }
    int index = 0;
    for (const auto& c : list) {
        const auto id = "music.ctrl." + std::to_string(++index);
        const std::string name = c.name;
        const double low = c.minimum, high = c.maximum;
        const double initial = c.initial, value = c.value;
        const auto normalized = [low, high](double x) {
            if (std::isfinite(high - low)) return (x - low) / (high - low);
            return (x * .5 - low * .5) / (high * .5 - low * .5);
        };
        if (rebuild) {
            auto& caption = row(group, (id + ".row").c_str(), 23);
            label(caption, id + ".label", name, true).layout.width = SizeRule::fraction();
            auto& field = caption.emplace<ui::TextField>(id + ".value");
            field.layout.width = SizeRule::fixed(86);
            auto& knob = group.emplace<ScoreSlider>(id);
            knob.layout.height = SizeRule::fixed(22);
            knob.wheel = false;
            knob.menu = [this, &knob, name, initial] {
                if (publishing() || !valid() || (!draft_.item && !draft_.drawing)) return;
                popup(knob, {entry("Set in other scores…", [this, name, initial] {
                          const auto it = draft_.values.find(name);
                          scores_->control(name, it == draft_.values.end() ? initial : it->second);
                      })});
            };
            knob.setDefault(normalized(initial));
            auto set = [this, name, initial](double v) {
                if (initial == v)
                    draft_.values.erase(name);
                else
                    draft_.values[name] = v;
                // Keep hidden and temporarily renamed controls recoverable.
                // Evict only unused names if the draft outgrows the score limit.
                if (draft_.values.size() > 64) {
                    const auto& current = knobs_.asArray();
                    std::erase_if(draft_.values, [&](const auto& pair) {
                        return std::none_of(current.begin(), current.end(), [&](const Value& row) {
                            return str(row, "name") == pair.first;
                        });
                    });
                }
                changed();
            };
            knob.onChange = [this, low, high, initial, &field, &knob, set](double v,
                                                                           ui::Gesture g) {
                if (g == ui::Gesture::Begin) {
                    dragging_ = false;
                    return;
                }
                if (g != ui::Gesture::End) {
                    if (!dragging_) remember();
                    dragging_ = true;
                    const double actual =
                        v == knob.defaultValue() ? initial : std::lerp(low, high, v);
                    field.setText(number(actual, 5));
                    set(actual);
                }
                if ((g == ui::Gesture::End || g == ui::Gesture::Set) &&
                    std::exchange(dragging_, false) && check_.kind != "analysis")
                    hearChange();
            };
            field.onBlur = field.onSubmit = [this, low, high, normalized, &knob, &field,
                                             set](const std::string& text) {
                const auto current = std::lerp(low, high, knob.value());
                if (text == number(current, 5)) return;
                double n = 0;
                if (!parse(text, n) || n < low || n > high) {
                    field.setText(number(current, 5));
                    return status("Choose a number from " + number(low) + " to " + number(high));
                }
                remember();
                knob.setValue(normalized(n));
                field.setText(number(n, 5));
                set(n);
            };
        }
        auto& field = *static_cast<ui::TextField*>(group.find(id + ".value"));
        auto& knob = *static_cast<ScoreSlider*>(group.find(id));
        knob.retained =
            value == initial && draft_.values.contains(name) && draft_.values.at(name) == value;
        knob.hint.name = name + "    " + number(low) + " to " + number(high);
        if (knob.retained)
            knob.hint.name += "    •    Kept at the default. Double-click to follow the code.";
        if (draft_.item || draft_.drawing)
            knob.hint.name += "    •    Right-click to set in other scores";
        if (!knob.dragging()) knob.setValue(normalized(value));
        if (panel_.root().focused() != &field) field.setText(number(value, 5));
    }
    if (rebuild) group.relayout();
}

void MusicEditor::jump(int line, int column) {
    showCode();
    const auto pos = sourceOffset(draft_.source, line, column);
    panel_.root().focus(w_.code);
    w_.code->setCaret(std::min(pos, draft_.source.size()));
}

void MusicEditor::popup(ui::Node& anchor, std::vector<ui::MenuItem> items) {
    panel_.root().openPopup(
        ui::makeMenu("music.menu", std::move(items), [this] { panel_.root().closePopup(); }),
        anchor.bounds(), ui::Placement::Below);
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
    controls({});
    changed();
    schedule(Clock::now());
}

void MusicEditor::destination() {
    if (draft_.pinned() || !valid()) return;
    if (draft_.env) return laneMenu();
    std::vector<ui::MenuItem> items;
    auto choose = [this](std::optional<model::Id> id) {
        if (draft_.item || !valid() || publishing()) return;
        draft_.track = id;
        rackNotes_.reset();
        refresh();
    };
    items.push_back(entry("New track", [choose] { choose({}); }));
    items.back().checked = !draft_.track && !rackNotes_;
    const auto& s = app_.head();
    for (const auto& t : s.tracks) {
        if (t.value->type != model::StripType::Channel) continue;
        items.push_back(entry(
            t.value->name.empty() ? t.id.str() : t.value->name, [choose, id = t.id] { choose(id); },
            !t.value->freeze));
        items.back().checked = !rackNotes_ && draft_.track == t.id;
    }
    // Each rack's Notes module: on the channel it already plays, or on a
    // new track routed into it. The rack itself never changes.
    bool rule = false;
    for (const auto& m : s.modules) {
        if (m.value->type != model::kNotesModule) continue;
        if (!std::exchange(rule, true)) {
            ui::MenuItem separator;
            separator.separator = true;
            items.push_back(std::move(separator));
        }
        auto pick = [this, id = m.id](bool newTrack) {
            if (draft_.item || draft_.env || !valid() || publishing()) return;
            const auto* module = app_.head().modules.find(id);
            if (!module || module->type != model::kNotesModule)
                return status("That rack's Notes module was removed. Choose another destination.");
            draft_.track.reset();
            rackNotes_ = RackNotes{id, newTrack};
            refresh();
        };
        const auto name = notesName(s, m.id) + " rack";
        const bool chosen = rackNotes_ && rackNotes_->module == m.id;
        if (const auto channel = notesChannel(s, *m.value)) {
            items.push_back(entry(
                name + ", on " + model::trackLabel(s, *channel), [pick] { pick(false); },
                !s.tracks.find(*channel)->freeze));
            items.back().checked = chosen && !rackNotes_->newTrack;
        }
        items.push_back(entry(name + ", on a new track", [pick] { pick(true); }));
        items.back().checked = chosen && rackNotes_->newTrack;
    }
    popup(*w_.target, std::move(items));
}

const model::RackModule* MusicEditor::rackNotes() const {
    if (!rackNotes_ || conflict_ || draft_.pinned() || draft_.env) return nullptr;
    const auto* module = app_.head().modules.find(rackNotes_->module);
    return module && module->type == model::kNotesModule ? module : nullptr;
}

void MusicEditor::examples() {
    if (auto read = readExamples(); !read) return status(read.error().message);
    std::vector<ui::MenuItem> items;
    for (const auto& e : (draft_.env ? gestures_ : examples_).asArray()) {
        auto option = entry(str(e, "name"), [this, &e] {
            replace([this, &e] { setSource(str(e, "source"), str(e, "name")); });
        });
        option.shortcut = str(e, "about");
        items.push_back(std::move(option));
    }
    items.push_back(
        entry("Blank score", [this] { replace([this] { setSource({}, "Untitled"); }); }));
    popup(*w_.examples, std::move(items));
}

void MusicEditor::fresh() {
    draft_.dirty = false;
    panel_.close();
    draft_ = {};
    rackNotes_.reset();
}

void MusicEditor::menu() {
    std::vector<ui::MenuItem> items;
    items.push_back(entry("Start a new item", [this] {
        replace([this] {
            const auto [position, length] = range ? range() : std::pair{0., 4.};
            draft_.dirty = false;
            if (auto st = create(selectedTrack(), position, length); !st)
                status(st.error().message);
        });
    }));
    if (draft_.env) {
        laneActions(items);
        items.push_back(entry("Discard and close", [this] { replace([this] { fresh(); }); }));
        return popup(*w_.menu, std::move(items));
    }
    items.push_back(entry("Keep code on a new track", [this] {
        Draft copy = draft_;
        const auto before = copy.profile;
        music_draft::moveToProject(copy, app_.projectGeneration(), app_.versions().branch());
        copy.track.reset();
        if (conflict_ && range) copy.position = std::max(0., range().first);
        copy.dirty = true;
        copy.modified = false;
        const bool dropped = copy.profile != before && !draft_.instrument;
        load(std::move(copy), true);
        if (dropped)
            status("This build cannot run the " + before +
                   " profile. The new item uses interactive limits; choose others in Draft….");
    }));
    if (!draft_.instrument) profileMenu(items);
    if (draft_.instrument) {
        const auto fx = draft_.instrument->fx;
        items.push_back(entry(
            "Reload track instrument",
            [this, fx] {
                if (auto opened = readInstrument(fx); !opened) status(opened.error().message);
            },
            app_.projectGeneration() == draft_.project &&
                app_.versions().branch() == draft_.branch && app_.head().fx.contains(fx)));
        items.push_back(entry("Discard and close", [this] { replace([this] { fresh(); }); }));
        return popup(*w_.menu, std::move(items));
    }
    items.push_back(entry(
        "Reload active take",
        [this] {
            replace([this] {
                if (!draft_.item || draft_.project != app_.projectGeneration())
                    return status("The original project has closed.");
                auto d = read(draft_.item->str());
                if (d)
                    load(std::move(*d));
                else
                    status(d.error().message);
            });
        },
        draft_.item && draft_.project == app_.projectGeneration()));
    if (conflict_ && draft_.item && draft_.project == app_.projectGeneration()) {
        items.push_back(entry("Use this code on the active take", [this] {
            if (!draft_.item || draft_.project != app_.projectGeneration()) return;
            auto next = read(draft_.item->str());
            if (!next) return status(next.error().message);
            music_draft::adoptCode(draft_, *next, draft_.branch == app_.versions().branch(),
                                   app_.head());
            const auto chosen = draft_.profile;
            load(std::move(*next), true);
            if (chosen != draft_.profile)
                status("The active take keeps its " + music_draft::profileLabel(draft_.profile) +
                       " limits. Choose others in Draft… to write under " +
                       music_draft::profileLabel(chosen) + ".");
        }));
    }
    items.push_back(entry("Discard and close", [this] { replace([this] { fresh(); }); }));
    popup(*w_.menu, std::move(items));
}

void MusicEditor::profileMenu(std::vector<ui::MenuItem>& items) {
    ui::MenuItem rule;
    rule.separator = true;
    items.push_back(std::move(rule));
    for (const auto& p : music_draft::kProfiles) {
        auto option = entry("Limits: " + std::string(p.label) + " (" + std::string(p.about) + ")",
                            [this, name = std::string(p.name)] { chooseProfile(name); });
        option.checked = draft_.profile == p.name;
        items.push_back(std::move(option));
    }
    // A newer build's profile stays shown, and stays chosen until replaced.
    if (!music_draft::knownProfile(draft_.profile)) {
        auto saved =
            entry("Limits: " + draft_.profile + " (saved; not in this build)", [] {}, false);
        saved.checked = true;
        items.push_back(std::move(saved));
    }
}

void MusicEditor::chooseProfile(std::string name) {
    if (publishing() || draft_.env || draft_.instrument || name == draft_.profile) return;
    stop();
    draft_.profile = std::move(name);
    ++revision_;
    alert_.clear();
    // The displayed check described other limits.
    schedule(Clock::now());
    const auto label = music_draft::profileLabel(draft_.profile);
    std::string note = draft_.profile == music_draft::kInteractive
                           ? "Interactive limits."
                           : label + " limits. Checks, previews and writes run as background jobs.";
    if (draft_.item && draft_.profile != draft_.savedProfile)
        note += " The next take is written under them; the active take keeps " +
                music_draft::profileLabel(draft_.savedProfile) + ".";
    if (mix_ && draft_.profile != music_draft::kInteractive)
        note += " In mix is paused: the arrangement plays within interactive limits.";
    status(std::move(note));
}

std::string MusicEditor::profileInfo() const {
    if (draft_.env || draft_.instrument) return {};
    const bool changed = draft_.item && draft_.profile != draft_.savedProfile;
    if (draft_.profile == music_draft::kInteractive && !changed) return {};
    std::string info = "    ·    " + music_draft::profileLabel(draft_.profile) + " limits";
    if (changed) info += " (saved " + music_draft::profileLabel(draft_.savedProfile) + ")";
    return info;
}

bool MusicEditor::mixing() const {
    if (draft_.env) return true;
    return !draft_.instrument && mix_ &&
           !music_draft::profileArgument(draft_, music_draft::ProfileUse::Preview);
}

void MusicEditor::voices() {
    std::vector<ui::MenuItem> items;
    for (const auto& name : check_.instruments) {
        auto option = entry(name, [this, text = name] {
            if (voice_ != text) word_.clear();
            voice_ = text;
            if (draft_.instrument) draft_.instrument->preferred = text;
            clearWordEdit();
            strike_ = {Action::Preview, 0, w_.keys->selected(), w_.keys->touch()};
            w_.phrase->setSelectedEvent(0);
            refresh();
            if (inspecting()) inspect(strike_);
        });
        option.checked = name == voice_;
        items.push_back(std::move(option));
    }
    popup(*w_.voice, std::move(items));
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

void MusicEditor::pressureMenu() {
    std::vector<ui::MenuItem> items;
    for (int level : {0, 16, 32, 48, 64, 80, 96, 112, 127}) {
        auto option = entry(std::to_string(level), [this, level] { pressKey(level); });
        option.checked = pressure_ == level;
        items.push_back(std::move(option));
    }
    popup(*w_.pressure, std::move(items));
}

void MusicEditor::holdMenu() {
    std::vector<ui::MenuItem> items;
    for (const double seconds : {.05, .1, .35, 1., 2., 5., 8.}) {
        auto option = entry(number(seconds) + " s", [this, seconds] {
            follow();
            if (!w_.hold || !w_.hold->visible || !w_.hold->enabled || conflict_ || publishing())
                return;
            holdSeconds_ = seconds;
            w_.hold->setText("Hold " + number(seconds) + " s");
            // A written attack may still have a word comparison open. Leave its
            // selection, preview and trace alone until the next keyboard strike.
            if (!strike_.event) w_.keys->onPlay(w_.keys->selected(), w_.keys->touch());
        });
        option.checked = seconds == holdSeconds_;
        items.push_back(std::move(option));
    }
    popup(*w_.hold, std::move(items));
}

void MusicEditor::live() {
    popup(*w_.live,
          {entry("New instrument track", [this] { request({Action::Keyboard}); }),
           entry(
               "New track with piano-roll notes", [this] { request({Action::Phrase}); },
               check_.events > 0),
           entry(
               "Add to rack…", [this] { rackMenu(); }, !app_.head().racks.empty()),
           entry("Save instrument to library", [this] { request({Action::Library}); }),
           entry("Save instrument file…", [this] { saveVoiceFile(); }, !!chooseInstrument)});
}

void MusicEditor::rackMenu() {
    if (!w_.live) return;
    const auto& s = app_.head();
    std::vector<ui::MenuItem> items;
    for (const auto& entryOf : s.racks) {
        const auto id = entryOf.id;
        items.push_back(entry(model::rackLabel(s, id), [this, id] {
            Request install{Action::Rack};
            install.rack = id;
            request(std::move(install));
        }));
    }
    if (items.empty()) return status("Add a rack first: Racks, then + on a channel.");
    popup(*w_.live, std::move(items));
}

void MusicEditor::installedInRack(const Value& result) {
    const auto& s = app_.head();
    const auto rack = model::Id::parse(str(result, "rack"));
    const auto module = model::Id::parse(str(result, "module"));
    std::string info =
        "Added " + voice_ + " to " +
        (rack && s.racks.contains(*rack) ? model::rackLabel(s, *rack) : std::string("the rack")) +
        " as a Plugin module.";
    if (const auto* warnings = result.find("warnings"); warnings && warnings->isArray())
        for (const auto& warning : warnings->asArray())
            if (warning.isString()) info += "    " + warning.asString();
    if (showModule && w_.code && module && s.modules.contains(*module))
        if (auto shown = showModule(*module); !shown) info += "    " + shown.error().message;
    status(info);
}

void MusicEditor::costs() {
    std::vector<ui::MenuItem> entries;
    const auto budget = static_cast<double>(check_.renderBudget);
    for (const auto& voice : check_.voiceCosts) {
        const int line = voice.line;
        const auto& name = voice.instrument;
        auto item = entry((name.empty() ? "Voice" : name) + "    Line " + std::to_string(line),
                          [this, line] { jump(line); });
        item.shortcut = std::to_string(voice.events) + " events    " +
                        number(100 * static_cast<double>(voice.nodeSamples) / budget, 3) + "%";
        entries.push_back(std::move(item));
    }
    popup(*w_.cost, std::move(entries));
}

void MusicEditor::showReport() {
    const auto* report = check_.report ? &*check_.report : nullptr;
    if (!checked_ || !report) return;
    auto content = std::make_unique<ui::Node>("music.report.window");
    content->layout.dir = Dir::Column;
    content->layout.width = SizeRule::fixed(762);
    content->layout.height = SizeRule::fixed(456);
    auto& heading = content->emplace<ui::PanelBar>("music.report.header", 46);
    auto& title =
        heading.emplace<ui::Heading>("music.report.title", ui::Icon::File, "Score report");
    title.layout.width = SizeRule::fraction();
    auto& body = content->emplace<ui::Node>("music.report.body");
    body.layout.dir = Dir::Column;
    body.layout.padding = ui::Insets::all(12);
    auto& text = body.emplace<ui::TextArea>("music.report.text", musicReport(*report));
    text.lineNumbers = false;
    text.readOnly = true;
    auto close = [this] { panel_.root().closePopup(); };
    text.onCancel = close;
    auto& raw = heading.emplace<ui::Toggle>(
        "music.report.raw", "JSON", "playing", [&text, report = *report](bool on) {
            text.setText(on ? json::writeCanonical(report, 86) : musicReport(report));
            text.setCaret(0);
        });
    raw.layout.width = SizeRule::fixed(72);
    button(heading, "music.report.close", "Close", close).symbol(ui::Icon::Close);
    panel_.root().openPopup(std::move(content), w_.code->bounds(), ui::Placement::Center);
    panel_.root().focus(&text);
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
    if (!playing_.empty() && app_.auditionStatus().path == playing_)
        (void)bus_.execute({"audition.stop", Value::object(), kOrigin});
    playing_.clear();
    animation_.reset();
    if (w_.phrase) w_.phrase->setPlayhead(-1);
    if (inspecting()) inspector_.inside().playhead(-1);
    resumeCheck();
    refresh();
}

bool MusicEditor::shortcut(const ui::KeyEvent& e) {
    if (scores_->visible()) return scores_->key(e);
    if (transfer_->visible()) return transfer_->key(e);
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
    const auto* line = note ? note->find("line") : nullptr;
    return line ? static_cast<int>(line->asInt()) : 0;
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
                          ? "Try curve(0, base(0)) or choose Examples to draw a gesture."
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
    if (r.action == Action::Write)
        if (auto refused = music_draft::profileRefusal(draft_)) {
            alert_ = *refused;
            return status(alert_);
        }
    if (instrumentOnly()) {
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

std::optional<MusicEditor::Value> MusicEditor::arguments() {
    double length = 0;
    int seed = 0;
    if (!parse(draft_.seed, seed) || seed < 0) {
        w_.phrase->setScore({});
        w_.summary->setText("Invalid seed");
        if (inspecting()) inspector_.inside().failed("Enter a valid seed");
        status("Enter a whole seed between 0 and 2147483647.");
        return {};
    }
    if (!parse(draft_.length, length) || length <= 0 || length > 4096) {
        w_.phrase->setScore({});
        w_.summary->setText("Invalid length");
        if (inspecting()) inspector_.inside().failed("Enter a valid length");
        status("Choose a length above zero, up to 4096 quarter beats.");
        return {};
    }
    auto args = Value::object({{"source", draft_.source}, {"seed", seed}, {"job", true}});
    if (draft_.item)
        args["item"] = draft_.item->str();
    else if (draft_.drawing)
        args["automation_item"] = draft_.drawing->str();
    else {
        if (draft_.env) args["env"] = draft_.env->str();
        args["position"] = draft_.position;
        args["length"] = length;
    }
    if (draft_.instrument) {
        args["fx"] = draft_.instrument->fx.str();
        args["fx_hash"] = draft_.instrument->hash;
    }
    if (draft_.input == "installed") {
        args["input"] = draft_.sampleInput;
    } else if (draft_.input == "file") {
        args["voice_file"] = draft_.voicePath;
        args["voice_hash"] = draft_.voiceHash;
    } else
        args["input"] = draft_.input;
    args["part"] = draft_.part;
    // Guard an audition or write against a change since the displayed check.
    if (checked_ && check_.part) args["expect_part_hash"] = check_.part->hash;
    args["recall"] = true;
    if (!draft_.values.empty()) {
        args["controls"] = Value::object();
        for (const auto& [name, value] : draft_.values) args["controls"][name] = value;
    }
    return args;
}
void MusicEditor::addStrike(Value& args, const Request& r) const {
    if (r.key >= 0) {
        args["instrument"] = voice_;
        args["key"] = r.key;
        args["velocity"] = r.velocity;
        args["hold"] = holdSeconds_;
        if (readsPressure()) args["pressure"] = pressure_ / 127.;
        if (!word_.empty()) args["word"] = word_;
    }
    if (r.event > 0) {
        args["event"] = r.event;
        if (r.noteWord) args["word"] = *r.noteWord;
    }
}

void MusicEditor::run(Request r) {
    if (!valid()) return follow();
    auto draft = arguments();
    if (!draft) return;
    auto& args = *draft;
    if (!draft_.midiHash.empty() &&
        (r.action == Action::Check || r.action == Action::Preview || r.action == Action::Write)) {
        args["expect_midi_hash"] = draft_.midiHash;
        if (draft_.keepEdits) {
            args["edits"] = "keep";
            if (!draft_.codeLanes.empty()) {
                auto lanes = Value::array();
                for (const auto& lane : draft_.codeLanes) lanes.push_back(lane);
                args["code_lanes"] = std::move(lanes);
            }
        }
    }
    const bool mix = r.action == Action::Preview && !r.event && r.key < 0 && mixing();
    {
        using Use = music_draft::ProfileUse;
        const auto use = r.action == Action::Check     ? std::optional{Use::Check}
                         : r.action == Action::Write   ? std::optional{Use::Write}
                         : r.action != Action::Preview ? std::nullopt
                         : mix                         ? std::optional{Use::MixPreview}
                                                       : std::optional{Use::Preview};
        if (use)
            if (auto profile = music_draft::profileArgument(draft_, *use))
                args["profile"] = std::move(*profile);
    }
    const auto* notes = draft_.env || draft_.item ? nullptr : rackNotes();
    if (notes && r.action == Action::Write) {
        args["rack"] = rackNotes_->module.str();
        if (rackNotes_->newTrack) args["new_track"] = true;
    } else if (notes && mix) {
        // The mix hears the rack only on the channel it already plays.
        const auto channel =
            rackNotes_->newTrack ? std::nullopt : notesChannel(app_.head(), *notes);
        if (channel)
            args["track"] = channel->str();
        else
            args["new_track"] = true;
    } else if (!draft_.env && !draft_.item && (r.action == Action::Write || mix)) {
        if (draft_.track)
            args["track"] = draft_.track->str();
        else
            args["new_track"] = true;
    }
    std::string command;
    switch (r.action) {
        case Action::Check:
            command = "music.check";
            args["outline"] = true;
            if (locate_) {
                const auto& song = app_.head();
                const auto beat = *locate_ - draft_.position;
                const auto length =
                    draft_.item      ? model::itemLengthBeats(song, *song.items.find(*draft_.item))
                    : draft_.drawing ? song.autoItems.find(*draft_.drawing)->length
                                     : 0.;
                if (beat >= 0 && beat < length) args["at"] = beat;
                locate_.reset();
            }
            break;
        case Action::Preview:
            command = "music.preview";
            args["play"] = true;
            args["loop"] = loop_ && r.event == 0 && r.key < 0;
            addStrike(args, r);
            if (!r.tap.empty()) args["tap"] = r.tap;
            if (!r.without.empty()) args["without"] = r.without;
            if (!r.stage.empty()) {
                inspector_.inside().rendering(r.operation);
                if (!r.operation.empty()) {
                    args["swap"] = Value::object({{"stage", r.stage}, {"op", r.operation}});
                    if (r.levels.isArray()) args["swap"]["levels"] = r.levels;
                }
            }
            if (mix) args["mix"] = true;
            status_ = mix ? "Rendering the arrangement…" : "Rendering preview…";
            break;
        case Action::Write:
            command = draft_.env ? "music.automate" : "music.write";
            if (draft_.drawing) args["expect_hash"] = draft_.recipeHash;
            if (draft_.env && cover_ && !draft_.drawing) args["cover"] = true;
            if (!draft_.pinned() && !draft_.name.empty()) args["name"] = draft_.name;
            status_ = draft_.env ? "Drawing points…"
                      : notes    ? "Writing notes for the rack…"
                                 : "Writing a performance…";
            break;
        default:
            command = "music.instrument";
            if (r.action == Action::Revise)
                args["target"] = "fx";
            else if (r.action == Action::SaveFile) {
                args["target"] = "file";
                args["path"] = r.path;
            } else if (r.action == Action::Rack) {
                args["target"] = "rack";
                args["rack"] = r.rack ? r.rack->str() : std::string();
            } else
                args["target"] = r.action == Action::Library ? "library" : "track";
            args["instrument"] = voice_;
            args["copy_notes"] = r.action == Action::Phrase;
            status_ = (r.action == Action::SaveFile ? "Saving " : "Building ") + voice_ + "…";
            break;
    }
    if (auto started = jobs_.start(command, std::move(args), {r, {}, draft_}); !started) {
        if (!r.stage.empty()) inspector_.inside().interrupted(started.error().message);
        return fail(cmd::encodeError(started.error(), cmd::ErrorFormat::Rpc), r.action);
    }
    refresh();
}

void MusicEditor::fail(const Value& error, Action action) {
    if (draft_.instrument && action != Action::OpenFx && str(error, "code") == "music.stale" &&
        str(error, "path").find("/fx") != std::string::npos) {
        draft_.instrument->base.reset();
        follow();
    }
    if (action == Action::Preview && inspecting() &&
        (str(error, "code") == "music.stage" || str(error, "code") == "music.harmonics")) {
        inspector_.inside().interrupted(str(error, "message"));
        return status(str(error, "hint"));
    }
    checkAlert_ = action == Action::Check;
    if (!checkAlert_) resumeCheck();
    // Write intentionally takes ownership immediately, even before a check.
    emptyWrite_ = !checked_ && action == Action::Write && str(error, "code") == "music.empty";
    if (!w_.code) {
        alert_ = str(error, "message");
        if (actions_.onError) actions_.onError("Music code: " + alert_);
        return;
    }
    const auto text = str(error, "message");
    const auto hint = str(error, "hint");
    if (const auto* line = error.find("line"); line && line->isInt() && line->asInt() > 0) {
        const auto* column = error.find("column");
        w_.code->setMarks({{static_cast<int>(line->asInt()),
                            column ? std::max(1, static_cast<int>(column->asInt())) : 1, text}});
    }
    if (!checked_) {
        if (action == Action::Check) showCode();
        w_.summary->setText("Check the score");
        if (action == Action::Check) w_.phrase->setScore({});
    }
    alert_ = text + (hint.empty() ? "" : "    " + hint);
    const auto code = str(error, "code");
    if ((code == "music.limit" || code == "music.length") && !draft_.env && !draft_.instrument &&
        draft_.profile == music_draft::kInteractive &&
        (action == Action::Check || action == Action::Preview || action == Action::Write))
        alert_ += "    Larger limits are in Draft….";
    else if (code == "music.busy")
        alert_ = text + "    Other large scores are running. Try again shortly.";
    else if (code == "music.profile" && !draft_.env && !draft_.instrument)
        alert_ = text + "    Choose limits in Draft….";
    else if (action == Action::Write && code == "music.stale" &&
             str(error, "path").find("/rack") != std::string::npos)
        alert_ =
            "The rack's Notes module was rewired while writing, so nothing was written.    "
            "Write again to follow its current settings.";
    else if (action == Action::Write && code == "music.rack")
        alert_ = text +
                 "    A rack plays notes: write them with note() or a MIDI part, or choose "
                 "a channel for audio.";
    if (draft_.keepEdits && str(error, "code").starts_with("music.edits"))
        alert_ = text + "    Turn off Keep piano-roll edits to try the code alone.";
    status(alert_);
}

void MusicEditor::checked(const music_results::Check& report, const Value& raw) {
    checkedSource_ = draft_.source;
    const bool analysis = report.kind == "analysis";
    const bool noPhrase = analysis || (!draft_.env && report.events == 0);
    if (std::exchange(emptyWrite_, false) && noPhrase) checkAlert_ = true;
    if (checkAlert_) {
        checkAlert_ = false;
        alert_.clear();
        status_.clear();
    }
    result_ = raw;
    check_ = report;
    checked_ = true;
    controls(report.controls);
    const auto& names = report.instruments;
    // A temporary single-voice result while typing may be a rename.
    // Never let that fallback decide which of several voices replaces an FX.
    const auto previousVoice = voice_;
    if (draft_.instrument) voice_ = draft_.instrument->preferred;
    if (std::none_of(names.begin(), names.end(), [this](const auto& s) { return s == voice_; }))
        voice_ = names.empty() || (draft_.instrument && names.size() != 1) ? "" : names.front();
    if (voice_ != previousVoice || !words() || !words()->find(word_)) word_.clear();
    w_.phrase->setScore(report, tempo_);
    midiSelect();
    w_.code->setMarks({});
    if (report.kind != "audio" || draft_.env) showCode();
    if (analysis) {
        w_.summary->setText("Score report");
        w_.readings->setText(musicReport(report.report.value_or(Value::object())));
        return status("Add a note to hear a phrase, or open Report for all values.");
    }
    if (draft_.env) {
        static const std::vector<music_results::CurvePoint> none;
        const auto& points = report.points ? *report.points : none;
        const auto count = points.size();
        std::string summary =
            "Automation    " + std::to_string(count) + (count == 1 ? " point" : " points");
        if (count) {
            auto value = [](const music_results::CurvePoint& p) {
                return p.scaled.value.value_or(p.value);
            };
            const auto [lo, hi] = std::minmax_element(
                points.begin(), points.end(),
                [&](const auto& a, const auto& b) { return value(a) < value(b); });
            summary += "    " + number(value(*lo), 4);
            if (value(*lo) != value(*hi)) summary += " to " + number(value(*hi), 4);
            if (report.lane) summary += " " + report.lane->unit;
        }
        w_.summary->setText(summary);
        return refresh();
    }
    const bool midi = report.kind == "midi";
    const auto count = report.events;
    w_.summary->setText((midi ? "MIDI    " : "Audio    ") + std::to_string(count) +
                        (count == 1 ? " note    " : " notes    ") + number(report.seconds, 4) +
                        " s");
    // A larger-profile check also says whether a write under that profile
    // renders the score. renderable and refusal keep describing interactive.
    const bool profiled = report.profileRenderable.has_value();
    const bool renderable = profiled ? *report.profileRenderable : report.renderable;
    const auto budget =
        profiled && report.profileRenderBudget ? *report.profileRenderBudget : report.renderBudget;
    const auto limits = music_draft::profileLabel(draft_.profile);
    const double pct = 100 * static_cast<double>(report.nodeSamples) /
                       static_cast<double>(std::max<std::int64_t>(budget, 1));
    w_.cost->setText(number(pct, 3) + "% of " + (profiled ? limits + " budget" : "render budget"));
    w_.cost->setTextColor(pct > 100 ? "meter-hot" : "");
    w_.cost->hint.name = "Cost by voice. Choose a voice to find its source.";
    if (midi && count == 0) {
        w_.summary->setText("MIDI    ·    All notes removed");
        status("This take has no notes. Turn off Keep piano-roll edits to hear the original code.");
    } else if (count == 0) {
        w_.summary->setText("Instrument    ·    No phrase");
        if (draft_.instrument)
            refresh();
        else
            status(file_->voiceProgram == draft_.source
                       ? "Try a key, then choose Add phrase to hear it in a tune."
                       : "Try a key or make an instrument track. Add play() to write a phrase.");
    } else if (!renderable && profiled && report.profileRefusal) {
        const auto& why = *report.profileRefusal;
        if (why.line && *why.line > 0) w_.code->setMarks({{*why.line, 1, why.message}});
        status(limits + " limits cannot write this score. " + why.message +
               (why.hint.empty() ? "" : "    " + why.hint));
    } else if (!renderable)
        status(midi ? "Too large for preview. You can still write the MIDI notes."
               : draft_.instrument || draft_.profile != music_draft::kInteractive
                   ? "Over the render budget. Click the cost to find expensive voices."
                   : "Over the render budget. Click the cost to find expensive voices, or choose "
                     "larger limits in Draft….");
    else if (profiled && !report.renderable)
        status(limits + " limits write this score as a background job. Interactive limits " +
               "would not" + (report.refusal ? ": " + report.refusal->message : std::string(".")));
    else
        refresh();
    if (inspecting()) trace(true);
}

// A result the engine did not encode through its schema is a fault, never
// a crash: report it like any failed request.
void MusicEditor::unreadable(const Job& job, const Error& error) {
    if (!job.request.stage.empty() && inspecting()) inspector_.inside().interrupted(error.message);
    Error shown("gui.music", "unexpected music result: " + error.message, error.path,
                "check the engine and the editor are the same version");
    fail(cmd::encodeError(shown, cmd::ErrorFormat::Rpc), job.request.action);
}

void MusicEditor::completed(const Job& job, const Value& result) {
    const auto action = job.request.action;
    std::optional<music_results::Check> check;
    if (action == Action::Check || action == Action::OpenFx || action == Action::OpenFile) {
        auto read = music_results::readCheck(result);
        if (!read) return unreadable(job, read.error());
        check = std::move(*read);
    }
    std::optional<music_results::Preview> heard;
    if (action == Action::Preview) {
        auto read = music_results::readPreview(result);
        if (!read) return unreadable(job, read.error());
        heard = std::move(*read);
    }
    switch (action) {
        case Action::OpenFx:
            openedInstrument(job, *check);
            break;
        case Action::Revise:
            revised(job, result);
            break;
        case Action::OpenFile:
            importVoice(job, *check);
            break;
        case Action::SaveFile:
            status("Saved " + str(result, "instrument") + "    " + str(result, "path"));
            break;
        case Action::Check:
            if (!w_.code) break;
            checked(*check, result);
            if (!job.preview && !inspecting() && !draft_.dirty && !w_.code->adjusting())
                markPlayhead(*check);
            if (job.preview && jobs_.current(job) && jobs_.auditionCurrent(job))
                request(*job.preview);
            break;
        case Action::Preview: {
            const auto& p = *heard;
            playing_ = p.audition.value_or("");
            audition_ = job.request;
            w_.keys->setPlaying(job.request.key);
            const auto& solo = p.solo;
            const double peak = p.peak;
            std::string info = job.request.key >= 0
                                   ? p.instrument.value_or("") + "    " +
                                         MusicKeyboard::pitchName(job.request.key) +
                                         "    Velocity " + number(job.request.velocity, 2)
                               : solo && solo->byHand ? "Piano-roll note"
                               : solo             ? "Dry note    Line " + std::to_string(solo->line)
                               : p.mix            ? "In mix"
                               : p.referenceVoice ? "MIDI reference voice"
                                                  : "Full score";
            if (job.request.key >= 0 && p.pressure)
                info += "    Pressure " + std::to_string(std::lround(*p.pressure * 127));
            info +=
                peak == 0 ? "    Silent" : "    Peak " + number(20 * std::log10(peak), 3) + " dBFS";
            const auto& word = solo ? solo->word : p.word;
            const auto& turns = solo ? solo->turn : p.turn;
            if (word) {
                info += "    (" + *word + ")";
                if (turns) info += turnText(*turns);
            }
            if (p.listenGainDb) {
                info = std::string(job.request.tap.empty() ? "Without    " : "Tap    ") + info;
                if (*p.listenGainDb < -.001)
                    info += "    Trim " + number(*p.listenGainDb, 3) + " dB";
                if (p.dcRemoved.value_or(false)) info += "    DC removed";
            }
            if (!job.request.stage.empty()) heardStage(job, p, result, info);
            if (peak > 1) info += "    Above full scale";
            if (p.truncated.value_or(false)) info += "    Preview shortened";
            if (p.warnings && !p.warnings->empty()) info += "    " + p.warnings->front();
            // A pending choice belongs to its job. Stop, a failed render
            // or a new request must leave the previous comparison intact.
            if (job.request.compareWord && checked_ && jobs_.current(job) &&
                job.request.event == strike_.event && noteWords()) {
                clearWordEdit();
                strike_.noteWord = job.request.noteWord;
                if (p.wordEdit) heardWord(job, *p.wordEdit, info);
                if (inspecting()) trace(true);
            }
            status(info);
            break;
        }
        case Action::Write: {
            if (draft_.project != app_.projectGeneration() ||
                draft_.branch != app_.versions().branch())
                return follow();
            const bool gesture = draft_.env.has_value();
            auto next = read(str(result, gesture ? "automation_item" : "item"));
            // A drawing keeps its ID across revisions. A second client can
            // replace the program between our job committing and this poll,
            // even with code that produces exactly the same points.
            if (gesture && (!next || next->recipeHash != str(result, "recipe_hash"))) {
                draft_.drawing = model::Id::parse(str(result, "automation_item"));
                draft_.base.reset();
                history_.forgetClean();
                draft_.dirty = true;
                ++revision_;
                follow();
                return schedule(Clock::now());
            }
            if (!next || (!gesture && (!next->take || next->take->str() != str(result, "take"))))
                return status(gesture ? "Written. The drawing has since changed."
                                      : "Written. The active take has since changed.");
            const bool item = draft_.item.has_value();
            history_.apply(draft_,
                           [&](Sources& x) { music_draft::pinSources(x, job.sources, *next); });
            history_.setClean(*next);
            const bool revised = !jobs_.current(job);
            if (revised) music_draft::keepNewer(draft_, *next);
            draft_ = std::move(*next);
            rackNotes_.reset();
            cover_ = false;
            if (gesture) drawings_ = app_.head().autoItems;
            if (gesture || !draft_.midiHash.empty()) {
                // Recompute lane ownership against this take, even when the
                // notes we wrote sound identical to the previous check.
                checked_ = false;
                if (w_.code) due_ = Clock::now();
            }
            if (w_.code) {
                w_.length->setText(draft_.length);
                w_.seed->setText(draft_.seed);
            }
            ++revision_;
            conflict_ = false;
            takeRev_ = sourceRev_ = itemRev_ = 0;
            if (revised)
                status("Previous revision written. Your newer edits are still in the draft.");
            else if (gesture)
                status("Drawing saved. Drag its points by hand or update them here.");
            else if (result.find("edits"))
                status(
                    "New take active with your piano-roll edits. The previous take is still "
                    "available.");
            else if (const auto* rack = result.find("rack"); rack && rack->isObject()) {
                const auto& now = app_.head();
                const auto rackId = model::Id::parse(str(*rack, "rack"));
                const auto module = model::Id::parse(str(*rack, "module"));
                const auto on = model::Id::parse(str(result, "track"));
                const auto name = module && now.modules.contains(*module)
                                      ? notesName(now, *module) + " rack"
                                  : rackId && now.racks.contains(*rackId)
                                      ? model::rackLabel(now, *rackId) + " rack"
                                      : std::string("rack");
                const auto channel =
                    on && now.tracks.contains(*on) ? model::trackLabel(now, *on) : "its channel";
                status(str(*rack, "wiring") == "route"
                           ? "Notes written on " + channel + ", a new track routed to the " + name +
                                 ". Write again to add another take."
                           : "Notes written on " + channel + " for the " + name +
                                 ". Write again to add another take.");
            } else if (str(result, "kind") == "midi" && !item)
                status("MIDI item created. Add a track instrument to play the notes.");
            else
                status(item ? "New take active. The previous take is still available."
                            : "Item created. Write again to add another take.");
            break;
        }
        case Action::Rack:
            installedInRack(result);
            break;
        default: {
            std::string info = job.request.action == Action::Library
                                   ? "Saved " + voice_ + " to the instrument library."
                                   : "Created instrument track for " + voice_ + ".";
            if (job.request.action == Action::Library && result.find("requires_material"))
                info += " Choose the WAV next to the script as Material when loading it.";
            if (const auto* notes = result.find("notes"))
                info += "    " + std::to_string(notes->asInt()) + " notes copied.";
            if (const auto* warnings = result.find("warnings"))
                for (const auto& warning : warnings->asArray()) info += "    " + warning.asString();
            if (openEditor && w_.code)
                if (auto fx = model::Id::parse(str(result, "fx")))
                    if (auto opened = openEditor(*fx); !opened)
                        info += "    " + opened.error().message;
            status(info);
        }
    }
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
    if (scores_->visible() || transfer_->visible()) return;
    poll();
    if (!w_.code) return;
    follow();
    if (due_ && now >= *due_ && !jobs_.running()) {
        due_.reset();
        if (!conflict_) run({Action::Check});
    }
    if (pendingControls_ && checked_ && !adjustingControls()) controls(check_.controls);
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
    // The draft menu changes execution limits. Its icon's accessible name
    // must not replace the result of the choice just made in that menu.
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
    const auto audition = app_.auditionStatus();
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
    if (!w_.code || scores_->visible() || transfer_->visible()) return {};
    return jobs_.running() ? animation_ : due_ ? due_ : animation_;
}
}  // namespace supple::gui
