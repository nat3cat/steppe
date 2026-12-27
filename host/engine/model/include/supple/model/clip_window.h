// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// Where in a clip its content plays.
#pragma once

#include <algorithm>
#include <cmath>
#include <optional>
#include <vector>

#include "supple/model/audio_warp.h"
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

    // What plays at a time of the clip.
    double contentAt(double time) const {
        return looping && !begins ? from + time - std::floor(time / length) * length : time;
    }
    // The same content in the pass that `first` counts from, if the whole content repeats.
    double wrapped(double at) const {
        return begins ? at - std::floor((at - *begins) / length) * length : at;
    }
    // The first time in the clip that content `at` plays; none if it never does.
    std::optional<double> first(double at) const {
        double in = at - from;
        if (begins) {
            if (!holds(at)) return std::nullopt;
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
    // What of a note from `on` to `off` plays: visit(pass, start, end, begins) for each time. One
    // that began before what plays is struck at that's start, and one that lasts beyond it ends
    // there, as an item strikes and ends it; `begins` is where it began, maybe before the clip. A
    // content that repeats as a whole lets a note ring over its end into the next pass, and the
    // first has those of the pass before it, which is pass -1.
    template <class Visit>
    void eachNote(double on, double off, Visit&& visit) const {
        if (!begins) {
            for (int pass = 0; plays(0, pass); ++pass) {
                const double at = pass * length, end = std::min(at + length, period);
                part(pass, on - from + at, off - from + at, at, end, visit);
            }
            return;
        }
        if (!holds(on)) return;
        const double first = std::floor(-*begins / length);
        for (int pass = -1; on + (first + pass) * length < period - kNone; ++pass) {
            const double shift = (first + pass) * length;
            part(pass, on + shift, off + shift, 0, period, visit);
        }
    }

  private:
    static constexpr double kNone = 1e-9;  // a rounding, not a pass
    // A content that repeats as a whole ends at its length, and what lies behind it never plays.
    bool holds(double at) const { return at >= *begins - kNone && at < *begins + length - kNone; }
    // Of a note from `on` to `off`, what of it lies between `from` and `to`.
    template <class Visit>
    static void part(int pass, double on, double off, double from, double to, Visit&& visit) {
        if (on > to - kNone || (on < from - kNone && off < from + kNone)) return;
        const double start = std::max(on, from);
        visit(pass, start, std::max(std::min(off, to), start), on);
    }
    bool plays(double in, int pass) const {
        return pass == 0 || (looping && in + pass * length < period - kNone);
    }
};

// How long a take's audio is, in seconds of the source; 0 when it has none.
inline double sourceSeconds(const Session& s, const Take& take) {
    const MediaSource* media =
        take.source && take.source->kind == Kind::Media ? s.media.find(*take.source) : nullptr;
    return media && media->sampleRate > 0 ? static_cast<double>(media->frames) / media->sampleRate
                                          : 0;
}

// The length of one pass of a take's content in played time: beats for MIDI, seconds for audio (the
// source's length over the take's playrate, or by its stretch markers); 0 when it has none.
inline double contentLength(const Session& s, const Take& take) {
    const double rate = take.playrate > 0 ? take.playrate : 1.0;
    if (!take.source) return 0;
    if (take.source->kind == Kind::Midi) {
        const MidiSource* m = s.midi.find(*take.source);
        return m && m->sequence.ppq > 0
                   ? static_cast<double>(m->sequence.length) / m->sequence.ppq / rate
                   : 0;
    }
    const double source = sourceSeconds(s, take);
    return source > 0 && activeWarp(take) ? AudioWarpMap(take, source).passSeconds()
                                          : source / rate;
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
    w.begins = activeWarp(take) ? audioItemAt(take, 0)
                                : -take.startOffset / (take.playrate > 0 ? take.playrate : 1.0);
    return w;
}

// loopSeconds of a clip's take: how long the audio is that repeats, if the clip repeats all of it.
inline double loopSeconds(const Session& s, const Clip& clip, const Take& take) {
    return clipWindow(s, clip, take).begins ? sourceSeconds(s, take) : 0;
}
// How much of its content a clip plays, in its unit from where the take starts.
inline double contentPlayed(const Session& s, const Clip& clip, const Take& take) {
    const ClipWindow w = clipWindow(s, clip, take);
    return w.looping && !w.begins ? w.from + std::min(w.length, w.period) : w.period;
}

}  // namespace supple::model
