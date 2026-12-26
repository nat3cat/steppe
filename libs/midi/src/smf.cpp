// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include <supple/midi/midi.h>
#include <supple/midi/parameter_order.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <limits>
#include <map>
#include <numeric>
#include <tuple>
#include <utility>

namespace supple::midi {
namespace {

using Bytes = std::vector<std::uint8_t>;

struct Reader {
    std::span<const std::uint8_t> bytes;
    std::size_t at = 0;

    bool take(std::size_t count, std::span<const std::uint8_t>& out) {
        if (count > bytes.size() - at) return false;
        out = bytes.subspan(at, count);
        at += count;
        return true;
    }
    bool byte(std::uint8_t& out) {
        std::span<const std::uint8_t> part;
        if (!take(1, part)) return false;
        out = part[0];
        return true;
    }
    bool be16(std::uint16_t& out) {
        std::span<const std::uint8_t> part;
        if (!take(2, part)) return false;
        out = static_cast<std::uint16_t>((part[0] << 8) | part[1]);
        return true;
    }
    bool be32(std::uint32_t& out) {
        std::span<const std::uint8_t> part;
        if (!take(4, part)) return false;
        out = (std::uint32_t(part[0]) << 24) | (std::uint32_t(part[1]) << 16) |
              (std::uint32_t(part[2]) << 8) | part[3];
        return true;
    }
    bool vlq(std::uint32_t& out) {
        out = 0;
        for (int i = 0; i < 4; ++i) {
            std::uint8_t b = 0;
            if (!byte(b)) return false;
            out = (out << 7) | (b & 0x7f);
            if ((b & 0x80) == 0) return true;
        }
        return false;
    }
};

Error badSmf(const char* reason) {
    return Error{
        "midi.smf_invalid", reason, {}, "Use a format 0 or 1 Standard MIDI File with PPQ timing."};
}

bool tagIs(std::span<const std::uint8_t> bytes, const char* expected) {
    return bytes.size() == 4 && std::equal(bytes.begin(), bytes.end(), expected);
}

void be16(Bytes& b, std::uint16_t v) {
    b.push_back(static_cast<std::uint8_t>(v >> 8));
    b.push_back(static_cast<std::uint8_t>(v));
}
void be32(Bytes& b, std::uint32_t v) {
    b.push_back(static_cast<std::uint8_t>(v >> 24));
    b.push_back(static_cast<std::uint8_t>(v >> 16));
    b.push_back(static_cast<std::uint8_t>(v >> 8));
    b.push_back(static_cast<std::uint8_t>(v));
}
void vlq(Bytes& b, std::uint32_t v) {
    std::array<std::uint8_t, 4> parts{};
    int n = 0;
    do {
        parts[static_cast<std::size_t>(n++)] = static_cast<std::uint8_t>(v & 0x7f);
        v >>= 7;
    } while (v != 0 && n < 4);
    while (n > 1)
        b.push_back(static_cast<std::uint8_t>(parts[static_cast<std::size_t>(--n)] | 0x80));
    b.push_back(parts[0]);
}

void emitDelta(Bytes& track, std::int64_t delta) {
    while (delta > 0x0fffffff) {
        vlq(track, 0x0fffffff);
        track.insert(track.end(), {0xff, 0x01, 0x00});
        delta -= 0x0fffffff;
    }
    vlq(track, static_cast<std::uint32_t>(delta));
}

struct Event {
    std::int64_t tick;
    int order;
    Bytes data;
};

struct NoteAction {
    std::int64_t tick;
    int track;
    std::size_t order;
    std::uint8_t channel;
    std::uint8_t pitch;
    std::uint8_t velocity;
    bool on;
    std::optional<std::size_t> pressure = {};  // no note but one of the controls
};

// Whether what `track` says to a channel belongs to `part`, which plays on it: it has no notes of
// its own.
bool setsUp(const SmfTrack& track, const SmfTrack& part, std::size_t channel) {
    return track.noteCount() == 0 && part.notes[channel] > 0;
}

// The changes of all tracks as one list in order, without those that change nothing. Of several at
// one time the last counts.
template <class T>
void inOrder(std::vector<std::pair<std::int64_t, T>>& changes) {
    std::ranges::stable_sort(changes, {}, [](const auto& change) { return change.first; });
    std::vector<std::pair<std::int64_t, T>> out;
    for (std::size_t i = 0; i < changes.size(); ++i) {
        if (i + 1 < changes.size() && changes[i + 1].first == changes[i].first) continue;
        if (out.empty() || !(out.back().second == changes[i].second)) out.push_back(changes[i]);
    }
    changes = std::move(out);
}

}  // namespace

Result<Sequence> readSmf(std::span<const std::uint8_t> bytes, SmfInfo* info,
                         const SmfReadOptions& options) {
    Reader file{bytes};
    std::span<const std::uint8_t> tag;
    std::uint32_t headerSize = 0;
    std::uint16_t format = 0, tracks = 0, division = 0;
    if (!file.take(4, tag) || !tagIs(tag, "MThd") || !file.be32(headerSize) || headerSize < 6 ||
        !file.be16(format) || !file.be16(tracks) || !file.be16(division))
        return badSmf("The MIDI header is incomplete.");
    if (format > 1 || tracks == 0 || (format == 0 && tracks != 1) || division == 0 ||
        division > 32767 || (division & 0x8000) != 0)
        return badSmf("The MIDI format or time division is unsupported.");
    if (options.track && (*options.track < 0 || *options.track >= tracks))
        return Error{"midi.track_range",
                     "Requested SMF track is out of range.",
                     {},
                     "Choose a zero-based track index below trackCount."};
    if (options.channel && (*options.channel < 0 || *options.channel > 15))
        return Error{"midi.channel_range",
                     "Requested SMF channel is out of range.",
                     {},
                     "Choose a channel from 0 to 15."};
    if (!file.take(headerSize - 6, tag)) return badSmf("The MIDI header is truncated.");
    Sequence out;
    out.ppq = division;
    SmfInfo metadata{};
    metadata.ppq = division;
    metadata.format = format;
    metadata.trackCount = tracks;
    std::map<std::pair<int, int>, std::deque<std::size_t>> active;
    std::vector<NoteAction> noteActions;
    std::vector<std::pair<int, Control>> controls;  // each with its track
    std::int64_t lastTick = 0;
    std::int64_t selectedLastTick = 0;
    for (int tr = 0; tr < tracks; ++tr) {
        std::uint32_t trackSize = 0;
        if (!file.take(4, tag) || !tagIs(tag, "MTrk") || !file.be32(trackSize) ||
            !file.take(trackSize, tag))
            return badSmf("A MIDI track is truncated.");
        Reader track{tag};
        SmfTrack& read = metadata.tracks.emplace_back();
        std::array<std::array<int, 2>, 16> rpn;  // the registered parameter each channel selected
        rpn.fill({127, 127});
        std::int64_t tick = 0;
        std::uint8_t running = 0;
        std::optional<Sysex> pendingSysex;
        while (track.at < track.bytes.size()) {
            std::uint32_t delta = 0;
            std::uint8_t first = 0;
            if (!track.vlq(delta) || !track.byte(first))
                return badSmf("A MIDI event is truncated.");
            tick += delta;
            lastTick = std::max(lastTick, tick);
            if (first == 0xff) {
                std::uint8_t type = 0;
                std::uint32_t n = 0;
                std::span<const std::uint8_t> payload;
                if (!track.byte(type) || !track.vlq(n) || !track.take(n, payload))
                    return badSmf("A meta event is truncated.");
                running = 0;
                if (type == 0x51 && n == 3) {
                    const std::uint32_t micros = (std::uint32_t(payload[0]) << 16) |
                                                 (std::uint32_t(payload[1]) << 8) | payload[2];
                    if (micros != 0) metadata.tempos.emplace_back(tick, 60000000.0 / micros);
                } else if (type == 0x58) {
                    // Tolerate malformed or unsupported metadata, as for zero tempo.
                    // Keep valid meters verbatim: 6/8 must not become 3/4.
                    if (n >= 4 && payload[0] >= 1 && payload[0] <= 64 && payload[1] <= 6)
                        metadata.meters.emplace_back(tick, Meter{payload[0], 1 << payload[1]});
                } else if (type == 0x03) {
                    if (read.name.empty())
                        read.name.assign(reinterpret_cast<const char*>(payload.data()),
                                         payload.size());
                } else if (type != 0x2f) {
                    ++metadata.skippedEvents;
                }
                if (type == 0x2f) break;
                continue;
            }
            if (first == 0xf0 || first == 0xf7) {
                std::uint32_t n = 0;
                std::span<const std::uint8_t> payload;
                if (!track.vlq(n) || !track.take(n, payload))
                    return badSmf("A sysex event is truncated.");
                if (first == 0xf0) {
                    if (pendingSysex) ++metadata.skippedEvents;
                    pendingSysex = Sysex{tick, {0xf0}};
                } else if (!pendingSysex) {
                    ++metadata.skippedEvents;
                }
                if (pendingSysex) {
                    pendingSysex->bytes.insert(pendingSysex->bytes.end(), payload.begin(),
                                               payload.end());
                    if (!pendingSysex->bytes.empty() && pendingSysex->bytes.back() == 0xf7) {
                        ++read.sysex;
                        if ((!options.track || *options.track == tr) && !options.channel)
                            out.sysex.push_back(std::move(*pendingSysex));
                        pendingSysex.reset();
                    }
                }
                running = 0;
                continue;
            }
            std::uint8_t status = first;
            std::uint8_t data1 = 0;
            if (first < 0x80) {
                if (running == 0) return badSmf("Running status has no preceding channel status.");
                status = running;
                data1 = first;
            } else {
                if (first >= 0xf0) return badSmf("An unsupported MIDI system event was found.");
                running = first;
                if (!track.byte(data1)) return badSmf("A channel event is truncated.");
            }
            const int kind = status >> 4;
            std::uint8_t data2 = 0;
            if (kind != 0xc && kind != 0xd && !track.byte(data2))
                return badSmf("A channel event is truncated.");
            if (data1 >= 128 || data2 >= 128)
                return badSmf("A channel event has an invalid data byte.");
            const std::uint8_t ch = status & 0x0f;
            if (kind == 0x9 && data2 != 0) ++read.notes[ch];
            if (kind != 0x8 && kind != 0x9) ++read.controls[ch];
            if (kind == 0xb) {
                if (data1 == 101) rpn[ch][0] = data2;
                if (data1 == 100) rpn[ch][1] = data2;
                // Registered parameter 6 on a zone's manager channel: its number of members.
                metadata.mpe = metadata.mpe || (data1 == 6 && data2 > 0 && (ch == 0 || ch == 15) &&
                                                rpn[ch] == std::array{0, 6});
            }
            if (options.channel && *options.channel != ch) continue;
            if (kind == 0x8 || kind == 0x9) {
                if (options.track && *options.track != tr) continue;
                const bool on = kind == 0x9 && data2 != 0;
                const auto velocity = static_cast<std::uint8_t>(on || kind == 0x8 ? data2 : 0);
                noteActions.push_back({tick, tr, noteActions.size(), ch, data1, velocity, on});
            } else if (kind == 0xa) {
                noteActions.push_back(
                    {tick, tr, noteActions.size(), ch, data1, data2, false, controls.size()});
                controls.push_back({tr, {tick, ControlKind::PolyPressure, ch, data1, data2}});
            } else if (kind == 0xb) {
                controls.push_back({tr, {tick, ControlKind::CC, ch, data1, data2}});
            } else if (kind == 0xc) {
                controls.push_back({tr, {tick, ControlKind::ProgramChange, ch, 0, data1}});
            } else if (kind == 0xd) {
                controls.push_back({tr, {tick, ControlKind::ChannelPressure, ch, 0, data1}});
            } else if (kind == 0xe) {
                controls.push_back({tr,
                                    {tick, ControlKind::PitchBend, ch, 0,
                                     static_cast<std::int32_t>((data2 << 7) | data1) - 8192}});
            }
        }
        if (pendingSysex) ++metadata.skippedEvents;
        if (options.track && *options.track == tr) selectedLastTick = tick;
    }
    if (options.track) lastTick = selectedLastTick;
    inOrder(metadata.meters);
    inOrder(metadata.tempos);
    std::stable_sort(
        noteActions.begin(), noteActions.end(), [](const NoteAction& a, const NoteAction& b) {
            return std::tie(a.tick, a.track, a.order) < std::tie(b.tick, b.track, b.order);
        });
    // In a sequence a pressure at a note's start is that note's. One that the file has there before
    // the start, for a note of the key that sounds already, goes a tick earlier to stay with it.
    struct Pressure {
        const NoteAction* action;
        std::size_t note;
    };
    std::map<std::pair<int, int>, std::vector<Pressure>> pressed;
    constexpr std::int64_t kNoPlace = -1;  // both notes start at that tick
    for (const auto& action : noteActions) {
        auto& queue = active[{action.channel, action.pitch}];
        if (action.pressure) {
            if (!queue.empty())
                pressed[{action.channel, action.pitch}].push_back({&action, queue.back()});
            continue;
        }
        if (action.on) {
            for (const auto& [p, note] :
                 std::exchange(pressed[{action.channel, action.pitch}], {})) {
                if (p->tick != action.tick || p->track != action.track) continue;
                auto& tick = controls[*p->pressure].second.tick;
                tick = out.notes[note].start < tick ? tick - 1 : kNoPlace;
            }
            out.notes.push_back(
                Note{action.tick, 0, action.channel, action.pitch, action.velocity, 0});
            queue.push_back(out.notes.size() - 1);
        } else if (!queue.empty()) {
            auto& note = out.notes[queue.front()];
            queue.pop_front();
            note.length = action.tick - note.start;
            note.offVelocity = action.velocity;
        } else {
            ++metadata.skippedEvents;
        }
    }
    for (auto& [key, queue] : active) {
        (void)key;
        for (const auto index : queue) out.notes[index].length = lastTick - out.notes[index].start;
    }
    for (const auto& [tr, control] : controls)
        if (control.tick != kNoPlace &&
            (!options.track || *options.track == tr ||
             setsUp(metadata.tracks[static_cast<std::size_t>(tr)],
                    metadata.tracks[static_cast<std::size_t>(*options.track)], control.channel)))
            out.controls.push_back(control);
    spreadParameters(out.controls);
    out.length = lastTick;
    for (const auto& control : out.controls) out.length = std::max(out.length, control.tick);
    out.canonicalize();
    if (info != nullptr) *info = std::move(metadata);
    return out;
}

std::int64_t SmfTrack::noteCount() const {
    return std::accumulate(notes.begin(), notes.end(), std::int64_t{0});
}

std::vector<SmfPart> smfParts(const SmfInfo& info) {
    std::vector<SmfPart> out;
    for (std::size_t i = 0; i < info.tracks.size(); ++i)
        if (const auto notes = info.tracks[i].noteCount(); notes > 0)
            out.push_back({{.track = static_cast<int>(i)}, info.tracks[i].name, notes});
    if (out.size() != 1 || info.mpe) return out;
    const SmfPart whole = out.front();
    const auto& notes = info.tracks[static_cast<std::size_t>(*whole.where.track)].notes;
    if (std::count_if(notes.begin(), notes.end(), [](auto n) { return n > 0; }) < 2) return out;
    out.clear();
    for (std::size_t c = 0; c < notes.size(); ++c)
        if (notes[c] > 0)
            out.push_back(
                {{.track = whole.where.track, .channel = static_cast<int>(c)}, {}, notes[c]});
    return out;
}

std::int64_t outsideParts(const SmfInfo& info) {
    const auto parts = smfParts(info);
    if (parts.size() < 2) return 0;
    const bool byChannel = parts.front().where.channel.has_value();
    std::int64_t left = 0;
    for (const SmfTrack& track : info.tracks) {
        const bool part = track.noteCount() > 0;
        if (part && !byChannel) continue;
        left += track.sysex;
        for (std::size_t c = 0; c < track.controls.size(); ++c)
            if (std::ranges::none_of(info.tracks,
                                     [&](const SmfTrack& other) { return other.notes[c] > 0; }))
                left += track.controls[c];
    }
    return left;
}

Result<std::vector<std::uint8_t>> writeSmf(
    const Sequence& source, const std::vector<std::pair<std::int64_t, Meter>>& meters,
    const std::vector<std::pair<std::int64_t, double>>& tempos) {
    auto invalid = [](std::string what, std::string hint) -> Error {
        return {"midi.smf_invalid", std::move(what), {}, std::move(hint)};
    };
    auto tooLarge = []() -> Error {
        return {"midi.smf_too_large", "encoded MIDI file exceeds the 16 MiB budget", "/length",
                "shorten the sequence or split it into smaller files"};
    };
    if (source.ppq < 1 || source.ppq > 32767 || source.length < 0)
        return invalid("Invalid PPQ or item length.", "Use PPQ 1..32767 and a nonnegative length.");
    std::int64_t lastEvent = 0;
    for (const auto& n : source.notes) {
        if (n.start < 0 || n.length < 0 ||
            n.start > std::numeric_limits<std::int64_t>::max() - n.length || n.channel > 15 ||
            n.pitch > 127 || n.velocity < 1 || n.velocity > 127 || n.offVelocity > 127)
            return invalid("Invalid note.",
                           "Check note time, channel, pitch, and velocity ranges.");
        lastEvent = std::max(lastEvent, n.start + n.length);
    }
    for (const auto& c : source.controls) {
        const bool bend = c.kind == ControlKind::PitchBend;
        if (c.tick < 0 || c.channel > 15 || c.number > 127 || c.kind > ControlKind::PitchBend ||
            c.value < (bend ? -8192 : 0) || c.value > (bend ? 8191 : 127))
            return invalid("Invalid control.",
                           "Check control time, kind, channel, number, and value.");
        lastEvent = std::max(lastEvent, c.tick);
    }
    for (const auto& sx : source.sysex) {
        if (sx.bytes.size() > kMaxSmfBytes - 26) return tooLarge();
        if (sx.tick < 0 || sx.bytes.size() < 2 || sx.bytes.front() != 0xf0 ||
            sx.bytes.back() != 0xf7)
            return invalid("Invalid sysex.",
                           "Frame sysex bytes with F0 and F7 at a nonnegative tick.");
        lastEvent = std::max(lastEvent, sx.tick);
    }
    if (source.length < lastEvent)
        return invalid("Item length ends before an event.",
                       "Extend the item length past every event.");
    Sequence sequence = source;
    sequence.clearTurns();
    sequence.canonicalize();
    std::vector<Event> events;
    for (const auto& [tick, meter] : meters) {
        if (tick < 0 || meter.numerator < 1 || meter.numerator > 64 || meter.denominator < 1 ||
            meter.denominator > 64 || (meter.denominator & (meter.denominator - 1)) != 0)
            return invalid("Invalid meter event.",
                           "Use tick >= 0 and a valid meter with denominator 1..64.");
        int power = 0;
        for (int d = meter.denominator; d > 1; d >>= 1) ++power;
        events.push_back({tick,
                          0,
                          {0xff, 0x58, 0x04, static_cast<std::uint8_t>(meter.numerator),
                           static_cast<std::uint8_t>(power), 24, 8}});
    }
    for (const auto& [tick, bpm] : tempos) {
        if (tick < 0 || !std::isfinite(bpm) || bpm < 60000000.0 / 16777215.0 || bpm > 60000000.0)
            return invalid("Invalid tempo event.", "Use a positive BPM encodable by SMF.");
        auto micros =
            static_cast<std::uint32_t>(std::clamp(std::llround(60000000.0 / bpm), 1LL, 16777215LL));
        events.push_back(
            {tick,
             0,
             {0xff, 0x51, 0x03, static_cast<std::uint8_t>(micros >> 16),
              static_cast<std::uint8_t>(micros >> 8), static_cast<std::uint8_t>(micros)}});
    }
    for (const auto& note : sequence.notes) {
        events.push_back(
            {note.start,
             3,
             {static_cast<std::uint8_t>(0x90 | note.channel), note.pitch, note.velocity}});
        events.push_back(
            {note.start + note.length,
             note.length == 0 ? 5 : 1,
             {static_cast<std::uint8_t>(0x80 | note.channel), note.pitch, note.offVelocity}});
    }
    for (const auto& c : sequence.controls) {
        Bytes data;
        const auto ch = c.channel;
        switch (c.kind) {
            case ControlKind::CC:
                data = {static_cast<std::uint8_t>(0xb0 | ch), c.number,
                        static_cast<std::uint8_t>(c.value)};
                break;
            case ControlKind::ProgramChange:
                data = {static_cast<std::uint8_t>(0xc0 | ch), static_cast<std::uint8_t>(c.value)};
                break;
            case ControlKind::ChannelPressure:
                data = {static_cast<std::uint8_t>(0xd0 | ch), static_cast<std::uint8_t>(c.value)};
                break;
            case ControlKind::PolyPressure:
                data = {static_cast<std::uint8_t>(0xa0 | ch), c.number,
                        static_cast<std::uint8_t>(c.value)};
                break;
            case ControlKind::PitchBend: {
                const int value = c.value + 8192;
                data = {static_cast<std::uint8_t>(0xe0 | ch),
                        static_cast<std::uint8_t>(value & 127),
                        static_cast<std::uint8_t>((value >> 7) & 127)};
                break;
            }
        }
        // A key's pressure reaches the note that begins with it only after its start.
        events.push_back({c.tick, c.kind == ControlKind::PolyPressure ? 4 : 2, std::move(data)});
    }
    for (const auto& sx : sequence.sysex) {
        if (sx.bytes.empty()) continue;
        Bytes data{sx.bytes.front()};
        vlq(data, static_cast<std::uint32_t>(sx.bytes.size() - 1));
        data.insert(data.end(), sx.bytes.begin() + 1, sx.bytes.end());
        events.push_back({sx.tick, 2, std::move(data)});
    }
    std::stable_sort(events.begin(), events.end(), [](const Event& a, const Event& b) {
        return std::tie(a.tick, a.order) < std::tie(b.tick, b.order);
    });
    // Account for long-delta padding without emitting it: an int64 length
    // can otherwise require billions of empty meta events.
    const auto deltaBytes = [](std::int64_t delta) -> std::uint64_t {
        constexpr std::int64_t maxDelta = 0x0fffffff;
        const auto chunks = delta > 0 ? (delta - 1) / maxDelta : 0;
        auto residual = static_cast<std::uint32_t>(delta - chunks * maxDelta);
        std::uint64_t size = static_cast<std::uint64_t>(chunks) * 7 + 1;
        while (residual >= 128) {
            ++size;
            residual >>= 7;
        }
        return size;
    };
    std::uint64_t encodedSize = 22;
    std::int64_t budgetPrevious = 0;
    for (const auto& e : events) {
        encodedSize += deltaBytes(e.tick - budgetPrevious) + e.data.size();
        if (encodedSize > kMaxSmfBytes) return tooLarge();
        budgetPrevious = e.tick;
    }
    encodedSize += deltaBytes(std::max(budgetPrevious, sequence.length) - budgetPrevious) + 3;
    if (encodedSize > kMaxSmfBytes) return tooLarge();
    Bytes track;
    track.reserve(static_cast<std::size_t>(encodedSize - 22));
    std::int64_t previous = 0;
    for (const auto& e : events) {
        emitDelta(track, e.tick - previous);
        track.insert(track.end(), e.data.begin(), e.data.end());
        previous = e.tick;
    }
    const std::int64_t end = std::max(previous, sequence.length);
    emitDelta(track, end - previous);
    track.insert(track.end(), {0xff, 0x2f, 0x00});
    Bytes out{'M', 'T', 'h', 'd'};
    be32(out, 6);
    be16(out, 0);
    be16(out, 1);
    be16(out, static_cast<std::uint16_t>(sequence.ppq));
    out.insert(out.end(), {'M', 'T', 'r', 'k'});
    be32(out, static_cast<std::uint32_t>(track.size()));
    out.insert(out.end(), track.begin(), track.end());
    return out;
}

}  // namespace supple::midi
