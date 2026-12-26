// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// Where in a clip its content plays.
#pragma once

#include <algorithm>
#include <cmath>
#include <optional>
#include <vector>

#include "supple/model/session.h"

namespace supple::model {

// Content is counted in the clip's unit from where its take starts, so what lies before that is
// negative. A clip that doesn't loop inside itself plays it from 0. One that does repeats a window
// of it from the window's start, unless the window is the whole content: that repeats as an item's
// loop does, from wherever the take starts and on from the content's end to its beginning.
struct ClipWindow {
    double period = 0;            // the clip's
    double from = 0, length = 0;  // what repeats; else the period
    bool looping = false;
    std::optional<double> begins;  // the whole content repeats, and begins here

    // The first time in the clip that content `at` plays; none if it never does.
    std::optional<double> first(double at) const {
        double in = at - from;
        if (begins) {
            if (at < *begins || at >= *begins + length) return std::nullopt;
            in -= std::floor(in / length) * length;
        }
        return in >= 0 && in < std::min(length, period) ? std::optional(in) : std::nullopt;
    }
    // Every time.
    std::vector<double> all(double at) const {
        std::vector<double> out;
        const auto in = first(at);
        for (int pass = 0; in && plays(*in, pass); ++pass) out.push_back(*in + pass * length);
        return out;
    }
    // What of a note from `on` to `off` plays: visit(pass, start, end) for each time. It ends with
    // the content or its window, and with the clip. One held where the take starts is struck there,
    // as an item strikes it.
    template <class Visit>
    void eachNote(double on, double off, Visit&& visit) const {
        if (!begins) {
            if (from == 0 && off > 0) on = std::max(on, 0.0);
            const auto in = first(on);
            const double lasts = std::min(off, from + length) - on;
            for (int pass = 0; in && plays(*in, pass); ++pass) {
                const double start = *in + pass * length;
                visit(pass, start, std::min(start + lasts, period));
            }
            return;
        }
        off = std::min(off, *begins + length);
        for (double pass = std::floor(-off / length); on + pass * length < period - kNone; ++pass)
            if (const double end = off + pass * length; end > kNone)
                visit(static_cast<int>(pass), std::max(on + pass * length, 0.0),
                      std::min(end, period));
    }

  private:
    static constexpr double kNone = 1e-9;  // a rounding, not a pass
    bool plays(double in, int pass) const {
        return pass == 0 || (looping && in + pass * length < period - kNone);
    }
};

// The length of one pass of a take's content in played time: beats for MIDI, seconds for audio (the
// source's length over the take's playrate); 0 when it has none.
inline double contentLength(const Session& s, const Take& take) {
    const double rate = take.playrate > 0 ? take.playrate : 1.0;
    if (!take.source) return 0;
    if (take.source->kind == Kind::Midi) {
        const MidiSource* m = s.midi.find(*take.source);
        return m && m->sequence.ppq > 0
                   ? static_cast<double>(m->sequence.length) / m->sequence.ppq / rate
                   : 0;
    }
    const MediaSource* media = s.media.find(*take.source);
    return media && media->sampleRate > 0
               ? static_cast<double>(media->frames) / media->sampleRate / rate
               : 0;
}

inline ClipWindow clipWindow(const Session& s, const Clip& clip, const Take& take) {
    ClipWindow w{.period = clip.length, .length = clip.length};
    if (!clip.loop.on || !(clip.loop.length > 0)) return w;
    w.looping = true;
    w.from = clip.loop.start;
    w.length = clip.loop.length;
    const double content = contentLength(s, take), tolerance = 1e-9 * std::max(1.0, content);
    if (std::abs(w.from) > tolerance || std::abs(w.length - content) > tolerance) return w;
    w.from = 0;
    w.begins = -take.startOffset / (take.playrate > 0 ? take.playrate : 1.0);
    return w;
}

}  // namespace supple::model
