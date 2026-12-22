// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include <algorithm>
#include <cstdint>
#include <iomanip>
#include <limits>
#include <map>
#include <optional>
#include <queue>
#include <set>
#include <sstream>
#include <tuple>
#include <utility>

#include "internal.h"

namespace supple::notation {
namespace {
using internal::durationName;

Error invalid(std::string message, std::string hint) {
    return {"notation.invalid_sequence", std::move(message), {}, std::move(hint)};
}

// Where every bar of the sequence starts, one past its end included.
class Timeline {
  public:
    static Result<Timeline> of(const midi::Sequence& s, const DecompileOptions& options) {
        Timeline time(s.ppq);
        while (time.starts_.back() <= s.length) {
            const int bar = static_cast<int>(time.meters_.size()) + 1;
            if (bar > internal::kLastBar) {
                if (time.starts_.back() == s.length) break;
                return invalid("Sequence exceeds the notation bar limit.",
                               "Use an item of at most 100000 bars.");
            }
            const auto meter = options.meterAt ? options.meterAt(bar) : midi::Meter{};
            const auto ticks = internal::barTicks(meter, s.ppq);
            if (!internal::validMeter(meter) || ticks < 1 || !internal::wholeTickBars(meter, s.ppq))
                return Error{"notation.tick_fraction",
                             "Meter has an invalid or fractional-tick bar.",
                             {},
                             "Use a valid meter and compatible PPQ throughout the item."};
            time.meters_.push_back(meter);
            time.starts_.push_back(time.starts_.back() + ticks);
        }
        return time;
    }

    int ppq() const { return ppq_; }
    midi::Meter meter(int bar) const { return meters_[static_cast<std::size_t>(bar - 1)]; }
    std::int64_t start(int bar) const {
        return starts_[static_cast<std::size_t>(
            std::clamp(bar, 1, static_cast<int>(starts_.size())) - 1)];
    }
    int bar(std::int64_t tick) const {
        return static_cast<int>(std::upper_bound(starts_.begin(), starts_.end(), tick) -
                                starts_.begin());
    }
    bool holds(std::int64_t tick) const { return bar(tick) <= internal::kLastBar; }
    // BAR.BEAT+Nt
    std::string position(std::int64_t tick) const {
        const int b = bar(tick);
        const auto denominator = meter(b).denominator;
        const auto within = tick - start(b);
        const bool wholeBeat = (std::int64_t(ppq_) * 4) % denominator == 0;
        const auto beatTicks = std::int64_t(ppq_) * 4 / denominator;
        const auto beat = wholeBeat ? within / beatTicks + 1 : 1;
        return std::to_string(b) + "." + std::to_string(beat) +
               plusTicks(wholeBeat ? within % beatTicks : within);
    }
    // BARS+Nt
    std::string length(std::int64_t tick) const {
        const int bars = bar(tick) - 1;
        return std::to_string(bars) + plusTicks(tick - start(bars + 1));
    }

  private:
    explicit Timeline(int ppq) : ppq_(ppq) {}
    static std::string plusTicks(std::int64_t ticks) {
        return ticks ? "+" + std::to_string(ticks) + "t" : std::string();
    }

    int ppq_;
    std::vector<midi::Meter> meters_;
    std::vector<std::int64_t> starts_{0};
};

// Notes that share a gate and velocities, written as one token.
struct Group {
    std::int64_t start = 0, length = 0;
    int velocity = 96, off = 0;
    std::vector<int> pitches;
};
struct Piece {
    std::int64_t tick = 0;
    std::int64_t length = 0;
    std::string token;
};
struct Grid {
    std::string text;
    int lastBar = 0;
};

Status check(const midi::Sequence& s) {
    std::int64_t end = 0;
    for (const auto& n : s.notes) {
        if (n.start < 0 || n.length < 0 ||
            n.length > std::numeric_limits<std::int64_t>::max() - n.start)
            return invalid("Note time is invalid or overflows.",
                           "Use non-negative note times whose sum fits in tick time.");
        end = std::max(end, n.start + n.length);
    }
    for (const auto& c : s.controls) end = std::max(end, c.tick);
    for (const auto& x : s.sysex) end = std::max(end, x.tick);
    if (s.ppq < 1 || s.ppq > 32767 || s.length < 0 || s.length < end)
        return invalid("Sequence has invalid PPQ or length.",
                       "Use PPQ 1..32767 and length at least the last event end.");
    return {};
}

Status checkEvents(const midi::Sequence& s, const Timeline& time) {
    for (const auto& n : s.notes) {
        if (!time.holds(n.start))
            return invalid("Note starts beyond the notation bar limit.",
                           "Use note positions in bars 1..100000.");
        if (n.channel > 15 || n.pitch > 127 || n.velocity < 1 || n.velocity > 127 ||
            n.offVelocity > 127)
            return invalid("Sequence has an invalid note.",
                           "Check note time, pitch, channel, and velocities.");
    }
    for (const auto& c : s.controls) {
        using Kind = midi::ControlKind;
        const bool bend = c.kind == Kind::PitchBend;
        const bool numbered = c.kind == Kind::CC || c.kind == Kind::PolyPressure;
        if (c.tick >= 0 && !time.holds(c.tick))
            return invalid("Control is beyond the notation bar limit.",
                           "Use control positions in bars 1..100000.");
        if (c.tick < 0 || c.channel > 15 || c.number > (numbered ? 127 : 0) ||
            static_cast<unsigned>(c.kind) > static_cast<unsigned>(Kind::PitchBend) ||
            c.value < (bend ? -8192 : 0) || c.value > (bend ? 8191 : 127))
            return invalid("Sequence has an invalid control.", "Check controller ranges.");
    }
    for (const auto& x : s.sysex) {
        if (x.tick >= 0 && !time.holds(x.tick))
            return invalid("Sysex is beyond the notation bar limit.",
                           "Use sysex positions in bars 1..100000.");
        if (x.tick < 0 || x.bytes.size() < 2 || x.bytes.front() != 0xf0 || x.bytes.back() != 0xf7)
            return invalid("Sequence has invalid sysex framing or time.",
                           "Use non-negative time and include F0 and F7.");
    }
    return {};
}

std::map<int, std::vector<Group>> groupNotes(const std::vector<midi::Note>& notes) {
    std::map<int, std::vector<Group>> channels;
    std::map<std::tuple<int, std::int64_t, std::int64_t, int, int>, std::size_t> index;
    for (const auto& n : notes) {
        auto& groups = channels[n.channel];
        const auto [found, added] = index.emplace(
            std::tuple{int(n.channel), n.start, n.length, int(n.velocity), int(n.offVelocity)},
            groups.size());
        if (added) groups.push_back({n.start, n.length, n.velocity, n.offVelocity, {}});
        groups[found->second].pitches.push_back(n.pitch);
    }
    return channels;
}

// Spread overlapping groups over as few voices as they need, each group on
// the first voice that is free when it starts.
std::vector<std::vector<Group>> layOut(std::vector<Group> groups) {
    std::sort(groups.begin(), groups.end(), [](const Group& a, const Group& b) {
        return std::tie(a.start, a.pitches[0], a.length, a.velocity, a.off) <
               std::tie(b.start, b.pitches[0], b.length, b.velocity, b.off);
    });
    std::vector<std::vector<Group>> voices;
    using End = std::pair<std::int64_t, std::size_t>;
    std::priority_queue<End, std::vector<End>, std::greater<End>> busy;
    std::set<std::size_t> idle;
    for (auto& group : groups) {
        std::sort(group.pitches.begin(), group.pitches.end());
        while (!busy.empty() && busy.top().first <= group.start) {
            idle.insert(busy.top().second);
            busy.pop();
        }
        if (idle.empty()) {
            idle.insert(voices.size());
            voices.emplace_back();
        }
        const auto voice = idle.extract(idle.begin()).value();
        busy.emplace(group.start + group.length, voice);
        voices[voice].push_back(std::move(group));
    }
    return voices;
}

int commonVelocity(const std::vector<Group>& groups) {
    std::map<int, int> counts;
    for (const auto& group : groups) ++counts[group.velocity];
    return std::max_element(counts.begin(), counts.end(),
                            [](const auto& a, const auto& b) { return a.second < b.second; })
        ->first;
}

class Writer {
  public:
    Writer(const midi::Sequence& s, const Timeline& time, const DecompileOptions& options)
        : s_(s), time_(time), options_(options) {}

    std::string run() {
        auto channels = groupNotes(s_.notes);
        constexpr int kDrums = 9;
        if (channels.contains(kDrums))
            if (const auto grid = drumGrid(kDrums)) {
                body_ += grid->text;
                lastBar_ = grid->lastBar;
                channels.erase(kDrums);
            }
        for (auto& [channel, groups] : channels) {
            const auto voices = layOut(std::move(groups));
            for (std::size_t i = 0; i < voices.size(); ++i) voice(channel, i, voices[i]);
        }
        lanes();
        events();
        return header() + body_;
    }

  private:
    const midi::Sequence& s_;
    const Timeline& time_;
    const DecompileOptions& options_;
    std::string body_;
    int lastBar_ = 0;

    // Named by `placeAt` when given, else by the constant key.
    harmony::Place place(std::int64_t tick) const {
        if (options_.placeAt) return options_.placeAt(tick);
        return harmony::Place{options_.key, std::nullopt};
    }

    std::string header() {
        for (const auto& c : s_.controls) lastBar_ = std::max(lastBar_, time_.bar(c.tick));
        for (const auto& x : s_.sysex) lastBar_ = std::max(lastBar_, time_.bar(x.tick));
        std::string out = "notation 1\nppq " + std::to_string(s_.ppq) + "\n";
        if (!options_.meterAt) out += "meter 4/4\n";
        // The compiler ends a text without a length after its last bar.
        if (s_.length != time_.start(lastBar_ + 1))
            out += "length " + time_.length(s_.length) + "\n";
        return out;
    }

    std::string noteToken(const Group& group, std::int64_t length, int baseVelocity, bool tied,
                          const harmony::Place& at) const {
        std::string out;
        for (const int pitch : group.pitches)
            out += (out.empty() ? "" : " ") + harmony::spell(pitch, at);
        if (group.pitches.size() > 1) out = "[" + out + "]";
        out += ":" + durationName(length, s_.ppq);
        if (group.velocity != baseVelocity || group.off != 0) {
            out += ":" + std::to_string(group.velocity);
            if (group.off != 0) out += "/" + std::to_string(group.off);
        }
        if (tied) out += "~";
        return out;
    }

    void voice(int channel, std::size_t index, const std::vector<Group>& groups) {
        const int velocity = commonVelocity(groups);
        const auto ch = std::to_string(channel + 1);
        body_ += "\nvoice c" + ch + "v" + std::to_string(index + 1) + " ch " + ch + " vel " +
                 std::to_string(velocity) + "\n";
        std::map<int, std::vector<Piece>> bars;
        for (const auto& group : groups) {
            // Names follow the place at the note's start, whichever bar a piece lands in.
            const auto named = place(group.start);
            auto at = group.start, left = group.length;
            do {
                const int bar = time_.bar(at);
                const auto take = std::min(left, time_.start(bar + 1) - at);
                bars[bar].push_back(
                    {at, take, noteToken(group, take, velocity, left > take, named)});
                left -= take;
                at += take;
            } while (left > 0);
        }
        writeBars(bars);
    }

    std::string barText(int bar, const std::vector<Piece>& pieces) const {
        std::string out;
        auto cursor = time_.start(bar);
        const auto rest = [&](std::int64_t until) {
            if (until > cursor) out += " r:" + durationName(until - cursor, s_.ppq);
        };
        for (const auto& p : pieces) {
            rest(p.tick);
            out += " " + p.token;
            cursor = std::max(cursor, p.tick + p.length);
        }
        rest(time_.start(bar + 1));
        return out;
    }

    // A bar that repeats an earlier one becomes a copy line, and a run of
    // them one line: `5-8 = 1-4`, or `5-8 = 1` for the same bar each time.
    void writeBars(std::map<int, std::vector<Piece>>& bars) {
        struct Line {
            int bar, source;  // source 0: written out
            std::string text;
        };
        std::vector<Line> lines;
        std::map<std::tuple<int, int, std::string>, int> earliest;
        for (auto& [bar, pieces] : bars) {
            std::stable_sort(pieces.begin(), pieces.end(),
                             [](const Piece& a, const Piece& b) { return a.tick < b.tick; });
            auto text = barText(bar, pieces);
            const auto meter = time_.meter(bar);
            const auto [it, first] =
                earliest.emplace(std::tuple{meter.numerator, meter.denominator, text}, bar);
            lines.push_back({bar, first ? 0 : it->second, std::move(text)});
        }
        lastBar_ = std::max(lastBar_, lines.back().bar);
        for (std::size_t i = 0; i < lines.size();) {
            const auto& first = lines[i];
            const auto bar = std::to_string(first.bar);
            if (first.source == 0) {
                body_ += bar + ":" + first.text + "\n";
                ++i;
                continue;
            }
            std::size_t end = i + 1;
            const int stride = end < lines.size() ? lines[end].source - first.source : 0;
            while (end < lines.size() && lines[end].source > 0 &&
                   lines[end].bar == lines[end - 1].bar + 1 && (stride == 0 || stride == 1) &&
                   lines[end].source == lines[end - 1].source + stride)
                ++end;
            const auto& last = lines[end - 1];
            body_ += bar + (end > i + 1 ? "-" + std::to_string(last.bar) : "") + " = " +
                     std::to_string(first.source) +
                     (end > i + 1 && stride == 1 ? "-" + std::to_string(last.source) : "") + "\n";
            i = end;
        }
    }

    void lanes() {
        using Kind = midi::ControlKind;
        struct Order {
            static int rank(Kind kind) {
                switch (kind) {
                    case Kind::CC:
                        return 0;
                    case Kind::PitchBend:
                        return 1;
                    case Kind::ChannelPressure:
                        return 2;
                    case Kind::PolyPressure:
                    case Kind::ProgramChange:
                        break;
                }
                return 3;
            }
        };
        std::map<std::tuple<int, int, int>, std::vector<const midi::Control*>> found;
        for (const auto& c : s_.controls)
            if (c.kind != Kind::ProgramChange)
                found[{Order::rank(c.kind), c.number, c.channel}].push_back(&c);
        for (const auto& [key, points] : found) {
            const auto& first = *points.front();
            body_ += "\nlane ";
            if (first.kind == Kind::CC)
                body_ += "cc " + std::to_string(first.number);
            else if (first.kind == Kind::PitchBend)
                body_ += "bend";
            else if (first.kind == Kind::ChannelPressure)
                body_ += "pressure";
            else
                body_ += "poly " + harmony::spell(first.number, place(first.tick).key);
            body_ += " ch " + std::to_string(first.channel + 1) + "\n";
            for (const auto* p : points)
                body_ += time_.position(p->tick) + " " + std::to_string(p->value) + "\n";
        }
    }

    // Programs by channel. Sysex has none and goes with the first.
    void events() {
        for (int channel = 0; channel < 16; ++channel) {
            std::string text;
            for (const auto& c : s_.controls)
                if (c.kind == midi::ControlKind::ProgramChange && c.channel == channel)
                    text += time_.position(c.tick) + " program " + std::to_string(c.value) + "\n";
            if (channel == 0)
                for (const auto& x : s_.sysex) {
                    std::ostringstream bytes;
                    bytes << std::uppercase << std::hex << std::setfill('0');
                    for (const auto byte : x.bytes)
                        bytes << ' ' << std::setw(2) << static_cast<int>(byte);
                    text += time_.position(x.tick) + " sysex" + bytes.str() + "\n";
                }
            if (!text.empty()) body_ += "\nevents ch " + std::to_string(channel + 1) + "\n" + text;
        }
    }

    // Step rows, when one grid holds every drum note: one gate, at most
    // three free velocities, no release velocity.
    std::optional<Grid> drumGrid(int channel) const {
        std::vector<midi::Note> notes;
        for (const auto& n : s_.notes)
            if (n.channel == channel) notes.push_back(n);
        if (!options_.drumGrids || notes.front().length == 0) return std::nullopt;
        const auto gate = notes.front().length;
        std::map<int, int> counts;
        for (const auto& n : notes) {
            if (n.length != gate || n.offVelocity != 0) return std::nullopt;
            ++counts[n.velocity];
        }
        std::vector<std::pair<int, int>> byCount;  // most first, then softest
        for (const auto& [velocity, count] : counts) byCount.emplace_back(-count, velocity);
        std::sort(byCount.begin(), byCount.end());
        const int base = byCount[0].second;
        const int accent = byCount.size() > 1 ? byCount[1].second : 127;
        const int ghost = byCount.size() > 2 ? byCount[2].second : 40;
        const auto symbol = [&](int velocity) -> char {
            if (velocity == base) return 'x';
            if (velocity == accent) return 'X';
            if (velocity == ghost) return 'o';
            for (int d = 1; d <= 9; ++d)
                if (velocity == 15 + (d - 1) * 14) return static_cast<char>('0' + d);
            return '\0';
        };
        for (const auto& n : notes)
            if (symbol(n.velocity) == '\0') return std::nullopt;
        for (const std::string_view step : {"s", "e3", "t", "s3", "x"}) {
            const auto rows = gridRows(notes, step, symbol);
            if (!rows) continue;
            Grid out;
            out.text = "\nvoice drums ch 10 grid " + std::string(step) + " len " +
                       durationName(gate, s_.ppq) + " vel " + std::to_string(base) + " accent " +
                       std::to_string(accent) + " ghost " + std::to_string(ghost) + "\n";
            for (const auto& [bar, drums] : *rows) {
                out.text += rowText(bar, drums);
                out.lastBar = bar;
            }
            return out;
        }
        return std::nullopt;
    }

    using Rows = std::map<int, std::map<int, std::string>>;  // bar, then pitch

    template <class Symbol>
    std::optional<Rows> gridRows(const std::vector<midi::Note>& notes, std::string_view name,
                                 const Symbol& symbol) const {
        bool fraction = false;
        const auto step = internal::duration(name, s_.ppq, fraction);
        if (!step || *step <= 0) return std::nullopt;
        Rows rows;
        for (const auto& n : notes) {
            const int bar = time_.bar(n.start);
            const auto length = time_.start(bar + 1) - time_.start(bar);
            const auto offset = n.start - time_.start(bar);
            if (length % *step != 0 || offset % *step != 0) return std::nullopt;
            auto& pattern = rows[bar][n.pitch];
            if (pattern.empty()) pattern.assign(static_cast<std::size_t>(length / *step), '.');
            auto& at = pattern[static_cast<std::size_t>(offset / *step)];
            if (at != '.') return std::nullopt;
            at = symbol(n.velocity);
        }
        return rows;
    }

    // Named drums in the map's order, then the rest by number.
    std::string rowText(int bar, std::map<int, std::string> drums) const {
        const auto& names = options_.drums && !options_.drums->names.empty() ? options_.drums->names
                                                                             : internal::gmDrums();
        const auto start = std::to_string(bar) + ": ";
        std::string out;
        std::set<int> written;
        for (const auto& [name, pitch] : names)
            if (const auto it = drums.find(pitch); it != drums.end()) {
                out += start + name + " " + it->second + "\n";
                written.insert(pitch);
            }
        for (const auto& [pitch, pattern] : drums)
            if (!written.contains(pitch))
                out += start + "n" + std::to_string(pitch) + " " + pattern + "\n";
        return out;
    }
};

}  // namespace

Result<std::string> decompile(const midi::Sequence& source, const DecompileOptions& options) {
    SUPPLE_TRY(check(source));
    midi::Sequence s = source;
    s.clearTurns();
    s.canonicalize();
    const auto time = Timeline::of(s, options);
    if (!time) return time.error();
    SUPPLE_TRY(checkEvents(s, *time));
    return Writer(s, *time, options).run();
}

}  // namespace supple::notation
