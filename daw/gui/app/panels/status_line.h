// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// The status line (docs/specs/gui.md#status-line): the project's counts, then a
// note: what an edit did or why it was refused, the control under the pointer,
// or what the audio is waiting for. With buttons for the side panels and the
// zoom.
#pragma once

#include <chrono>
#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "shell/app_actions.h"
#include "supple/engine/app.h"
#include "supple/ui/node.h"
#include "supple/ui/widgets.h"
#include "supple/views/arrange.h"

namespace supple::gui {

// The status line's counts: "4 tracks  2 scenes  version 9" (scenes only
// when there are some).
std::string countsText(const model::Session& session);

// What the engine's events of one pass (EngineApp::takeEvents) say about a
// recording, whoever or whatever stopped it: a record.error, then each
// record.warning once, joined by "; ". Empty when they say nothing.
std::string recordingNote(const model::Session& session,
                          const std::vector<std::pair<std::string, json::Value>>& events);

// Which note the line shows. One that was set is transient: it goes kLife
// after it was set, and at once when another project is open.
class StatusNote {
  public:
    static constexpr std::chrono::seconds kLife{8};
    using Time = std::chrono::steady_clock::time_point;

    explicit StatusNote(const engine::EngineApp& app) : app_(app) {}
    std::function<Time()> clock = [] { return std::chrono::steady_clock::now(); };  // tests' own
    // What runs in the background and how far it is ("Exporting… 42%"), shown
    // while there is nothing newer to say, with the action that ends it.
    struct Work {
        std::string text, cancel;  // empty: nothing runs
    };
    std::function<Work()> underway = [] { return Work{}; };

    void set(const std::string& text);
    const std::string& text() const { return text_; }  // as last set, until it goes
    // The one to show now, asked on every pass. A control named under the
    // pointer (`hint`, with its action's keys) is said in the note's place
    // until the pointer leaves it or a newer note arrives (a press's error is
    // not hidden); so is audio that is being prepared. Without any of these it
    // is what goes on in the background.
    std::string current(const ui::Hint& hint, const AppActions& actions);
    // The pass that lets the note go.
    std::optional<Time> expiry() const;

  private:
    const engine::EngineApp& app_;
    std::string text_;
    Time setAt_{};
    std::uint64_t project_ = 0;  // it was set on
    ui::Hint hovered_;
    std::uint64_t serial_ = 0, serialAtHover_ = 0;
};

class StatusLine : public ui::Label {
  public:
    StatusLine(const std::string& initial, AppActions& actions, views::ArrangeView& arrange);
    // `cancel`: the action behind the Cancel button; without one there is no button.
    void show(const std::string& summary, const std::string& note, const std::string& cancel = {});
    void arrange(const ui::Canvas& c, const ui::Rect& b) override;
    void paint(ui::Canvas& c) override;

  private:
    ui::Rect content_;
    std::string message_;
    std::size_t summarySize_ = std::string::npos;
    std::string cancel_;
};

}  // namespace supple::gui
