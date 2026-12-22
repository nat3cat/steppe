// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// The scene menu's Lay out scenes… dialog (gui.md §4.15).
#include <algorithm>
#include <memory>
#include <string>
#include <string_view>
#include <utility>

#include "supple/time/timeline.h"
#include "supple/ui/canvas.h"
#include "supple/ui/dialog.h"
#include "supple/ui/forms.h"
#include "supple/ui/root.h"
#include "supple/ui/scroll_view.h"
#include "supple/ui/text_field.h"
#include "supple/ui/theme.h"
#include "supple/ui/widgets.h"
#include "supple/views/arrange.h"
#include "supple/views/launcher.h"
#include "supple/views/object_name.h"

namespace supple::views {

namespace {

// A dialog field as a command's whole number: digits, with spaces only at
// the ends; 0 for anything else (empty, a sign, a point, a space between
// digits). Any length: past a billion it is held there, so a number past a
// command's limit is still sent and the command's refusal says the limit.
std::int64_t wholeNumber(std::string_view text) {
    while (!text.empty() && text.front() == ' ') text.remove_prefix(1);
    while (!text.empty() && text.back() == ' ') text.remove_suffix(1);
    if (text.empty()) return 0;
    constexpr std::int64_t kHeld = 1000000000;
    std::int64_t value = 0;
    for (char ch : text) {
        if (ch < '0' || ch > '9') return 0;
        value = std::min(kHeld, value * 10 + (ch - '0'));
    }
    return value;
}

// The index in "/sequence/<i>/…" from `at` (past "/sequence/"); npos if none.
std::size_t wholeNumberAt(const std::string& path, std::size_t at) {
    std::size_t end = at;
    while (end < path.size() && path[end] >= '0' && path[end] <= '9') ++end;
    if (end == at) return std::string::npos;
    return static_cast<std::size_t>(wholeNumber(std::string_view(path).substr(at, end - at)));
}

// The Lay out dialog's status: the text wrapped to the dialog's width, its
// height following the lines (one line's when empty).
class LayOutNote : public ui::Node {
  public:
    explicit LayOutNote(std::string id) : Node(std::move(id)) {
        layout.height = ui::SizeRule::content();
    }
    void setText(std::string text) {
        if (text == text_) return;
        text_ = std::move(text);
        relayout();
        invalidate();
    }
    std::string valueText() const override { return text_; }
    ui::Size measure(const ui::Canvas& c, ui::Size available) override {
        const float size = c.theme().type("small");
        const std::size_t lines =
            text_.empty() ? 1 : c.wrap(text_, ui::Font::Ui, size, available.w).size();
        return {available.w, static_cast<float>(std::max<std::size_t>(1, lines)) * size * 1.4f};
    }
    void paint(ui::Canvas& c) override {
        const ui::Rect b = bounds();
        const float size = c.theme().type("small");
        float y = b.y;
        for (const std::string& line : c.wrap(text_, ui::Font::Ui, size, b.w)) {
            c.text({b.x, y, b.w, size * 1.4f}, line, ui::Font::Ui, size, c.theme().color("ink"),
                   ui::kLeft | ui::kMiddle);
            y += size * 1.4f;
        }
    }

  private:
    std::string text_;
};

}  // namespace

void LauncherHeader::openLayOut() {
    ui::Root* r = root();
    if (!r) return;
    const model::Session& s = view_.session();
    const std::vector<model::Id> scenes = launcherColumns(s).scenes;
    if (scenes.empty()) return;
    r->closePopups();
    auto form =
        std::make_unique<ui::Dialog>("launcher.layout", ui::Icon::Launcher, "Lay out scenes", 442);
    form->addClose([r] { r->closePopups(); });
    auto& body = form->body();
    auto row = [](ui::Node& parent, const std::string& id) -> ui::Node& {
        return parent.emplace<ui::CommandRow>(id, 28);
    };
    body.emplace<ui::Section>("launcher.layout.sequence", "Sequence", ui::Icon::Arrange);
    // Each scene in pane order, for its longest clip's whole bars where it
    // would land after the ones before it. Past eight scenes their rows
    // scroll. A row a refusal is about gets a mark before its check.
    auto& list = body.emplace<ui::ScrollView>("launcher.layout.scenes");
    list.layout.height = ui::SizeRule::content();
    list.layout.maxHeight = 8 * 28 + 7 * 3;
    list.content().layout.dir = ui::Layout::Dir::Column;
    list.content().layout.gap = 3;
    const int start = barAfterArrangement(s);
    int at = start;
    // Lay out is enabled while a scene is checked: an empty sequence has
    // nothing to lay out.
    auto runnable = [r, count = scenes.size()] {
        bool any = false;
        for (std::size_t i = 0; i < count && !any; ++i)
            if (const auto* use = dynamic_cast<const ui::Checkbox*>(
                    r->find("launcher.layout.use." + std::to_string(i))))
                any = use->checked();
        if (ui::Node* button = r->find("launcher.layout.run"); button && button->enabled != any) {
            button->enabled = any;
            button->invalidate();
        }
    };
    // A row's bars until edited by hand follow the rows before it: unticking
    // a row, editing a bars field or From bar works the others out again
    // (sceneBars where each would land, so a meter change between them is
    // counted). A row edited by hand keeps what was typed.
    auto edited = std::make_shared<std::vector<bool>>(scenes.size(), false);
    auto recompute = [this, r, scenes, edited] {
        const auto* fromField = dynamic_cast<const ui::TextField*>(r->find("launcher.layout.bar"));
        std::int64_t from = fromField ? wholeNumber(fromField->text()) : 0;
        if (from < 1 || from > 100000) return;  // the dialog or the command says so at Lay out
        const model::Session& now = view_.session();
        int place = static_cast<int>(from);
        for (std::size_t i = 0; i < scenes.size(); ++i) {
            const std::string n = std::to_string(i);
            const auto* use =
                dynamic_cast<const ui::Checkbox*>(r->find("launcher.layout.use." + n));
            auto* field = dynamic_cast<ui::TextField*>(r->find("launcher.layout.bars." + n));
            if (!use || !field || !use->checked()) continue;  // not laid: takes no bars
            std::int64_t bars = 0;
            if ((*edited)[i]) {
                bars = wholeNumber(field->text());
            } else {
                bars = sceneBars(now, scenes[i], place);
                if (field->text() != std::to_string(bars)) field->setText(std::to_string(bars));
            }
            place += static_cast<int>(std::clamp<std::int64_t>(bars, 0, 100000));
        }
    };
    for (std::size_t i = 0; i < scenes.size(); ++i) {
        const std::int64_t bars = sceneBars(s, scenes[i], at);
        at += static_cast<int>(bars);
        const std::string n = std::to_string(i);
        auto& line = row(list.content(), "launcher.layout.scene." + n);
        line.layout.gap = 4;
        line.emplace<ui::Label>("launcher.layout.mark." + n, "", ui::Font::UiBold, "small", "armed")
            .layout.width = ui::SizeRule::fixed(8);
        auto& use =
            line.emplace<ui::Checkbox>("launcher.layout.use." + n, objectName(s, scenes[i]), true);
        use.layout.width = ui::SizeRule::fraction();
        use.onToggle = [runnable, recompute](bool) {
            runnable();
            recompute();
        };
        auto& barsField =
            line.emplace<ui::TextField>("launcher.layout.bars." + n, std::to_string(bars));
        barsField.layout.width = ui::SizeRule::fixed(76);
        barsField.onChange = [edited, i, recompute](const std::string&) {
            (*edited)[i] = true;
            recompute();
        };
        line.emplace<ui::Label>("launcher.layout.unit." + n, "bars", ui::Font::Ui, "small",
                                "ink-quiet")
            .layout.width = ui::SizeRule::fixed(32);
    }
    auto& from = row(body, "launcher.layout.from");
    from.layout.gap = 4;
    from.emplace<ui::Label>("launcher.layout.mark.from", "", ui::Font::UiBold, "small", "armed")
        .layout.width = ui::SizeRule::fixed(8);
    from.emplace<ui::Label>("launcher.layout.from.label", "From bar", ui::Font::Ui, "small",
                            "ink-quiet")
        .layout.width = ui::SizeRule::fraction();
    auto& fromField = from.emplace<ui::TextField>("launcher.layout.bar", std::to_string(start));
    fromField.layout.width = ui::SizeRule::fixed(76);
    fromField.onChange = [recompute](const std::string&) { recompute(); };
    // Under the scenes' fields, which leave room for their scroll bar.
    from.emplace<ui::Node>("launcher.layout.from.pad").layout.width =
        ui::SizeRule::fixed(32 + ui::ScrollBar::kThickness);
    // The same two choices as the scene menu's: one state.
    body.emplace<ui::Section>("launcher.layout.harmony", "Harmony", ui::Icon::Chords);
    const SceneLaying laying = view_.sceneLaying();
    auto& follow =
        row(body, "launcher.layout.follow.row")
            .emplace<ui::Checkbox>("launcher.layout.follow", "Follow the song's key and chords",
                                   laying.followSong);
    follow.onToggle = [this](bool on) {
        SceneLaying next = view_.sceneLaying();
        next.followSong = on;
        view_.setSceneLaying(next);
    };
    auto& context =
        row(body, "launcher.layout.context.row")
            .emplace<ui::Checkbox>("launcher.layout.context", "Write harmony to the context track",
                                   laying.writeContext);
    context.onToggle = [this](bool on) {
        SceneLaying next = view_.sceneLaying();
        next.writeContext = on;
        view_.setSceneLaying(next);
    };
    body.emplace<LayOutNote>("launcher.layout.status");
    auto& actions = form->actions();
    actions.emplace<ui::Node>("launcher.layout.actions.pad").layout.width =
        ui::SizeRule::fraction();
    // Lay out: the checked scenes, in order. A field that is not a whole
    // number from 1 (the commands' own lower limit) is the dialog's to say,
    // since text cannot be sent; every other limit is the command's, whose
    // refusal is said with the scenes' names, its hint, and a mark on the
    // row its path points at.
    auto run = [this, r, count = scenes.size(), scenes] {
        // `mark`: the row (an index into scenes), "from", or none.
        auto show = [r, count](const std::string& text, const std::string& mark) {
            for (std::size_t i = 0; i < count; ++i)
                if (auto* m = dynamic_cast<ui::Label*>(
                        r->find("launcher.layout.mark." + std::to_string(i))))
                    m->setText(mark == std::to_string(i) ? "•" : "");
            if (auto* m = dynamic_cast<ui::Label*>(r->find("launcher.layout.mark.from")))
                m->setText(mark == "from" ? "•" : "");
            if (auto* note = dynamic_cast<LayOutNote*>(r->find("launcher.layout.status")))
                note->setText(text);
        };
        std::vector<std::pair<model::Id, std::int64_t>> sequence;
        std::vector<std::size_t> rows;  // the dialog's row of each entry sent
        for (std::size_t i = 0; i < count; ++i) {
            const std::string n = std::to_string(i);
            const auto* use =
                dynamic_cast<const ui::Checkbox*>(r->find("launcher.layout.use." + n));
            if (!use || !use->checked()) continue;
            const auto* field =
                dynamic_cast<const ui::TextField*>(r->find("launcher.layout.bars." + n));
            const std::int64_t bars = field ? wholeNumber(field->text()) : 0;
            if (bars < 1) {
                show(use->text() + ": give its bars as a whole number from 1", n);
                return;
            }
            sequence.emplace_back(scenes[i], bars);
            rows.push_back(i);
        }
        if (sequence.empty()) return;  // Lay out is disabled then
        const auto* barField = dynamic_cast<const ui::TextField*>(r->find("launcher.layout.bar"));
        const std::int64_t bar = barField ? wholeNumber(barField->text()) : 0;
        if (bar < 1) {
            show("From bar: give a whole number from 1", "from");
            return;
        }
        auto done = layOut(sequence, static_cast<int>(bar));
        if (done) {
            r->closePopups();
            return;
        }
        // The command's own words, with scene names for ids. A refusal of
        // the arguments' form says its first listed error; the path (the
        // error's, or that error's) names the entry, so its row is marked
        // and named; then the hint.
        const Error& e = done.error();
        const Error& first = e.details.empty() ? e : e.details[0];
        std::string path = first.path;
        if (path.rfind("/args", 0) == 0) path = path.substr(5);
        std::string mark, prefix, text = objectNames(view_.session(), e.message);
        if (!e.details.empty()) text += ": " + objectNames(view_.session(), first.message);
        if (path.rfind("/sequence/", 0) == 0) {
            const std::size_t entry = wholeNumberAt(path, 10);
            if (entry < rows.size()) {
                mark = std::to_string(rows[entry]);
                if (const auto* use =
                        dynamic_cast<const ui::Checkbox*>(r->find("launcher.layout.use." + mark));
                    use && text.find(use->text()) == std::string::npos)
                    prefix = use->text() + ": ";
            }
        } else if (path == "/bar") {
            mark = "from";
            prefix = "From bar: ";
        }
        // The listed error's own hint; the wrapper's ("fix the listed
        // argument errors") says nothing more here.
        const std::string& fix = first.hint;
        show(prefix + text + (fix.empty() ? std::string() : "; " + fix), mark);
    };
    auto& lay = actions.emplace<ui::Button>("launcher.layout.run", "Lay out", run);
    lay.primary = true;
    lay.icon = ui::Icon::Arrange;
    r->openPopup(std::move(form), {}, ui::Placement::Center);
    runnable();
}

}  // namespace supple::views
