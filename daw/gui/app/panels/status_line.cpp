// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "panels/status_line.h"

#include <algorithm>
#include <cmath>
#include <memory>
#include <string_view>

#include "supple/json/get.h"
#include "supple/views/modulation_words.h"
#include "supple/views/object_name.h"
#include "supple/views/track_layout.h"

namespace supple::gui {

std::string countsText(const model::Session& s) {
    const std::size_t tracks = views::countTracks(s);
    const std::size_t scenes = s.scenes.size();
    std::string text = std::to_string(tracks) + (tracks == 1 ? " track  " : " tracks  ");
    if (scenes > 0)  // the launcher's, only when there are some
        text += std::to_string(scenes) + (scenes == 1 ? " scene  " : " scenes  ");
    return text + "version " + std::to_string(s.version);
}

std::string recordingNote(const model::Session& session,
                          const std::vector<std::pair<std::string, json::Value>>& events) {
    std::string failure, warnings;
    json::Value routes = json::Value::object({{"warnings", json::Value::array()}});
    for (const auto& [topic, payload] : events) {
        const std::string message = json::text(payload, "message");
        if (topic == "record.error") {
            const std::string file = json::text(payload, "file");
            failure = "Recording failed: " +
                      (!message.empty() ? message : json::text(payload, "error", "storage error")) +
                      "; written audio kept" + (file.empty() ? "" : " (" + file + ")");
        }
        if (topic != "record.warning") continue;
        // A recording's copy drops its routes past the limit rather than
        // being refused (ADR-0096): said in the GUI's words from the
        // warning's code and path, never its text (views::modulationNote).
        if (json::text(payload, "code").starts_with("modulation.")) {
            routes["warnings"].push_back(payload);
            continue;
        }
        if (warnings.find(message) != std::string::npos) continue;  // once each; or empty
        warnings += (warnings.empty() ? "" : "; ") + message;
    }
    std::string out = failure;
    for (const std::string& said : {warnings, views::modulationNote(session, routes)})
        if (!said.empty()) out += (out.empty() ? "" : "; ") + said;
    return out;
}

void StatusNote::set(const std::string& text) {
    // No id reaches the user: each is said by name (views::objectNames).
    text_ = views::objectNames(app_.head(), text);
    setAt_ = clock();
    project_ = app_.projectGeneration();
    ++serial_;
}

std::string StatusNote::current(const ui::Hint& hint, const AppActions& actions) {
    if (app_.projectGeneration() != project_ || clock() - setAt_ >= kLife) text_.clear();
    if (hint != hovered_) {
        hovered_ = hint;
        serialAtHover_ = serial_;
    }
    if (serial_ == serialAtHover_) {
        // An action this build does not have has no name.
        const actions::Action* action = actions.registry().find(hint.action);
        const std::string name = hint.name.empty() && action ? action->name : hint.name;
        const std::string keys = hint.action.empty() ? "" : actions.keysFor(hint.action, true);
        if (!name.empty()) return keys.empty() ? name : name + " (" + keys + ")";
    }
    if (app_.preparingAudio()) return "Preparing audio…";
    if (!app_.preparationError().empty()) return app_.preparationError();
    // The note that says it began gives way to how far it is.
    const std::string running = underway().text;
    return text_.empty() || running.starts_with(text_) ? running : text_;
}

std::optional<StatusNote::Time> StatusNote::expiry() const {
    if (text_.empty()) return std::nullopt;
    return setAt_ + kLife;
}

// Hints and failures take priority over the project totals when space is short.
// Keep the complete text available to the node inspector at every width.
StatusLine::StatusLine(const std::string& initial, AppActions& actions, views::ArrangeView& arrange)
    : Label("status", initial) {
    layout.width = ui::SizeRule::fraction();
    layout.height = ui::SizeRule::fixed(30);
    clipsChildren = true;
    auto addKey = [&](const char* id, const char* caption, ui::Icon symbol,
                      std::function<void()> run) {
        auto& key = emplace<ui::Button>(std::string("status.") + id, caption, std::move(run));
        key.hint = {{}, id};
        key.icon = symbol;
        key.quiet = true;
    };
    addKey("cancel", "Cancel", ui::Icon::Close, [this, &actions] { actions.invoke(cancel_); });
    children().front()->hint = {};  // its action comes with what runs
    for (const auto& [id, caption] :
         {std::pair{"ui.inspector", "Inspector"}, std::pair{"ui.browser", "Browser"},
          std::pair{"ui.history", "History"}})
        addKey(id, caption, ui::actionIcon(id), [&actions, id] { actions.invoke(id); });
    addKey("ui.arrange.zoom_out", "Zoom out", ui::Icon::ZoomOut,
           [&arrange] { arrange.zoomStep(false); });
    addKey("ui.arrange.zoom_in", "Zoom in", ui::Icon::ZoomIn,
           [&arrange] { arrange.zoomStep(true); });
}

void StatusLine::show(const std::string& summary, const std::string& note,
                      const std::string& cancel) {
    if (cancel_ != cancel) {
        cancel_ = cancel;
        children().front()->hint.action = cancel;
        relayout();
    }
    if (message_ != note) {
        message_ = note;
        invalidate();
    }
    setText(summary + (note.empty() || summary.empty() ? "" : " · ") + note);
    summarySize_ = summary.size();
}

void StatusLine::arrange(const ui::Canvas& c, const ui::Rect& b) {
    setBounds(b);
    float right = b.right() - 8;
    for (auto it = children().rbegin(); it != children().rend(); ++it) {
        auto& key = static_cast<ui::Button&>(**it);
        const bool zoom = key.icon == ui::Icon::ZoomIn || key.icon == ui::Icon::ZoomOut;
        key.iconOnly = zoom || b.w < 925;
        const float w = key.iconOnly ? 28 : std::ceil(key.measure(c, {b.w, b.h}).w);
        const bool wanted = !cancel_.empty() || &key != children().front().get();
        key.visible = wanted && right - w > b.x + 170;
        if (key.visible) {
            right -= w;
            key.arrange(c, {right, b.y + 3, w, b.h - 6});
        } else
            key.arrange(c, {});
        if (key.icon == ui::Icon::ZoomOut) right -= 12;
    }
    content_ = {b.x + 12, b.y, std::max(0.f, right - b.x - 22), b.h};
}

void StatusLine::paint(ui::Canvas& c) {
    const auto& t = c.theme();
    const auto b = bounds();
    c.fillRect(b, t.color("chrome"));
    c.fillRect({b.x, b.y, b.w, 1}, t.color("rule"));
    auto area = content_;
    auto take = [&](float w) {
        const ui::Rect out{area.x, area.y, std::min(w, area.w), area.h};
        area.x += out.w;
        area.w -= out.w;
        return out;
    };
    const auto size = t.type("small");
    const auto font = t.design() == ui::Design::Ion ? ui::Font::Mono : ui::Font::Ui;
    const auto summary = std::string_view(text()).substr(0, summarySize_);
    const float sw = c.textWidth(summary, font, size);
    if (!summary.empty() &&
        (message_.empty() || area.w > sw + c.textWidth(message_, ui::Font::Ui, size) + 68)) {
        ui::drawIcon(c, ui::Icon::Track, take(16), t.color("ink-faint"), 15);
        take(6);
        c.text(take(sw + 2), summary, font, size, t.color("ink-quiet"));
        if (!message_.empty()) {
            take(12);
            c.fillRect({take(1).x, b.y + 8, 1, b.h - 16}, t.color("rule"));
            take(12);
        }
    }
    if (!message_.empty()) {
        ui::drawIcon(c, ui::Icon::Next, take(14), t.color("accent"), 14);
        take(4);
        c.text(area, message_, ui::Font::Ui, size, t.color("ink"));
    }
    if (children().size() > 2 && children()[children().size() - 3]->visible) {
        const auto left = children()[children().size() - 2]->bounds().x;
        c.fillRect({left - 6, b.y + 8, 1, b.h - 16}, t.color("rule"));
    }
}

}  // namespace supple::gui
