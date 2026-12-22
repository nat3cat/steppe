// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "document.h"

#include <algorithm>
#include <limits>
#include <set>

namespace supple::notation::internal {
namespace {

std::vector<Tokens> lex(std::string_view input) {
    std::vector<Tokens> result;
    Tokens statement;
    int line = 1, column = 1;
    std::size_t i = 0;
    const auto advance = [&] {
        if (input[i++] == '\n') {
            ++line;
            column = 1;
        } else {
            ++column;
        }
    };
    const auto finish = [&] {
        if (!statement.empty()) result.push_back(std::move(statement));
        statement = {};
    };
    while (i < input.size()) {
        const char c = input[i];
        if (c == '#') {
            finish();
            while (i < input.size() && input[i] != '\n') advance();
        } else if (c == ';' || c == '\n') {
            finish();
            advance();
        } else if (c == ' ' || c == '\t' || c == '\r') {
            advance();
        } else {
            // A token runs to the next separator outside brackets.
            Token token{"", line, column};
            const auto begin = i;
            int bracket = 0;
            do {
                const char next = input[i];
                if (next == '[' || next == '{') ++bracket;
                if (next == ']' || next == '}') --bracket;
                advance();
            } while (i < input.size() &&
                     (bracket > 0 ||
                      std::string_view(" \t\r\n;").find(input[i]) == std::string_view::npos));
            token.text = input.substr(begin, i - begin);
            statement.push_back(std::move(token));
        }
    }
    finish();
    return result;
}

std::size_t distance(std::string_view a, std::string_view b) {
    std::vector<std::size_t> older(b.size() + 1), previous(b.size() + 1), row(b.size() + 1);
    for (std::size_t j = 0; j <= b.size(); ++j) previous[j] = j;
    for (std::size_t i = 1; i <= a.size(); ++i) {
        row[0] = i;
        for (std::size_t j = 1; j <= b.size(); ++j) {
            row[j] = std::min(
                {previous[j] + 1, row[j - 1] + 1, previous[j - 1] + (a[i - 1] != b[j - 1])});
            if (i > 1 && j > 1 && a[i - 1] == b[j - 2] && a[i - 2] == b[j - 1])
                row[j] = std::min(row[j], older[j - 2] + 1);
        }
        older.swap(previous);
        previous.swap(row);
    }
    return previous[b.size()];
}

// The N in Nt.
std::optional<std::int64_t> tickCount(std::string_view text) {
    if (text.size() < 2 || text.back() != 't') return std::nullopt;
    return integer(text.substr(0, text.size() - 1));
}

bool startsBar(std::string_view head) {
    return !head.empty() && head.front() >= '0' && head.front() <= '9' && head.back() == ':';
}

class Parser {
  public:
    Parser(const CompileContext& context, Issues& issues)
        : context_(context), issues_(issues), out_(context) {
        out_.bars.ppq = context.ppq.value_or(960);
    }

    Document run(std::string_view text) {
        if (!issues_.spend(text.size(), Token{"", 1, 1})) return std::move(out_);
        for (const auto& line : lex(text)) {
            const auto& head = line[0].text;
            if (issues_.phrase() && (head == "tempo" || head == "lane" || head == "events")) {
                issues_.add("notes_only", "A phrase cannot include a " + head + " declaration.",
                            line[0],
                            "Use the project tempo and write only notes, rests and drum grids.");
                break;
            }
            statement(line);
            if (issues_.halted()) break;
        }
        return std::move(out_);
    }

  private:
    enum class Section { Header, Voice, Lane, Events };

    const CompileContext& context_;
    Issues& issues_;
    Document out_;
    Section section_ = Section::Header;
    std::set<std::string> names_;
    int lastMeterBar_ = 0;

    void statement(const Tokens& t) {
        const auto& head = t[0].text;
        if (head == "notation")
            version(t);
        else if (head == "ppq")
            ppq(t);
        else if (head == "pickup")
            pickup(t);
        else if (head == "tempo")
            tempo(t);
        else if (head == "length")
            length(t);
        else if (head == "meter")
            meter(t);
        else if (head == "voice")
            voice(t);
        else if (head == "lane")
            lane(t);
        else if (head == "events")
            events(t);
        else
            content(t);
    }

    void version(const Tokens& t) {
        if (t.size() != 2 || t[1].text != "1")
            issues_.add("syntax", "Unsupported notation version.", t[0], "Write 'notation 1'.");
    }

    void ppq(const Tokens& t) {
        const auto n = t.size() == 2 ? integer(t[1].text) : std::nullopt;
        if (!n || *n < 1 || *n > 32767)
            issues_.add("syntax", "Invalid PPQ.", t[0], "Use ppq 960 or another positive integer.");
        else if (context_.ppq && *context_.ppq != *n)
            issues_.add("syntax", "PPQ conflicts with host PPQ.", t[0], "Use the host's PPQ.");
        else
            out_.bars.ppq = static_cast<int>(*n);
    }

    void pickup(const Tokens& t) {
        if (t.size() != 2) {
            issues_.add("syntax", "Pickup needs a duration.", t[0], "Use pickup q or pickup 240t.");
            return;
        }
        if (const auto ticks = readDuration(t[1], out_.bars.ppq, issues_))
            out_.bars.pickup = *ticks;
    }

    void tempo(const Tokens& t) {
        const auto n = t.size() == 2 ? number(t[1].text) : std::nullopt;
        if (!n || *n <= 0)
            issues_.add("syntax", "Invalid tempo.", t[0], "Use a positive BPM, such as tempo 120.");
        else
            out_.tempo = *n;
    }

    void length(const Tokens& t) {
        out_.lengthToken = t[0];
        if (t.size() != 2) {
            issues_.add("syntax", "Invalid length header.", t[0], "Use length 8 or length 8+480t.");
            return;
        }
        const std::string_view text = t[1].text;
        const auto plus = text.find('+');
        const auto bars = integer(text.substr(0, plus));
        std::optional<std::int64_t> extra = 0;
        if (plus != std::string_view::npos) extra = tickCount(text.substr(plus + 1));
        if (!bars || *bars < 0 || *bars > kLastBar || !extra || *extra < 0) {
            issues_.add("syntax", "Invalid item length.", t[1], "Use length B or length B+Nt.");
            return;
        }
        out_.length = {static_cast<int>(*bars), *extra};
    }

    void meter(const Tokens& t) {
        const std::string_view text = t.size() >= 2 ? std::string_view(t[1].text) : "";
        const auto slash = text.find('/');
        const auto split = slash != std::string_view::npos;
        const auto n = split ? integer(text.substr(0, slash)) : std::nullopt;
        const auto d = split ? integer(text.substr(slash + 1)) : std::nullopt;
        if (!n || !d || *n < 1 || *d < 1 || *n > 64 || *d > 64 ||
            !validMeter({static_cast<int>(*n), static_cast<int>(*d)})) {
            issues_.add("syntax", "Invalid meter.", t[0],
                        "Use meter N/D with a power-of-two denominator.");
            return;
        }
        const midi::Meter value{static_cast<int>(*n), static_cast<int>(*d)};
        int bar = 1;
        if (t.size() == 4 && t[2].text == "at") {
            const auto at = integer(t[3].text);
            if (!at || *at < 1 || *at > kLastBar) {
                issues_.add("syntax", "Invalid meter bar.", t[3], "Use meter 3/4 at 5.");
                return;
            }
            bar = static_cast<int>(*at);
        } else if (t.size() != 2) {
            issues_.add("syntax", "Invalid meter change.", t[0], "Use meter 3/4 at 5.");
            return;
        }
        if (bar <= lastMeterBar_)
            issues_.add("meter_order", "Meter changes are out of order.", t[0],
                        "Write meter changes in increasing bar order.");
        lastMeterBar_ = bar;
        out_.bars.change(bar, value);
        if (context_.meterAt && value != context_.meterAt(bar))
            issues_.add("meter_mismatch", "Meter differs from host meter.", t[0],
                        "Use the host meter at the specified bar.");
        if (!wholeTickBars(value, out_.bars.ppq))
            issues_.add("tick_fraction", "Meter produces a fractional tick bar.", t[1],
                        "Use a PPQ divisible by this meter denominator.");
    }

    void voice(const Tokens& t) {
        if (t.size() < 2) {
            issues_.add("syntax", "Voice needs a name.", t[0], "Use voice bass ch 1.");
            return;
        }
        const auto& name = t[1].text;
        const bool valid = !name.empty() && name[0] >= 'a' && name[0] <= 'z' &&
                           std::all_of(name.begin(), name.end(), [](char c) {
                               return (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_';
                           });
        if (!valid)
            issues_.add("syntax", "Invalid voice name.", t[1],
                        "Use lowercase letters, digits, and underscores.");
        if (names_.contains(name))
            issues_.add("duplicate_voice", "Voice name is repeated.", t[1],
                        "Give each voice a distinct name.");
        auto& voice = startVoice(name);
        for (std::size_t i = 2; i < t.size(); i += 2) {
            if (i + 1 >= t.size()) {
                issues_.add("syntax", "Voice option needs a value.", t[i],
                            "Add a value after the option.");
                break;
            }
            voiceOption(voice, t[i], t[i + 1]);
        }
        if (voice.grid && voice.hitLength == 0) voice.hitLength = voice.step;
    }

    Voice& startVoice(const std::string& name) {
        names_.insert(name);
        section_ = Section::Voice;
        auto& voice = out_.voices.emplace_back();
        voice.name = name;
        return voice;
    }

    void voiceOption(Voice& voice, const Token& key, const Token& value) {
        if (key.text == "ch") {
            if (const auto ch = readChannel(value, issues_)) voice.channel = *ch;
        } else if (key.text == "vel") {
            if (const auto v = readVelocity(value, issues_)) voice.velocity = *v;
        } else if (key.text == "accent") {
            if (const auto v = readVelocity(value, issues_)) voice.accent = *v;
        } else if (key.text == "ghost") {
            if (const auto v = readVelocity(value, issues_)) voice.ghost = *v;
        } else if (key.text == "octave") {
            const auto n = integer(value.text);
            if (!n || *n < -1 || *n > 8)
                issues_.add("syntax", "Chord octave is invalid.", value,
                            "Use octave -1 through 8.");
            else
                voice.octave = static_cast<int>(*n);
        } else if (key.text == "grid") {
            if (const auto ticks = readDuration(value, out_.bars.ppq, issues_)) {
                voice.grid = true;
                voice.step = *ticks;
            }
        } else if (key.text == "len") {
            if (const auto ticks = readDuration(value, out_.bars.ppq, issues_))
                voice.hitLength = *ticks;
        } else {
            issues_.add(
                "unknown_keyword", "Unknown voice option '" + key.text + "'.", key,
                "Did you mean '" +
                    closest(key.text, {"ch", "vel", "grid", "len", "accent", "ghost", "octave"}) +
                    "'?");
        }
    }

    void lane(const Tokens& t) {
        auto& lane = out_.lanes.emplace_back();
        section_ = Section::Lane;
        if (t.size() < 2) {
            issues_.add("syntax", "Lane needs a kind.", t[0],
                        "Use lane cc 74, lane bend, lane pressure, or lane poly C4.");
            return;
        }
        std::size_t i = 2;
        if (t[1].text == "cc" || t[1].text == "poly") {
            if (i >= t.size()) {
                issues_.add("syntax", "Lane needs a number or pitch.", t[1],
                            "Add a CC number or poly pitch.");
                return;
            }
            laneNumber(lane, t[1].text == "poly", t[i++]);
        } else if (t[1].text == "bend") {
            lane.kind = midi::ControlKind::PitchBend;
        } else if (t[1].text == "pressure") {
            lane.kind = midi::ControlKind::ChannelPressure;
        } else {
            issues_.add("unknown_keyword", "Unknown lane kind.", t[1],
                        "Use cc, bend, pressure, or poly.");
        }
        for (; i + 1 < t.size(); i += 2) {
            if (t[i].text == "ch") {
                if (const auto ch = readChannel(t[i + 1], issues_)) lane.channel = *ch;
            } else if (t[i].text == "range") {
                const auto n = number(t[i + 1].text);
                if (!n || *n <= 0)
                    issues_.add("syntax", "Invalid bend range.", t[i + 1],
                                "Use a positive semitone range.");
                else
                    lane.range = *n;
            } else {
                issues_.add("unknown_keyword", "Unknown lane option.", t[i], "Use ch or range.");
            }
        }
        if (i < t.size())
            issues_.add("syntax", "Lane option needs a value.", t[i], "Add its value.");
    }

    void laneNumber(Lane& lane, bool poly, const Token& token) {
        if (poly) {
            lane.kind = midi::ControlKind::PolyPressure;
            if (const auto p = readPitch(token, issues_)) lane.number = *p;
            return;
        }
        const auto n = integer(token.text);
        if (n && *n >= 0 && *n <= 127)
            lane.number = static_cast<int>(*n);
        else if (const auto it = ccNames().find(token.text); it != ccNames().end())
            lane.number = it->second;
        else
            issues_.add("syntax", "Unknown CC name or number.", token,
                        "Use CC 0..127 or a named CC such as cutoff.");
    }

    void events(const Tokens& t) {
        auto& events = out_.events.emplace_back();
        section_ = Section::Events;
        if (t.size() == 3 && t[1].text == "ch") {
            if (const auto ch = readChannel(t[2], issues_)) events.channel = *ch;
        } else if (t.size() != 1) {
            issues_.add("syntax", "Invalid events header.", t[0], "Use events or events ch N.");
        }
    }

    // A line without a keyword belongs to the section it stands in.
    void content(const Tokens& t) {
        const auto& head = t[0].text;
        // Bars before any voice line are one voice.
        if (section_ == Section::Header && startsBar(head)) startVoice("main");
        if (section_ == Section::Voice)
            bars(out_.voices.back(), t);
        else if (startsBar(head))
            issues_.add("syntax", "Numbered bar needs a voice section.", t[0],
                        "Add a voice NAME line before this bar.");
        else if (section_ == Section::Lane)
            out_.lanes.back().points.push_back(t);
        else if (section_ == Section::Events)
            out_.events.back().points.push_back(t);
        else
            issues_.add("unknown_keyword", "Unknown statement '" + head + "'.", t[0],
                        "Did you mean '" +
                            closest(head, {"notation", "meter", "ppq", "tempo", "length", "voice",
                                           "lane", "events"}) +
                            "'?");
    }

    void bars(Voice& voice, const Tokens& t) {
        if (t.size() >= 3 && t[1].text == "=") {
            copyBars(voice, t);
            return;
        }
        const auto range =
            t[0].text.ends_with(':')
                ? barRange(std::string_view(t[0].text).substr(0, t[0].text.size() - 1))
                : std::nullopt;
        if (!range) {
            issues_.add(t[0].text == "0:" && out_.bars.pickup == 0 ? "no_pickup" : "syntax",
                        "Expected a numbered bar.", t[0],
                        "Use pickup DUR before bar 0, or N: followed by events.");
            return;
        }
        const bool written = voice.grid ? gridRow(voice, t, *range) : melodicBars(voice, t, *range);
        if (written) reached(voice.lastBar, t[0]);
    }

    void reached(int bar, const Token& at) {
        if (bar <= out_.lastBar) return;
        out_.lastBar = bar;
        out_.lastBarToken = at;
    }

    std::optional<std::pair<int, int>> barRange(std::string_view text) const {
        const auto dash = text.find('-');
        const auto a = integer(text.substr(0, dash));
        const auto b = dash == std::string_view::npos ? a : integer(text.substr(dash + 1));
        if (!a || !b || *a < 0 || (*a == 0 && out_.bars.pickup == 0) || *b < *a || *b > kLastBar)
            return std::nullopt;
        return std::pair<int, int>{static_cast<int>(*a), static_cast<int>(*b)};
    }

    // The text alone cannot bound a copied range: charge the expanded rows
    // before making them.
    void copyBars(Voice& voice, const Tokens& t) {
        const auto dest = barRange(t[0].text), source = barRange(t[2].text);
        if (!dest || !source || t.size() != 3) {
            issues_.add("syntax", "Invalid copy range.", t[0], "Use 5-8 = 1-4.");
            return;
        }
        if (dest->first <= voice.lastBar)
            issues_.add("bar_order", "Copied bars are out of order.", t[0],
                        "Use increasing bar numbers.");
        if (!issues_.spend(16 * static_cast<std::size_t>(dest->second - dest->first + 1), t[0]))
            return;
        for (int b = dest->first; b <= dest->second; ++b) {
            const int from =
                source->first + (b - dest->first) % (source->second - source->first + 1);
            const auto it = voice.bars.find(from);
            if (it == voice.bars.end()) {
                issues_.add("copy_source", "Copy source bar was not written.", t[2],
                            "Write the source bar before copying it.");
                continue;
            }
            std::size_t work = 0;
            for (const auto& row : it->second.rows) {
                work += 8;
                for (const auto& token : row) work += 4 + token.text.size();
            }
            if (!issues_.spend(work, t[0])) return;
            voice.bars[b] = it->second;
        }
        voice.lastBar = dest->second;
        reached(voice.lastBar, t[0]);
    }

    bool gridRow(Voice& voice, const Tokens& t, std::pair<int, int> range) {
        if (range.first < voice.lastBar)
            issues_.add("bar_order", "Grid bars are out of order.", t[0],
                        "Use increasing bar numbers.");
        if (t.size() < 3) {
            issues_.add("syntax", "Grid row needs an instrument and pattern.", t[0],
                        "Add a step pattern.");
            return false;
        }
        std::string pattern;
        for (std::size_t i = 2; i < t.size(); ++i) pattern += t[i].text;
        std::size_t offset = 0;
        for (int b = range.first; b <= range.second; ++b) {
            if (!issues_.spend(16 + t[1].text.size(), t[0])) return false;
            const auto steps = static_cast<std::size_t>(out_.bars.ticks(b) / voice.step);
            auto& bar = voice.bars[b];
            bar.line = t[0].line;
            bar.rows.push_back({t[1], Token{pattern.substr(std::min(offset, pattern.size()), steps),
                                            t[0].line, t[2].column}});
            offset += steps;
        }
        if (offset != pattern.size())
            issues_.add("grid_steps", "Grid row has " + std::to_string(pattern.size()) + " steps.",
                        t.back(), "Use exactly " + std::to_string(offset) + " steps.");
        voice.lastBar = std::max(voice.lastBar, range.second);
        return true;
    }

    bool melodicBars(Voice& voice, const Tokens& t, std::pair<int, int> range) {
        int bar = range.first;
        if (range.first != range.second)
            issues_.add("syntax", "A melodic bar line names one bar.", t[0],
                        "Use N: or a copy line.");
        if (bar <= voice.lastBar && (bar != 0 || voice.bars.contains(0)))
            issues_.add(voice.bars.contains(bar) ? "bar_overlap" : "bar_order",
                        "Bar appears twice or out of order.", t[0],
                        "Write each bar once in increasing order.");
        Tokens row;
        for (std::size_t i = 1; i <= t.size(); ++i) {
            if (bar > kLastBar) {
                issues_.add("syntax", "Inline bar exceeds the supported bar range.", t[i - 1],
                            "Use bar numbers up to 100000.");
                break;
            }
            if (i == t.size() || t[i].text == "|") {
                voice.bars[bar].rows.push_back(row);
                voice.bars[bar].line = t[0].line;
                row.clear();
                ++bar;
            } else if (i == 1 || t[i - 1].text != "|" || !namesNextBar(t[i], bar)) {
                row.push_back(t[i]);
            }
        }
        voice.lastBar = bar - 1;
        return true;
    }

    // A number right after `|` is tolerated when it names the bar the pipe
    // starts, so `1: ... | 2: ...` reads naturally.
    bool namesNextBar(const Token& token, int bar) {
        if (!token.text.ends_with(':')) return false;
        const auto written = integer(std::string_view(token.text).substr(0, token.text.size() - 1));
        if (!written) return false;
        if (*written != bar)
            issues_.add("bar_after_pipe",
                        "Bar " + std::to_string(*written) + " follows a pipe where bar " +
                            std::to_string(bar) + " comes next.",
                        token,
                        "Drop the number after `|` (bar " + std::to_string(bar) +
                            " continues there), or start a new line `" + std::to_string(*written) +
                            ": ...`.");
        return true;
    }
};

}  // namespace

std::string closest(std::string_view input, const std::vector<std::string>& choices) {
    std::string answer;
    std::size_t best = 100000;
    for (const auto& choice : choices) {
        const auto difference = input.size() > choice.size() ? input.size() - choice.size()
                                                             : choice.size() - input.size();
        if (difference >= best) continue;
        const auto cost = distance(input, choice);
        if (cost < best) {
            best = cost;
            answer = choice;
        }
    }
    return answer;
}

void Issues::add(std::string code, std::string message, const Token& at, std::string hint) {
    constexpr std::size_t kMost = 50;
    if (errors_.size() >= kMost) return;
    Error error{"notation." + code, std::move(message),
                std::to_string(at.line) + ":" + std::to_string(at.column), std::move(hint)};
    error.loc = SourceLoc{at.line, at.column};
    errors_.push_back(std::move(error));
}

void Issues::halt(const char* code, const char* message, const Token& at, const char* hint) {
    halt_ = Error(code, message, std::to_string(at.line) + ":" + std::to_string(at.column), hint);
    halt_->loc = SourceLoc{at.line, at.column};
}

bool Issues::spend(std::size_t work, const Token& at) {
    if (!budget_) return true;
    if (budget_->cancelled && budget_->cancelled()) {
        halt("job.cancelled", "Phrase compilation cancelled.", at, "Try again when ready.");
        return false;
    }
    if (work > budget_->work) {
        halt("notation.limit", "Phrase expansion limit reached.", at,
             "Use fewer bars or shorter repetitions.");
        return false;
    }
    budget_->work -= work;
    return true;
}

bool Issues::spendNote(const Token& at) {
    if (!budget_) return true;
    if (!budget_->notes) {
        halt("notation.limit", "Phrase note limit reached.", at,
             "Use fewer notes or split the score across items.");
        return false;
    }
    --budget_->notes;
    return true;
}

Error Issues::take() {
    if (halt_) return std::move(*halt_);
    if (errors_.size() == 1) return std::move(errors_.front());
    Error all{"notation.invalid",
              "The notation has multiple errors.",
              {},
              "Fix each listed error and compile again."};
    all.details = std::move(errors_);
    return all;
}

midi::Meter Bars::meter(int bar) const {
    if (host_) return host_(bar);
    const auto next = changes_.upper_bound(bar);
    return next == changes_.begin() ? midi::Meter{} : std::prev(next)->second;
}

std::int64_t Bars::start(int bar, Issues& issues) {
    if (bar <= 0) return 0;
    if (starts_.empty()) starts_.push_back(pickup);
    const auto count = static_cast<std::size_t>(std::min(bar, kLastBar + 1));
    while (starts_.size() < count) {
        const auto span = ticks(static_cast<int>(starts_.size()));
        if (span > std::numeric_limits<std::int64_t>::max() - starts_.back()) {
            issues.add("bad_duration", "Bar position overflows tick time.", Token{"pickup", 1, 1},
                       "Use a shorter pickup.");
            return 0;
        }
        starts_.push_back(starts_.back() + span);
    }
    return starts_[count - 1];
}

std::optional<int> readChannel(const Token& token, Issues& issues) {
    const auto value = integer(token.text);
    if (!value || *value < 1 || *value > 16) {
        issues.add("channel_range", "Channel must be 1..16.", token, "Use ch 1 through ch 16.");
        return std::nullopt;
    }
    return static_cast<int>(*value - 1);
}

std::optional<int> readVelocity(const Token& token, Issues& issues) {
    const auto value = integer(token.text);
    if (!value || *value < 1 || *value > 127) {
        issues.add("velocity_range", "Velocity must be 1..127.", token,
                   "Use a value from 1 to 127.");
        return std::nullopt;
    }
    return static_cast<int>(*value);
}

std::optional<int> readPitch(const Token& token, Issues& issues) {
    const auto value = pitch(token.text);
    if (value) return value;
    // A well-formed pitch beyond MIDI is a range error, not a spelling one.
    const std::string_view text = token.text;
    bool range = false;
    if (text.starts_with('n')) {
        const auto n = integer(text.substr(1));
        range = n && (*n < 0 || *n > 127);
    } else if (!text.empty() &&
               std::string_view("ABCDEFGabcdefg").find(text[0]) != std::string_view::npos) {
        const auto octave = text.find_first_not_of("#b", 1);
        range = octave != std::string_view::npos && integer(text.substr(octave)).has_value();
    }
    issues.add(range ? "pitch_range" : "bad_pitch", "Invalid pitch '" + token.text + "'.", token,
               "Use C4, F#3, Bb2, or n60 (MIDI 0..127).");
    return std::nullopt;
}

std::optional<std::int64_t> readDuration(const Token& token, int ppq, Issues& issues,
                                         bool allowZero) {
    bool fraction = false;
    const auto ticks = duration(token.text, ppq, fraction);
    if (!ticks || (!allowZero && *ticks == 0)) {
        issues.add(fraction ? "tick_fraction" : "bad_duration",
                   "Invalid duration '" + token.text + "'.", token,
                   "Use w, h, q, e, s, t, x, dots, tuplets, sums, or positive Nt ticks.");
        return std::nullopt;
    }
    return ticks;
}

Document parse(std::string_view text, const CompileContext& context, Issues& issues) {
    return Parser(context, issues).run(text);
}

}  // namespace supple::notation::internal
