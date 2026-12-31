// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include <algorithm>
#include <cassert>
#include <cmath>
#include <map>
#include <tuple>
#include <utility>

#include "launcher/clip_launch.h"
#include "playback/plan.h"
#include "playback/plan_process.h"
#include "playback/plan_takes.h"
#include "playrate/rate_sources.h"
#include "supple/dsp/dsp.h"
#include "supple/model/fade_shape.h"

namespace supple::engine::detail {
namespace {
struct Source {
    const Clip& clip;
    const PlayrateTimeline& timeline;
    // The clip launcher's cut (Clip::gateFrom), song samples; none on a
    // stretch converter, whose history must run on.
    std::int64_t gateFrom = INT64_MIN, gateUntil = INT64_MAX;
    Miss miss = Miss::Silence;
    const RecordedReading* recorded = nullptr;  // read instead of the clip's audio
    // The same for one read as it was recorded, by `frame` of its own audio. The converter reads
    // its frames alone, none between them, and a frame may be half a one off (recordedFrame).
    struct RecordedPlace {
        std::int64_t frame = -1;         // silence
        bool first = true, last = true;  // whether that is in the first pass, and in the last
    };
    RecordedPlace recordedAt(std::int64_t frame) const SUPPLE_RT {
        const double project = (double(frame) - recorded->offset) / recorded->speed +
                               double(clip.start - clip.deviceShift);
        const double song = timeline.wrapped(project);
        if (song < double(gateFrom) || song >= double(gateUntil)) return {};
        const double k = song - double(clip.start - clip.deviceShift);
        if (k <= -1 || k >= double(clip.length) + 1) return {};
        const double pass = recorded->pass, into = recorded->into;
        // (The next one begins on its first frame, whichever way the clock's last digits go.)
        const double before = pass > 0 ? std::floor((into + k + 1e-4) / pass) * pass : 0;
        frame += std::llround((song - project - before) * recorded->speed);
        RecordedPlace out;
        if (pass > 0) {
            out.first = before <= into;
            // (Its last frame is in the last pass, however the length of the item was rounded.)
            out.last = before + pass > into + double(clip.length - 1);
        }
        const std::int64_t begin = recorded->begins && out.first ? recorded->from : 0,
                           last = (recorded->ends && out.last ? recorded->to
                                                              : recorded->audio->frames()) -
                                  1;
        out.frame = frame;
        if (pass > 0) {
            out.frame = std::clamp(frame, std::min(begin, last), last);
            return out;
        }
        // Items meet on a frame of the song, which may lie beside where their audio ends and
        // begins. Up to there the last one is held, or the first one.
        if (recorded->endsWithin && clip.followed) out.frame = std::min(out.frame, last);
        if (clip.follows) out.frame = std::max(out.frame, begin);
        out.frame = std::max<std::int64_t>(out.frame, -1);
        return out;
    }
    // What is played at frame `frame` of the clip, or of the items that lie against it, `k` samples
    // into one of them. Null: silence. Outside their span the converter reads nothing, for what was
    // trimmed off is not on the timeline. A loop wrap keeps its history (ADR-0045): past the seam
    // it reads the loop end's material, silent here when the item had ended there, as before the
    // item on the first pass.
    struct Place {
        const Clip* clip;
        std::int64_t k, song;
    };
    Place placeOf(std::int64_t frame) const SUPPLE_RT {
        const double project = double(frame - clip.offset + clip.start - clip.deviceShift);
        const double song = timeline.wrapped(project);
        if (song < double(gateFrom) || song >= double(gateUntil)) return {nullptr, 0, 0};
        const auto away = static_cast<std::int64_t>(std::llround(song - project));
        std::int64_t k = frame - clip.offset + away - at.from;
        while (k < 0 && at.clip->before) {
            at.clip = at.clip->before;
            at.from -= at.clip->length;
            k += at.clip->length;
        }
        while (k >= at.clip->length && at.clip->after) {
            k -= at.clip->length;
            at.from += at.clip->length;
            at.clip = at.clip->after;
        }
        return {k >= 0 && k < at.clip->length ? at.clip : nullptr, k, away};
    }
    // Where it found the last one: `from` samples after the start of the clip.
    struct Found {
        const Clip* clip;
        std::int64_t from;
    };
    mutable Found at{&clip, 0};
    void lookFrom(const Clip& near) SUPPLE_RT {
        at = {&near, near.start - near.deviceShift - (clip.start - clip.deviceShift)};
    }

    // A print has two channels where what is beside it may have one, which is heard on both.
    static std::size_t channelOf(const Clip& from, std::size_t channel) SUPPLE_RT {
        return std::min(channel, from.data->channels() - 1);
    }
    const float* fetch(std::size_t channel, std::int64_t first,
                       std::span<float> scratch) const SUPPLE_RT {
        const auto count = static_cast<std::int64_t>(scratch.size());
        if (recorded) {
            const SourceAudio& data = *recorded->audio;
            const auto begin = recordedAt(first), last = recordedAt(first + count - 1);
            if (begin.frame >= 0 && last.frame < data.frames() &&
                last.frame == begin.frame + count - 1 && begin.first == last.first &&
                begin.last == last.last &&
                recorded->plain(begin.frame, last.frame + 1, begin.first, begin.last)) {
                const auto run = data.run(channel, begin.frame, miss);
                if (run.data && last.frame < run.to) return run.data + (begin.frame - run.from);
            }
            for (std::int64_t i = 0; i < count; ++i) {
                const RecordedPlace place = recordedAt(first + i);
                float& out = scratch[static_cast<std::size_t>(i)];
                out = 0;
                if (place.frame < 0 || place.frame >= data.frames()) continue;
                const Heard heard = recorded->heardAt(place.frame, place.first, place.last);
                out = heard.seam
                          ? heard.seam->channels[channel][static_cast<std::size_t>(heard.frame)]
                          : data.sample(channel, place.frame, miss);
            }
            return scratch.data();
        }
        // As a rule all of it lies together in memory.
        const Place begin = placeOf(first), last = placeOf(first + count - 1);
        if (begin.clip && begin.clip == last.clip && begin.song == last.song) {
            const Heard heard = begin.clip->heardAt(begin.k);
            const SourceAudio& data = *begin.clip->data;
            if (!heard.seam && heard.frame >= 0 && heard.frame < data.frames() &&
                heard.until > last.k) {
                const auto run = data.run(channelOf(*begin.clip, channel), heard.frame, miss);
                if (run.data && heard.frame + count <= run.to)
                    return run.data + (heard.frame - run.from);
            }
        }
        SourceAudio::Run run;
        const SourceAudio* of = nullptr;
        for (std::int64_t i = 0; i < count; ++i) {
            float& out = scratch[static_cast<std::size_t>(i)];
            out = 0;
            const Place place = placeOf(first + i);
            if (!place.clip) continue;
            const Heard heard = place.clip->heardAt(place.k);
            if (heard.seam) {
                out = heard.seam->channels[channelOf(*place.clip, channel)]
                                          [static_cast<std::size_t>(heard.frame)];
                continue;
            }
            const SourceAudio& data = *place.clip->data;
            if (heard.frame < 0 || heard.frame >= data.frames()) continue;
            if (&data != of || heard.frame < run.from || heard.frame >= run.to) {
                run = data.run(channelOf(*place.clip, channel), heard.frame, miss);
                of = &data;
            }
            if (run.data) out = run.data[heard.frame - run.from];
        }
        return scratch.data();
    }
    static std::int64_t startOf(const Clip& c) SUPPLE_RT { return c.start - c.deviceShift; }
    // The converter counts the frames of the song, whichever of the clips of a row it reads for: so
    // the fractions of a frame are the same for each. The recorded audio's own are counted there.
    static const float* read(const void* ctx, std::size_t channel, std::int64_t first,
                             std::span<float> scratch) noexcept {
        const Source& source = *static_cast<const Source*>(ctx);
        if (!source.recorded) first += source.clip.offset - source.startOf(source.clip);
        return source.fetch(channel, first, scratch);
    }
    RateSource reader() const { return {this, read, clip.data->channels()}; }
};

// The frame of a take's own audio that is played as it was recorded at `device`, and one more with
// each frame after it: the nearest. Halves go down, and with them what rounds to one, or the frame
// would hang on the last bits of the clock.
double recordedFrame(const RecordedReading& recorded, const Clip& clip,
                     const PlayrateTimeline& timeline, std::int64_t device) SUPPLE_RT {
    const double k = timeline.phase(device) - double(clip.start - clip.deviceShift);
    return std::ceil(recorded.offset + k * recorded.speed - .5 - 1e-4);
}

// The converter's next output, for the quantum at `q`. `clip` has it, and `near` is where the song
// is.
bool processQuantum(RateClipState& state, const Clip& clip, const Clip& near,
                    const PlayrateTimeline& timeline, std::int64_t q, Miss miss) SUPPLE_RT {
    Source source{clip, timeline};
    source.miss = miss;
    source.lookFrom(near);
    state.turn(q);
    if (state.recorded.audio) source.recorded = &state.recorded;
    if (!state.preserve) {
        source.gateFrom = clip.gateFrom;
        source.gateUntil = clip.gateUntil;
    }
    state.gateFrom = source.gateFrom;
    state.gateUntil = source.gateUntil;
    // Its furthest read lies within the prepared window (rateReserve).
    assert(timeline.holds(q + kRateQuantum + (state.preserve ? state.stretch->lookahead() : 0)));
    bool ok;
    if (state.preserve) {
        const double end = timeline.phase(q + kRateQuantum + state.stretch->lookahead()) +
                           state.stretch->analysisLookahead();
        ok = state.primed && state.stretch->process(source.reader(), end, state.pointers);
    } else {
        std::array<double, kRateQuantum + 1> positions;
        const double from = source.recorded ? recordedFrame(state.recorded, clip, timeline, q) : 0;
        for (std::size_t j = 0; j < positions.size(); ++j)
            positions[j] = source.recorded ? from + double(j)
                                           : timeline.phase(q + static_cast<std::int64_t>(j));
        ok = state.tape.process(source.reader(), positions, state.pointers);
    }
    state.failed |= !ok;
    if (!ok)
        for (auto& channel : state.output) channel.fill(0);
    return ok;
}

bool primeClip(RateClipState& state, const Clip& clip, PlayrateTimeline& timeline,
               std::int64_t device) {
    state.quantum = state.earlierQuantum = INT64_MIN;
    if (!state.preserve) return true;
    Source source{clip, timeline};
    source.miss = Miss::Wait;
    const int latency = state.stretch->lookahead();
    assert(timeline.holds(device + latency));  // its last prime's read
    const int quanta = (latency + kRateQuantum - 1) / kRateQuantum;
    const int extra = quanta * kRateQuantum - latency;
    const double start = timeline.phase(device - extra);
    state.stretch->seek(source.reader(), start + extra, 1.);
    for (int q = 1; q <= quanta; ++q) {
        const auto at = device - quanta * kRateQuantum + q * kRateQuantum + latency;
        const double end = timeline.phase(at) + state.stretch->analysisLookahead();
        if (!state.stretch->primeTo(source.reader(), end)) return false;
    }
    for (auto& channel : state.output) channel.fill(0);
    state.quantum = device - kRateQuantum;
    state.primed = true;
    return true;
}
}  // namespace

namespace {
// What lies against each other in `all` and plays different audio. `after` and `before` have those
// that play the same, and get these.
void joinOthers(const std::vector<Clip*>& all, bool preserve, std::map<Clip*, Clip*>& after,
                std::map<Clip*, Clip*>& before) {
    const auto startOf = [](const Clip& clip) { return clip.start - clip.deviceShift; };
    // What stands for an item there is what it is a print of, as it did before it was printed. If
    // nothing has that audio any more, the print does.
    struct Edge {
        Clip* clip = nullptr;
        bool file = false, fades = false;
    };
    std::map<std::int64_t, std::vector<Edge>> begins, ends;
    const auto add = [&](std::vector<Edge>& there, Clip& clip, bool file, bool fades) {
        if (there.empty() || there.front().clip->item == clip.item)
            there.push_back({&clip, file, fades});
    };
    for (Clip* clip : all) {
        if (clip->length <= 0) continue;
        add(begins[startOf(*clip)], *clip, clip->fromStart, clip->fadesIn);
        add(ends[startOf(*clip) + clip->length], *clip, clip->toEnd, clip->fadesOut);
    }
    const auto standsFor = [](const std::vector<Edge>& there) {
        Edge out;
        for (const Edge& edge : there) {
            if (!edge.clip->printed || edge.clip->data) out.clip = edge.clip;
            out.file = edge.file;  // the audio's, whether it is there or not
            out.fades = edge.fades;
        }
        return out;
    };
    for (const auto& [at, there] : ends) {
        const auto next = begins.find(at);
        if (next == begins.end()) continue;
        const Edge end = standsFor(there), begin = standsFor(next->second);
        if (!end.clip || !begin.clip || end.fades || begin.fades) continue;
        end.clip->followed = begin.clip->follows = true;
        if (preserve && !(end.file && begin.file)) continue;
        if (!hearsAt(end.clip->gainDb, begin.clip->gainDb) ||
            !hearsAt(begin.clip->gainDb, end.clip->gainDb))
            continue;
        if (after.contains(end.clip) || before.contains(begin.clip)) continue;
        after.emplace(end.clip, begin.clip);
        before.emplace(begin.clip, end.clip);
        end.clip->after = begin.clip;
        begin.clip->before = end.clip;
    }
}
}  // namespace

void joinItems(Node& node, bool preserve) {
    const auto startOf = [](const Clip& clip) { return clip.start - clip.deviceShift; };
    std::erase_if(node.beside, [](const Clip& clip) { return !clip.printed; });
    std::vector<Clip*> all;
    for (Clip& clip : node.clips) all.push_back(&clip);
    for (Clip& clip : node.beside) all.push_back(&clip);
    // By what they play and where.
    const auto placeAt = [](const Clip& clip, std::int64_t start) {
        return std::tuple(clip.data.get(), clip.data ? Id{} : clip.take, start);
    };
    std::map<std::tuple<const SourceAudio*, Id, std::int64_t>, Clip*> begins;
    for (Clip* clip : all) {
        clip->before = clip->after = nullptr;
        clip->follows = clip->followed = false;
        clip->reader = clip;
        if (clip->length > 0) begins.try_emplace(placeAt(*clip, startOf(*clip)), clip);
    }
    std::map<Clip*, Clip*> after, before;
    for (Clip* clip : all) {
        if (clip->length <= 0) continue;
        const auto next = begins.find(placeAt(*clip, startOf(*clip) + clip->length));
        if (next == begins.end() || !before.emplace(next->second, clip).second) continue;
        after.emplace(clip, next->second);
        clip->after = next->second;
        clip->after->before = clip;
    }
    joinOthers(all, preserve, after, before);
    std::vector<std::vector<Clip*>> printed;  // the rows with something in them that is
    for (Clip* clip : all) {
        if (before.contains(clip)) continue;
        // By how far ahead they are read, and how many channels that is.
        std::map<std::pair<std::int64_t, std::size_t>, Clip*> readers;
        std::vector<Clip*> row;
        for (Clip* c = clip; c;) {
            row.push_back(c);
            if (!c->printed && !c->recorded.audio)
                c->reader =
                    readers.try_emplace({node.leadOf(*c), c->data->channels()}, c).first->second;
            const auto next = after.find(c);
            c = next == after.end() ? nullptr : next->second;
        }
        if (std::ranges::any_of(row, &Clip::printed)) printed.push_back(std::move(row));
    }
    // The prints go on from and to what is beside them as well, but the row is another for them: it
    // has the prints in it, and not what they are prints of.
    for (const auto& row : printed) {
        Clip* last = nullptr;
        for (const Clip* c : row) {
            Clip* next = nullptr;
            if (c->printed) {
                const auto print = std::ranges::find_if(node.clips, [&](const Clip& clip) {
                    return clip.item == c->item && !clip.recorded.audio;
                });
                if (print != node.clips.end()) next = &*print;
            } else {
                next = &node.beside.emplace_back();
                next->deviceShift = c->deviceShift;
                next->data = c->data;
                next->start = c->start;
                next->length = c->length;
                next->offset = c->offset;
                next->end = c->end;
                next->loop = c->loop;
                next->seams = c->seams;
            }
            if (next == last) continue;
            if (last && next && !last->after && !next->before &&
                startOf(*last) + last->length == startOf(*next)) {
                last->after = next;
                next->before = last;
            }
            last = next;
        }
    }
}

std::int64_t quantumAt(const Plan& p, std::int64_t pos) SUPPLE_RT {
    const auto offset = pos - p.rateOrigin;
    auto q = offset / kRateQuantum;
    if (offset < 0 && offset % kRateQuantum != 0) --q;
    return p.rateOrigin + q * kRateQuantum;
}

void prepareRateWindow(Plan& p, std::int64_t pos, std::uint32_t frames, NodeClass cls,
                       const LoopRange* loop) SUPPLE_RT {
    if (!p.rateEnabled) return loopWithin(p, loop ? *loop : LoopRange{}, pos, cls);
    for (int c = 0; c < 2; ++c) {
        if (!inClass(cls, c == 1)) continue;
        auto& timeline = *p.timelines[static_cast<std::size_t>(c)];
        if (loop) timeline.loop(double(loop->start), double(loop->end), loop->active());
        const auto end = pos + frames + rateReserve(p, pos);
        timeline.ensure(end);
        if (p.previousTimelines[static_cast<std::size_t>(c)])
            p.previousTimelines[static_cast<std::size_t>(c)]->ensure(end);
    }
}

Status prepareRateSources(Plan& p, std::int64_t device, double timeline, const LoopRange* loop) {
    if (!p.rateEnabled) return {};
    p.rateOrigin = device;
    p.rateControlsChanged = false;
    p.rateSwitchDevice = p.rateSafeDevice = INT64_MIN;
    for (auto& clock : p.previousTimelines) clock.reset();
    for (auto& node : p.nodes)
        for (auto& clip : node.clips)
            if (clip.rateState) clip.rateState->previous.reset();
    for (auto& clock : p.timelines) clock->reset(device, timeline);
    prepareRateWindow(p, device, p.block, NodeClass::All, loop);
    return primeRateSources(p, device);
}

Status primeRateSources(Plan& p, std::int64_t device) {
    dsp::DenormalGuard denormals;
    if (!p.rateEnabled) return {};
    const ReadSection reading(p.streams.reader.get());
    // A changed trajectory primes its sources at the switch, which can lie
    // the previous plan's source lead ahead: its window starts there.
    prepareRateWindow(p, p.rateControlsChanged ? p.rateSwitchDevice : device, p.block,
                      NodeClass::All);
    for (std::size_t c = 0; c < 2; ++c) p.rateControl[c] = p.timelines[c]->snapshot(device);
    const auto commonStart = quantumAt(p, device - p.rateSourceBehind);
    for (auto& node : p.nodes) {
        auto& clock = *p.timelines[node.live ? 1 : 0];
        for (auto& clip : node.clips) {
            if (!clip.rateState) continue;
            auto& state = *clip.rateState;
            const auto first = quantumAt(p, device + node.leadOf(clip));
            const auto start = p.rateControlsChanged ? p.rateSwitchDevice : commonStart;
            if (!primeClip(state, clip, clock, start))
                return Error("playrate.trajectory",
                             "source priming exceeds the supported trajectory", {},
                             "restore a 0.25..4 rate envelope and seek again");
            if (!p.rateControlsChanged && state.preserve)
                for (auto q = start; q < first; q += kRateQuantum)
                    if (!processQuantum(state, clip, clip, clock, q, Miss::Wait))
                        return Error("playrate.trajectory",
                                     "source preroll exceeds the supported trajectory", {},
                                     "seek again");
            if (state.previous) {
                auto& old = *p.previousTimelines[node.live ? 1 : 0];
                if (!primeClip(*state.previous, clip, old, commonStart))
                    return Error("playrate.trajectory", "previous source priming failed", {},
                                 "seek again");
                if (state.previous->preserve)
                    for (auto q = commonStart; q < first; q += kRateQuantum)
                        if (!processQuantum(*state.previous, clip, clip, old, q, Miss::Wait))
                            return Error("playrate.trajectory", "previous source preroll failed",
                                         {}, "seek again");
            }
        }
    }
    p.ratePrepared = true;
    return {};
}

std::uint32_t rateUntil(Plan& p, std::int64_t pos, std::uint32_t frames, const LoopRange& loop,
                        NodeClass cls) SUPPLE_RT {
    if (!p.rateEnabled) return untilPasses(p, loop, pos, frames, cls);
    const auto offset = static_cast<std::uint64_t>(pos - p.rateOrigin) & 63;
    frames = std::min(frames, static_cast<std::uint32_t>(64 - offset));
    prepareRateWindow(p, pos, frames, cls, &loop);
    const PlayrateTimeline& timeline = *p.timelines[cls == NodeClass::Live ? 1 : 0];
    frames = inOnePass(p, pos, frames, cls == NodeClass::Live);
    if (timeline.looping())
        for (const Node& n : p.nodes)
            if (inClass(cls, n.live)) frames = untilLeft(p, n, pos, frames);
    return frames;
}
bool rateWrapped(const Plan& p, std::int64_t from, std::int64_t to, bool live) SUPPLE_RT {
    const auto& clock = *p.timelines[live ? 1 : 0];
    return clock.cycle(clock.phase(from)) != clock.cycle(clock.phase(to));
}
RateAdoption rateAdoption(const Plan& p, const Plan* previous, std::int64_t stream,
                          std::uint64_t epoch, bool playing) SUPPLE_RT {
    if (p.hand.epoch > epoch) return RateAdoption::Wait;
    if (!p.ratePrepared || p.hand.epoch != epoch) return RateAdoption::Reseek;
    if (p.rateSeekSequence != 0 || !playing) return RateAdoption::Ready;
    // The consumed clock can name an older unity plan than the renderer runs
    // (unity plans publish no trajectory of their own); between unity plans
    // the identity trajectory is the same, so either is the predecessor.
    const bool predecessor = p.rateFromGeneration == (previous ? previous->generation : 0) ||
                             (p.rateFromUnity && (!previous || !previous->rateEnabled));
    if (stream > p.hand.at || !predecessor) return RateAdoption::Reseek;
    return stream == p.hand.at ? RateAdoption::Ready : RateAdoption::Wait;
}

namespace {
// Whether a stretched item of `previous` plays on in `p` at another lead.
// Moving it in compensated device time needs its past converter state, not just
// past clock samples: priming it alone would shift its phase against unchanged
// linked sources.
bool stretchLeadMoved(const Plan& p, const Plan& previous) {
    if (!previous.rateEnabled ||
        !(p.masterPlayrate.preservePitch || previous.masterPlayrate.preservePitch))
        return false;
    for (const Node& node : p.nodes) {
        const auto was = std::find_if(previous.nodes.begin(), previous.nodes.end(),
                                      [&](const Node& n) { return n.id == node.id; });
        if (was == previous.nodes.end()) continue;
        for (const Clip& clip : node.clips)
            for (const Clip& old : was->clips)
                if (old.item == clip.item && old.take == clip.take &&
                    sameAudio(old.data, clip.data) && was->leadOf(old) != node.leadOf(clip))
                    return true;
    }
    return false;
}

// Whether an item of `previous` plays on in `p` that one of the two reads as it was recorded and
// the other doesn't.
bool readsOtherwise(const Plan& p, const Plan& previous) {
    if (!p.readsRecorded && !previous.readsRecorded) return false;
    if (p.readsRecorded != previous.readsRecorded) return true;
    std::map<std::pair<Id, Id>, bool> was;
    for (const Node& node : previous.nodes)
        for (const Clip& clip : node.clips)
            was[{clip.item, clip.take}] = clip.recorded.audio != nullptr;
    for (const Node& node : p.nodes)
        for (const Clip& clip : node.clips)
            if (const auto old = was.find({clip.item, clip.take});
                old != was.end() && old->second != (clip.recorded.audio != nullptr))
                return true;
    return false;
}

// Launched audio under stretch.
bool stretchesPlayers(const Plan& plan) {
    if (!plan.rateStretch) return false;
    for (const Node& node : plan.nodes)
        for (const ClipPlayer& pl : node.players)
            if (!pl.midi) return true;
    return false;
}

// How long the old trajectory is read after a switch: an outgoing launched
// reading may still read it through its switch crossfade, 240 song samples, at
// the slowest rate.
std::int64_t oldTrajectoryKept(const Plan& p, const Plan* previous) {
    std::int64_t keep = p.smoothFrames;
    if (stretchesPlayers(p) || (previous && stretchesPlayers(*previous)))
        for (const Node& node : p.nodes)
            keep = std::max<std::int64_t>(
                keep, static_cast<std::int64_t>(
                          std::ceil(double(node.launchFadeFrames) / model::kMinPlayrate)));
    return keep;
}

// Fallback readers for newly added or replaced sources, by the previous plan's
// converters (`stretch`: a plan's are its own kind from its switch on).
// Existing sources transfer their running converters at the executor's adoption
// boundary. Returns how far ahead they read; without `read`, there are none.
std::int64_t makeFallbacks(Plan& p, bool read, bool stretch) {
    std::int64_t ahead = 0;
    for (auto& node : p.nodes)
        for (auto& clip : node.clips) {
            if (!clip.rateState) continue;
            auto& fallback = clip.rateState->previous;
            fallback.reset();
            if (!read) continue;
            fallback = std::make_unique<RateClipState>(clip.data->channels(), p.rate, stretch);
            if (fallback->stretch)
                ahead = std::max<std::int64_t>(ahead, fallback->stretch->lookahead());
        }
    return ahead;
}
}  // namespace

Status configureRateTransition(Plan& p, Plan* previous, PlayrateTimeline& old,
                               std::int64_t device) {
    if (previous && stretchLeadMoved(p, *previous))
        return Error("playrate.history", "a stretched item moved in time with its latency", {},
                     "stop playback and try again");
    // A changed trajectory, or the same one read otherwise (by stretch or tape,
    // Plan::rateStretch, or as it was recorded, Clip::recorded), switches sources:
    // this plan's own take over at rateSwitchDevice, crossfaded from the previous plan's
    // (carryRateSources). Other converters alone keep the trajectory: its
    // clock and the scalar edits still ahead play on, once.
    const bool controls =
        !previous || !previous->rateEnabled || p.masterPlayrate.rate != previous->requestedScalar ||
        p.masterPlayrate.preservePitch != previous->masterPlayrate.preservePitch ||
        p.timelines[0]->points() != old.points();
    const bool changed =
        controls || p.rateStretch != previous->rateStretch || readsOtherwise(p, *previous);
    p.rateControlsChanged = changed;
    const auto ahead = std::max(p.rateSourceAhead, previous ? previous->rateSourceAhead : 0);
    // Keeping the pitch, a plan compiled at 1.0 reads tape only where the
    // rate rests there (leaving 1.0 prepares stretch: Engine::Impl::applyScalarRate);
    // a knob's glide to 1.0 still under way keeps the stretch converters
    // (Engine::Impl::loadNow), so tape takes over at once, as any switch does.
    p.rateSwitchDevice = changed ? quantumAt(p, device + ahead + 63) : previous->rateSwitchDevice;
    // An unchanged trajectory keeps its switch (none after a seek). The
    // previous trajectory is read until this plan's latest source has played
    // the crossfade: later than the previous plan's, when this one delays a
    // source more.
    const auto safe =
        p.rateSwitchDevice == INT64_MIN
            ? INT64_MIN
            : p.rateSwitchDevice + oldTrajectoryKept(p, previous) + p.rateSourceBehind + 64;
    p.rateSafeDevice = changed ? safe : std::max(previous->rateSafeDevice, safe);
    // While the previous trajectory is still read (playRateClip: through the
    // switch's crossfade, from the earliest source frame this plan plays).
    const bool read = changed || device - p.rateSourceBehind < p.rateSwitchDevice + p.smoothFrames;
    const std::int64_t fallbacks = makeFallbacks(p, read, previous && previous->rateStretch);
    // Inherited converters read as far ahead as in the plan that prepared
    // them (rateReserve). Unchanged controls and converters carry the
    // previous plan's running ones on (carryRateSources, carryLaunchReaders):
    // its items' are of this plan's kind, in its own horizon, but a retiring
    // launch has no reader of its own here (addRetiring). Until the safe
    // frame its outgoing ones and the fallbacks read on as well.
    if (!changed && stretchesPlayers(*previous))
        p.rateHorizon = std::max(p.rateHorizon, previous->rateHorizon);
    const auto outgoing = !previous ? 0
                          : changed ? previous->rateHorizon
                                    : previous->rateCrossHorizon;
    p.rateCrossHorizon = std::max({p.rateHorizon, outgoing, fallbacks});
    const auto wait = changed ? static_cast<std::uint32_t>(p.rateSwitchDevice - device) : 0;
    const auto first = device - p.rateDeviceMargin - 64;
    const auto last = device + wait + p.block + rateReserve(p, device);
    // Check before advancing the old ring: a large latency jump must not evict
    // the trajectory still used by playback while its replacement is prepared.
    if (last - first >= static_cast<std::int64_t>(old.capacity()) ||
        device - first >
            static_cast<std::int64_t>(std::min(old.capacity(), p.timelines[0]->capacity()) / 2) ||
        !old.hasHistory(first, device))
        return Error("playrate.history", "the edit needs more of the playrate's past than is kept",
                     {}, "stop playback and try again");
    old.ensure(last);
    p.scalarHistory.clear();
    if (previous)
        for (const auto& edit : previous->scalarHistory)
            if (edit.device > device) p.scalarHistory.push_back(edit);
    // Leaving 1.0 for a scalar rate in the same mode, from the unity bypass or a
    // preserve-pitch plan compiled at 1.0 (Engine::Impl::applyScalarRate), or
    // leaving the rate that takes were recorded at, is a knob move: glide as live
    // knob moves do, not in 10 ms. The rate holds through the converter
    // crossfade, so both sources agree while both play.
    const bool knob =
        previous && p.timelines[0]->points().empty() && old.points().empty() &&
        (!previous->rateEnabled || previous->requestedScalar == 1 || previous->readsRecorded) &&
        p.masterPlayrate.preservePitch == previous->masterPlayrate.preservePitch;
    const auto ramp = knob ? scalarRampFrames(p.rate) : p.smoothFrames;
    const auto smoothing = knob ? scalarSmoothingFrames(p.rate) : 0u;
    // A retried preparation (prepareRatePlan) adopts again: the timelines
    // drop what an earlier attempt queued (PlayrateTimeline::adopt), and the
    // history still ahead is queued once, from here.
    p.scalarPublication->latest = ScalarPublication::kUnresolved;
    for (std::size_t c = 0; c < 2; ++c) {
        p.timelines[c]->adopt(old, device, ramp, wait, controls, smoothing);
        const auto& prior = old;
        p.previousTimelines[c] = std::make_unique<PlayrateTimeline>(
            old.capacity(), prior.snapshot(device).clock.target, prior.points());
        p.previousTimelines[c]->adopt(prior, device, 0, 0, false);
        // Historical edits, already placed: sequence 0 plays them as queued.
        // The plan's own edits are proposed after them (applyScalarRate).
        for (auto edit : p.scalarHistory) {
            edit.sequence = 0;
            p.previousTimelines[c]->scalarEdits.push(edit);
            if (controls) continue;
            p.timelines[c]->scalarEdits.push(edit);
            p.scalarPublication->latest = std::max(p.scalarPublication->latest, edit.device);
        }
    }
    if (controls) p.scalarHistory.clear();
    return primeRateSources(p, device);
}

namespace {
// Whether `clip` is what `old` was.
bool goesOnWith(const Clip& clip, const Clip& old) SUPPLE_RT {
    return old.item == clip.item && old.take == clip.take && sameAudio(old.data, clip.data) &&
           old.offset == clip.offset &&
           old.start - old.deviceShift == clip.start - clip.deviceShift && old.loop == clip.loop;
}

// Where in the song the audio of `clip` is over, with what lies against it of the same.
std::int64_t audioUntil(const Clip& clip) SUPPLE_RT {
    const Clip* last = &clip;
    while (last->after && sameAudio(last->after->data, clip.data)) last = last->after;
    return last->start - last->deviceShift + last->length;
}

// Whether `clip` ends elsewhere than `old`, whose converter has already read on from there, where
// the song is at `now`: it has heard silence that `clip` fills, or what is silent now. (The
// converter's place, too, counts on through the passes of a loop.)
bool readTooFar(const Clip& clip, const Clip& old, const PlayrateTimeline& clock,
                double now) SUPPLE_RT {
    const RateClipState& state = *old.reader->rateState;
    if (!state.preserve || !state.primed) return false;  // (tape reads nothing ahead)
    const auto [first, last] = std::minmax({audioUntil(clip), audioUntil(old)});
    if (first == last || (clock.looping() && double(first) >= clock.loopEnd())) return false;
    const double read = state.stretch->inputPosition();
    for (auto pass = clock.cycle(now); pass <= clock.cycle(read); ++pass) {
        const double begun = double(pass) * clock.cycleLength();
        if (begun + double(first) < read && begun + double(last) > now) return true;
    }
    return false;
}

// The converter of `old` plays on for `clip`, both the readers of their rows. `old`'s plan gets the
// one that was made for `clip`: these swaps never destroy a converter on an audio executor.
void handOver(Clip& old, Clip& clip, bool changed) SUPPLE_RT {
    if (!changed) {
        clip.rateState.swap(old.rateState);
        return;
    }
    clip.rateState->previous.swap(old.rateState);
    // Retire the completed fade through the old plan.
    if (clip.rateState->previous->previous)
        clip.rateState->previous->previous.swap(old.rateState->previous);
}
}  // namespace

void carryRateSources(Plan& from, Plan& to, NodeClass cls, const LoopRange* loop,
                      std::int64_t pos) SUPPLE_RT {
    if (!from.rateEnabled || !to.rateEnabled || to.rateSeekSequence != 0) return;
    const ReadSection reading(to.streams.reader.get());
    for (auto& oldNode : from.nodes) {
        if (!inClass(cls, oldNode.live)) continue;
        Node* const found = findNode(to, oldNode.id);
        if (!found) continue;
        Node& node = *found;
        // Launched audio's stretch converters, as the items'. `loop` is for
        // this executor's timeline: a node moving across the live region
        // reads the other one.
        if (!to.rateControlsChanged)
            carryLaunchReaders(oldNode, node);
        else
            carryLaunchAcross(to, oldNode, node, inClass(cls, node.live) ? loop : nullptr);
        // An edit may part a row of items that share a converter, or join two. The one that is
        // heard goes on with the item that plays.
        const PlayrateTimeline& clock = *from.timelines[oldNode.live ? 1 : 0];
        const auto into = [&](const Clip& clip) SUPPLE_RT {
            return clock.absolutePosition(pos + node.leadOf(clip)) - clock.origin() -
                   double(clip.start - clip.deviceShift);
        };
        const auto plays = [&](const Clip& clip) SUPPLE_RT {
            const double k = pos == INT64_MIN ? -1 : into(clip);
            return k >= 0 && k < double(clip.length);
        };
        for (const bool heard : {true, false})
            for (auto& clip : node.clips) {
                Clip& reader = *clip.reader;
                if (reader.tookOver || (heard && !plays(clip))) continue;
                for (auto& old : oldNode.clips) {
                    if (!goesOnWith(clip, old) || old.reader->handedOn) continue;
                    if (!to.rateControlsChanged && old.recorded != clip.recorded) continue;
                    if (oldNode.leadOf(old) != node.leadOf(clip)) continue;
                    if (to.rateControlsChanged && !reader.rateState->previous) continue;
                    if (pos != INT64_MIN &&
                        readTooFar(clip, old, clock, clock.phase(pos + node.leadOf(clip))))
                        continue;
                    handOver(*old.reader, reader, to.rateControlsChanged);
                    reader.tookOver = old.reader->handedOn = true;
                    break;
                }
            }
        // Another converter is elsewhere in its waves, though it plays the same.
        for (const Clip& clip : node.clips)
            node.readsAnew |= clip.reader->rateState && clip.reader->rateState->preserve &&
                              !clip.reader->tookOver && plays(clip) && into(clip) >= 1;
    }
}

namespace {
// What the converter that `clip` is played through has for the quantum at `q`.
const RateClipState::Output& quantumOf(RateClipState& state, const Clip& clip,
                                       const PlayrateTimeline& timeline, std::int64_t q,
                                       Miss miss) SUPPLE_RT {
    // One of tape read under another cut than the clip's now is read again. (A stretch converter's
    // is not: its history runs on.)
    if (!state.preserve && (state.gateFrom != clip.gateFrom || state.gateUntil != clip.gateUntil))
        state.quantum = state.earlierQuantum = INT64_MIN;
    if (q == state.earlierQuantum) return state.earlier;
    if (q != state.quantum) {
        const Clip& reader = *clip.reader;
        // It takes them all, in order, whatever each of those that share it asks for.
        if (state.preserve && state.quantum != INT64_MIN)
            while (
                state.quantum < q - kRateQuantum &&
                processQuantum(state, reader, clip, timeline, state.quantum + kRateQuantum, miss)) {
            }
        processQuantum(state, reader, clip, timeline, q, miss);
    }
    return state.output;
}
}  // namespace

void playRateClip(Plan& p, Clip& clip, const ChainAudio& into, std::int64_t pos,
                  std::uint32_t frames, std::int64_t ahead, bool live) SUPPLE_RT {
    auto& selected = *clip.reader->rateState;
    auto& clock = *p.timelines[live ? 1 : 0];
    const auto channels = clip.data->channels();
    if (channels == 0 || !frames) return;
    const auto start = double(clip.start - clip.deviceShift) + clock.origin();
    const auto first = pos + ahead - clip.deviceShift;
    const std::size_t further = std::min(channels, into.more.size() + 2);
    // Tape has no history. A linear pass that misses the item needs no
    // reads at all. Stretch still needs every quantum to stay in phase, one item of a row for all.
    const bool keeps = clip.reader == &clip;
    if (!(keeps && (selected.preserve || (selected.previous && selected.previous->preserve))) &&
        !clock.looping() &&
        (clock.absolutePosition(first + frames - 1) < start ||
         clock.absolutePosition(first) - start >= double(clip.length)))
        return;
    for (std::uint32_t i = 0; i < frames; ++i) {
        const auto device = first + i;
        const double k = clock.absolutePosition(device) - start;
        const bool inside = k >= 0 && k < double(clip.length);
        const bool before = selected.previous && device < p.rateSwitchDevice;
        auto& state = before ? *selected.previous : selected;
        if (!inside && !(keeps && state.preserve)) continue;
        const auto q = quantumAt(p, device);
        auto& trajectory = before ? *p.previousTimelines[live ? 1 : 0] : clock;
        const RateClipState::Output& output = quantumOf(state, clip, trajectory, q, p.diskMiss);
        if (!inside) continue;
        const auto index = static_cast<std::size_t>(device - q);
        const RateClipState::Output* old = nullptr;
        float mix = 1;
        if (!before && selected.previous && device < p.rateSwitchDevice + p.smoothFrames) {
            old = &quantumOf(*selected.previous, clip, *p.previousTimelines[live ? 1 : 0], q,
                             p.diskMiss);
            mix = static_cast<float>(double(device - p.rateSwitchDevice) / p.smoothFrames);
        }
        const auto heard = [&](std::size_t channel) SUPPLE_RT {
            const float now = output[channel][index];
            if (!old) return now;
            const float was = (*old)[channel][index];
            return was + mix * (now - was);
        };
        float left = heard(0), right = heard(channels > 1 ? 1 : 0);
        for (std::size_t c = 2; c < further; ++c) into.more[c - 2][i] += heard(c);
        applyChannelMode(clip.mode, left, right);
        const double fade = clip.level.fadeAt(k, double(clip.length));
        into.pair.l[i] += static_cast<float>(double(left) * clip.level.gainL * fade);
        into.pair.r[i] += static_cast<float>(double(right) * clip.level.gainR * fade);
    }
}

}  // namespace supple::engine::detail
