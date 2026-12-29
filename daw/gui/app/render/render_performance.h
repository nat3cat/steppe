// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// What a mix or stems render plays besides the arrangement
// (docs/specs/render.md#a-performance): the launcher's last capture, on the
// version it played on, or the launcher as it plays now, from Start to End. No
// widgets.
#pragma once

#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <utility>

#include "render/render_version.h"
#include "supple/engine/app.h"
#include "supple/json/value.h"

namespace supple::gui {

class RenderPerformance {
  public:
    enum class Plays { Arrangement, Capture, Launcher };

    // `shown` is the version it is rendered on, whose bars it is written in.
    RenderPerformance(engine::EngineApp& app, const RenderVersion& shown)
        : app_(app), shown_(shown) {}

    // The choice is kept while the app runs; a capture that is gone gives the
    // arrangement again.
    Plays plays() const { return plays_; }
    bool captured() const { return plays_ == Plays::Capture; }
    // The launcher then needs settle(), once its version is shown.
    void choose(Plays plays);
    void open();  // the dialog opens: the launcher's range starts from its default

    // Why Last capture cannot be chosen ("" when it can): no capture with
    // running time, or one made at another sample rate.
    std::string unavailable() const;
    // Whether the capture is another than at the last call (or gone, begun or
    // stopped), or can be chosen now when it could not. Walks the history: for
    // once a second.
    bool follow();
    // A track plays a launcher clip, or holds one that stopped: not the arrangement.
    bool clipsHeld() const;
    // The version that the capture which is chosen played on.
    std::optional<std::uint64_t> playedOn() const;
    // The capture is still running, so its range grows.
    bool growing() const { return capture_ && capture_->running; }

    // The launcher's range in beats, and its two fields as typed.
    double start() const { return start_.value_or(0); }
    double end() const { return end_.value_or(0); }
    void type(const std::string& id, const std::string& text);
    std::string shown(const std::string& id, std::string value) const;
    std::optional<std::string> problem() const;
    void retime();  // as RenderSettings::retime()
    // The default again when the range is incomplete or out of order: from the
    // playhead's bar for the longest clip playing, in whole bars (four when
    // none plays).
    void settle();

    // The commands' `performance` argument.
    json::Value argument() const;
    // A dry run's answer: the range it plays, and whether that is what was heard.
    void answered(const json::Value& reply);
    void refused() { asHeard_.clear(); }
    // "As heard", or "Not as heard: <reasons>"; "" for the other sources.
    const std::string& asHeard() const { return asHeard_; }

    // Last capture's line: "Bars 3.1.000 – 7.1.000, looped · 0:12.000 so far".
    std::string rangeLine() const;
    std::string version() const;  // "As played (v12)"
    // What plays, for the queue's list: "launcher, bars 3–6". The capture as it
    // is now, which is the one a queued render pins.
    std::string queueName() const;

    struct Heard {
        bool all = false;
        std::string line;  // as asHeard()
    };
    // What a render's reply says of the capture; nothing when it says nothing.
    std::optional<Heard> heard(const json::Value& reply) const;

  private:
    // What Last capture shows of one. Two captures alike in all of it render
    // alike (there is no capture serial).
    struct Capture {
        std::int64_t start = 0;
        std::uint64_t version = 0;
        bool running = false, kept = false;
        std::int64_t frames = -1;  // stopped only: a running one grows
        std::size_t launches = 0;
        engine::CaptureFacts facts;  // stopped only
        bool operator==(const Capture&) const = default;
    };
    struct Run {
        double seconds = 0;
        bool looped = false;  // it plays the wraps, longer than its span
    };
    std::optional<Capture> captureNow() const;
    void forgetAnswer();
    void defaultRange();

    engine::EngineApp& app_;
    const RenderVersion& shown_;
    Plays plays_ = Plays::Arrangement;
    std::optional<double> start_, end_;
    std::map<std::string, std::string> typed_, problems_;
    std::optional<Capture> capture_;
    bool offered_ = false;
    // The dry run's.
    std::optional<std::pair<double, double>> range_;  // beats
    std::optional<Run> run_;
    std::string asHeard_;
};

}  // namespace supple::gui
