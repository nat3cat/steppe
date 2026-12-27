// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "supple/views/item_body.h"

#include <algorithm>
#include <cmath>
#include <vector>

#include "supple/model/audio_warp.h"
#include "supple/model/fade_shape.h"
#include "supple/model/source_mapping.h"

namespace supple::views {

bool fileMissing(const model::Session& session, const model::Take* take,
                 const peaks::PeakService& peaks,
                 const std::function<std::filesystem::path(const model::MediaSource&)>& resolve) {
    if (!take || !take->source) return false;
    const model::MediaSource* media = session.media.find(*take->source);
    return media && peaks.missing(resolve(*media));
}

float drawMissing(ui::Canvas& canvas, float right, float y) {
    constexpr const char* kWord = "missing";
    const ui::Theme& t = canvas.theme();
    const float size = t.type("caption");
    const float w = canvas.textWidth(kWord, ui::Font::UiBold, size) + 8;
    const ui::Color red = t.color("meter-clip");
    const ui::Rect badge{right - w, y, w, 13};
    canvas.fillRound(badge, t.radius("s"), red);
    canvas.text(badge, kWord, ui::Font::UiBold, size, t.on(red), ui::kCenter | ui::kMiddle);
    return w;
}

AudioWindow clipWindow(const model::ClipWindow& clip, std::function<double(float x)> timeAt,
                       double unitsPerSecond) {
    return {[clip, timeAt = std::move(timeAt)](float x) { return clip.contentAt(timeAt(x)); },
            unitsPerSecond, clip.begins.has_value()};
}

std::size_t drawAudioBody(ui::StripRenderer& strips, const ui::GlFrame& frame, const ui::Rect& r,
                          const peaks::Pyramid& pyramid, const model::Take& take,
                          const AudioWindow& window, float gain, std::uint32_t rgba) {
    const int channels = std::max(1, pyramid.channels());
    const ui::Rect vis = r.intersect(frame.clip);
    if (vis.empty() || r.h < 4) return 0;
    const float px = 1.0f / frame.ratio;  // one device pixel in design units
    const double rate = pyramid.sampleRate();
    const double sourceSeconds = static_cast<double>(pyramid.frames()) / rate;
    const model::AudioWarpMap timeMap(take, window.loop ? sourceSeconds : 0);
    const double speed = model::audioSpeed(take);  // pitch unpreserved: faster or slower
    const double framesPerUnit = rate * speed / window.unitsPerSecond;
    const peaks::Level& level = pyramid.pick(framesPerUnit * static_cast<double>(px));
    const float laneH = r.h / static_cast<float>(channels);
    std::size_t columns = 0;
    for (int c = 0; c < channels; ++c) {
        const float mid = r.y + laneH * (static_cast<float>(c) + 0.5f), half = laneH * 0.5f - 1;
        strips.beginRun();
        // Columns by index: an accumulated fractional step would drift off
        // the device pixels.
        const auto first = static_cast<long>(std::floor(vis.x * frame.ratio));
        for (long i = first;; ++i) {
            const float x = static_cast<float>(i) / frame.ratio;
            if (x >= vis.right()) break;
            // The waveform and playback share original-source coordinates.
            double s0 = timeMap.sourceAt(window.secondsAt(x));
            double s1 = timeMap.sourceAt(window.secondsAt(x + px));
            if (s1 < s0)
                s1 = s0 + framesPerUnit / rate *
                              static_cast<double>(px);  // a loop of a part goes back here
            if (window.loop && sourceSeconds > 0) {
                const double wrap = std::floor(s0 / sourceSeconds) * sourceSeconds;
                s0 -= wrap;
                s1 -= wrap;
            }
            const peaks::Span sp = pyramid.range(level, c, s0 * rate, s1 * rate);
            float top = mid - std::clamp(sp.max * gain, -1.0f, 1.0f) * half;
            float bottom = mid - std::clamp(sp.min * gain, -1.0f, 1.0f) * half;
            if (bottom - top < px) {  // silence still shows a hairline
                const float centre = (top + bottom) / 2;
                top = centre - px / 2;
                bottom = centre + px / 2;
            }
            strips.pair(x, top, bottom, rgba);
            ++columns;
        }
        strips.endRun();
    }
    return columns;
}

namespace {

// A note's bar inside the item: a gap before the next note once it is long
// enough to spare one, a visible sliver however short or low the row.
ui::Rect noteCell(const ui::Rect& r, float x0, float x1, float y, float noteH) {
    const float left = std::clamp(x0, r.x, std::max(r.x, r.right() - 1));
    const float right = std::min(r.right(), x1 - (x1 - x0 >= 6 ? 1.f : 0.f));
    const float height = std::max(1.55f, noteH - (noteH > 5 ? 0.75f : 0.f));
    return {left, std::clamp(y, r.y, r.bottom() - height), std::max(1.f, right - left), height};
}

constexpr std::size_t kGlyphs = 8192;

// The rows of the pitches from `lo` to `hi`, with a free one above and below.
struct NoteRows {
    NoteRows(const ui::Rect& r, int lo, int highest) : hi(highest) {
        const auto rows = static_cast<float>(hi - lo + 3);
        height = std::min(7.f, r.h / rows);
        top = r.y + (r.h - height * rows) / 2;
    }
    float y(int pitch) const { return top + static_cast<float>(hi + 1 - pitch) * height; }

    int hi;
    float height, top;
};

}  // namespace

std::size_t drawMidiBody(ui::RectRenderer& notes, const ui::Rect& r, const model::Take& take,
                         const model::MidiSource& source, const MidiWindow& window,
                         std::uint32_t rgba, std::uint32_t border) {
    const midi::Sequence& seq = source.sequence;
    if (seq.notes.empty() || r.h < 4) return 0;
    const double ppq = seq.ppq > 0 ? seq.ppq : 960;
    const model::SourceBeatMapping mapping{take.startOffset,
                                           take.playrate > 0 ? take.playrate : 1.0,
                                           static_cast<double>(seq.length) / ppq};
    const bool looping = window.loop && mapping.sourceLength > 0;
    int lo = 127, hi = 0;
    double end = 0;
    bool hasNotes = false;
    for (const midi::Note& n : seq.notes) {
        if (looping && n.start >= seq.length) continue;
        hasNotes = true;
        lo = std::min(lo, static_cast<int>(n.pitch));
        hi = std::max(hi, static_cast<int>(n.pitch));
        end = std::max(end, (static_cast<double>(n.start) + static_cast<double>(n.length)) / ppq /
                                mapping.rate);
    }
    if (!hasNotes) return 0;
    const double tail = std::max(0.0, end - mapping.period());
    const NoteRows rows(r, lo, hi);
    std::size_t glyphs = 0;
    for (const double base :
         mapping.visibleOrigins(window.length, looping, window.from, window.to, tail))
        for (const midi::Note& n : seq.notes) {
            if (looping && n.start >= seq.length) continue;
            const double b0 = base + static_cast<double>(n.start) / ppq / mapping.rate;
            const double b1 = b0 + static_cast<double>(n.length) / ppq / mapping.rate;
            if (b1 <= window.from || b0 >= window.to) continue;
            if (glyphs >= kGlyphs) return glyphs;
            ++glyphs;
            const float x0 = window.xAt(std::max(0.0, b0));
            const float x1 = std::min(window.xAt(b1), window.end);
            notes.add(noteCell(r, x0, x1, rows.y(n.pitch), rows.height), rgba, border, 1);
        }
    return glyphs;
}

std::size_t drawClipNotes(ui::RectRenderer& notes, const ui::Rect& r, const model::Take& take,
                          const model::MidiSource& source, model::ClipWindow clip,
                          const std::function<float(double beat)>& xAt, float end,
                          std::uint32_t rgba, std::uint32_t border) {
    const midi::Sequence& seq = source.sequence;
    if (r.h < 4 || !(clip.length > 0)) return 0;
    const double ppq = seq.ppq > 0 ? seq.ppq : 960;
    const model::SourceBeatMapping mapping{take.startOffset,
                                           take.playrate > 0 ? take.playrate : 1.0, 0};
    const auto content = [&](std::int64_t tick) {
        return mapping.itemBeat(static_cast<double>(tick) / ppq);
    };
    // No more passes of a tiny loop are gone through than are drawn.
    clip.period = std::min(clip.period, clip.length * static_cast<double>(kGlyphs));
    struct Glyph {
        float from, to;
        int pitch;
    };
    std::vector<Glyph> glyphs;
    int lo = 127, hi = 0;
    for (const midi::Note& n : seq.notes)
        clip.eachNote(content(n.start), content(n.start + n.length),
                      [&](int, double on, double off, double) {
                          if (glyphs.size() >= kGlyphs || !(off - on > 1e-9)) return;
                          const float from = xAt(on);
                          if (from >= end) return;
                          glyphs.push_back({from, std::min(xAt(off), end), n.pitch});
                          lo = std::min<int>(lo, n.pitch);
                          hi = std::max<int>(hi, n.pitch);
                      });
    if (glyphs.empty()) return 0;
    const NoteRows rows(r, lo, hi);
    for (const Glyph& g : glyphs)
        notes.add(noteCell(r, g.from, g.to, rows.y(g.pitch), rows.height), rgba, border, 1);
    return glyphs.size();
}

std::size_t drawSoundingBody(ui::RectRenderer& notes, const ui::Rect& r,
                             std::span<const model::SoundingNote> heard, const model::Take& take,
                             const model::MidiSource& source, const MidiWindow& window,
                             double itemBeat, std::uint32_t rgba, std::uint32_t border) {
    const midi::Sequence& seq = source.sequence;
    if (heard.empty() || r.h < 4) return 0;
    const double ppq = seq.ppq > 0 ? seq.ppq : 960;
    const double rate = take.playrate > 0 ? take.playrate : 1.0;
    int lo = 127, hi = 0;
    for (const model::SoundingNote& o : heard) {
        lo = std::min(lo, o.sounds.pitch);
        hi = std::max(hi, o.sounds.pitch);
    }
    const NoteRows rows(r, lo, hi);
    std::size_t glyphs = 0;
    for (const model::SoundingNote& o : heard) {
        if (o.note >= seq.notes.size()) continue;
        const midi::Note& n = seq.notes[o.note];
        const double b0 = o.songBeat - itemBeat;
        const double b1 = b0 + static_cast<double>(n.length) / ppq / rate;
        if (b1 <= window.from || b0 >= window.to) continue;
        if (glyphs >= kGlyphs) return glyphs;
        ++glyphs;
        const float x0 = window.xAt(std::max(0.0, b0));
        const float x1 = std::min(window.xAt(b1), window.end);
        notes.add(noteCell(r, x0, x1, rows.y(o.sounds.pitch), rows.height), rgba, border, 1);
    }
    return glyphs;
}

bool drawFadeCurve(ui::StripRenderer& strips, const ui::Rect& r, float x0, float x1, float t0,
                   float t1, model::FadeShape shape, double bend, int steps, std::uint32_t rgba,
                   std::uint32_t shade, float left, float right) {
    if (x1 <= r.x || x0 >= r.right() || x1 - x0 < 0.5f) return false;
    // The share of the fade inside [left, right]: all of it unless it is cut.
    float from = 0, to = 1;
    if (x0 < left) from = (left - x0) / (x1 - x0);
    if (x1 > right) to = (right - x0) / (x1 - x0);
    if (to <= from) return false;
    auto at = [&](int k) {
        return from + (to - from) * (static_cast<float>(k) / static_cast<float>(steps));
    };
    auto yAt = [&](float t) {
        const float gain = static_cast<float>(
            model::fadeGain(shape, bend, static_cast<double>(t0 + (t1 - t0) * t)));
        return (r.bottom() - 1) - gain * (r.h - 2);
    };
    strips.beginRun();
    for (int k = 0; k <= steps; ++k) {
        const float t = at(k);
        strips.pair(x0 + (x1 - x0) * t, r.y + 1, yAt(t), shade);
    }
    strips.endRun();
    strips.beginRun();
    for (int k = 0; k <= steps; ++k) {
        const float t = at(k);
        const float y = yAt(t);
        strips.pair(x0 + (x1 - x0) * t, y - 0.75f, y + 0.75f, rgba);
    }
    strips.endRun();
    return true;
}

}  // namespace supple::views
