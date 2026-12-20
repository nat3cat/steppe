// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio

#include "music_scores.h"

#include <SDL3/SDL_keycode.h>
#include <supple/engine/music.h>
#include <supple/model/context.h>
#include <supple/ui/list.h>
#include <supple/ui/root.h>
#include <supple/ui/text_area.h>
#include <supple/ui/text_field.h>
#include <supple/views/lanes.h>
#include <algorithm>
#include <utility>

#include "music_editor.h"
#include "music_list_widgets.h"
#include "music_phrase.h"
#include "music_widgets.h"

namespace supple::gui {
using namespace music_ui;
namespace {
using model::Id;
using model::Kind;

std::string fold(std::string text) {
    for (char& ch : text)
        if (ch >= 'A' && ch <= 'Z') ch = static_cast<char>(ch + 'a' - 'A');
    return text;
}

std::string identity(const json::Value& row) {
    return str(row, "take") + "/" + str(row, "recipe_hash");
}

std::string countText(std::size_t n) { return std::to_string(n) + (n == 1 ? " score" : " scores"); }

std::string sourceName(const model::Session& song, Id id, bool recording) {
    const auto* it = song.items.find(id);
    if (!it) return recording ? "Missing recording" : "Missing MIDI item";
    auto name = views::Lanes::itemLabel(song, *it);
    return name.empty() ? model::trackLabel(song, it->track) : name;
}

}  // namespace

MusicScores::MusicScores(MusicEditor& editor) : editor_(editor) {
    editor.actions_.addUi("ui.music.scores", "View: music scores…", [this] { browse(); });
    editor.actions_.addUi("ui.music.at_playhead", "Music: edit score at playhead",
                          [this] { browse(true); });
    editor.actions_.addUiFor(
        "ui.music.update", "Music: update scores from an audio or MIDI item", "item",
        [this](const Value& value) -> Status {
            auto id = value.isString() ? Id::parse(value.asString()) : std::nullopt;
            if (!id && !value.isString() && !editor_.state_.selectedItems.empty())
                id = Id::parse(*editor_.state_.selectedItems.begin());
            const auto& song = editor_.app_.head();
            const auto* item = id ? song.items.find(*id) : nullptr;
            if (!item)
                return Error("gui.music", "Choose the audio or MIDI item used by the scores.");
            const auto* take = item->activeTake ? song.takes.find(*item->activeTake) : nullptr;
            const auto audio = take && take->source && take->source->kind == Kind::Media;
            update(*id, audio ? Mode::Input : Mode::Part);
            return {};
        });
}

void MusicScores::mount(ui::Node& pages, ui::Node& editor) {
    auto& page = pages.emplace<ui::Node>("music.scores.page");
    w_.page = &page;
    w_.editor = &editor;
    page.visible = writing_;
    editor.visible = !writing_;
    page.layout.dir = Dir::Column;
    auto& header = page.emplace<ui::PanelBar>("music.scores.header", 50);
    header.layout.padding = ui::Insets::xy(15, 8);
    auto& body = page.emplace<ui::Node>("music.scores.body");
    body.layout.dir = Dir::Column;
    body.layout.padding = ui::Insets::xy(16, 10);
    body.layout.gap = 6;
    w_.title = &header.emplace<ui::Heading>("music.scores.title", ui::Icon::Notes, "Scores");
    w_.title->layout.width = SizeRule::fraction();
    w_.search =
        &header.emplace<ui::TextField>("music.scores.search", "", "Find a score, track or section");
    w_.search->search = true;
    w_.search->layout.width = SizeRule::fixed(250);
    w_.search->onChange = [this](const auto&) { filter(); };
    w_.search->onSubmit = [this](const auto&) { open(); };
    w_.search->onOtherKey = [this](const auto& e) {
        return (e.key == SDLK_UP || e.key == SDLK_DOWN) && w_.list->onKey(e);
    };
    w_.amount = &header.emplace<ui::TextField>("music.scores.amount");
    w_.amount->layout.width = SizeRule::fixed(110);
    w_.space = &header.emplace<ui::Node>("music.scores.gap");
    w_.amount->onChange = [this](const auto&) { check(); };
    w_.location = &button(
        header, "music.scores.location", "At playhead", [this] { browse(mode_ == Mode::Song); },
        113);
    w_.refresh = &button(
        header, "music.scores.refresh", "Refresh",
        [this] {
            if (writing_) return;
            if (!sameSong() || written_) return browse();
            if (mode_ == Mode::Here) return browse(true);
            read(true);
        },
        86);
    w_.back = &button(header, "music.scores.back", "Back to draft", [this] { back(); }, 118);
    w_.back->icon = ui::Icon::Previous;
    w_.refresh->symbol(ui::Icon::Refresh);
    w_.refresh->layout.width = SizeRule::fixed(32);
    w_.summary = &label(body, "music.scores.summary", "");
    w_.summary->layout.height = SizeRule::fixed(22);

    auto& list = body.emplace<CheckedList>("music.scores.list", 48);
    w_.list = &list;
    list.layout.height = SizeRule::fraction();
    list.paintRow = [this](ui::Canvas& c, std::size_t i, const ui::Rect& r, bool selected) {
        paint(c, i, r, selected);
    };
    list.tick = [this](std::size_t i) { toggle(i); };
    list.onSelect = [this](std::size_t) { display(); };
    list.onActivate = [this](std::size_t i) {
        if (changing()) return toggle(i);
        open();
    };
    w_.detail = &label(body, "music.scores.detail", "", true);
    w_.detail->layout.height = SizeRule::fixed(22);
    w_.notice = &label(body, "music.scores.notice", "");
    w_.notice->layout.height = SizeRule::fixed(21);
    auto& actions = page.emplace<ui::PanelBar>("music.scores.actions", 50);
    w_.clear = &button(
        actions, "music.scores.clear", "Clear selection",
        [this] {
            if (!current() || writing_ || written_) return;
            for (auto& item : rows_) item.ticked = false;
            check();
        },
        138);
    actions.emplace<ui::Node>("music.scores.space").layout.width = SizeRule::fraction();
    w_.cancel = &button(actions, "music.scores.cancel", "Cancel update", [this] { cancel(); }, 144);
    w_.undo = &button(actions, "music.scores.undo", "Undo update", [this] { undo(); }, 134);
    w_.catchUp = &button(
        actions, "music.scores.part", "Update from part…",
        [this] {
            if (auto id = binding("part"); id && current()) update(*id, Mode::Part);
        },
        184);
    w_.recording = &button(
        actions, "music.scores.recording", "Update from recording…",
        [this] {
            if (auto id = binding("input"); id && current()) update(*id, Mode::Input);
        },
        207);
    w_.answers = &button(
        actions, "music.scores.answers", "Update answers…",
        [this] {
            if (const auto* choice = selected(); choice && current())
                update(choice->id, choice->kind == "midi" ? Mode::Part : Mode::Input);
        },
        162);
    w_.edit = &button(actions, "music.scores.edit", "Open score", [this] { open(); }, 130);
    w_.edit->icon = ui::Icon::Code;
    w_.edit->primary = true;
    w_.undo->icon = ui::Icon::Undo;
    w_.write = &button(actions, "music.scores.write", "Update", [this] { write(); }, 171);
    w_.write->primary = true;
    w_.write->icon = ui::Icon::Check;
    if (writing_) {
        if (const auto* controls = checked_.find("controls"))
            w_.amount->setText(number(controls->find(name_)->asDouble()));
        filter();
    }
}

bool MusicScores::visible() const { return w_.page && w_.page->visible; }

void MusicScores::closed() {
    stopChecking();
    w_ = {};
    if (!writing_) rows_.clear();
}

bool MusicScores::sameSong() const {
    return project_ == editor_.app_.projectGeneration() &&
           branch_ == editor_.app_.versions().branch();
}

bool MusicScores::current() const {
    return !stale_ && sameSong() && version_ == editor_.app_.head().version;
}

bool MusicScores::begin(Mode mode) {
    if (editor_.publishing()) {
        if (auto ok = editor_.show(); !ok && editor_.actions_.onError)
            editor_.actions_.onError(ok.error().message);
        return false;
    }
    if (!visible()) {
        if (auto ok = editor_.show(); !ok) {
            if (editor_.actions_.onError) editor_.actions_.onError(ok.error().message);
            return false;
        }
    } else
        editor_.panel_.raise();
    editor_.enterSheet(*w_.page, *w_.editor, *w_.list);
    stopChecking();
    mode_ = mode;
    written_.reset();
    redo_.reset();
    anchor_.reset();
    track_.reset();
    name_.clear();
    w_.search->setText("");
    return true;
}

void MusicScores::browse(bool here) {
    if (!begin(here ? Mode::Here : Mode::Song)) return;
    if (here) {
        track_ = editor_.selectedTrack();
        playhead_ = editor_.playhead ? editor_.playhead()
                    : editor_.range  ? editor_.range().first
                                     : 0.;
    }
    read();
}

void MusicScores::control(const std::string& name, double value) {
    if (!editor_.valid()) return;
    const auto& d = editor_.draft_;
    const auto source = d.item ? d.item : d.drawing;
    if (!source || !begin(Mode::Control)) return;
    anchor_ = source;
    name_ = name;
    track_ = d.track;
    if (d.env) {
        const auto& target = editor_.app_.head().envelopes.find(*d.env)->target;
        if (target.object.kind == Kind::Track) track_ = target.object;
    }
    w_.amount->setText(number(value));
    read();
}

void MusicScores::update(Id id, Mode mode) {
    if (!begin(mode)) return;
    anchor_ = id;
    name_ = sourceName(editor_.app_.head(), id, mode == Mode::Input);
    read();
}

void MusicScores::showEditor() {
    stopChecking();
    editor_.leaveSheet(*w_.page, *w_.editor);
    rows_.clear();
    filtered_.clear();
}

void MusicScores::back() {
    if (writing_ || !visible()) return;
    if (!editor_.history_.clean() && !editor_.draft_.dirty) return editor_.panel_.close();
    showEditor();
}

bool MusicScores::key(const ui::KeyEvent& e) {
    if (e.key == SDLK_ESCAPE) {
        if (!e.repeat && !writing_) back();
        return true;
    }
    if ((e.mods & ui::kCtrl) && e.key == SDLK_F) {
        if (!changing()) editor_.panel_.root().focus(w_.search);
        return true;
    }
    return false;
}

// Navigation is silent. Pick the latest attack sounding now, or the
// nearest attack in a rest. The engine has already mapped the item through
// trims, loops, time stretches, audio warps and the played MIDI period.
void MusicEditor::markPlayhead(const music_results::Check& report) {
    if (report.at) {
        w_.phrase->setPlayhead(report.at->sourceBeat);
        jump(report.at->line);
        return;
    }
    if (!report.sourceBeat) return;
    const auto at = *report.sourceBeat;
    if (at < 0) return status("The playhead is outside the score's recorded span.");
    w_.phrase->setPlayhead(at);
    static const std::vector<music_results::Event> none;
    const auto& notes = report.outline ? *report.outline : none;
    const auto& active = report.active ? *report.active : none;
    const auto& choices = active.size() ? active : notes;
    if (choices.empty()) return;
    auto distance = [at](const music_results::Event& note) { return std::abs(note.beat - at); };
    const auto& nearest =
        *std::min_element(choices.begin(), choices.end(),
                          [&](const auto& a, const auto& b) { return distance(a) < distance(b); });
    const auto event = static_cast<int>(nearest.event);
    const auto line = nearest.line;
    const bool limited = event > static_cast<int>(notes.size()) ||
                         (active.empty() && static_cast<std::size_t>(report.events) > notes.size());
    if (limited && active.empty())
        return status("The playhead is in a rest. Only the first 1,024 notes are visible.");
    if (line > 0) jump(line, nearest.column.value_or(1));
    if (limited) return status("This note falls outside the first 1,024 shown below the code.");
    w_.phrase->setSelectedEvent(event);
    if (report.kind == "audio") {
        strike_ = {Action::Preview, event};
        refresh();
    }
    if (!line) status("This note came from the piano roll.");
}

bool MusicScores::Score::eligible() const {
    return !draft && sourceState != "missing" && sourceState != "unavailable" &&
           sourceState != "self";
}

void MusicScores::read(bool keepSelection) {
    std::map<Id, std::pair<std::string, bool>> previous;
    if (keepSelection && changing() && sameSong())
        for (const auto& row : rows_)
            previous.emplace(row.id, std::pair{identity(row.facts), row.ticked});
    repeating_ = false;
    stopChecking();
    message_.clear();
    written_.reset();
    redo_.reset();
    rows_.clear();
    project_ = editor_.app_.projectGeneration();
    branch_ = editor_.app_.versions().branch();
    const auto& song = editor_.app_.head();
    observed_ = version_ = song.version;
    stale_ = false;

    // The same command, order and revision guards as a client outside
    // the window. Fetch every page before choosing the related scores.
    Value args = Value::object({{"limit", 128}});
    if (track_) args["track"] = track_->str();
    if (mode_ == Mode::Part) args["part"] = anchor_->str();
    if (mode_ == Mode::Input) args["input"] = anchor_->str();
    const auto& draft = editor_.draft_;
    std::string functions, source;
    bool found = false;
    for (;;) {
        auto result = editor_.bus_.execute({"music.list", args, kOrigin});
        if (!result) {
            message_ = result.error().message;
            rows_.clear();
            filter();
            return;
        }
        for (auto& row : (*result)["scores"].asArray()) {
            const auto beat = row["position"].asDouble();
            if (mode_ == Mode::Here &&
                (beat > playhead_ || beat + row["length"].asDouble() <= playhead_))
                continue;
            const auto id = Id::parse(str(row, row.find("item") ? "item" : "automation_item"));
            if (!id) continue;
            if (mode_ == Mode::Control) {
                if (!track_ && draft.env) {
                    const auto* env = song.envelopes.find(*draft.env);
                    if (!env || str(row, "target") != env->target.object.str()) continue;
                }
                if (*id == anchor_) {
                    functions = str(row, "functions_hash");
                    source = str(row, "source_hash");
                    found = true;
                }
                if (!row["controls"].find(name_)) continue;
            }
            Score s;
            s.beat = beat;
            s.bar = song.timeMap->barBeat(beat).bar;
            s.id = *id;
            s.draft = draft.dirty && draft.project == project_ && draft.branch == branch_ &&
                      (draft.item == id || draft.drawing == id);
            s.name = str(row, "name");
            if (s.name.empty()) s.name = "Untitled score";
            s.kind = str(row, "kind");
            if (auto env = Id::parse(str(row, "env")))
                s.owner = editor_.laneName(*env);
            else if (auto track = Id::parse(str(row, "track")))
                s.owner = model::trackLabel(song, *track);
            if (auto section = model::sectionAt(song, beat))
                s.section = song.regions.find(*section)->name;
            // A score can use both a pianist's notes and a recording.
            // On an update page only the chosen origin affects eligibility.
            auto origin = [&](std::string_view field, bool recording) {
                const auto* link = row.find(field);
                if (!link) return;
                const auto state = str(*link, "status");
                if (auto sourceId = Id::parse(str(*link, "item"))) {
                    if (!s.sourceName.empty()) s.sourceName += " · ";
                    s.sourceName += sourceName(song, *sourceId, recording);
                    if (const auto* originItem = song.items.find(*sourceId))
                        s.sourceTracks += " " + model::trackLabel(song, originItem->track);
                }
                if (state.empty() || state == "detached") {
                    if (s.info.empty()) s.info = recording ? "Saved recording" : "Saved part";
                    return;
                }
                if (!s.sourceState.empty() && s.sourceState != "current") {
                    if (s.sourceState == "changed" && state == "changed")
                        s.info = "Both changed";
                    else if (state != "current")
                        s.info += " · recording " + state;
                    return;
                }
                s.sourceState = state;
                s.info = recording ? "Recording" : "Part";
                s.info += state == "current" ? " up to date" : " " + state;
            };
            if (mode_ != Mode::Input) origin("part", false);
            if (mode_ != Mode::Part) origin("input", true);
            if (s.info.empty() && row["adjusted"].size()) s.info = "Adjusted controls";
            if (mode_ == Mode::Control) {
                for (const auto& a : row["adjusted"].asArray())
                    if (a.asString() == name_) s.adjusted = true;
                // A control update plays the saved part, even if its original is gone.
                s.sourceState.clear();
            } else if (following()) {
                if (s.id == anchor_) {
                    s.sourceState = "self";
                    s.info = "Reads its earlier take";
                }
                s.ticked = s.sourceState == "changed" && s.eligible();
            }
            s.facts = std::move(row);
            rows_.push_back(std::move(s));
        }
        if (!result->find("next")) break;
        args["first"] = (*result)["next"];
    }
    if (mode_ == Mode::Control) {
        if (!found || !editor_.valid()) {
            rows_.clear();
            message_ = "The original score has changed. Reopen it to choose a control.";
        }
        // Repeating the same move should keep the musician's exceptions.
        // Equality of control values alone cannot distinguish the bridge.
        if (last_.project == project_ && last_.branch == branch_ && last_.control == name_ &&
            (last_.anchor == anchor_ || (anchor_ && last_.results.contains(*anchor_)))) {
            for (const auto& row : rows_) {
                const auto it = last_.results.find(row.id);
                if (row.eligible() && it != last_.results.end() &&
                    it->second == identity(row.facts))
                    repeating_ = true;
            }
        }
        for (auto& s : rows_) {
            const bool related =
                (!functions.empty() && functions == str(s.facts, "functions_hash")) ||
                (!source.empty() && source == str(s.facts, "source_hash"));
            const auto it = last_.results.find(s.id);
            s.ticked = s.eligible() &&
                       (repeating_ ? it != last_.results.end() && it->second == identity(s.facts)
                                   : related && !s.adjusted);
        }
    }
    for (auto& row : rows_) {
        const auto it = previous.find(row.id);
        if (it != previous.end() && it->second.first == identity(row.facts))
            row.ticked = row.eligible() && it->second.second;
    }
    // Prefer the attack at a join to the previous section's release.
    if (mode_ == Mode::Here)
        std::stable_sort(rows_.begin(), rows_.end(),
                         [](const Score& a, const Score& b) { return a.beat > b.beat; });
    filter();
    if (changing() && message_.empty()) check();
}

void MusicScores::filter() {
    filtered_.clear();
    const auto search = fold(w_.search->text());
    for (std::size_t i = 0; i < rows_.size(); ++i) {
        const auto& item = rows_[i];
        if (!search.empty() &&
            fold(item.name + " " + item.owner + " " + item.section + " " + item.sourceName +
                 item.sourceTracks + " " + item.kind + " bar " + std::to_string(item.bar))
                    .find(search) == std::string::npos)
            continue;
        filtered_.push_back(i);
    }
    w_.list->setCount(filtered_.size());
    w_.list->select(filtered_.empty() ? std::nullopt : std::optional<std::size_t>(0));
    display();
}

const MusicScores::Score* MusicScores::selected() const {
    const auto i = w_.list->selected();
    return i && *i < filtered_.size() ? &rows_[filtered_[*i]] : nullptr;
}

std::optional<Id> MusicScores::binding(std::string_view field) const {
    const auto* item = selected();
    if (!item || changing()) return {};
    if (const auto* link = item->facts.find(field)) {
        auto id = Id::parse(str(*link, "item"));
        if (id != item->id) return id;
    }
    return {};
}

void MusicScores::open() {
    if (changing() || !current() || !selected()) return;
    const auto score = selected()->id.str();
    showEditor();
    const auto at = mode_ == Mode::Here ? std::optional<double>(playhead_) : std::nullopt;
    if (auto s = editor_.open(score, at); !s) editor_.status(s.error().message);
}

void MusicScores::toggle(std::size_t row) {
    if (!changing() || !current() || written_ || writing_ || row >= filtered_.size()) return;
    auto& item = rows_[filtered_[row]];
    if (!item.eligible()) return;
    item.ticked = !item.ticked;
    check();
}

void MusicScores::paint(ui::Canvas& c, std::size_t i, const ui::Rect& r, bool chosen) {
    const auto& s = rows_[filtered_[i]];
    const auto& theme = c.theme();
    const auto ink = theme.color("ink"), quiet = theme.color("ink-quiet"),
               accent = theme.color("accent"), rule = theme.color("rule");
    const auto text = [&](float x, float w, float line, const std::string& value, ui::Color color,
                          bool bold = false) {
        c.text({r.x + x, r.y + line, w, 20}, value, bold ? ui::Font::UiBold : ui::Font::Ui,
               theme.type(bold ? "body" : "small"), color);
    };
    const float start = changing() ? 43 : 50;
    if (!changing()) {
        const bool midi = s.kind == "midi", env = s.kind == "automation";
        const auto glyph = env ? ui::Icon::Automation : midi ? ui::Icon::Midi : ui::Icon::Audio;
        const auto tint = theme.color(env ? "track-orange" : midi ? "track-teal" : "track-blue");
        const ui::Rect tile{r.x + 10, r.y + 8, 32, 32};
        c.fillRound(tile, theme.radius("s"), tint.withAlpha(0.14f));
        ui::drawIcon(c, glyph, tile, tint, 18);
    }
    const float title = start + 70, owner = title + (r.w - title) * .34f,
                info = owner + (r.w - title) * .31f;
    if (!chosen) c.line({r.x, r.bottom() - .5f}, {r.right(), r.bottom() - .5f}, rule);
    if (changing()) CheckedList::box(c, r, s.ticked, s.eligible());
    text(start, 66, 4, "Bar " + std::to_string(s.bar), chosen ? accent : ink, true);
    text(start, 66, 24,
         s.kind == "automation" ? "Drawing"
         : s.kind == "midi"     ? "MIDI"
                                : "Audio",
         quiet);
    text(title, owner - title - 12, 4, s.name, ink, true);
    text(title, owner - title - 12, 24, s.section, quiet);
    const double beats = s.facts.find("length")->asDouble();
    const auto span = number(beats, 5) + (beats == 1 ? " beat" : " beats");
    text(owner, info - owner - 12, 4, s.owner == s.name ? span : s.owner, ink);
    if (s.facts.find("modified")->asBool())
        text(owner, info - owner - 12, 24, s.kind == "midi" ? "Piano-roll edits" : "Edited", quiet);
    text(info, r.w - info - 10, 4, s.info, s.ticked ? accent : ink, true);
    std::string sub = s.draft                                           ? "Unwritten draft"
                      : s.adjusted                                      ? "Already adjusted"
                      : mode_ != Mode::Control && !s.sourceName.empty() ? s.sourceName
                                                                        : "";
    if (!s.issue.empty()) sub = s.issue;
    text(info, r.w - info - 10, 24, sub,
         s.issue.empty() && !s.draft ? quiet : theme.color("track-orange"));
}

void MusicScores::display() {
    if (!visible()) return;
    const bool done = written_.has_value();
    const bool editable = changing() && !writing_ && !done && current();
    const auto count = static_cast<std::size_t>(
        std::count_if(rows_.begin(), rows_.end(), [](const Score& s) { return s.ticked; }));
    const auto countLabel = countText(count);
    auto heading = std::string("Scores");
    if (mode_ == Mode::Control) heading = "Set " + name_ + " to";
    if (following()) heading = "Update from " + name_;
    if (mode_ == Mode::Here) heading = "At playhead";
    w_.title->setText(heading);
    w_.title->layout.width = mode_ == Mode::Control ? SizeRule::content() : SizeRule::fraction();
    w_.title->layout.maxWidth = mode_ == Mode::Control ? 280 : 1e9f;
    show(*w_.space, mode_ == Mode::Control);
    w_.back->setText(editor_.history_.clean() || editor_.draft_.dirty ? "Back to draft" : "Close");
    enable(*w_.back, !writing_);
    w_.location->setText(mode_ == Mode::Song ? "At playhead" : "All scores");
    w_.refresh->setText(done || !sameSong() ? "All scores" : "Refresh");
    show(*w_.location, !done && sameSong());
    enable(*w_.location, !writing_);
    enable(*w_.refresh, !writing_);
    show(*w_.amount, mode_ == Mode::Control);
    enable(*w_.amount, editable);
    show(*w_.search, !changing());
    show(*w_.edit, !changing());
    enable(*w_.edit, current() && selected());
    show(*w_.catchUp, binding("part").has_value());
    enable(*w_.catchUp, current());
    show(*w_.recording, binding("input").has_value());
    enable(*w_.recording, current());
    const auto* lead = selected();
    const auto& song = editor_.app_.head();
    const bool answers =
        !changing() && current() && lead &&
        ((lead->kind == "audio" && engine::music_code::recordingReaders(song, lead->id)) ||
         (lead->kind == "midi" && engine::music_code::readers(song, lead->id).total));
    show(*w_.answers, answers);
    show(*w_.write, changing() && !writing_ && !done);
    enable(*w_.write, ready_ && editable);
    w_.write->setText("Update " + countLabel);
    show(*w_.clear, changing() && !writing_ && !done);
    enable(*w_.clear, editable && count);
    show(*w_.undo, done);
    enable(*w_.undo, done && current());
    show(*w_.cancel, writing_);
    static_cast<CheckedList*>(w_.list)->checkboxes = changing();
    w_.list->invalidate();
    std::string summary;
    if (done && !current())
        summary = "This list shows an earlier update.";
    else if (done && pendingAnswers_)
        summary = countText(pendingAnswers_) +
                  (pendingAnswers_ == 1 ? " still uses" : " still use") +
                  " an earlier take. Choose All scores to find the answers.";
    else if (done)
        summary = "Updated " + countLabel + ". Return to the editor or undo the update here.";
    else if (mode_ == Mode::Control && repeating_)
        summary = "Your last group starts selected. Check the sections before updating again.";
    else if (mode_ == Mode::Control)
        summary =
            "Related scores start selected. Adjusted controls keep their settings unless you tick "
            "them.";
    else if (mode_ == Mode::Input) {
        const auto* input = rows_.empty() ? nullptr : rows_.front().facts.find("input");
        if (input && input->find("notice"))
            summary =
                "These scores hear the original recording, before playback speed and timing edits.";
        else
            summary =
                "Choose which scores should hear the current recording. Earlier takes keep their "
                "samples.";
    } else if (mode_ == Mode::Part)
        summary =
            "Choose the scores that should hear the latest notes and pedal. Each keeps its own "
            "settings.";
    else {
        summary = countText(filtered_.size());
        if (mode_ == Mode::Here) {
            if (sameSong() && track_ && editor_.app_.head().tracks.contains(*track_))
                summary += " on " + model::trackLabel(editor_.app_.head(), *track_);
            summary +=
                " at bar " + std::to_string(editor_.app_.head().timeMap->barBeat(playhead_).bar);
        } else
            summary += "    •    Active takes and automation drawings in song order";
    }
    w_.summary->setText(summary);
    std::string detail, notice;
    if (const auto* item = selected()) {
        detail = item->name;
        if (item->owner != item->name) detail += "    •    " + item->owner;
        detail += "    •    Bar " + std::to_string(item->bar);
        if (!item->section.empty()) detail += "    •    " + item->section;
        if (!item->issue.empty())
            detail = item->name + "    •    " + item->issue;
        else if (item->draft)
            detail += "    •    Write or discard the draft before updating this score.";
        else if (!item->info.empty())
            detail += "    •    " + item->info;
    } else if (mode_ == Mode::Here)
        detail = "No written score here. Try All scores or move the playhead and refresh.";
    else if (mode_ == Mode::Input)
        detail = "No written scores use this recording.";
    else if (mode_ == Mode::Part)
        detail = "No written scores use this MIDI item.";
    else if (mode_ == Mode::Control)
        detail = "No written scores on this track use that control.";
    else
        detail = rows_.empty() ? "Write a take or draw automation to see it here." : "No matches.";
    if (!message_.empty())
        notice = message_;
    else if (!changing())
        notice = "Double-click a score or press Enter to edit it.";
    else if (following() && selected() && selected()->sourceState == "self")
        notice = mode_ == Mode::Input
                     ? "Open this score and choose the current item as Material to sample it again."
                     : "Open this score and choose the current item as Part to read it again.";
    else if (following() && selected() &&
             (selected()->sourceState == "missing" || selected()->sourceState == "unavailable"))
        notice =
            mode_ == Mode::Input
                ? "The saved audio still plays. Open a score and choose a new recording under "
                  "Material."
                : "The saved notes still play. Open a score and choose a new MIDI item under Part.";
    else if (!count && following() && !rows_.empty() &&
             std::all_of(rows_.begin(), rows_.end(),
                         [](const auto& row) { return row.sourceState == "current"; }))
        notice = mode_ == Mode::Input ? "All these scores already use the current recording."
                                      : "All these scores already use the latest notes and pedal.";
    else if (!count && !rows_.empty())
        notice = "Tick a row or press Enter to include it.";
    else if (!job_.empty())
        notice = "Checking " + countLabel + "…";
    else if (ready_)
        notice = "Ready to update " + countLabel + " in one undo step.";
    if (!writing_ && !current())
        notice = !sameSong() ? "The project or branch changed. Choose All scores to start again."
                 : done      ? "History has moved. Choose All scores to see the current takes."
                             : "The song changed. Refresh and check your selection again.";
    w_.detail->setText(detail);
    w_.notice->setText(notice);
    w_.detail->hint.name = detail;
    w_.notice->hint.name = notice;
}

void MusicScores::stopChecking() {
    if (writing_) return;
    ready_ = false;
    checked_ = {};
    if (!job_.empty()) {
        editor_.bus_.jobs().release(job_);
        job_.clear();
    }
}

void MusicScores::check() {
    if (writing_ || written_ || !current()) return;
    stopChecking();
    message_.clear();
    auto targets = Value::array();
    double amount = 0;
    const bool valid = mode_ != Mode::Control || parse(w_.amount->text(), amount);
    for (auto& item : rows_) {
        item.issue.clear();
        const auto& row = item.facts;
        if (mode_ == Mode::Control) {
            item.info = number(row.find("controls")->find(name_)->asDouble(), 7);
            if (item.ticked && valid) item.info += "  →  " + number(amount, 7);
        }
        if (!item.ticked) continue;
        auto target = Value::object(
            {{item.id.kind == Kind::AutoItem ? "automation_item" : "item", item.id.str()},
             {"expect_hash", str(row, "recipe_hash")}});
        if (row.find("midi_hash")) target["expect_midi_hash"] = str(row, "midi_hash");
        if (mode_ == Mode::Part)
            target["expect_part_hash"] = str(*row.find("part"), "current_hash");
        if (mode_ == Mode::Input)
            target["expect_input_hash"] = str(*row.find("input"), "current_hash");
        targets.push_back(std::move(target));
    }
    if (!valid)
        message_ = "Enter a number for " + name_ + ".";
    else if (targets.size() > 32)
        message_ = "Choose at most 32 scores for one update.";
    else if (targets.size()) {
        checked_ =
            Value::object({{"scores", std::move(targets)}, {"job", true}, {"dry_run", true}});
        if (mode_ == Mode::Part)
            checked_["refresh_part"] = true;
        else if (mode_ == Mode::Input)
            checked_["refresh_input"] = true;
        else
            checked_["controls"] = Value::object({{name_, amount}});
        auto job = editor_.bus_.execute({"music.revise", checked_, kOrigin});
        if (!job)
            message_ = job.error().message;
        else
            job_ = str(*job, "job");
    }
    display();
}

void MusicScores::write() {
    if (!current() || !ready_ || writing_ || written_ || !job_.empty()) return;
    auto args = checked_;
    args["dry_run"] = false;
    ready_ = false;
    auto started = editor_.bus_.execute({"music.revise", std::move(args), kOrigin});
    if (!started)
        message_ = started.error().message;
    else {
        writing_ = true;
        job_ = str(*started, "job");
        message_ = "Updating scores…";
    }
    display();
}

void MusicScores::cancel() {
    if (!writing_) return;
    (void)editor_.bus_.jobs().cancel(job_);
    poll();
}

void MusicScores::reloadDraft(bool before) {
    auto& d = editor_.draft_;
    if (!sameSong() || d.dirty || d.branch != branch_ || d.project != project_) return;
    for (const auto& item : rows_) {
        if (!item.ticked || (item.id != d.item && item.id != d.drawing)) continue;
        // A fader or label edit after publication needn't leave a clean
        // draft behind. An independent change to its take still matters.
        if (!before && !current()) {
            const auto* step = written_ ? editor_.app_.versions().version(*written_) : nullptr;
            if (!step || !step->session) return;
            const auto& head = editor_.app_.head();
            if (d.item) {
                const auto* atWrite = step->session->items.find(item.id);
                const auto* now = head.items.find(item.id);
                if (!atWrite || !now || now->activeTake != atWrite->activeTake) return;
            } else {
                const auto* atWrite = step->session->autoItems.find(item.id);
                const auto* now = head.autoItems.find(item.id);
                if (!atWrite || !now || now->music != atWrite->music) return;
            }
        }
        auto next = editor_.read(item.id.str());
        if (next) {
            editor_.load(std::move(*next), true);
            if (visible()) editor_.panel_.root().focus(w_.list);
        }
        return;
    }
}

void MusicScores::undo() {
    if (!written_ || !current()) return;
    auto back = editor_.bus_.execute({"history.undo", Value::object(), kOrigin});
    if (!back) {
        message_ = back.error().message;
        return display();
    }
    undone();
}

void MusicScores::undone() {
    const auto step = written_;
    reloadDraft(true);
    read(true);
    redo_ = step;
    message_ = mode_ == Mode::Input  ? "Update undone. The lead recording is unchanged."
               : mode_ == Mode::Part ? "Update undone. The MIDI item still has your edits."
                                     : "Update undone. The earlier settings are back.";
    display();
}

void MusicScores::poll() {
    if (job_.empty()) return;
    auto state = editor_.bus_.jobs().status(job_);
    if (state && str(*state, "status") == "running") {
        if (writing_ && visible()) {
            const auto& progress = (*state)["progress"];
            const auto message = str(progress, "message");
            if (!message.empty())
                w_.notice->setText(
                    message + "    •    " +
                    std::to_string(static_cast<int>(progress.find("fraction")->asDouble() * 100)) +
                    "%");
        }
        return;
    }
    editor_.bus_.jobs().release(job_);
    job_.clear();
    const bool write = std::exchange(writing_, false);
    if (!state)
        message_ = state.error().message;
    else if (auto* e = state->find("error"))
        message_ = str(*e, "message");
    else if (str(*state, "status") != "done") {
        message_ = "Update cancelled. No scores changed.";
        if (write && current()) ready_ = true;
    } else {
        const auto& reply = (*state)["result"];
        if (write) {
            version_ = static_cast<std::uint64_t>(reply.find("version")->asInt());
            written_ = version_;
            redo_.reset();
            const auto count = static_cast<std::size_t>(reply.find("written")->asInt());
            pendingAnswers_ = static_cast<std::size_t>(reply.find("pending_answers")->asInt());
            message_ = "Updated " + countText(count) + " in one undo step.";
            if (mode_ == Mode::Control) {
                last_ = {project_, branch_, name_, anchor_, {}};
                std::size_t i = 0;
                for (const auto& row : rows_)
                    if (row.ticked) last_.results[row.id] = identity(reply.find("scores")->at(i++));
            }
            reloadDraft();
            observed_ = version_;
            applied_.clear();
            // A write may complete after the panel and its fields have gone.
            if (const auto* controls = checked_.find("controls"))
                appliedAmount_ = number(controls->find(name_)->asDouble());
            for (auto& item : rows_) {
                if (!item.ticked) continue;
                if (following()) item.info = "Updated";
                applied_[item.id] = item.info;
            }
        } else if (current()) {
            ready_ = reply.find("ready")->asBool();
            std::size_t i = 0, errors = 0;
            for (auto& item : rows_) {
                if (!item.ticked) continue;
                const auto& row = reply.find("scores")->at(i++);
                if (const auto* error = row.find("error")) {
                    item.issue = str(*error, "message");
                    const auto prefix = item.id.str() + " — ";
                    if (item.issue.starts_with(prefix)) item.issue.erase(0, prefix.size());
                    ++errors;
                }
            }
            if (!ready_)
                message_ = countText(errors) + (errors == 1 ? " needs" : " need") +
                           " attention. Untick a blocked row to update the others.";
        }
    }
    if (!visible()) {
        if (write && editor_.actions_.onNotice) editor_.actions_.onNotice(message_);
        rows_.clear();
    } else
        display();
}

void MusicScores::sync() {
    poll();
    if (!visible() || writing_) return;
    const auto head = editor_.app_.head().version;
    if (redo_ && sameSong() && *redo_ == head) {
        // Reuse the before/after rows from the parent. Re-reading the
        // updated scores would select a new group and lose the undo target.
        stopChecking();
        written_ = std::exchange(redo_, std::nullopt);
        observed_ = version_ = head;
        stale_ = false;
        if (mode_ == Mode::Control) w_.amount->setText(appliedAmount_);
        for (auto& item : rows_) {
            item.issue.clear();
            auto found = applied_.find(item.id);
            item.ticked = found != applied_.end();
            if (item.ticked)
                item.info = found->second;
            else if (mode_ == Mode::Control)
                item.info = number(item.facts.find("controls")->find(name_)->asDouble(), 7);
        }
        reloadDraft();
        message_ = "Update restored. The new settings are back.";
        return display();
    }
    if (written_ && sameSong() && observed_ != head) {
        observed_ = head;
        const auto* step = editor_.app_.versions().version(*written_);
        if (step && !step->parents.empty() && step->parents.front() == head) return undone();
        if (head == *written_) {
            stale_ = false;
            reloadDraft();
            return display();
        }
    }
    if (!stale_ && !current()) {
        stale_ = true;
        stopChecking();
        display();
    }
}
}  // namespace supple::gui
