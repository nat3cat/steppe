// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// A player's named sounds on the piano roll. Read the definitions only
// when asked. The notes remain ordinary turns, even after an edit.
#include "midi_editor.h"

#include <SDL3/SDL_keycode.h>
#include <algorithm>
#include <utility>
#include "music_widgets.h"
#include "supple/engine/app.h"
#include "supple/model/schemas.h"
#include "supple/ui/controls.h"
#include "supple/ui/list.h"
#include "supple/ui/popup.h"

namespace supple::gui {
namespace {
using namespace music_ui;
const cmd::Origin kRoll{cmd::Origin::Type::Ui, "midi", {}};
constexpr float kWordsWidth = 185;
constexpr float kValueWidth = 107;
using Turns = std::map<midi::Knob, double>;

std::string amount(double value) {
    if (value == 0) return "Base";
    return (value < 0 ? "−" : "+") + number(std::abs(value), 6);
}

// Compare the offsets, not the automated value that happened to be on
// the knob when playback stopped. Missing turns have offset zero.
struct Amounts {
    std::size_t count = 0;
    bool varies = false;
    double first = 0;
    void include(double value) {
        if (count++ == 0)
            first = value;
        else
            varies |= first != value;
    }
};
struct Change {
    std::string knob, before, after;
    bool changes = false;
};

void cell(ui::Canvas& c, const ui::Rect& r, float start, float width, const std::string& text,
          const char* ink, bool bold = false) {
    c.text({r.x + start, r.y, width, r.h}, text, bold ? ui::Font::UiBold : ui::Font::Ui,
           c.theme().type("small"), c.theme().color(ink));
}

std::string targetTitle(const RollState& state, bool pooled) {
    std::string title = "Try a word · ";
    if (state.selected.size() == 1) {
        const auto i = *state.selected.begin();
        const auto& n = state.notes[i];
        title += harmony::spell(state.drawnPitch(i, n), state.namePlace(i, n));
        if (n.chordSize > 1)
            title += " · " + std::to_string(n.chordIndex + 1) + "/" + std::to_string(n.chordSize);
    } else
        title += std::to_string(state.selected.size()) + " notes";
    if (pooled) title += " · Shared";
    return title;
}
}  // namespace

class MidiEditor::WordPanel final : public ui::Node {
  public:
    WordPanel(MidiEditor& editor, std::uint64_t version, bool pooled)
        : Node("midi.words"),
          editor_(editor),
          app_(editor.app_),
          bus_(editor.dispatcher_),
          version_(version),
          generation_(app_.projectGeneration()),
          loadVersion_(app_.loadOverridesVersion()),
          branch_(app_.versions().branch()),
          item_(editor.state_.item),
          selected_(editor.state_.selected),
          layers_(editor.wordLayers_) {
        const auto& roll = editor_.state_;
        if (roll.following && roll.passesDiffer && !roll.clip) pass_ = roll.pass;
        for (const auto i : selected_) {
            indices_.push_back(static_cast<std::int64_t>(i));
            if (const auto& turns = roll.notes[i].turns)
                for (const auto& t : *turns) current_[*t.knob].include(t.amount);
        }
        // Padding, labels and disabled buttons belong to this keyboard context too.
        interactive = focusable = clipsChildren = true;
        layout.dir = Dir::Column;
        layout.padding = ui::Insets::all(16);
        layout.width = SizeRule::fixed(588);
        layout.height = SizeRule::fixed(356);
        layout.gap = 8;
        auto& top = row(*this, "midi.words.top", 30);
        top.emplace<ui::Label>("midi.words.title", targetTitle(roll, pooled), ui::Font::UiBold,
                               "body")
            .layout.width = SizeRule::fraction();
        if (layers_.size() > 1)
            layer_ = &button(top, "midi.words.layer", "", [this] { layerMenu(); }, 222);
        else
            single_ = &label(top, "midi.words.instrument", layers_.front().name, true);

        auto& heading = row(*this, "midi.words.heading", 18, 0);
        label(heading, "midi.words.word", "Word").layout.width = SizeRule::fixed(kWordsWidth + 14);
        label(heading, "midi.words.knob", "Knob").layout.width = SizeRule::fraction();
        label(heading, "midi.words.before", "Current").layout.width = SizeRule::fixed(kValueWidth);
        after_ = &label(heading, "midi.words.after", "With word");
        after_->layout.width = SizeRule::fixed(kValueWidth);
        auto& body = row(*this, "midi.words.body", 156, 6);
        body.layout.height = SizeRule::fraction();
        list_ = &body.emplace<ui::List>("midi.words.list");
        list_->layout.width = SizeRule::fixed(kWordsWidth);
        list_->layout.height = SizeRule::fraction();
        list_->rowHeight = 26;
        list_->paintRow = [this](auto& c, auto i, const auto& r, bool highlighted) {
            if (i < choices_.size()) cell(c, r, 8, r.w - 16, choices_[i].name, "ink", highlighted);
        };
        list_->onSelect = [this](auto index) { choose(index); };
        // Selection already starts the job on the second press of a double-click.
        list_->onActivate = [this](auto) {
            if (job_.empty() || !trying_) listen(true);
        };
        detail_ = &body.emplace<ui::List>("midi.words.changes");
        detail_->layout.width = SizeRule::fraction();
        detail_->layout.height = SizeRule::fraction();
        detail_->rowHeight = 26;
        // A click on amounts is for reading. Tab still reaches this list
        // explicitly so a long comparison can be scrolled by keyboard.
        detail_->focusable = false;
        detail_->onSelect = [this](auto) {
            if (!detail_->focused()) detail_->select(std::nullopt);
        };
        detail_->paintRow = [this](auto& c, auto i, const auto& r, bool) {
            if (i >= changes_.size()) return;
            const auto& change = changes_[i];
            const auto width = after_->bounds().w;
            const auto x = detail_->bounds().w - 2 * width;
            cell(c, r, 8, x - 14, change.knob, "ink");
            cell(c, r, x, width - 6, change.before, "ink-quiet");
            cell(c, r, x + width, r.w - x - width - 5, change.after,
                 change.changes ? "accent" : "ink-quiet", change.changes);
        };
        auto& options = row(*this, "midi.words.options", 26);
        keep_ = &options.emplace<ui::Toggle>("midi.words.keep", "Keep other turns", "accent",
                                             [this](bool) {
                                                 if (choice_) choose(*choice_);
                                             });
        keep_->layout.width = SizeRule::fixed(kWordsWidth);
        keep_->textSize = "small";
        keep_->offInk = "ink";
        keep_->hint.name = "Keep offsets on vocabulary knobs left out of the word.";
        explanation_ = &label(options, "midi.words.explain", "");
        explanation_->layout.width = SizeRule::fraction();
        status_ = &label(*this, "midi.words.message", "", true);
        status_->layout.height = SizeRule::fixed(20);
        auto& controls = row(*this, "midi.words.controls", 30);
        currentButton_ =
            &button(controls, "midi.words.current", "Hear current", [this] { listen(false); }, 114);
        hear_ = &button(controls, "midi.words.hear", "Hear word", [this] { listen(true); }, 101);
        stop_ = &button(
            controls, "midi.words.stop", "Stop",
            [this] {
                stop();
                refresh();
            },
            62);
        controls.emplace<ui::Node>("midi.words.space").layout.width = SizeRule::fraction();
        close_ = &button(
            controls, "midi.words.close", "Close", [this] { editor_.root_.closePopup(); }, 76);
        apply_ = &button(controls, "midi.words.apply", "Apply", [this] { apply(); }, 84);
        currentButton_->hint.name = "A · Hear the selection as played on this track";
        hear_->hint.name = "B · Hear the same selection with the chosen word";
        apply_->setTextColor("accent");
        load(0);
    }
    ~WordPanel() override { stop(); }
    void focusList() {
        if (!choices_.empty()) editor_.root_.focus(list_);
    }
    void arrange(const ui::Canvas& canvas, const ui::Rect& r) override {
        // Let the lists scroll before sacrificing any action. Keep the
        // headings aligned with the columns as the window gets narrower.
        const bool compact = r.w < 540 || r.h < 350;
        const float margin = compact ? 8 : 16;
        layout.padding = ui::Insets::all(margin);
        layout.gap = compact ? 4 : 8;
        const float room = std::max(0.f, r.w - margin * 2);
        const auto names = std::min(kWordsWidth, room / 3);
        const auto amounts = std::min(kValueWidth, room * .19f);
        list_->layout.width = keep_->layout.width = SizeRule::fixed(names);
        find("midi.words.word")->layout.width = SizeRule::fixed(names + 14);
        find("midi.words.before")->layout.width = after_->layout.width = SizeRule::fixed(amounts);
        if (layer_) layer_->layout.width = SizeRule::fixed(std::min(222.f, room * .45f));
        auto& controls = currentButton_->parent()->layout;
        controls.gap = layout.gap;
        const auto buttons = {currentButton_, hear_, stop_, close_, apply_};
        float needed = 0;
        for (auto* b : buttons) needed += b->layout.width.value;
        // There's also a flexible spacer before Close.
        const float free = room - static_cast<float>(buttons.size()) * controls.gap;
        const float scale = std::clamp(free / needed, 0.f, 1.f);
        for (auto* b : buttons) b->layout.maxWidth = b->layout.width.value * scale;
        Node::arrange(canvas, r);
    }
    void paint(ui::Canvas&) override {}
    bool onKey(const ui::KeyEvent& key) override {
        if (key.key == SDLK_TAB && (key.mods == 0 || key.mods == ui::kShift)) {
            std::vector<ui::Node*> order{layer_, list_, detail_, keep_, currentButton_,
                                         hear_,  stop_, close_,  apply_};
            std::erase_if(order, [](auto* node) { return !node || !node->enabled; });
            auto it = std::find(order.begin(), order.end(), editor_.root_.focused());
            if (key.mods == ui::kShift)
                it = std::prev(it == order.begin() ? order.end() : it);
            else if (it == order.end() || ++it == order.end())
                it = order.begin();
            editor_.root_.focus(*it);
            return true;
        }
        if (!key.mods && (key.key == SDLK_UP || key.key == SDLK_DOWN) && list_->enabled) {
            focusList();
            return list_->onKey(key);
        }
        if (key.mods || key.repeat) return false;
        if (key.key == SDLK_A || key.key == SDLK_B) {
            listen(key.key == SDLK_B);
            return true;
        }
        if (key.key != SDLK_SPACE) return false;
        stop();
        refresh();
        return true;
    }

    std::string job() const { return job_; }
    bool busy() const { return !job_.empty() || !playing_.empty(); }
    void poll() {
        if (!current()) {
            if (!stale_) {
                stale_ = true;
                stop();
                refresh();
            }
            return;
        }
        if (audio_ != bool(app_.engine())) {
            if (!app_.engine()) stop();
            refresh();
        }
        if (!job_.empty()) {
            auto state = bus_.jobs().status(job_);
            if (state && str(*state, "status") == "running") return;
            bus_.jobs().release(job_);
            job_.clear();
            if (!state)
                message_ = state.error().message;
            else if (const auto* error = state->find("error"))
                fail(str(*error, "code"), str(*error, "message"));
            else if (const auto* result = state->find("result")) {
                playing_ = str(*result, "audition");
                if (trying_ && result->find("changed")->asInt() == 0) noChange_ = true;
                std::string what = trying_ ? choices_[*choice_].name : "Current";
                if (const auto* warnings = result->find("warnings"); warnings && warnings->size())
                    message_ = warnings->at(0).asString();
                else if (result->find("peak")->asDouble() < 1e-6)
                    message_ = "No sound on this track. Check the instrument and fader.";
                else if (result->find("truncated")->asBool())
                    message_ = what + " · Only the beginning played";
                else if (trying_ && noChange_)
                    message_ = what + " · These notes already have those turns.";
                else
                    message_ = what + " · " + number(result->find("seconds")->asDouble(), 3) + " s";
            } else
                message_ = "Cancelled";
            refresh();
        }
        if (!playing_.empty()) {
            const auto heard = app_.auditionStatus();
            if (!heard.playing || heard.path != playing_) {
                playing_.clear();
                refresh();
            }
        }
    }

  private:
    struct Choice {
        std::string name;
        Turns amounts;
    };
    bool current() const {
        const auto& roll = editor_.state_;
        return !stale_ && version_ == app_.head().version &&
               generation_ == app_.projectGeneration() &&
               loadVersion_ == app_.loadOverridesVersion() && branch_ == app_.versions().branch() &&
               item_ == roll.item && selected_ == roll.selected && (!pass_ || *pass_ == roll.pass);
    }
    void layerMenu() {
        if (!current()) return poll();
        std::vector<ui::MenuItem> menu;
        for (std::size_t i = 0; i < layers_.size(); ++i) {
            ui::MenuItem m;
            m.label = layers_[i].name;
            m.shortcut = "Layer " + std::to_string(i + 1);
            m.checked = i == picked_;
            m.run = [this, i] {
                if (!current()) return poll();
                load(i);
                focusList();
            };
            menu.push_back(std::move(m));
        }
        auto& root = editor_.root_;
        root.openPopup(ui::makeMenu("midi.words.layers", std::move(menu),
                                    [this] { editor_.root_.closePopup(); }),
                       layer_->bounds());
    }
    void load(std::size_t index) {
        stop();
        choice_.reset();
        picked_ = index;
        frozen_ = false;
        refused_ = false;
        keep_->setOn(false);
        choices_.clear();
        scope_.clear();
        issue_.clear();
        const auto& layer = layers_[picked_];
        if (layer_) layer_->setText(std::to_string(picked_ + 1) + " · " + layer.name + "…");
        auto args = Value::object({{"item", item_}, {"fx", layer.fx}});
        auto vocab = bus_.execute({"midi.words", std::move(args), kRoll});
        if (!vocab) {
            const auto& error = vocab.error();
            if (error.code == "track.frozen") {
                frozen_ = true;
                issue_ = "Unfreeze this track to use the instrument’s words.";
            } else if (error.code == "plugin.disabled")
                issue_ = "The instrument is disabled. Choose Enable in the FX window.";
            else if (error.code == "music.instrument")
                issue_ = "Can’t read this instrument. Check File → Project instruments…";
            else
                issue_ = error.message;
        } else {
            if (single_) single_->setText(str(*vocab, "instrument"));
            for (const auto& [name, settings] : vocab->find("words")->asObject()) {
                Choice word{name, {}};
                for (const auto& entry : settings.asArray()) {
                    auto knob = model::schemaOf<midi::Knob>().decode(*entry.find("knob"));
                    if (!knob) continue;
                    scope_.insert(*knob);
                    word.amounts.emplace(*knob, entry.find("amount")->asDouble());
                }
                choices_.push_back(std::move(word));
            }
            std::sort(choices_.begin(), choices_.end(),
                      [](const auto& a, const auto& b) { return a.name < b.name; });
            if (choices_.empty()) issue_ = "This instrument has no words.";
        }
        list_->select(std::nullopt);
        list_->setCount(choices_.size());
        if (!choices_.empty()) list_->scrollTo(0);
        compare();
        refresh();
    }

    void compare() {
        // Only show knobs in use, or moved by the proposal. A hand turn
        // outside this player's vocabulary always survives.
        const auto* word = choice_ ? &choices_[*choice_] : nullptr;
        auto knobs = current_;
        if (word)
            for (const auto& [knob, value] : word->amounts) knobs.try_emplace(knob);
        changes_.clear();
        conflict_ = false;
        bool changed = false;
        std::size_t omitted = 0;
        std::string other;
        for (const auto& [knob, amounts] : knobs) {
            const bool mixed =
                amounts.varies || (amounts.count != selected_.size() && amounts.first != 0);
            const auto before = mixed ? "Mixed" : amount(amounts.first);
            std::optional<double> set;
            if (word) {
                if (auto it = word->amounts.find(knob); it != word->amounts.end())
                    set = it->second;
                else if (scope_.contains(knob)) {
                    if (!omitted++) other = knob.name;
                    if (!keep_->on()) set = 0;
                }
            }
            // set_turns also checks a descriptor when clearing a knob.
            // A retired range must not look like an unchanged offset.
            if (word && amounts.count && !scope_.contains(knob)) {
                for (const auto& candidate : scope_)
                    if (candidate.key == knob.key &&
                        (!keep_->on() || word->amounts.contains(candidate))) {
                        conflict_ = true;
                        break;
                    }
            }
            const bool changing = set && (mixed || amounts.first != *set);
            changes_.push_back({knob.name, before,
                                !word ? ""
                                : set ? amount(*set)
                                      : before,
                                changing});
            changed |= changing;
        }
        noChange_ = word && !changed && !conflict_;
        after_->setText(word ? word->name : "With word");
        detail_->select(std::nullopt);
        detail_->setCount(changes_.size());
        if (!changes_.empty()) detail_->scrollTo(0);
        if (omitted == 1)
            explanation_->setText(other +
                                  (keep_->on() ? " stays as played." : " returns to base."));
        else if (omitted)
            explanation_->setText(std::to_string(omitted) + (keep_->on()
                                                                 ? " other turns stay as played."
                                                                 : " other turns return to base."));
        else if (layers_.size() > 1)
            explanation_->setText("All matching layers hear these turns.");
        else if (editor_.state_.clip)
            explanation_->setText("Hear the clip once from song beat zero.");
        else
            explanation_->setText("The amounts are offsets from the knobs’ bases.");
    }
    void refresh() {
        audio_ = bool(app_.engine());
        const bool word = !stale_ && choice_.has_value();
        enable(*list_, !stale_ && !choices_.empty());
        enable(*detail_, !changes_.empty());
        if (layer_) enable(*layer_, !stale_);
        enable(*currentButton_, !stale_ && !frozen_ && audio_);
        enable(*keep_, !stale_ && !choices_.empty());
        enable(*hear_, word && !conflict_ && audio_);
        enable(*stop_, busy());
        enable(*apply_, word && !conflict_ && !refused_ && !noChange_);
        if (stale_)
            status_->setText("The selection or song changed. Close and select the notes again.");
        else if (conflict_)
            status_->setText(
                "A note already turns a different knob with this key. Clear the old turn first.");
        else if (!message_.empty())
            status_->setText(message_);
        else if (!issue_.empty())
            status_->setText(issue_);
        else if (noChange_)
            status_->setText("These notes already have those turns.");
        else if (!audio_)
            status_->setText("Audio is off. You can still apply a word.");
        else
            status_->setText(
                "Choose a word to hear it. A plays the current notes, B tries the word.");
    }
    void choose(std::size_t i) {
        if (!current()) return poll();
        if (i >= choices_.size()) return;
        choice_ = i;
        refused_ = false;
        stop();
        compare();
        if (app_.engine() && !conflict_)
            listen(true);
        else
            refresh();
    }
    void fail(const std::string& code, const std::string& why) {
        if (trying_ && (code == "midi.word_merge" || code == "midi.turn" || code == "midi.word"))
            refused_ = true;
        message_ = why;
    }
    Value request(bool word) const {
        auto args = Value::object({{"notes", indices_}});
        if (word) {
            args["word"] = choices_[*choice_].name;
            args["fx"] = layers_[picked_].fx;
            args["keep_others"] = keep_->on();
        }
        return args;
    }

    void listen(bool proposed) {
        if (!current()) return poll();
        if (!app_.engine() || frozen_ || (proposed && (!choice_ || conflict_))) return;
        stop();
        trying_ = proposed;
        auto args = request(proposed);
        args["item"] = item_;
        args["play"] = true;
        args["job"] = true;
        if (pass_) args["pass"] = *pass_;
        auto r = bus_.execute({"midi.preview", std::move(args), kRoll});
        if (!r)
            fail(r.error().code, r.error().message);
        else {
            job_ = str(*r, "job");
            message_ = "Preparing " +
                       (proposed ? choices_[*choice_].name : std::string("current notes")) + "…";
        }
        refresh();
    }
    void stop() {
        if (!job_.empty()) {
            // The worker may have won the audition slot since the last
            // frame. Never stop a newer audition from another window.
            auto status = bus_.jobs().status(job_);
            if (status && status->find("result"))
                playing_ = str(*status->find("result"), "audition");
            (void)bus_.jobs().cancel(job_);
            bus_.jobs().release(job_);
            job_.clear();
        }
        if (!playing_.empty() && app_.auditionStatus().path == playing_)
            (void)bus_.execute({"audition.stop", Value::object(), kRoll});
        playing_.clear();
        message_.clear();
    }
    void apply() {
        if (!current()) return poll();
        if (!choice_ || conflict_ || noChange_ || refused_) return;
        stop();
        auto op = request(true);
        op["op"] = "word";
        auto done = editor_.edit(json::Array{std::move(op)}, version_);
        if (!done) {
            message_ = done.error().message;
            refused_ = true;
            refresh();
            return;
        }
        editor_.root_.closePopup();
    }

    MidiEditor& editor_;
    engine::EngineApp& app_;
    cmd::Dispatcher& bus_;
    const std::uint64_t version_, generation_, loadVersion_;
    const std::string branch_, item_;
    const std::set<std::size_t> selected_;
    const std::vector<Layer> layers_;
    std::optional<int> pass_;
    json::Array indices_;
    std::map<midi::Knob, Amounts> current_;
    std::set<midi::Knob> scope_;
    std::vector<Choice> choices_;
    std::vector<Change> changes_;
    std::size_t picked_ = 0;
    std::optional<std::size_t> choice_;
    bool conflict_ = false, frozen_ = false;
    bool trying_ = false, noChange_ = false, stale_ = false, refused_ = false, audio_ = false;
    std::string job_, playing_, message_, issue_;
    ui::List *list_ = nullptr, *detail_ = nullptr;
    ui::Label *status_ = nullptr, *single_ = nullptr, *after_ = nullptr, *explanation_ = nullptr;
    ui::Button *currentButton_ = nullptr, *hear_ = nullptr, *stop_ = nullptr, *apply_ = nullptr,
               *close_ = nullptr, *layer_ = nullptr;
    ui::Toggle* keep_ = nullptr;
};

void MidiEditor::openWords() {
    if (words_) return;
    if (!isOpen() || state_.audio) return refuse("Open a MIDI item or clip to try a word.");
    const auto version = beginGesture();
    if (!isOpen() || state_.selected.empty() || *state_.selected.rbegin() >= state_.notes.size())
        return refuse("Select the notes you want to try a word on.");
    if (wordLayers_.empty() && !wordPathIssue_.empty()) return refuse(wordPathIssue_);
    if (wordLayers_.empty()) return refuse("Choose notes on a track with a music instrument.");
    const auto owner = midiOwner(app_.head(), state_.item);
    if (!owner || !owner->source) return;
    auto panel = std::make_unique<WordPanel>(*this, version, owner->source->pooled);
    words_ = panel.get();
    root_.openPopup(std::move(panel), {}, ui::Placement::Center, [this] { words_ = nullptr; });
    words_->focusList();
}
void MidiEditor::closeWords() {
    while (words_ && root_.popupOpen()) root_.closePopup();
}
void MidiEditor::pollWords() {
    if (words_) words_->poll();
}
std::string MidiEditor::wordJob() const { return words_ ? words_->job() : std::string{}; }
bool MidiEditor::hearingWords() const { return words_ && words_->busy(); }
}  // namespace supple::gui
