// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include <algorithm>
#include <charconv>
#include <cmath>
#include <limits>
#include <numeric>
#include <set>
#include <sstream>

#include "document.h"

namespace supple::notation {
namespace {
using namespace internal;

constexpr auto kEnd = std::numeric_limits<std::int64_t>::max();

// One note, chord or chord symbol as written, e.g. [C4 E4]:q.>:100~&(oh)
struct Attack {
    const Token& at;
    std::vector<int> pitches = {};
    std::optional<harmony::Chord> symbol = {};  // a {SYMBOL} that compiled
    std::string word = {};
    int wordColumn = 0;
    bool layered = false, tied = false, staccato = false, accent = false;
    Token durationAt = {};
    std::int64_t ticks = 0;
    int velocity = 0, offVelocity = 0;
};

class Compiler {
  public:
    Compiler(Document document, const CompileContext& context, Issues& issues)
        : context_(context), issues_(issues), in_(std::move(document)) {
        out_.sequence.ppq = in_.bars.ppq;
        out_.pickupTicks = in_.bars.pickup;
        out_.tempo = in_.tempo;
    }

    Result<Compiled> run() {
        checkMeters();
        if (issues_.any()) return issues_.take();
        for (const auto& voice : in_.voices) {
            if (voice.grid)
                compileGrid(voice);
            else
                compileVoice(voice);
            if (issues_.halted()) return issues_.take();
        }
        // Voices compile in declaration order, so a stable sort by tick keeps the
        // earlier-declared voice first at one tick.
        std::stable_sort(
            out_.chords.begin(), out_.chords.end(),
            [](const ChordSymbol& a, const ChordSymbol& b) { return a.tick < b.tick; });
        for (const auto& lane : in_.lanes) compileLane(lane);
        for (const auto& events : in_.events) compileEvents(events);
        if (issues_.any()) return issues_.take();
        setLength();
        if (issues_.any()) return issues_.take();
        for (int b = 1; b <= in_.lastBar; ++b) out_.barMeters.push_back(in_.bars.meter(b));
        if (issues_.phrase())
            canonicalizePhrase();
        else
            out_.sequence.canonicalize();
        return std::move(out_);
    }

  private:
    const CompileContext& context_;
    Issues& issues_;
    Document in_;
    Compiled out_;

    // The token that made the text as long as it is.
    const Token& extent() const {
        return in_.length && in_.length->first + 1 >= in_.lastBar ? in_.lengthToken
                                                                  : in_.lastBarToken;
    }

    void checkMeters() {
        const int last = std::max(in_.lastBar, in_.length ? in_.length->first + 1 : 1);
        if (!issues_.spend(8 * static_cast<std::size_t>(last), extent())) return;
        for (int bar = 1; bar <= last; ++bar) {
            if (bar % 128 == 0 && !issues_.spend(0, extent())) return;
            const auto m = in_.bars.meter(bar);
            if (validMeter(m) && wholeTickBars(m, in_.bars.ppq)) continue;
            issues_.add("tick_fraction",
                        "Bar " + std::to_string(bar) + " has a fractional or invalid meter length.",
                        Token{"meter", 1, 1},
                        "Use a valid meter and a PPQ that makes whole-tick bars.");
            return;
        }
    }

    std::int64_t lastEventEnd() const {
        std::int64_t end = 0;
        for (const auto& n : out_.sequence.notes) end = std::max(end, n.start + n.length);
        for (const auto& c : out_.sequence.controls) end = std::max(end, c.tick);
        for (const auto& x : out_.sequence.sysex) end = std::max(end, x.tick);
        return end;
    }

    // As the header says, or whole bars up to the last event.
    void setLength() {
        const auto end = lastEventEnd();
        auto& length = out_.sequence.length;
        if (in_.length) {
            const auto [bars, ticks] = *in_.length;
            if (ticks >= barTicks(in_.bars.meter(bars + 1), in_.bars.ppq)) {
                issues_.add("syntax", "Length tick remainder must be less than one bar.",
                            in_.lengthToken,
                            "Increase the whole-bar count and reduce the tick remainder.");
                return;
            }
            const auto start = in_.bars.start(bars + 1, issues_);
            if (issues_.any()) return;
            if (ticks > kEnd - start) {
                issues_.add("bad_duration", "Item length overflows tick time.", in_.lengthToken,
                            "Use a shorter pickup or length.");
                return;
            }
            length = start + ticks;
        } else {
            length = in_.bars.start(in_.lastBar + 1, issues_);
            if (issues_.any()) return;
            const Token at = extent();
            while (length < end && in_.lastBar < kLastBar) {
                if (!issues_.spend(8, at)) return;
                const auto span = barTicks(in_.bars.meter(++in_.lastBar), in_.bars.ppq);
                if (span > kEnd - length) {
                    issues_.add("bad_duration", "Item length overflows tick time.", in_.lengthToken,
                                "Use a shorter pickup or duration.");
                    return;
                }
                length += span;
            }
        }
        if (length < end)
            issues_.add("length_short", "Item length ends before the last event.", in_.lengthToken,
                        "Increase the length header to include the last event.");
    }

    bool markNote(const Voice& voice, const Token& at, std::string_view word = {}, int column = 0,
                  std::size_t bytes = 0) {
        if (!issues_.phrase()) return true;
        if (!issues_.spend(voice.name.size() + word.size(), at) || !issues_.spendNote(at))
            return false;
        out_.origins.push_back(
            {voice.name, {at.line, at.column}, std::string(word), column, bytes});
        return true;
    }

    void canonicalizePhrase() {
        // A phrase contains only notes. Sort the finished gates after ties,
        // keeping unisons in declaration order even if a word gets renamed.
        auto notes = std::move(out_.sequence.notes);
        auto origins = std::move(out_.origins);
        std::vector<std::size_t> order(notes.size());
        std::iota(order.begin(), order.end(), std::size_t{0});
        std::stable_sort(order.begin(), order.end(),
                         [&](auto a, auto b) { return midi::NoteLess{}(notes[a], notes[b]); });
        auto& out = out_.sequence.notes;
        out.clear();
        out.reserve(notes.size());
        out_.origins.clear();
        out_.origins.reserve(notes.size());
        std::set<std::string> words;
        for (auto i : order) {
            if (out.empty() || out.back() != notes[i]) {
                words.clear();
            } else {
                if (words.empty()) words.insert(out_.origins.back().word);
                if (!words.insert(origins[i].word).second) continue;
            }
            out.push_back(std::move(notes[i]));
            out_.origins.push_back(std::move(origins[i]));
        }
    }

    // --- Bars of notes -----------------------------------------------------

    struct Tie {
        std::vector<int> pitches;
        std::vector<std::size_t> notes;
        std::int64_t end;
        Token at;
    };
    // Where a voice has got to while its bars compile.
    struct Playing {
        const Voice& voice;
        int velocity;
        int bar = 0;
        std::int64_t limit = 0, cursor = 0;  // ticks in this bar
        std::optional<Tie> tie = {};
    };
    enum class Next { Token, SkipOne, Stop };

    void compileVoice(const Voice& voice) {
        Playing at{voice, voice.velocity};
        for (const auto& [bar, written] : voice.bars) {
            at.bar = bar;
            at.limit = in_.bars.ticks(bar);
            at.cursor = 0;
            for (const auto& row : written.rows)
                for (std::size_t i = 0; i < row.size(); ++i) {
                    const auto next = token(at, row, i);
                    if (next == Next::Stop) return;
                    if (next == Next::SkipOne) ++i;
                }
            if (at.cursor != at.limit) barLength(at, written.line);
        }
        if (at.tie)
            issues_.add("dangling_tie", "Tie has no continuation.", at.tie->at,
                        "Add the same pitch at the tie's end, or remove ~.");
    }

    void barLength(const Playing& at, int line) {
        const auto missing = at.limit - at.cursor;
        issues_.add(
            at.bar == 0 ? "pickup_length" : "bar_length",
            "Voice " + at.voice.name + " bar " + std::to_string(at.bar) + " has " +
                std::to_string(at.cursor) + " ticks; needs " + std::to_string(at.limit) + ".",
            Token{"", line, 1},
            missing > 0 ? "Add r:" + durationName(missing, in_.bars.ppq) + " or end with r:*."
                        : "Remove or shorten events by " + std::to_string(-missing) + " ticks.");
    }

    Next token(Playing& at, const Tokens& row, std::size_t i) {
        const Token& t = row[i];
        const auto& s = t.text;
        if (const auto it = dynamics().find(s); it != dynamics().end()) {
            at.velocity = it->second;
            return Next::Token;
        }
        if (s.starts_with("r:")) {
            rest(at, t, i + 1 == row.size());
            return Next::Token;
        }
        const auto colon = s.find(':');
        if (issues_.phrase()) {
            // Treat a separated word as one placement mistake.
            if (colon == s.npos && i + 1 < row.size() && row[i + 1].text.starts_with('(')) {
                issues_.add("word", "Put the word after the duration, with no space.", row[i + 1],
                            "Try C4:q(oh) or [C4 E4]:h(oh).");
                return Next::SkipOne;
            }
            // Parentheses inside a chord symbol belong to its quality.
            if (const auto open = s.find('('); open < colon && !s.starts_with('{')) {
                issues_.add("word", "Put the word after the duration, with no space.",
                            Token{"", t.line, t.column + static_cast<int>(open)},
                            "Try C4:q(oh) or [C4 E4]:h(oh). For a chord symbol, try {C7b9}:w.");
                return Next::Token;
            }
        }
        if (colon == s.npos) {
            issues_.add("syntax", "Expected note:DUR or rest.", t, "Use C4:q, [C4 E4]:h, or r:q.");
            return Next::Token;
        }
        const auto attack = readAttack(at, t, colon);
        if (!attack) return Next::Token;
        if (issues_.phrase() && (attack->offVelocity || !attack->ticks)) {
            issues_.add("notes_only", "A phrase needs a positive gate and zero off velocity.", t,
                        "Give the note a duration and omit the release velocity.");
            return Next::Stop;
        }
        return play(at, *attack) ? Next::Token : Next::Stop;
    }

    void rest(Playing& at, const Token& t, bool last) {
        if (issues_.phrase() && t.text.find('(') != t.text.npos) {
            issues_.add("word", "A rest has no attack.", t,
                        "Put the word on a note or chord, e.g. C4:q(oh).");
            return;
        }
        if (t.text == "r:*") {
            if (!last)
                issues_.add("fill_not_last", "Fill rest must end the bar.", t,
                            "Move r:* to the end.");
            at.cursor = std::max(at.cursor, at.limit);
            return;
        }
        const Token length{t.text.substr(2), t.line, t.column + 2};
        const auto ticks = readDuration(length, in_.bars.ppq, issues_);
        if (!ticks) return;
        if (*ticks > kEnd - at.cursor)
            issues_.add("bad_duration", "Rest duration overflows tick time.", length,
                        "Use a shorter rest.");
        else
            at.cursor += *ticks;
    }

    // Empty when the token has no usable word or duration, with an issue added.
    std::optional<Attack> readAttack(const Playing& at, const Token& t, std::size_t colon) {
        Attack a{t};
        readPitches(a, std::string_view(t.text).substr(0, colon), at.voice.octave);
        std::string tail = t.text.substr(colon + 1);
        if (const auto open = tail.find_first_of("()"); issues_.phrase() && open != tail.npos) {
            a.wordColumn = t.column + static_cast<int>(colon + open + 2);
            if (tail[open] == '(' && tail.back() == ')')
                a.word = tail.substr(open + 1, tail.size() - open - 2);
            if (!validWord(a.word)) {
                issues_.add("word", "Expected one word at the end of the note.",
                            Token{"", t.line, a.wordColumn - 1},
                            "Try C4:q(oh). Start with a letter, omit spaces and use at most 32 "
                            "bytes.");
                return std::nullopt;
            }
            tail.resize(open);
        }
        // Marks come off the end: & last, then ~, then accents and staccato.
        const auto mark = [&](char c) {
            const bool found = tail.ends_with(c);
            if (found) tail.pop_back();
            return found;
        };
        a.layered = mark('&');
        a.tied = mark('~');
        for (bool more = true; more;) {
            const bool staccato = mark(kStaccato), accent = mark(kAccent);
            a.staccato |= staccato;
            a.accent |= accent;
            more = staccato || accent;
        }
        const auto separator = tail.find(':');
        a.durationAt = {tail.substr(0, separator), t.line, t.column + static_cast<int>(colon + 1)};
        const auto ticks = readDuration(a.durationAt, in_.bars.ppq, issues_, true);
        if (!ticks) return std::nullopt;
        a.ticks = *ticks;
        a.velocity = at.velocity;
        if (separator != tail.npos)
            readVelocities(a, std::string_view(tail).substr(separator + 1),
                           t.column + static_cast<int>(colon + separator + 2));
        if (a.accent) a.velocity = std::min(127, a.velocity + 20);
        return a;
    }

    void readPitches(Attack& a, std::string_view head, int octave) {
        const Token& t = a.at;
        if (head.starts_with('[') && head.ends_with(']')) {
            std::istringstream names(std::string(head.substr(1, head.size() - 2)));
            for (std::string name; names >> name;)
                if (const auto p = readPitch({name, t.line, t.column + 1}, issues_))
                    a.pitches.push_back(*p);
            auto sorted = a.pitches;
            std::sort(sorted.begin(), sorted.end());
            if (std::adjacent_find(sorted.begin(), sorted.end()) != sorted.end())
                issues_.add("duplicate_pitch", "Chord repeats a pitch.", t,
                            "Remove the duplicate pitch.");
        } else if (head.starts_with('{') && head.ends_with('}')) {
            readSymbol(a, head.substr(1, head.size() - 2), octave);
        } else if (const auto p = readPitch({std::string(head), t.line, t.column}, issues_)) {
            a.pitches.push_back(*p);
        }
    }

    // The grammar, the quality table and the voicing are harmony's; the
    // issues keep the compiler's codes and wording.
    void readSymbol(Attack& a, std::string_view text, int octave) {
        const auto symbol = text.substr(0, text.find('/'));
        if (symbol.empty()) return;
        const auto parsed = harmony::parseChord(text);
        auto pitches = parsed ? harmony::chordPitches(*parsed, octave)
                              : Result<std::vector<int>>(parsed.error());
        if (pitches) {
            a.symbol = *parsed;
            a.pitches = std::move(*pitches);
            return;
        }
        const std::string& code = pitches.error().code;
        if (code == "chord.bad_root") {
            issues_.add("bad_pitch", "Invalid chord root.", a.at, "Use a root such as C or Bb.");
        } else if (code == "chord.unknown_quality") {
            std::size_t i = 1;
            if (i < symbol.size() && (symbol[i] == '#' || symbol[i] == 'b')) ++i;
            const std::string quality(symbol.substr(i));
            std::vector<std::string> names;
            for (const auto& entry : harmony::chordQualities()) names.push_back(entry.first);
            issues_.add("unknown_chord", "Unknown chord quality '" + quality + "'.", a.at,
                        "Did you mean '" + closest(quality, names) + "'?");
        } else if (code == "chord.bad_bass") {
            issues_.add("bad_pitch", "Invalid slash bass.", a.at, "Use a bass letter such as C/E.");
        } else {
            issues_.add("pitch_range", "Chord pitch exceeds MIDI range.", a.at,
                        "Use a lower chord octave.");
        }
    }

    // VEL or VEL/OFF
    void readVelocities(Attack& a, std::string_view text, int column) {
        const auto slash = text.find('/');
        const Token at{std::string(text.substr(0, slash)), a.at.line, column};
        if (const auto n = readVelocity(at, issues_)) a.velocity = *n;
        if (slash == text.npos) return;
        const auto n = integer(text.substr(slash + 1));
        if (!n || *n < 0 || *n > 127)
            issues_.add("velocity_range", "Off velocity must be 0..127.", at,
                        "Use /0 through /127.");
        else
            a.offVelocity = static_cast<int>(*n);
    }

    // False when the phrase budget ran out.
    bool play(Playing& at, const Attack& a) {
        const auto gate = a.staccato ? std::max<std::int64_t>(1, a.ticks / 2) : a.ticks;
        const auto base = in_.bars.start(at.bar, issues_);
        if (at.cursor > kEnd - base || gate > kEnd - base - at.cursor) {
            issues_.add("bad_duration", "Note duration overflows tick time.", a.durationAt,
                        "Use a shorter duration.");
            return true;
        }
        const auto start = base + at.cursor;
        if (at.tie && at.tie->end == start && at.tie->pitches == a.pitches)
            continueTie(at, a, gate);
        else if (!strike(at, a, start, gate))
            return false;
        if (a.layered) return true;
        if (a.ticks > kEnd - at.cursor)
            issues_.add("bad_duration", "Bar cursor overflows tick time.", a.durationAt,
                        "Use a shorter duration.");
        else
            at.cursor += a.ticks;
        return true;
    }

    void continueTie(Playing& at, const Attack& a, std::int64_t gate) {
        if (!a.word.empty())
            issues_.add("word", "A tie continues the first attack.",
                        Token{"", a.at.line, a.wordColumn},
                        "Give the word only on the first note of the tie.");
        for (const auto index : at.tie->notes) {
            auto& note = out_.sequence.notes[index];
            if (gate > kEnd - note.length) {
                issues_.add("bad_duration", "Tied note duration overflows tick time.", a.durationAt,
                            "Use a shorter tied duration.");
                continue;
            }
            note.length += gate;
            note.offVelocity = static_cast<std::uint8_t>(a.offVelocity);
        }
        if (a.tied)
            at.tie->end += gate;
        else
            at.tie.reset();
    }

    bool strike(Playing& at, const Attack& a, std::int64_t start, std::int64_t gate) {
        if (at.tie) {
            issues_.add(at.tie->end == start ? "tie_mismatch" : "dangling_tie",
                        "Tied note has no matching adjacent continuation.", at.tie->at,
                        "Continue the same pitch exactly at the note end.");
            at.tie.reset();
        }
        if (a.symbol) out_.chords.push_back({start, *a.symbol, at.voice.name});
        Tie tie{a.pitches, {}, start + gate, a.at};
        for (const int p : a.pitches) {
            if (!markNote(at.voice, a.at, a.word, a.wordColumn, a.at.text.size())) return false;
            tie.notes.push_back(out_.sequence.notes.size());
            out_.sequence.notes.push_back({start, gate, static_cast<std::uint8_t>(at.voice.channel),
                                           static_cast<std::uint8_t>(p),
                                           static_cast<std::uint8_t>(a.velocity),
                                           static_cast<std::uint8_t>(a.offVelocity)});
        }
        if (a.tied && !a.pitches.empty()) at.tie = std::move(tie);
        return true;
    }

    // --- Drum grids ----------------------------------------------------------

    void compileGrid(const Voice& voice) {
        for (const auto& [bar, written] : voice.bars)
            for (const auto& row : written.rows)
                if (!gridRow(voice, bar, row[0], row[1])) return;
    }

    bool gridRow(const Voice& voice, int bar, const Token& drum, const Token& pattern) {
        const auto pitch = drumPitch(drum);
        if (!pitch) return true;
        const auto steps = in_.bars.ticks(bar) / voice.step;
        if (static_cast<std::int64_t>(pattern.text.size()) != steps) {
            issues_.add("grid_steps",
                        "Grid row has " + std::to_string(pattern.text.size()) + " steps.", pattern,
                        "Use exactly " + std::to_string(steps) + " steps.");
            return true;
        }
        for (std::size_t i = 0; i < pattern.text.size(); ++i) {
            const auto velocity = hitVelocity(voice, pattern.text[i]);
            if (!velocity)
                issues_.add("grid_char", "Invalid grid character.", pattern,
                            "Use ., -, x, X, o, or 1..9.");
            if (velocity.value_or(0) == 0) continue;
            const auto base = in_.bars.start(bar, issues_);
            const auto offset = static_cast<std::int64_t>(i) * voice.step;
            if (offset > kEnd - base) {
                issues_.add("bad_duration", "Grid note start overflows tick time.", drum,
                            "Use a shorter pickup.");
                continue;
            }
            const auto start = base + offset;
            if (voice.hitLength > kEnd - start) {
                issues_.add("bad_duration", "Grid note duration overflows tick time.", drum,
                            "Use a shorter hit length.");
                continue;
            }
            if (!markNote(voice, pattern)) return false;
            out_.sequence.notes.push_back(
                {start, voice.hitLength, static_cast<std::uint8_t>(voice.channel),
                 static_cast<std::uint8_t>(*pitch), static_cast<std::uint8_t>(*velocity), 0});
        }
        return true;
    }

    std::optional<int> drumPitch(const Token& token) {
        const auto& names =
            context_.drums && !context_.drums->names.empty() ? context_.drums->names : gmDrums();
        // The last entry wins when a drum map repeats a name.
        const auto it = std::find_if(names.rbegin(), names.rend(),
                                     [&](const auto& entry) { return entry.first == token.text; });
        if (it != names.rend()) return it->second;
        if (const auto n = pitch(token.text)) return n;
        std::vector<std::string> options;
        for (const auto& entry : names) options.push_back(entry.first);
        issues_.add("unknown_drum", "Unknown drum '" + token.text + "'.", token,
                    "Did you mean '" + closest(token.text, options) + "'?");
        return std::nullopt;
    }

    static std::optional<int> hitVelocity(const Voice& voice, char c) {
        if (c == '.' || c == '-') return 0;
        if (c == 'x') return voice.velocity;
        if (c == 'X') return voice.accent;
        if (c == 'o') return voice.ghost;
        if (c >= '1' && c <= '9') return (c - '1') * 14 + 15;
        return std::nullopt;
    }

    // --- Lanes and events ----------------------------------------------------

    // BAR.BEAT or BAR.BEAT+Nt, as a tick.
    std::optional<std::int64_t> position(const Token& token) {
        const std::string_view s = token.text;
        const auto dot = s.find('.');
        const auto plus = s.find('+');
        const auto bar = dot == s.npos ? std::nullopt : integer(s.substr(0, dot));
        const auto beat = dot == s.npos
                              ? std::nullopt
                              : integer(s.substr(dot + 1, plus == s.npos ? plus : plus - dot - 1));
        std::optional<std::int64_t> offset = 0;
        if (plus != s.npos) {
            const auto tail = s.substr(plus + 1);
            offset = tail.size() > 1 && tail.back() == 't'
                         ? integer(tail.substr(0, tail.size() - 1))
                         : std::nullopt;
        }
        if (!bar || *bar < 1 || *bar > kLastBar || !beat || !offset || *offset < 0) {
            issues_.add("position", "Invalid bar.beat position.", token,
                        "Use a position such as 2.3+120t.");
            return std::nullopt;
        }
        const auto m = in_.bars.meter(static_cast<int>(*bar));
        if (!validMeter(m) || *beat < 1 || *beat > m.numerator) {
            issues_.add("position", "Beat exceeds this bar's meter.", token,
                        "Choose a beat within the meter.");
            return std::nullopt;
        }
        const auto beatNumerator = (*beat - 1) * std::int64_t(in_.bars.ppq) * 4;
        if (beatNumerator % m.denominator != 0) {
            issues_.add("tick_fraction", "Position falls on a fractional tick.", token,
                        "Use a beat with a whole-tick onset, or use beat 1 with a tick offset.");
            return std::nullopt;
        }
        const auto beatOffset = beatNumerator / m.denominator;
        if (*offset >= barTicks(m, in_.bars.ppq) - beatOffset) {
            issues_.add("position", "Tick offset exceeds this bar.", token,
                        "Use an offset that stays within the bar.");
            return std::nullopt;
        }
        const auto within = beatOffset + *offset;
        in_.lastBar = std::max(in_.lastBar, static_cast<int>(*bar));
        const auto start = in_.bars.start(static_cast<int>(*bar), issues_);
        if (within > kEnd - start) {
            issues_.add("position", "Position overflows tick time.", token,
                        "Use a shorter pickup.");
            return std::nullopt;
        }
        return start + within;
    }

    std::optional<int> laneValue(const Lane& lane, const Token& token) {
        const bool bend = lane.kind == midi::ControlKind::PitchBend;
        const int minimum = bend ? -8192 : 0, maximum = bend ? 8191 : 127;
        const std::string_view text = token.text;
        if (bend && text.ends_with("st")) {
            if (const auto n = number(text.substr(0, text.size() - 2)))
                return static_cast<int>(
                    std::clamp(std::round(*n / lane.range * 8192.0), -8192.0, 8191.0));
        } else if (const auto n = integer(text); n && *n >= minimum && *n <= maximum) {
            return static_cast<int>(*n);
        }
        issues_.add("lane_value", "Lane value is out of range.", token,
                    "Use " + std::to_string(minimum) + ".." + std::to_string(maximum) + ".");
        return std::nullopt;
    }

    void compileLane(const Lane& lane) {
        const auto emit = [&](std::int64_t when, int value) {
            out_.sequence.controls.push_back({when, lane.kind,
                                              static_cast<std::uint8_t>(lane.channel),
                                              static_cast<std::uint8_t>(lane.number), value});
        };
        std::optional<std::pair<std::int64_t, int>> previous;
        for (const auto& t : lane.points) {
            if (t.size() < 2 || t.size() > 3) {
                issues_.add("syntax", "Lane point needs position and value.", t[0],
                            "Use 1.1 64 or 2.1 100 lin.");
                continue;
            }
            const auto tick = position(t[0]);
            if (!tick) continue;
            if (previous && *tick < previous->first)
                issues_.add("lane_order", "Lane position decreased.", t[0],
                            "Write points in non-decreasing time order.");
            const auto value = laneValue(lane, t[1]);
            if (!value) continue;
            const std::string shape = t.size() == 3 ? t[2].text : "step";
            if (shape != "step" && shape != "lin" && shape != "slow" && shape != "fast")
                issues_.add("syntax", "Unknown lane shape.", t.back(),
                            "Use step, lin, slow, or fast.");
            if (previous)
                interpolateLane(previous->first, previous->second, *tick, *value, in_.bars.ppq,
                                shape, emit);
            emit(*tick, *value);
            previous = {*tick, *value};
        }
    }

    void compileEvents(const Events& events) {
        for (const auto& t : events.points) {
            if (t.size() < 3) {
                issues_.add("syntax", "Event needs position and value.", t[0],
                            "Use 1.1 program 5.");
                continue;
            }
            const auto tick = position(t[0]);
            if (!tick) continue;
            if (t[1].text == "program") {
                const auto n = integer(t[2].text);
                if (t.size() != 3 || !n || *n < 0 || *n > 127)
                    issues_.add("lane_value", "Program must be 0..127.", t[2],
                                "Use program 0 through 127.");
                else
                    out_.sequence.controls.push_back({*tick, midi::ControlKind::ProgramChange,
                                                      static_cast<std::uint8_t>(events.channel), 0,
                                                      static_cast<int>(*n)});
            } else if (t[1].text == "sysex") {
                sysex(*tick, t);
            } else {
                issues_.add("unknown_keyword", "Unknown event kind.", t[1],
                            "Use program or sysex.");
            }
        }
    }

    void sysex(std::int64_t tick, const Tokens& t) {
        midi::Sysex message;
        message.tick = tick;
        bool valid = true;
        for (std::size_t i = 2; i < t.size(); ++i) {
            unsigned int byte = 0;
            const auto* first = t[i].text.data();
            const auto* last = first + t[i].text.size();
            const auto [end, error] = std::from_chars(first, last, byte, 16);
            if (error != std::errc{} || end != last || byte > 255) {
                issues_.add("syntax", "Invalid sysex byte.", t[i],
                            "Use two-digit hexadecimal bytes.");
                valid = false;
            } else {
                message.bytes.push_back(static_cast<std::uint8_t>(byte));
            }
        }
        if (!valid) return;
        if (message.bytes.size() < 2 || message.bytes.front() != 0xf0 ||
            message.bytes.back() != 0xf7) {
            issues_.add("syntax", "Sysex must include F0 and F7.", t[2],
                        "Start with F0 and end with F7.");
            return;
        }
        out_.sequence.sysex.push_back(std::move(message));
    }
};

Result<Compiled> compileText(std::string_view text, const CompileContext& context,
                             PhraseBudget* budget) {
    Issues issues(budget);
    if (const int ppq = context.ppq.value_or(960); ppq < 1 || ppq > 32767) {
        issues.add("syntax", "Invalid host PPQ.", Token{"ppq", 1, 1}, "Use PPQ 1..32767.");
        return issues.take();
    }
    auto document = parse(text, context, issues);
    if (issues.any()) return issues.take();
    return Compiler(std::move(document), context, issues).run();
}

}  // namespace

Result<Compiled> compile(std::string_view text, const CompileContext& context) {
    return compileText(text, context, nullptr);
}

Result<Compiled> compilePhrase(std::string_view text, const CompileContext& context,
                               PhraseBudget& budget) {
    return compileText(text, context, &budget);
}

}  // namespace supple::notation
