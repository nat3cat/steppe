// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// The scene menu's Lay out scenes… dialog (docs/specs/gui-arrange.md#clip-launcher).
#include <algorithm>
#include <functional>
#include <memory>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "launcher_internal.h"
#include "supple/ui/dialog.h"
#include "supple/ui/forms.h"
#include "supple/ui/root.h"
#include "supple/ui/scroll_view.h"
#include "supple/ui/text_field.h"
#include "supple/ui/widgets.h"
#include "supple/views/arrange.h"
#include "supple/views/launcher.h"
#include "supple/views/object_name.h"

namespace supple::views {

namespace {

// A field as a command's whole number: digits, with spaces only at the ends;
// 0 for anything else. Past a billion it is held there, so a number past a
// command's limit is still sent and the command's refusal says the limit.
std::int64_t wholeNumber(std::string_view text) {
    while (!text.empty() && text.front() == ' ') text.remove_prefix(1);
    while (!text.empty() && text.back() == ' ') text.remove_suffix(1);
    constexpr std::int64_t kHeld = 1000000000;
    std::int64_t value = 0;
    for (char ch : text) {
        if (ch < '0' || ch > '9') return 0;
        value = std::min(kHeld, value * 10 + (ch - '0'));
    }
    return value;
}

constexpr float kRowHeight = 28, kRowGap = 3, kMarkWidth = 8, kUnitWidth = 32, kFieldWidth = 76;
constexpr int kRowsShown = 8;  // more scroll
constexpr std::int64_t kMostBars = 100000;

class LayOutDialog : public ui::Dialog {
  public:
    LayOutDialog(ArrangeView& view, std::function<void()> close)
        : Dialog("launcher.layout", ui::Icon::Launcher, "Lay out scenes", 442),
          view_(view),
          now_(view.noteIds()),
          close_(std::move(close)) {
        addClose(close_);
        addScenes();
        addHarmony();
        status_ = &body().emplace<ui::TextBlock>("launcher.layout.status", "");
        actions().emplace<ui::Node>("launcher.layout.actions.pad").layout.width =
            ui::SizeRule::fraction();
        run_ =
            &actions().emplace<ui::Button>("launcher.layout.run", "Lay out", [this] { layOut(); });
        run_->primary = true;
        run_->icon = ui::Icon::Arrange;
        refresh();
    }

  private:
    struct Row {
        model::Id scene;            // as it was called when the dialog opened
        ui::Label* mark = nullptr;  // before the row a refusal is about
        ui::Checkbox* use = nullptr;
        ui::TextField* bars = nullptr;
        bool edited = false;  // by hand: it keeps what was typed
    };

    static ui::Label& addMark(ui::Node& line, const std::string& row) {
        auto& mark = line.emplace<ui::Label>("launcher.layout.mark." + row, "", ui::Font::UiBold,
                                             "small", "armed");
        mark.layout.width = ui::SizeRule::fixed(kMarkWidth);
        return mark;
    }

    void addScenes() {
        body().emplace<ui::Section>("launcher.layout.sequence", "Sequence", ui::Icon::Arrange);
        auto& list = body().emplace<ui::ScrollView>("launcher.layout.scenes");
        list.layout.height = ui::SizeRule::content();
        list.layout.maxHeight = kRowsShown * kRowHeight + (kRowsShown - 1) * kRowGap;
        list.content().layout.dir = ui::Layout::Dir::Column;
        list.content().layout.gap = kRowGap;
        const std::vector<model::Id>& scenes = view_.launcherGrid().scenes();
        rows_.reserve(scenes.size());
        for (std::size_t i = 0; i < scenes.size(); ++i) {
            const std::string n = std::to_string(i);
            Row row{.scene = scenes[i]};
            auto& line = ui::addRow(list.content(), "launcher.layout.scene." + n, kRowHeight, 4);
            row.mark = &addMark(line, n);
            row.use = &line.emplace<ui::Checkbox>("launcher.layout.use." + n,
                                                  objectName(view_.session(), scenes[i]), true);
            row.use->layout.width = ui::SizeRule::fraction();
            row.use->onToggle = [this](bool) { refresh(); };
            row.bars = &line.emplace<ui::TextField>("launcher.layout.bars." + n);
            row.bars->layout.width = ui::SizeRule::fixed(kFieldWidth);
            row.bars->onChange = [this, i](const std::string&) {
                rows_[i].edited = true;
                refresh();
            };
            line.emplace<ui::Label>("launcher.layout.unit." + n, "bars", ui::Font::Ui, "small",
                                    "ink-quiet")
                .layout.width = ui::SizeRule::fixed(kUnitWidth);
            rows_.push_back(row);
        }
        auto& from = ui::addRow(body(), "launcher.layout.from", kRowHeight, 4);
        fromMark_ = &addMark(from, "from");
        from.emplace<ui::Label>("launcher.layout.from.label", "From bar", ui::Font::Ui, "small",
                                "ink-quiet")
            .layout.width = ui::SizeRule::fraction();
        from_ = &from.emplace<ui::TextField>("launcher.layout.bar",
                                             std::to_string(barAfterArrangement(view_.session())));
        from_->layout.width = ui::SizeRule::fixed(kFieldWidth);
        from_->onChange = [this](const std::string&) { refresh(); };
        // Under the scenes' fields, which leave room for their scroll bar.
        from.emplace<ui::Node>("launcher.layout.from.pad").layout.width =
            ui::SizeRule::fixed(kUnitWidth + ui::ScrollBar::kThickness);
    }

    // The same two choices as the scene menu's: one state.
    void addHarmony() {
        body().emplace<ui::Section>("launcher.layout.harmony", "Harmony", ui::Icon::Chords);
        const auto choice = [this](const std::string& id, const char* label,
                                   bool SceneLaying::* field) {
            ui::addRow(body(), id + ".row", kRowHeight)
                .emplace<ui::Checkbox>(id, label, view_.sceneLaying().*field)
                .onToggle = [this, field](bool on) {
                SceneLaying next = view_.sceneLaying();
                next.*field = on;
                view_.setSceneLaying(next);
            };
        };
        choice("launcher.layout.follow", "Follow the song's key and chords",
               &SceneLaying::followSong);
        choice("launcher.layout.context", "Write harmony to the context track",
               &SceneLaying::writeContext);
    }

    // The bars of the rows not edited by hand follow the rows before them
    // (sceneBars where each would land, so a meter change between them is
    // counted), and Lay out is enabled while a scene is checked.
    void refresh() {
        const bool any = std::ranges::any_of(rows_, [](const Row& r) { return r.use->checked(); });
        if (run_->enabled != any) {
            run_->enabled = any;
            run_->invalidate();
        }
        const std::int64_t from = wholeNumber(from_->text());
        if (from < 1 || from > kMostBars) return;  // said at Lay out
        int place = static_cast<int>(from);
        for (Row& row : rows_) {
            if (!row.use->checked()) continue;
            std::int64_t bars = wholeNumber(row.bars->text());
            if (!row.edited) {
                const auto scene = now_(row.scene);
                if (!scene) continue;  // said at Lay out
                bars = sceneBars(view_.session(), *scene, place);
                if (const std::string text = std::to_string(bars); row.bars->text() != text)
                    row.bars->setText(text);
            }
            place += static_cast<int>(std::min(bars, kMostBars));
        }
    }

    // `at`: the mark of the row the text is about, if any.
    void say(const std::string& text, const ui::Label* at) {
        for (const Row& row : rows_) row.mark->setText(row.mark == at ? "•" : "");
        fromMark_->setText(fromMark_ == at ? "•" : "");
        status_->setText(text);
    }

    // A field that is not a whole number from 1 (the commands' own lower
    // limit) is the dialog's to say, since text cannot be sent; every other
    // limit is the command's.
    void layOut() {
        json::Value sequence = json::Value::array();
        std::vector<const Row*> sent;
        for (const Row& row : rows_) {
            if (!row.use->checked()) continue;
            const auto scene = now_(row.scene);
            if (!scene) return say(row.use->text() + " isn't here any more", row.mark);
            const std::int64_t bars = wholeNumber(row.bars->text());
            if (bars < 1)
                return say(row.use->text() + ": give its bars as a whole number from 1", row.mark);
            sequence.push_back(json::Value::object({{"scene", scene->str()}, {"bars", bars}}));
            sent.push_back(&row);
        }
        if (sent.empty()) return;
        const std::int64_t bar = wholeNumber(from_->text());
        if (bar < 1) return say("From bar: give a whole number from 1", fromMark_);
        auto args = json::Value::object({{"sequence", std::move(sequence)}, {"bar", bar}});
        addLaying(args, view_.sceneLaying());
        const auto done = view_.runLauncher("arrangement.build", std::move(args));
        if (done)
            close_();  // destroys this
        else
            refuse(done.error(), sent);
    }

    // The command's own words, with scene names for ids. A refusal of the
    // arguments' form says its first listed error; the path (the error's, or
    // that one's) names the entry, so its row is marked and named; then the
    // hint (the listed error's own: the wrapper's only says to fix it).
    void refuse(const Error& error, const std::vector<const Row*>& sent) {
        const Error& first = error.details.empty() ? error : error.details[0];
        std::string text = objectNames(view_.session(), error.message);
        if (!error.details.empty()) text += ": " + objectNames(view_.session(), first.message);
        const ui::Label* mark = nullptr;
        std::string_view path = first.path;
        if (path.starts_with("/args")) path.remove_prefix(5);
        if (constexpr std::string_view kEntry = "/sequence/"; path.starts_with(kEntry)) {
            path.remove_prefix(kEntry.size());
            path = path.substr(0, path.find('/'));
            const auto entry = static_cast<std::size_t>(wholeNumber(path));
            if (!path.empty() && entry < sent.size()) {
                const std::string& scene = sent[entry]->use->text();
                mark = sent[entry]->mark;
                if (text.find(scene) == std::string::npos) text = scene + ": " + text;
            }
        } else if (path == "/bar") {
            mark = fromMark_;
            text = "From bar: " + text;
        }
        if (!first.hint.empty()) text += "; " + first.hint;
        say(text, mark);
    }

    ArrangeView& view_;
    Selection::Renamed now_;  // since it opened
    std::function<void()> close_;
    std::vector<Row> rows_;
    ui::Label* fromMark_ = nullptr;
    ui::TextField* from_ = nullptr;
    ui::TextBlock* status_ = nullptr;
    ui::Button* run_ = nullptr;
};

}  // namespace

void openLayOutDialog(ui::Node& owner, ArrangeView& view) {
    ui::Root* root = owner.root();
    if (!root || view.launcherGrid().scenes().empty()) return;
    root->closePopups();
    root->openPopup(std::make_unique<LayOutDialog>(view, [root] { root->closePopups(); }), {},
                    ui::Placement::Center);
}

}  // namespace supple::views
