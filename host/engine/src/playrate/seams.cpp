// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "playrate/seams.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <deque>
#include <vector>

#include "supple/json/json.h"

namespace supple::engine::detail {
namespace {

// A piece lasts whole frames of the output, which its audio may not, and a clip's last pass of its
// loop makes up for the ones before it. This many frames before the end come gradually closer or
// further, by less than anyone hears. A rest of more frames than kMostRest is not made up for.
constexpr std::int64_t kSettle = 512;
constexpr double kMostRest = 4;

// How far a frame of the output is from the last one that it hears.
std::int64_t reachOf(double step) {
    return static_cast<std::int64_t>(std::ceil(dsp::WindowedResampler::tapsFor(step) / 2. / step)) +
           1;
}

// How much of a piece may sound otherwise at one of its ends.
std::int64_t mostOf(double step) { return reachOf(step) + kSettle; }
// A shorter one is made as a whole, and if it is a pass of a loop makes up for its rest all over.
bool isShort(const Piece& piece, double step) { return piece.count < 2 * mostOf(step); }

// How far its frames have come closer by its end.
double driftedBy(const Piece& piece) {
    return piece.lead + piece.drift * static_cast<double>(piece.count);
}
bool goesOn(const Piece& a, const Piece& b) {
    return a.other == b.other && a.from + a.count == b.from && a.drift == b.drift &&
           std::abs(driftedBy(a) - b.lead) < 1e-9;
}
Piece joined(const Piece& a, const Piece& b) {
    return {a.from, a.count + b.count, a.start, b.end, a.lead, a.drift, a.in, a.other};
}

// From the end of `a` to the start of `b`, in whole frames of the file.
std::int64_t backFrom(const Piece& a, const Piece& b, double step) {
    // Where the audio of one ends and that of the other begins, if their frames do about there: the
    // ones of a long row of passes are further away the longer it is.
    const auto about = [&](double audio, double frames) {
        return std::abs(audio - frames) <= kMostRest * step ? audio : frames;
    };
    const double end = about(a.end, static_cast<double>(a.from + a.count) * step + driftedBy(a));
    const double start = about(b.start, static_cast<double>(b.from) * step + b.lead);
    // (One half way between two frames, as a period of 44.1 kHz audio often ends, goes the
    // same way whether an item says it or a clip, which differ on the last digits.)
    return static_cast<std::int64_t>(std::floor(end - start + .5 + 1e-4));
}
// How far `a` still is from there with its last frame.
double offAt(const Piece& a, const Piece& b, std::int64_t back, double step) {
    return static_cast<double>(back) + static_cast<double>(b.from - a.from - a.count) * step +
           b.lead - driftedBy(a);
}

// The file as the pieces play it.
class Spliced {
  public:
    struct Part {
        Piece piece;
        // Of the file: where the piece begins, and how far from there on the next one goes back.
        std::int64_t first = 0, back = 0;
        double off = 0;  // how far its end is from there
    };
    Spliced(const FrameInput& file, std::span<const FrameInput> others, const Meeting& meeting,
            double step)
        : file_(file), others_(others), scales_(meeting.others), step_(step) {
        for (const Piece& piece : meeting.pieces) parts.push_back({piece, 0, 0, 0});
        meet();
    }

    std::vector<Part> parts;

    // `count` frames of the file from `first` on, as heard in part `at`: into scratch().
    Status read(std::size_t at, std::int64_t first, int count) {
        scratch_.resize(file_.channels);
        for (auto& channel : scratch_) channel.resize(static_cast<std::size_t>(count));
        for (int done = 0; done < count;) {
            std::size_t part = at;
            std::int64_t s = first + done;
            while (part > 0 && s < parts[part].first) s += parts[--part].back;
            const auto end = [&](std::size_t p) {
                return p + 1 < parts.size() ? parts[p + 1].first + parts[p].back : INT64_MAX / 2;
            };
            while (s >= end(part)) s -= parts[part++].back;
            const auto run = static_cast<int>(std::min<std::int64_t>(count - done, end(part) - s));
            const std::size_t other = parts[part].piece.other;
            SUPPLE_TRY(other ? copyOther(other - 1, s, run, done) : copy(s, run, done));
            done += run;
        }
        return okStatus();
    }
    const std::vector<std::vector<float>>& scratch() const { return scratch_; }

  private:
    void meet() {
        for (std::size_t i = 0; i < parts.size(); ++i) {
            Part& part = parts[i];
            part.first = static_cast<std::int64_t>(
                std::ceil(static_cast<double>(part.piece.from) * step_ + part.piece.lead - 1e-6));
            if (i + 1 == parts.size()) break;
            const Piece &a = part.piece, &b = parts[i + 1].piece;
            if (goesOn(a, b)) continue;
            part.back = backFrom(a, b, step_);
            part.off = offAt(a, b, part.back, step_);
        }
    }

    static constexpr std::int64_t kBlock = 8192;
    struct Block {
        std::size_t file = 0;  // 0, or one more than the place of another
        std::int64_t first = INT64_MIN;
        std::vector<std::vector<float>> channels;
    };
    // The one that frame `s` of a file is in, silent outside the file.
    Result<const Block*> blockOf(std::size_t of, std::int64_t s) {
        const FrameInput& file = of ? others_[of - 1] : file_;
        const std::int64_t first = (s >= 0 ? s / kBlock : -((-s - 1) / kBlock) - 1) * kBlock;
        const auto found = std::find_if(blocks_.begin(), blocks_.end(), [&](const Block& b) {
            return b.file == of && b.first == first;
        });
        if (found != blocks_.end()) return &*found;
        Block block{of, first,
                    std::vector<std::vector<float>>(file.channels,
                                                    std::vector<float>(std::size_t{kBlock}))};
        std::vector<float*> pointers;
        for (auto& channel : block.channels) pointers.push_back(channel.data());
        const std::int64_t some = std::min(kBlock, file.frames - first);
        if (first >= 0 && some > 0)
            SUPPLE_TRY(file.read(first, static_cast<std::size_t>(some), pointers.data()));
        return &blocks_.emplace_back(std::move(block));
    }
    Status copy(std::int64_t s, int count, int to) {
        for (int done = 0; done < count;) {
            const auto block = blockOf(0, s + done);
            if (!block) return block.error();
            const auto at = static_cast<int>(s + done - (*block)->first);
            const int run = std::min(count - done, static_cast<int>(kBlock) - at);
            for (std::size_t c = 0; c < scratch_.size(); ++c)
                std::copy_n((*block)->channels[c].begin() + at, run,
                            scratch_[c].begin() + to + done);
            done += run;
        }
        return okStatus();
    }
    // What another one has at those frames of the file: between two of its own on a curve through
    // these and the next ones. Its first and its last frame go on for as much of one as is asked.
    Status copyOther(std::size_t other, std::int64_t s, int count, int to) {
        const std::int64_t frames = others_[other].frames;
        const double scale = scales_[other].scale;
        for (int i = 0; i < count; ++i) {
            const double x = static_cast<double>(s + i) * scale;
            const double base = std::floor(x), t = x - base;
            if (!(x > -1 && x < static_cast<double>(frames))) {
                for (auto& channel : scratch_) channel[static_cast<std::size_t>(to + i)] = 0;
                continue;
            }
            for (std::size_t c = 0; c < scratch_.size(); ++c) {
                std::array<double, 4> y{};
                for (std::int64_t k = t == 0 ? 1 : 0; k < (t == 0 ? 2 : 4); ++k) {
                    const std::int64_t frame = std::clamp<std::int64_t>(
                        static_cast<std::int64_t>(base) + k - 1, 0, frames - 1);
                    const auto block = blockOf(other + 1, frame);
                    if (!block) return block.error();
                    y[static_cast<std::size_t>(k)] = heardIn(
                        (*block)->channels, c, static_cast<std::size_t>(frame - (*block)->first));
                }
                const double bend = y[3] - y[0] + 3 * (y[1] - y[2]);
                const double dip = 2 * y[0] - 5 * y[1] + 4 * y[2] - y[3];
                scratch_[c][static_cast<std::size_t>(to + i)] =
                    static_cast<float>(y[1] + t / 2 * (y[2] - y[0] + t * (dip + t * bend)));
            }
        }
        return okStatus();
    }
    // Mono is heard on both channels, and both are in mono.
    double heardIn(const std::vector<std::vector<float>>& from, std::size_t channel,
                   std::size_t frame) const {
        if (from.size() == 1) return static_cast<double>(from[0][frame]);
        if (scratch_.size() == 1) {
            double sum = 0;
            for (const auto& each : from) sum += static_cast<double>(each[frame]);
            return sum / static_cast<double>(from.size());
        }
        return channel < from.size() ? static_cast<double>(from[channel][frame]) : 0;
    }

    const FrameInput& file_;
    std::span<const FrameInput> others_;
    const std::vector<Meeting::Other>& scales_;
    double step_;
    std::deque<Block> blocks_;
    std::vector<std::vector<float>> scratch_;
};

// Between the middle ones of four frames, on a cubic curve through them.
float halfWay(float a, float b, float c, float d) {
    return static_cast<float>((9 * (double(b) + double(c)) - double(a) - double(d)) / 16);
}

}  // namespace

std::int64_t heardOtherwise(std::int64_t count, double step) {
    return isShort({0, count, 0, 0}, step) ? count : mostOf(step);
}

std::int64_t heardBehind(std::int64_t count, double step) {
    return std::max<std::int64_t>(0, reachOf(step) - count);
}

double driftOf(const Piece& loop, double step) {
    if (loop.count <= 0 || !isShort(loop, step)) return 0;
    return offAt(loop, loop, backFrom(loop, loop, step), step) / static_cast<double>(loop.count);
}

std::string Meeting::name() const {
    std::string out = (fills ? "fill-" : "seam-") + std::to_string(last) + "+" +
                      std::to_string(end) + "-" + std::to_string(next) + "+" +
                      std::to_string(start);
    for (const Piece& piece : pieces)
        out += "|" + std::to_string(piece.from) + "+" + std::to_string(piece.count) + "@" +
               json::formatDouble(piece.start) + "-" + json::formatDouble(piece.end) +
               (piece.drift != 0
                    ? "~" + json::formatDouble(piece.lead) + "+" + json::formatDouble(piece.drift)
                    : "") +
               (piece.in != 0 ? "/" + std::to_string(piece.in) : "") +
               (piece.other != 0 ? "#" + std::to_string(piece.other) : "");
    for (const Other& other : others)
        out += "|" + (other.holds ? "holds " + std::to_string(*other.holds)
                                  : other.source.str() + "*" + json::formatDouble(other.scale));
    return out;
}

Meeting meetingOf(const Pieces& pieces, double step) {
    // As far as the frames of two short pieces hear, whose own ends give way before them. A piece
    // there is known well enough once it isn't short.
    const std::int64_t most = 2 * mostOf(step) + reachOf(step) + kSettle;
    // (Those before it the nearest first.)
    const auto gather = [&](std::int64_t first, std::int64_t by) {
        std::vector<Piece> out;
        std::int64_t heard = 0;
        for (std::int64_t n = first;; n += by) {
            const auto piece = pieces(n);
            if (!piece || piece->count <= 0) break;
            const bool same =
                !out.empty() && (by > 0 ? goesOn(out.back(), *piece) : goesOn(*piece, out.back()));
            if (heard >= most && !(same && isShort(out.back(), step))) break;
            if (!same)
                out.push_back(*piece);
            else if (by > 0)
                out.back() = joined(out.back(), *piece);
            else
                out.back() = joined(*piece, out.back());
            heard += piece->count;
        }
        return out;
    };
    const std::vector<Piece> before = gather(-1, -1), after = gather(0, 1);
    Meeting out;
    if (before.empty() || after.empty()) return out;
    out.pieces.assign(before.rbegin(), before.rend());
    out.last = out.next = out.pieces.size() - 1;
    out.end = before.front().count;
    if (goesOn(before.front(), after.front())) {
        out.start = out.end;
        out.pieces.back() = joined(before.front(), after.front());
        out.pieces.insert(out.pieces.end(), after.begin() + 1, after.end());
    } else {
        ++out.next;
        out.pieces.insert(out.pieces.end(), after.begin(), after.end());
    }
    return out;
}

Meeting resampledTo(const Meeting& meeting, double step, double to, std::int64_t frames) {
    Meeting out;
    if (!meeting || to == 1) return out;
    out = meeting;
    out.fills = false;
    // Each begins and ends on the frame next to where its audio does.
    const auto frameAt = [&](const Piece& piece, std::int64_t in, double audio) {
        const double lies = static_cast<double>(piece.from + in) * step + piece.lead +
                            piece.drift * static_cast<double>(in);
        const auto frame = static_cast<std::int64_t>(
            std::llround((std::abs(audio - lies) <= kMostRest * step ? audio : lies) / to));
        return piece.other ? frame : std::clamp<std::int64_t>(frame, 0, frames);
    };
    for (std::size_t i = 0; i < out.pieces.size(); ++i) {
        const Piece& was = meeting.pieces[i];
        Piece& piece = out.pieces[i];
        piece.from = frameAt(was, 0, was.start);
        piece.count = frameAt(was, was.count, was.end) - piece.from;
        if (piece.count <= 0) return {};
        piece.lead = 0;
        piece.drift = 0;
        piece.in = std::llround(static_cast<double>(was.in) * step / to);
        const auto within = [&](std::int64_t at) {
            if (at == 0 || at == was.count) return at == 0 ? 0 : piece.count;
            return std::clamp<std::int64_t>(
                std::llround(static_cast<double>(was.from + at) * step / to) - piece.from, 0,
                piece.count);
        };
        if (i == meeting.last) out.end = within(meeting.end);
        if (i == meeting.next) out.start = within(meeting.start);
    }
    return out;
}

Result<Seam> seamOf(const FrameInput& file, std::span<const FrameInput> others,
                    const dsp::WindowedResampler& resampler, const Meeting& meeting) {
    const double step = resampler.position(1);
    Spliced spliced(file, others, meeting, step);
    if (meeting.fills) {
        Seam seam;
        seam.before = 1;
        seam.audio.sampleRate = file.sampleRate;
        SUPPLE_TRY(spliced.read(meeting.last, file.frames - 2, 4));
        for (const auto& y : spliced.scratch())
            seam.audio.channels.push_back({halfWay(y[0], y[1], y[2], y[3])});
        return seam;
    }

    const auto much = [&](std::size_t part, std::int64_t frames) {
        return std::min(frames, heardOtherwise(meeting.pieces[part].count, step));
    };
    Seam seam;
    const std::int64_t rest = meeting.pieces[meeting.next].count - meeting.start;
    const std::int64_t before = much(meeting.last, meeting.end), after = much(meeting.next, rest);
    // A piece that is only a few frames long doesn't keep what is behind it from hearing further.
    const std::int64_t earlier = meeting.last > 0 ? std::min(heardBehind(meeting.end, step),
                                                             meeting.pieces[meeting.last - 1].count)
                                                  : 0;
    const std::int64_t later =
        meeting.next + 1 < meeting.pieces.size()
            ? std::min(heardBehind(rest, step), meeting.pieces[meeting.next + 1].count)
            : 0;
    seam.before = earlier + before;
    seam.after = after + later;
    seam.audio.sampleRate = file.sampleRate / step;
    seam.audio.channels.assign(
        file.channels, std::vector<float>(static_cast<std::size_t>(seam.before + seam.after)));
    const auto make = [&](std::size_t part, std::int64_t from, std::int64_t count,
                          std::int64_t to) -> Status {
        const Spliced::Part& p = spliced.parts[part];
        if (p.piece.other != 0) return okStatus();
        for (std::int64_t k = from; k < from + count; ++k) {
            double position = resampler.position(p.piece.from + k) + p.piece.lead +
                              p.piece.drift * static_cast<double>(k);
            const std::int64_t settle = std::min(kSettle, p.piece.in + p.piece.count);
            const double x = std::max(
                0., static_cast<double>(k - p.piece.count + settle) / static_cast<double>(settle));
            position += p.off * x * x * (3 - 2 * x);
            // (What rings on around the file's own ends isn't heard elsewhere either.)
            if (position < -1e-6 || position + step / 2 > static_cast<double>(file.frames) + 1e-6)
                continue;
            SUPPLE_TRY(spliced.read(part, resampler.firstTap(position), resampler.taps()));
            for (std::size_t c = 0; c < file.channels; ++c)
                seam.audio.channels[c][static_cast<std::size_t>(to + k - from)] =
                    resampler.at(position, spliced.scratch()[c]);
        }
        return okStatus();
    };
    if (earlier > 0)
        SUPPLE_TRY(
            make(meeting.last - 1, meeting.pieces[meeting.last - 1].count - earlier, earlier, 0));
    SUPPLE_TRY(make(meeting.last, meeting.end - before, before, earlier));
    SUPPLE_TRY(make(meeting.next, meeting.start, after, seam.before));
    if (later > 0) SUPPLE_TRY(make(meeting.next + 1, 0, later, seam.before + after));
    return seam;
}

Result<Seam> fillLast(const FrameInput& heard, const FrameInput& next) {
    std::vector<std::array<float, 4>> around(heard.channels);
    std::vector<std::array<float, 2>> after(next.channels);
    std::vector<float*> last, first;
    for (auto& y : around) last.push_back(y.data());
    for (auto& y : after) first.push_back(y.data());
    SUPPLE_TRY(heard.read(-3, 2, last.data()));
    SUPPLE_TRY(next.read(0, 2, first.data()));
    Seam seam;
    seam.before = 1;
    seam.audio.sampleRate = heard.sampleRate;
    for (std::size_t c = 0; c < around.size(); ++c) {
        const auto& then = after[std::min(c, after.size() - 1)];
        seam.audio.channels.push_back({halfWay(around[c][0], around[c][1], then[0], then[1])});
    }
    return seam;
}

std::optional<Heard> heardAtEdge(const Seam* start, const Seam* end, std::int64_t length,
                                 std::int64_t k) SUPPLE_RT {
    if (start && k >= 0 && k < start->after)
        return Heard{&start->audio, start->before + k, start->after};
    if (end && k < length && k >= length - end->before)
        return Heard{&end->audio, k - (length - end->before), length};
    return std::nullopt;
}

std::optional<Heard> heardInPass(const Seams& seams, std::int64_t length, std::int64_t n,
                                 std::int64_t k, bool first, bool last) SUPPLE_RT {
    if (!seams.pass) return std::nullopt;
    const Seam& pass = *seams.pass;
    if (n < pass.after && (!first || pass.after == length))
        return Heard{&pass.audio, pass.before + n, k + pass.after - n};
    if (n >= length - pass.before && !last)
        return Heard{&pass.audio, n - (length - pass.before), k + length - n};
    return std::nullopt;
}

}  // namespace supple::engine::detail
