// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// Plan processing (plan.h): the audio path, per block, from transport and
// edges through the nodes to the executors' blocks. Stages, notes and takes
// are in plan_stage.cpp, plan_events.cpp and plan_takes.cpp.
#include "playback/plan_process.h"

#include <algorithm>
#include <atomic>
#include <cassert>
#include <utility>

#include "launcher/clip_launch.h"
#include "midi/track_midi.h"
#include "playback/plan_events.h"
#include "playback/plan_internal.h"
#include "playback/plan_mix.h"
#include "playback/plan_stage_run.h"
#include "playback/plan_takes.h"
#include "playrate/rate_sources.h"
#include "rack/rack_process.h"
#include "realtime/live_workers.h"
#include "supple/dsp/dsp.h"

namespace supple::engine::detail {

host::Transport transportAtSeconds(const Plan& p, double seconds) SUPPLE_RT {
    host::Transport t;
    const double beat = p.timeMap->beatAt(seconds);
    const auto bb = p.timeMap->barBeat(beat);
    const auto meter = p.timeMap->meterAt(bb.bar);
    t.playing = true;
    t.tempo = p.timeMap->bpmAt(beat);
    t.beat = beat;
    t.barStartBeat = p.timeMap->beatOfBar(bb.bar);
    t.bar = bb.bar == std::numeric_limits<int>::min() ? bb.bar : bb.bar - 1;
    t.numerator = static_cast<std::uint16_t>(meter.numerator);
    t.denominator = static_cast<std::uint16_t>(meter.denominator);
    t.seconds = seconds;
    return t;
}

host::Transport transportAt(const Plan& p, std::int64_t sample, const LoopRange* loop,
                            bool live) SUPPLE_RT {
    const double seconds = p.songSeconds(sample, live);
    host::Transport t = transportAtSeconds(p, seconds);
    if (p.rateEnabled) {
        const auto control = sample - static_cast<std::int64_t>(
                                          static_cast<std::uint64_t>(sample - p.rateOrigin) & 63);
        const auto controlBeat = p.timeMap->beatAt(p.rateSeconds(control, live));
        t.tempo = p.timeMap->bpmAt(controlBeat) * p.timelines[live ? 1 : 0]->rate(control);
    }
    if (loop && loop->active()) {
        t.loopActive = true;
        t.loopStartSeconds = p.startSeconds + static_cast<double>(loop->start) / p.rate;
        t.loopEndSeconds = p.startSeconds + static_cast<double>(loop->end) / p.rate;
        t.loopStartBeat = p.timeMap->beatAt(t.loopStartSeconds);
        t.loopEndBeat = p.timeMap->beatAt(t.loopEndSeconds);
    }
    return t;
}

const Stereo& edgeSignal(const Plan& p, const Edge& e) SUPPLE_RT {
    if (e.rackSend) return e.encoded;  // after the send's level and mute
    if (e.rackOut >= 0) return p.nodes[e.from].rackOuts[static_cast<std::size_t>(e.rackOut)];
    if (e.encode) return e.encoded;
    const Node& src = p.nodes[e.from];
    if (e.stage >= 0 && e.tap == model::Tap::PostFader) return src.postKey;
    return e.tap == model::Tap::PreFx      ? src.preFx
           : e.tap == model::Tap::PreFader ? src.preFader
                                           : src.post;
}

namespace {
// A key route's level and mute at a frame of the block, where the key is.
double keyLevel(Edge& e, const SongClock& song, std::uint32_t i) SUPPLE_RT {
    const bool muted = e.autoMute.active() ? e.autoMute.at(song, i) >= .5 : e.muted;
    return muted ? 0 : dbToGain(e.volumeCurve() ? e.autoVolume.at(song, i) : e.volumeDb);
}
}  // namespace

namespace {

// What `edge` brings, frame by frame, to `out(i, l, r)`.
template <class Out>
void streamEdge(Plan& p, Edge& e, SongClock song, std::uint32_t n, Out&& out) SUPPLE_RT {
    const Stereo& tap = p.split && e.frontier ? e.frontierBuf : edgeSignal(p, e);
    const float* inL = tap.l.data();
    const float* inR = tap.r.data();
    if (e.stage < 0) {
        e.delay.stream(inL, inR, n, out);
        return;
    }
    // A key route at `sg` (polarity times level) through `m`.
    const auto send = [&e, &out](std::uint32_t i, float l, float r, double sg, const PanMatrix& m)
                          SUPPLE_RT {
                              if (e.mono) l = r = .5f * (l + r);
                              double pl, pr;
                              applyPan(m, l, r, pl, pr);
                              l = static_cast<float>(sg * pl);
                              r = static_cast<float>(sg * pr);
                              e.applyMap(l, r);  // on the send's output, after its pan
                              out(i, l, r);
                          };
    const double sign = e.invert ? -1 : 1;
    if (!e.autoMute.active() && !e.volumeCurve() && !e.panCurve() &&
        !(e.followPan && e.stripPanCurve()) && !e.extraPanCurve()) {
        // Static controls: one level and one matrix for the block.
        const double sg = sign * keyLevel(e, song, 0);
        const PanMatrix& m = e.panCache.at(e.panSettings(e.pan, song, 0));
        e.delay.stream(inL, inR, n,
                       [&](std::uint32_t i, float l, float r) SUPPLE_RT { send(i, l, r, sg, m); });
        return;
    }
    e.delay.stream(inL, inR, n, [&](std::uint32_t i, float l, float r) SUPPLE_RT {
        const double g = keyLevel(e, song, i);
        const double pan = e.panCurve()                       ? e.autoPan.at(song, i)
                           : e.followPan && e.stripPanCurve() ? e.stripPan.at(song, i)
                                                              : e.pan;
        send(i, l, r, sign * g, e.panCache.at(e.panSettings(pan, song, i)));
    });
}

}  // namespace

// Audio edges carry only the encoded signal and PDC; key controls are conventional.
void addEdge(Plan& p, Edge& e, Stereo& into, SongClock song, std::uint32_t n) SUPPLE_RT {
    if (e.midi || n == 0) return;
    float* const outL = into.l.data();
    float* const outR = into.r.data();
    RestartTail& stepL = e.restartTails[0];
    RestartTail& stepR = e.restartTails[1];
    if (e.stage >= 0) {
        LevelMark mark;
        e.addTo(mark);
        mark.add(e.autoMute.mark()).add(e.muted ? 1. : 0.);
        if (const auto was = std::exchange(e.keyMark, mark.value()); was && was != mark.value()) {
            const auto glide = [&](RestartTail& tail) SUPPLE_RT {
                if (!tail.restarts) tail.restart(p.rate, true);
            };
            for (RestartTail& tail : e.restartTails) glide(tail);
            for (Edge::AuxLink& link : e.auxLinks) glide(link.restart);  // (addLink comes next)
        }
    }
    // What it plays until its strip begins again would be heard beside what still ends of it.
    const bool waits = p.waitsForPlace(e);
    const bool steps = stepL.running() || stepR.running() || e.tails[0].rest.running();
    const CutWindow* const cut = p.cutAt(e);
    if (steps || cut || waits) {
        streamEdge(p, e, song, n, [&](std::uint32_t i, float l, float r) SUPPLE_RT {
            // (What a cut ends here ends with all that a new plan was still taking off it.)
            if (cut && e.cutsHere && cut->cutsAt(i)) {
                stepL.settle();
                stepR.settle();
            }
            l = waits ? 0 : stepL.at(l);
            r = waits ? 0 : stepR.at(r);
            outL[i] +=
                cut ? e.tails[0].at(*cut, i, l, e.late, e.cutsHere) : l * e.tails[0].rest.take();
            outR[i] +=
                cut ? e.tails[1].at(*cut, i, r, e.late, e.cutsHere) : r * e.tails[1].rest.take();
        });
    } else {
        float lastL = 0, lastR = 0;
        streamEdge(p, e, song, n, [&](std::uint32_t i, float l, float r) SUPPLE_RT {
            outL[i] += lastL = l;
            outR[i] += lastR = r;
        });
        stepL.last = lastL;
        stepR.last = lastR;
    }
    if (waits)
        for (RestartTail& tail : e.restartTails) tail.beginAgain(p.rate);
    e.tails[0].departing.run(outL, n);
    e.tails[1].departing.run(outR, n);
    if (cut) return;
    e.tails[0].passed(e.cutsHere ? stepL.last : 0.0f);
    e.tails[1].passed(e.cutsHere ? stepR.last : 0.0f);
}

// A send's level is on what waits in the delay line, as its main pair's is; a key route's on what
// comes out of it.
void addLink(Plan& p, Edge& e, Edge::AuxLink& link, float* to, std::uint32_t n) SUPPLE_RT {
    const Node& src = p.nodes[e.from];
    const Stereo& main = e.tap == model::Tap::PreFx      ? src.preFx
                         : e.tap == model::Tap::PreFader ? src.preFader
                                                         : src.postLink;
    const auto& more = e.tap == model::Tap::PreFx ? src.preFxMore : src.aux;
    const float* from = link.from >= 2   ? more[static_cast<std::size_t>(link.from - 2)].data()
                        : link.from == 0 ? main.l.data()
                                         : main.r.data();
    std::vector<float>& x = e.auxTmp;
    std::copy_n(from, n, x.begin());
    const float sign = e.invert ? -1.0f : 1.0f;
    const auto level = [&]() SUPPLE_RT {
        for (std::uint32_t i = 0; i < n; ++i) x[i] *= sign * e.linkGain[i];
    };
    if (e.stage < 0) level();
    link.delay.process(x.data(), n);
    if (e.stage >= 0) level();
    const CutWindow* const cut = p.cutAt(p.nodes[e.to]);
    if (p.waitsForPlace(e)) {
        std::fill_n(x.begin(), n, 0.0f);
        link.restart.beginAgain(p.rate);
    } else if (cut && e.cutsHere) {
        for (std::uint32_t i = 0; i < n; ++i) {
            if (cut->cutsAt(i)) link.restart.settle();
            x[i] = link.restart.at(x[i]);
        }
    } else {
        link.restart.run(x.data(), n);
    }
    if (cut)
        for (std::uint32_t i = 0; i < n; ++i)
            to[i] += link.tail.at(*cut, i, x[i], e.late, e.cutsHere);
    else
        for (std::uint32_t i = 0; i < n; ++i) to[i] += x[i] * link.tail.rest.take();
    link.tail.departing.run(to, n);
    if (!cut) link.tail.passed(e.cutsHere ? x[n - 1] : 0.0f);
}

namespace {

// Strip meters read the post-pan signal before encoding. A master meters
// the decoded output, including its own items.
struct StripMeter {
    double peakL = 0, peakR = 0, sumL = 0, sumR = 0;
    void add(double l, double r) SUPPLE_RT {
        peakL = std::max(peakL, std::fabs(l));
        peakR = std::max(peakR, std::fabs(r));
        sumL += l * l;
        sumR += r * r;
    }
    void publish(Node& node) const SUPPLE_RT {
        node.meterPeak[0] = static_cast<float>(peakL);
        node.meterPeak[1] = static_cast<float>(peakR);
        node.meterSumSq[0] = static_cast<float>(sumL);
        node.meterSumSq[1] = static_cast<float>(sumR);
    }
};

void stripFader(Node& node, SongClock song, std::uint32_t n, std::uint32_t smooth,
                bool postItems) SUPPLE_RT {
    const bool volumeCurve = node.volumeCurve(), panCurve = node.panCurve();
    const bool automated = volumeCurve || node.vcas.automated() || panCurve ||
                           node.extraPanCurve() || !node.mixMods.empty();
    const bool keyed = node.postKeyed || node.postLinked;
    LevelMark mark;
    mark.add(node.volumeDb).add(node.autoVolume.mark(volumeCurve));
    mark.add(node.pan).add(node.autoPan.mark(panCurve)).add(node.panSettings);
    mark.add(node.autoWidth.mark(!node.holdWidth)).add(node.autoPanLeft.mark(!node.holdPanLeft));
    mark.add(node.autoPanRight.mark(!node.holdPanRight));
    mark.add(node.autoPanBoost.mark(!node.holdPanBoost));
    node.vcas.addTo(mark);
    for (const int mod : {node.modVolume, node.modPan, node.modWidth}) mark.add(node.modSet(mod));
    node.fader.follow(mark, smooth);
    node.keyFader.follow(mark, smooth);
    const auto update = [&](std::uint32_t i) {
        double db = volumeCurve ? node.autoVolume.at(song, i) : node.volumeDb;
        // Modulation adds after automation; the sum stays in range.
        if (node.modVolume >= 0 && db > model::kSilenceDb)
            db = std::clamp(db + node.modOffset(node.modVolume, i), model::kSilenceDb, kMixMaxDb);
        PanSettings panSettings = node.panSettings;
        panSettings.pan = panCurve ? node.autoPan.at(song, i) : node.pan;
        if (node.modPan >= 0)
            panSettings.pan =
                std::clamp(panSettings.pan + node.modOffset(node.modPan, i), -100., 100.);
        if (node.autoWidth.active() && !node.holdWidth)
            panSettings.width = node.autoWidth.at(song, i);
        if (node.modWidth >= 0)
            panSettings.width =
                std::clamp(panSettings.width + node.modOffset(node.modWidth, i), -100., 100.);
        if (node.autoPanLeft.active() && !node.holdPanLeft)
            panSettings.left = node.autoPanLeft.at(song, i);
        if (node.autoPanRight.active() && !node.holdPanRight)
            panSettings.right = node.autoPanRight.at(song, i);
        if (node.autoPanBoost.active() && !node.holdPanBoost)
            panSettings.law.boost = node.autoPanBoost.at(song, i) >= .5;
        const PanMatrix& panTarget = node.panCache.at(panSettings);
        bool ownMuted = node.autoMute.active() ? node.autoMute.at(song, i) >= .5 : node.mute;
        node.vcas.evaluate(song, i, db, ownMuted);
        if (!node.vcas.empty()) db = std::min(db, model::kFaderCeilingDb);
        const bool muted = node.soloSilenced || ownMuted;
        const double g = volumeCurve || node.modVolume >= 0 || !node.vcas.empty()
                             ? stripGain(node.master, db)
                             : node.staticGain;
        node.fader.set(g, panTarget, muted, automated, smooth);
        if (keyed) node.keyFader.set(g, panTarget, ownMuted, automated, smooth);
    };

    StripMeter meter;
    const bool metered = node.meterSlot != 0xffff;
    const auto render = [&](std::uint32_t first, std::uint32_t end,
                            const FaderControl::Level& level) {
        for (auto i = first; i < end; ++i) {
            const float l = node.sum.l[i], r = node.sum.r[i];
            const FaderControl::Level key = keyed ? node.keyFader.next() : FaderControl::Level{};
            if (node.postLinked) {
                node.postLink.l[i] = l * static_cast<float>(key.gain);
                node.postLink.r[i] = r * static_cast<float>(key.gain);
                if (postItems) {
                    node.postLink.l[i] += node.items.l[i] * static_cast<float>(key.gate);
                    node.postLink.r[i] += node.items.r[i] * static_cast<float>(key.gate);
                }
            }
            if (node.master) {
                // A balance (pan mode, 0 dB law): one gain per side. Items on
                // the master are already mixed, so only the mute ramps them.
                const auto balance = [&](Stereo& out, const FaderControl::Level& f) {
                    out.l[i] = l * static_cast<float>(f.gain * f.pan.ll);
                    out.r[i] = r * static_cast<float>(f.gain * f.pan.rr);
                    if (&out == &node.post && node.postItems) {
                        node.mix.l[i] = out.l[i];
                        node.mix.r[i] = out.r[i];
                    }
                    if (postItems) {
                        out.l[i] += node.items.l[i] * static_cast<float>(f.gate);
                        out.r[i] += node.items.r[i] * static_cast<float>(f.gate);
                    }
                };
                balance(node.post, level);
                if (node.postKeyed) balance(node.postKey, key);
                if (metered) meter.add(double(node.post.l[i]), double(node.post.r[i]));
            } else {
                double pl, pr;
                applyPan(level.pan, l, r, pl, pr);
                node.post.l[i] = static_cast<float>(pl);
                node.post.r[i] = static_cast<float>(pr);
                if (metered) meter.add(pl * level.gain, pr * level.gain);
                if (node.postKeyed) {
                    applyPan(key.pan, l, r, pl, pr);
                    node.keyEncoder.sample(static_cast<float>(pl), static_cast<float>(pr),
                                           node.postKey.l[i], node.postKey.r[i], key.gain);
                }
            }
        }
        if (!node.master)
            node.encoder.process(node.post.l.data() + first, node.post.r.data() + first,
                                 end - first, level.gain);
    };
    // A mute curve changes the gate without disabling smoothing of the gain.
    node.fader.run(n, automated || node.autoMute.active() || !node.vcas.empty(), update, render);
    if (metered) meter.publish(node);
}

void sendFader(Node& node, Edge& e, SongClock song, std::uint32_t n,
               std::uint32_t smooth) SUPPLE_RT {
    const Stereo& input = e.tap == model::Tap::PreFx ? node.preFx : node.preFader;
    const bool post = e.tap == model::Tap::PostFader;
    const bool volumeCurve = e.volumeCurve(), panCurve = e.panCurve();
    const bool stripVolumeCurve = e.stripVolumeCurve(), stripPanCurve = e.stripPanCurve();
    // What modulates the source's fader and pan moves a send that takes them.
    const bool sourceMoves = post && (stripVolumeCurve || node.modVolume >= 0 || !e.vcas.empty());
    const int modPan = e.followPan && !panCurve ? node.modPan : -1;
    const int modWidth = e.followPan ? node.modWidth : -1;
    const bool automated = volumeCurve || panCurve || e.modVolume >= 0 ||
                           (post && (stripVolumeCurve || e.vcas.automated())) ||
                           (e.followPan && stripPanCurve) || e.extraPanCurve() ||
                           ((post || e.followPan) && !node.mixMods.empty());
    LevelMark mark;
    e.addTo(mark);
    mark.add(node.modSet(e.modVolume)).add(node.modSet(modPan)).add(node.modSet(modWidth));
    if (post) {
        mark.add(node.volumeDb).add(e.stripVolume.mark(stripVolumeCurve));
        mark.add(node.modSet(node.modVolume));
        e.vcas.addTo(mark);
    }
    e.fader.follow(mark, smooth);
    const auto update = [&](std::uint32_t i) {
        double sourceDb = stripVolumeCurve ? e.stripVolume.at(song, i) : node.volumeDb;
        bool sourceMute = e.stripMute.active() ? e.stripMute.at(song, i) >= .5 : node.mute;
        if (post) {
            if (node.modVolume >= 0 && sourceDb > model::kSilenceDb)
                sourceDb = std::clamp(sourceDb + node.modOffset(node.modVolume, i),
                                      model::kSilenceDb, kMixMaxDb);
            e.vcas.evaluate(song, i, sourceDb, sourceMute);
            // A post-fader send starts from the member's applied level;
            // attenuation cannot recover gain beyond the member's ceiling.
            if (!e.vcas.empty()) sourceDb = std::min(sourceDb, model::kFaderCeilingDb);
        }
        double routeDb = volumeCurve ? e.autoVolume.at(song, i) : e.volumeDb;
        if (e.modVolume >= 0 && routeDb > model::kSilenceDb)
            routeDb =
                std::clamp(routeDb + node.modOffset(e.modVolume, i), model::kSilenceDb, kMixMaxDb);
        const double sourcePan = stripPanCurve ? e.stripPan.at(song, i) : node.pan;
        double pan = panCurve ? e.autoPan.at(song, i) : e.followPan ? sourcePan : e.pan;
        if (modPan >= 0) pan = std::clamp(pan + node.modOffset(modPan, i), -100., 100.);
        const bool muted = node.soloSilenced || (post && sourceMute) ||
                           (e.autoMute.active() ? e.autoMute.at(song, i) >= .5 : e.muted);
        // -inf plus a send boost remains -inf.
        const double db = (routeDb <= model::kSilenceDb || (post && sourceDb <= model::kSilenceDb))
                              ? model::kSilenceDb
                              : routeDb + (post ? sourceDb : 0);
        const double g = volumeCurve || e.modVolume >= 0 || sourceMoves
                             ? db <= model::kSilenceDb ? 0.0 : console9::faderGain(db)
                             : e.staticGain;
        // A following send takes the strip's mode, positions and law (ADR-0019).
        PanSettings panSettings = e.panSettings(pan, song, i);
        if (modWidth >= 0)
            panSettings.width =
                std::clamp(panSettings.width + node.modOffset(modWidth, i), -100., 100.);
        const PanMatrix& panTarget = e.panCache.at(panSettings);
        e.fader.set(g, panTarget, muted, automated, smooth);
    };
    const auto render = [&](std::uint32_t first, std::uint32_t end,
                            const FaderControl::Level& level) {
        // A rack input is a linear tap with route controls and no console.
        const double scale = e.rackIn >= 0 ? std::clamp(level.gain, 0., 4.) : 1.;
        for (auto i = first; i < end; ++i) {
            float l = input.l[i], r = input.r[i];
            if (e.mono) l = r = .5f * (l + r);
            if (e.invert) {
                l = -l;
                r = -r;
            }
            double pl, pr;
            applyPan(level.pan, l, r, pl, pr);
            e.encoded.l[i] = static_cast<float>(pl * scale);
            e.encoded.r[i] = static_cast<float>(pr * scale);
        }
        if (e.rackIn < 0)
            e.encoder.process(e.encoded.l.data() + first, e.encoded.r.data() + first, end - first,
                              level.gain);
    };
    e.fader.run(
        n, automated || e.autoMute.active() || (post && (e.stripMute.active() || !e.vcas.empty())),
        update, render);
    // The channel map moves the encoded channels, after the pan.
    if (e.mapped)
        for (std::uint32_t i = 0; i < n; ++i) e.applyMap(e.encoded.l[i], e.encoded.r[i]);
}

// The level of a send's links (Edge::auxLinks): the route's own, and silent where the source is
// silenced by a solo, as the main pair of a send is.
void sendLinks(Node& node, Edge& e, SongClock song, std::uint32_t n,
               std::uint32_t smooth) SUPPLE_RT {
    const bool volumeCurve = e.volumeCurve();
    const bool automated = volumeCurve || e.modVolume >= 0;
    LevelMark mark;
    mark.add(e.volumeDb).add(e.autoVolume.mark(volumeCurve)).add(node.modSet(e.modVolume));
    e.linkFader.follow(mark, smooth);
    const auto update = [&](std::uint32_t i) SUPPLE_RT {
        double db = volumeCurve ? e.autoVolume.at(song, i) : e.volumeDb;
        if (e.modVolume >= 0 && db > model::kSilenceDb)
            db = std::clamp(db + node.modOffset(e.modVolume, i), model::kSilenceDb, kMixMaxDb);
        const bool muted =
            node.soloSilenced || (e.autoMute.active() ? e.autoMute.at(song, i) >= .5 : e.muted);
        e.linkFader.set(dbToGain(db), PanMatrix{}, muted, automated, smooth);
    };
    const auto render = [&](std::uint32_t first, std::uint32_t end,
                            const FaderControl::Level& level) SUPPLE_RT {
        std::fill(e.linkGain.begin() + first, e.linkGain.begin() + end,
                  static_cast<float>(level.gain));
    };
    e.linkFader.run(n, automated || e.autoMute.active(), update, render);
}

// A node's mixer targets (ADR-0096): at each grid point of the absolute
// 32-frame grid the interval's end becomes the route values read there
// (delivered one interval early), and each frame's offset is linear between
// the interval's start and end. A rack the other executor still owns holds:
// the end stays.
void fillMixMods(Plan& p, Node& node, std::int64_t grid, std::uint32_t n,
                 std::int64_t origin) SUPPLE_RT {
    if (node.mixMods.empty()) return;
    const auto phase = static_cast<std::uint32_t>(
        ((grid % kAutomationStep + origin % kAutomationStep) % kAutomationStep + kAutomationStep) %
        kAutomationStep);
    for (Node::MixMod& mm : node.mixMods) {
        mm.set = {};
        for (const std::uint32_t mi : mm.routes) {
            const ModEdge& me = p.modEdges[mi];
            if (me.enabled) mm.set.add(std::uint64_t{me.route.n}).add(me.depth);
        }
        for (std::uint32_t i = 0; i < n; ++i) {
            const std::uint32_t k = (phase + i) % kAutomationStep;
            const bool arrives = mm.arrives >= 0 && mm.arrives-- == 0;
            if (k == 0 || arrives) {
                bool held = false;
                double sum = 0.0;
                for (const std::uint32_t mi : mm.routes) {
                    const ModEdge& me = p.modEdges[mi];
                    held = held || p.nodes[me.from].rack->modStale;
                    if (me.enabled) sum += me.values[i] * me.depth;
                }
                if (k == 0) mm.prev = mm.next;
                if (!held) mm.next = sum;
                if (arrives) mm.prev = mm.next;
            }
            mm.offsets[i] = mm.prev + (mm.next - mm.prev) * double(k) / double(kAutomationStep);
        }
    }
    for (const Node::MixMod& mm : node.mixMods)
        if (mm.telemetry >= 0 && n > 0)
            p.modOffsets[static_cast<std::size_t>(mm.telemetry)].store(mm.offsets[n - 1],
                                                                       std::memory_order_relaxed);
}

// Behind a stage, or a parallel group, that is new in a chain that plays on: what it changes at its
// first frame is a step for what comes next.
void smoothBehind(const Plan& p, std::vector<Stage>& chain, std::vector<ChainStep>& end, Stage& st,
                  const ChainAudio& audio) SUPPLE_RT {
    if (st.group >= 0 && !st.groupEnd) return;
    Stage& first = st.group < 0 ? st : chain[static_cast<std::size_t>(st.group)];
    if (!std::exchange(first.arrives, false)) return;
    const std::size_t next = static_cast<std::size_t>(&st - chain.data()) + 1;
    auto& steps = next < chain.size() ? chain[next].steps : end;
    for (std::size_t c = 0; c < std::min(steps.size(), first.steps.size()); ++c)
        steps[c].tail.fade.add(first.steps[c].first - audio.channel(static_cast<int>(c))[0],
                               FadingStep::framesAt(p.rate));
}

// One block of a node.
class NodeBlock {
  public:
    NodeBlock(Plan& plan, Node& n_, std::int64_t at, std::uint32_t frames, const host::Transport& t,
              const void* owner) SUPPLE_RT : p(plan),
                                             node(n_),
                                             pos(at),
                                             song(plan.songAt(at, t.playing, n_.live)),
                                             n(frames),
                                             transport(t),
                                             self(owner) {}

    // False on a plug-in or a source that failed offline.
    bool run() SUPPLE_RT;
    void modulationIn() SUPPLE_RT;

  private:
    void sumInputs() SUPPLE_RT;
    const float* deviceChannel(const std::vector<int>& inputs, std::size_t k) const SUPPLE_RT;
    bool runInputFx() SUPPLE_RT;
    void hearDevice() SUPPLE_RT;
    void sumAuxLinks() SUPPLE_RT;
    void playItems() SUPPLE_RT;
    void silencePunch() SUPPLE_RT;
    void cutItems() SUPPLE_RT;
    void smoothItems() SUPPLE_RT;
    void trackMidi() SUPPLE_RT;
    void timelineMidi() SUPPLE_RT;
    template <class Send>
    void endEdited(const StreamPast& past, Send&& send) SUPPLE_RT;
    void songMidi() SUPPLE_RT;
    void putControlsBack() SUPPLE_RT;
    void deviceMidi() SUPPLE_RT;
    void playNoteTarget() SUPPLE_RT;
    void automate(Stage& st) SUPPLE_RT;
    void keyIn(Stage& st) SUPPLE_RT;
    bool runChain() SUPPLE_RT;
    void playPrint() SUPPLE_RT;

    Plan& p;
    Node& node;
    const std::int64_t pos;
    const SongClock song;
    const std::uint32_t n;
    const host::Transport& transport;
    const void* const self;
    bool hearInput = false;  // the device input is heard
    bool inputFx = false;    // the input chain ran, into inputBuf
    bool postItems = false;  // a master's items, joined after its plain stage
};

// Modulation routes in: this block's source values, delayed, every block (a
// key edge's delay keeps time the same way); then the mixer targets' offsets.
// A rack is a target too: its sends' levels.
void NodeBlock::modulationIn() SUPPLE_RT {
    for (std::size_t mi : node.modIn) {
        ModEdge& me = p.modEdges[mi];
        if (me.values.empty()) continue;  // inert
        const RackNode& rack = *p.nodes[me.from].rack;
        const auto& source = rack.modValues[static_cast<std::size_t>(
            me.modOut * rack::host::kModOutInputs + me.input)];
        me.delay.process(source.data(), me.values.data(), n);
    }
    fillMixMods(p, node, song.grid, n, time::samplesAt(p.startSeconds, p.rate));
}

// The inputs in their fixed order, each through its compensation delay.
void NodeBlock::sumInputs() SUPPLE_RT {
    node.sum.clear(n);
    for (std::size_t ei : node.in)
        if (p.edges[ei].stage < 0 && !p.edges[ei].auxOnly && !p.edges[ei].rackSend)
            addEdge(p, p.edges[ei], node.sum, song, n);
    node.goneEncoded[0].run(node.sum.l.data(), n);
    node.goneEncoded[1].run(node.sum.r.data(), n);
}

const float* NodeBlock::deviceChannel(const std::vector<int>& inputs,
                                      std::size_t k) const SUPPLE_RT {
    const int c = inputs[std::min(k, inputs.size() - 1)];
    return c >= 0 && static_cast<std::uint32_t>(c) < p.deviceInChannels ? p.deviceIn[c] : nullptr;
}

// Input FX: the armed record input through the input chain, every block
// (recorded whether or not it is heard; ADR-0014).
bool NodeBlock::runInputFx() SUPPLE_RT {
    const bool rackFx = node.recordRack && !node.inputChain.empty();
    inputFx = rackFx || (!node.recordInputs.empty() && p.deviceIn);
    if (!inputFx) {
        skipModulation(node.inputChain, n);
        return true;
    }
    const ChainAudio all{node.inputBuf, node.inputMore};
    if (rackFx)
        node.inputBuf.copyFrom(node.sum, n);
    else
        for (int c = 0; c < all.channels(); ++c) {
            const float* x = deviceChannel(node.recordInputs, static_cast<std::size_t>(c));
            if (x)
                std::copy_n(x, n, all.channel(c));
            else
                std::fill_n(all.channel(c), n, 0.0f);
        }
    // Channels no pin reaches run beside the chain.
    const bool beside = !node.inputMoreDelay.empty();
    const ChainAudio audio{node.inputBuf, beside ? decltype(all.more){} : all.more};
    for (Stage& st : node.inputChain) {
        st.blockEvents.clear();
        automate(st);
        smoothBefore(node.inputChain, st, audio, n);
        enterGroup(node.inputChain, st, audio, n);
        if (st.keyed) {
            clearKey(st, n);
            addKeyPins(st, audio, n);
        }
        if (!runChainStage(p, node.inputChain, st, audio, n, transport, song, self)) return false;
        smoothBehind(p, node.inputChain, node.inputEnd, st, audio);
    }
    smoothSteps(node.inputEnd, audio, n);
    if (beside)
        for (std::size_t c = 0; c < node.inputMore.size(); ++c)
            node.inputMoreDelay[c].process(node.inputMore[c].data(), n);
    if (rackFx) node.sum.copyFrom(node.inputBuf, n);
    return true;
}

// The monitored device input, through the input chain where it ran.
void NodeBlock::hearDevice() SUPPLE_RT {
    if (!hearInput || node.monitorInputs.empty() || !p.deviceIn) return;
    const float* l = inputFx ? node.inputBuf.l.data() : deviceChannel(node.monitorInputs, 0);
    const float* r = inputFx ? node.inputBuf.r.data() : deviceChannel(node.monitorInputs, 1);
    if (l)
        for (std::uint32_t i = 0; i < n; ++i) node.sum.l[i] += l[i];
    if (r)
        for (std::uint32_t i = 0; i < n; ++i) node.sum.r[i] += r[i];
}

// The links into the strip, after the decode.
void NodeBlock::sumAuxLinks() SUPPLE_RT {
    for (auto& a : node.aux) std::fill_n(a.begin(), n, 0.0f);
    for (std::size_t ei : node.in)
        if (Edge& e = p.edges[ei]; e.stage < 0)
            for (Edge::AuxLink& link : e.auxLinks) addLink(p, e, link, node.channel(link.to), n);
    for (std::size_t c = 0; c < node.gone.size(); ++c)
        node.gone[c].run(node.channel(static_cast<int>(c)), n);
}

// The audio items and launched clips, before the chain (not when stopped); a
// master's into its own buffer.
void NodeBlock::playItems() SUPPLE_RT {
    postItems = node.postItems &&
                (node.hasItems() || node.itemSteps[0].running() || node.itemSteps[1].running());
    if (postItems) node.items.clear(n);
    Stereo& itemsInto = postItems ? node.items : node.sum;
    // The clip launcher (ADR-0097): its audio, and how much of the
    // arrangement plays (null: all of it).
    if (transport.playing)
        launchAudio(p, node, itemsInto, pos, n);
    else
        node.arrangementGain = nullptr;
    if (const float* g = node.arrangementGain) {
        node.launchBuf.clear(n);
        bool any = false;
        for (std::uint32_t i = 0; i < n && !any; ++i) any = g[i] != 0.0f;
        // Silent while a launched clip holds the track, a stretch converter
        // still runs every quantum, its output unused: skipped quanta would
        // leave its history behind the song, and it refuses to jump when the
        // arrangement returns. Those playRateClip runs: the clip's own, and
        // the previous plan's while it is read, until the switch and through
        // its crossfade (after a switch to tape).
        const auto converts = [&](const Clip& c) {
            const RateClipState* s = p.rateEnabled ? c.rateState.get() : nullptr;
            return s &&
                   (s->preserve || (s->previous && s->previous->preserve &&
                                    pos - c.deviceShift < p.rateSwitchDevice + p.smoothFrames));
        };
        for (Clip& c : node.clips)
            if ((any || converts(c)) && transport.playing && c.takeChain < 0)
                playClip(p, c, {node.launchBuf}, pos, n, 0, node.live);
        if (any)
            for (std::uint32_t i = 0; i < n; ++i) {
                itemsInto.l[i] += node.launchBuf.l[i] * g[i];
                itemsInto.r[i] += node.launchBuf.r[i] * g[i];
            }
    } else {
        for (Clip& c : node.clips)
            if (transport.playing && c.takeChain < 0)
                playClip(p, c, {itemsInto}, pos, n, 0, node.live);
    }
}

// A recording master's items are silent in the punch range (ADR-0056).
void NodeBlock::silencePunch() SUPPLE_RT {
    if (!postItems || node.silent == SilentSpan{}) return;
    for (std::uint32_t i = 0; i < n; ++i) {
        const double at = mappedAt(p, node.live, pos + i, node.itemShift) - double(node.itemShift);
        const double gain = node.silent.gainAt(at);
        if (gain == 1) continue;
        node.items.l[i] = static_cast<float>(double(node.items.l[i]) * gain);
        node.items.r[i] = static_cast<float>(double(node.items.r[i]) * gain);
    }
}

// Where monitored input is heard with them, the items fade at a cut on their
// own: a master's in their buffer, a channel's as what they added to the sum.
void NodeBlock::cutItems() SUPPLE_RT {
    const bool here = node.cutsItems;
    const CutWindow* const cut = p.cutAt(node);
    if (!here && !cut) {
        node.itemTails = {};
        return;
    }
    if (node.postItems && !postItems) return;
    const auto fade = [&](std::vector<float>& x, const std::vector<float>* under,
                          CutTail& tail) SUPPLE_RT {
        const auto below = [under](std::uint32_t i)
                               SUPPLE_RT { return under ? (*under)[i] : 0.0f; };
        if (cut)
            for (std::uint32_t i = 0; i < n; ++i)
                x[i] = below(i) + tail.at(*cut, i, x[i] - below(i), node.itemShift, here);
        else
            tail.passed(x[n - 1] - below(n - 1));
        tail.departing.run(x.data(), n);
    };
    Stereo& into = postItems ? node.items : node.sum;
    fade(into.l, postItems ? nullptr : &node.preFx.l, node.itemTails[0]);
    fade(into.r, postItems ? nullptr : &node.preFx.r, node.itemTails[1]);
}

// Where a new plan changed what plays: a master's items in their buffer, a channel's as what they
// added to the sum.
void NodeBlock::smoothItems() SUPPLE_RT {
    if (node.postItems && !postItems) return;
    Stereo& into = postItems ? node.items : node.sum;
    node.itemSteps[0].run(into.l.data(), n, postItems ? nullptr : node.preFx.l.data());
    node.itemSteps[1].run(into.r.data(), n, postItems ? nullptr : node.preFx.r.data());
}

// This block's events in the track's MIDI stream and on its bus. Notes still
// held at a loop wrap end first, at the start of the block after it.
void NodeBlock::trackMidi() SUPPLE_RT {
    for (Stage& st : node.chain) st.blockEvents.clear();
    // The MIDI bus (ADR-0068): which note-output plug-ins run, and the
    // releases of what no longer reaches a stage.
    const bool plays = transport.playing && !node.chasing.due;
    node.chasing.began = !plays;
    const bool preFxTarget = beginMidiBus(node, self, plays);
    const bool wrapped = std::exchange(node.releaseHeld, false);
    const bool cut = std::exchange(node.releaseSong, false);
    if (wrapped || cut) {
        node.midiReleaseTimeline = true;
        if (node.noteTarget >= 0)
            releaseVoices(node.chain[static_cast<std::size_t>(node.noteTarget)], false);
    } else if (node.noteTarget >= 0) {
        releaseVoices(node.chain[static_cast<std::size_t>(node.noteTarget)], true, true,
                      static_cast<std::int64_t>(mappedAt(p, node.live, pos, node.timelineShift)));
    }
    beginTrackMidi(node, transport.playing, hearInput);
    node.controls.hear(hearInput && node.midiIn.has_value(), node.midiLeft);
    leaveSends(p, node, cut);
    if (cut) putControlsBack();
    timelineMidi();
    deviceMidi();
    addRackMidi(p, node, pos, n, transport.playing);
    tellJoined(p, node, pos);
    finishTrackMidi(node);
    fillMidiBus(node);
    if (node.noteTarget >= 0 && preFxTarget) playNoteTarget();
}

// After a cut the strip's plug-ins play through: the controllers the song
// moved, where the player has them.
void NodeBlock::putControlsBack() SUPPLE_RT {
    auto& target = node.midiStage.blockEvents;
    node.controls.putBack(
        [&](std::uint8_t status, std::uint8_t data1, std::uint8_t data2, bool songs) SUPPLE_RT {
            if (target.size() == target.capacity()) return;
            host::Event e;
            e.kind = host::Event::Kind::Midi;
            e.noteId = songs ? kSongsController : kPlayersController;
            e.channel = static_cast<std::int16_t>(status & 0x0f);
            e.midi[0] = status;
            e.midi[1] = data1;
            e.midi[2] = data2;
            markChased(e, kBeforeStart);
            target.push_back(e);
        });
}

// What the song plays here, its controllers told from the player's (addRackMidi notes both).
void NodeBlock::timelineMidi() SUPPLE_RT {
    const std::size_t before = node.midiStage.blockEvents.size();
    node.chasing.player = &node.controls;
    node.ownControls.begin(node.chasing, before);
    songMidi();
    for (std::size_t i = before; i < node.midiStage.blockEvents.size(); ++i) {
        auto& e = node.midiStage.blockEvents[i];
        if (e.kind == host::Event::Kind::Midi && e.noteId == kPlayersController)
            e.noteId = kSongsController;
    }
}

// The song's notes that the stream holds and that an edit has ended behind the playhead: `past` is
// what the song holds there now.
template <class Send>
void NodeBlock::endEdited(const StreamPast& past, Send&& send) SUPPLE_RT {
    const auto over = [&](const HeldVoice& v) SUPPLE_RT { return !past.plays(v.sourceId); };
    auto& voices = node.midiStage.voices;
    for (const HeldVoice& v : voices) {
        if (!over(v)) continue;
        host::Event off;
        off.kind = host::Event::Kind::NoteOff;
        off.noteId = v.sourceId;
        off.port = v.port;
        off.channel = v.channel;
        off.key = v.key;
        send(off);
    }
    std::erase_if(voices, over);
}

// The timeline's notes, or the launched clip's.
void NodeBlock::songMidi() SUPPLE_RT {
    if (!transport.playing) {  // its notes have ended: playing on is a start
        node.chasing.due = true;
        return;
    }
    const auto send = [&](const host::Event& e) SUPPLE_RT {
        auto& target = node.midiStage.blockEvents;
        if (target.size() == target.capacity()) return;  // never allocate here
        target.push_back(e);
        node.chasing.hear(e);
    };
    node.past.mend(
        node.chasing,
        [&](StreamPast& past) SUPPLE_RT {
            ownPast(p, node, pos, past);
            endEdited(past, send);
        },
        send);
    // While a clip holds the track, its timeline notes pass unplayed.
    const bool arrangementMidi = node.launch.now.kind == LaunchState::Kind::Arrangement;
    if (p.rateEnabled) {
        if (arrangementMidi)
            rateEvents(p, node.live, streamOf(node), node.midiStage, pos, n, node.timelineShift);
        else
            rateLaunchMidi(p, node, pos, n);  // the clip's, by the rate timeline
        return;
    }
    const std::int64_t at = p.clockAt(pos, node.timelineShift, node.live);
    if (arrangementMidi && node.chasing.due)
        streamOf(node).start(node.nextEvent, double(at), 0, send);
    while (node.nextEvent < node.events.size() && node.events[node.nextEvent].sample < at + n) {
        const TimedEvent& te = node.events[node.nextEvent++];
        if (!arrangementMidi) continue;
        host::Event e = te.event;
        e.time = static_cast<std::uint32_t>(std::max<std::int64_t>(0, te.sample - at));
        send(e);
    }
    launchMidi(p, node, pos, n);
}

// Live MIDI from the device, playing or not, after timeline MIDI at the
// same frame; not counted as held (a loop wrap does not cut what the
// performer holds).
void NodeBlock::deviceMidi() SUPPLE_RT {
    if (!hearInput || !node.midiIn || p.deviceMidi.empty()) return;
    auto& target = node.midiStage.blockEvents;
    const std::size_t before = target.size();
    for (const MidiInputEvent& ev : p.deviceMidi) {
        if (ev.frame < p.deviceMidiOffset) continue;
        if (ev.frame >= p.deviceMidiOffset + n || target.size() >= target.capacity()) break;
        std::uint8_t m[3];
        if (!routeMidi(ev, node.midiIn->ports, node.midiIn->fromChannel, node.midiIn->toChannel, m))
            continue;
        host::Event e;
        e.time = ev.frame - p.deviceMidiOffset;
        e.channel = static_cast<std::int16_t>(m[0] & 0x0f);
        const int kind = m[0] & 0xf0;
        if (kind == 0x90 && m[2] > 0) {
            e.kind = host::Event::Kind::NoteOn;
            e.key = static_cast<std::int16_t>(m[1]);
            e.velocity = m[2] / 127.0;
        } else if (kind == 0x80 || kind == 0x90) {
            e.kind = host::Event::Kind::NoteOff;
            e.key = static_cast<std::int16_t>(m[1]);
            e.velocity = m[2] / 127.0;
        } else {
            e.kind = host::Event::Kind::Midi;
            std::copy_n(m, 3, e.midi);
            e.noteId = kPlayersController;
        }
        target.push_back(e);
    }
    if (target.size() > before) sortEventsByTime(target, &node.midiSortScratch);
}

// The pre-FX stream plays the note target under its own ids: item notes'
// compiled ids, keys by tuple, routed notes past kRoutedNoteBase.
void NodeBlock::playNoteTarget() SUPPLE_RT {
    auto& target = node.chain[static_cast<std::size_t>(node.noteTarget)];
    if (stageQuarantined(target)) return;
    for (std::size_t i = 0; i < node.midiPreFx.size(); ++i) {
        const auto id = node.midiInstrument[i];
        if (id == kSendsController || id == kNotTargetNote) continue;  // the sends' alone
        auto event = node.midiPreFx[i];
        if (streamHolds(event) && !target.joins) continue;
        event.noteId = id;
        if (target.blockEvents.size() < target.blockEvents.capacity())
            target.blockEvents.push_back(event);
        else
            ++target.voiceDropped;
    }
}

// Plug-in parameter automation, then modulation.
void NodeBlock::automate(Stage& st) SUPPLE_RT {
    automateStage(st, song, n, time::samplesAt(p.startSeconds, p.rate), &p, nullptr,
                  &node.midiSortScratch);
    modulateStage(p, st, song, n, time::samplesAt(p.startSeconds, p.rate), self,
                  &node.midiSortScratch);
}

// A keyed stage's key.
void NodeBlock::keyIn(Stage& st) SUPPLE_RT {
    const int stageIndex = static_cast<int>(&st - node.chain.data());
    clearKey(st, n);
    for (std::size_t ei : node.in)
        if (Edge& e = p.edges[ei]; e.stage == stageIndex) {
            addEdge(p, e, st.key, song, n);
            if (e.auxLinks.empty()) continue;
            for (std::uint32_t i = 0; i < n; ++i)
                e.linkGain[i] = static_cast<float>(keyLevel(e, song, i));
            for (Edge::AuxLink& link : e.auxLinks) addLink(p, e, link, st.keyChannel(link.to), n);
        }
    for (std::size_t c = 0; c < st.keyGone.size(); ++c)
        st.keyGone[c].run(st.keyChannel(static_cast<int>(c)), n);
    addKeyPins(st, node.audio(), n);  // track channels into the detector (a key on 3/4)
}

// The FX chain, in place on `sum`; the MIDI bus through it.
bool NodeBlock::runChain() SUPPLE_RT {
    for (Stage& st : node.chain) {
        feedMidiBus(node, st, static_cast<std::size_t>(&st - node.chain.data()));
        smoothBefore(node.chain, st, node.audio(), n);
        enterGroup(node.chain, st, node.audio(), n);
        // Its key first, every block (the key edges' delay lines and
        // automation keep time even while the stage is bypassed).
        if (st.keyed) keyIn(st);
        if (!runChainStage(p, node.chain, st, node.audio(), n, transport, song, self)) return false;
        smoothBehind(p, node.chain, node.chainEnd, st, node.audio());
        stageMidiBus(node, st);
    }
    smoothSteps(node.chainEnd, node.audio(), n);
    finishMidiBus(node);
    for (std::size_t k = 0; k < node.chain.size(); ++k) {
        Stage& st = node.chain[k];
        if (static_cast<int>(k) == node.noteTarget)
            trackVoices(st, true);
        else if (st.instance && st.instance->acceptsNotes())
            trackVoices(st, false);  // the bus's other listeners
    }
    return true;
}

// A frozen track's print in place of its chain, and a clip still fading out
// after the freeze. What went into the chain is in the second half of the
// print's channels, where something takes it.
void NodeBlock::playPrint() SUPPLE_RT {
    const SourceAudio& print = *node.frozenAudio;
    const std::size_t channels = 2 + static_cast<std::size_t>(node.auxCount);
    for (std::size_t c = 0; c < print.channels(); ++c) {
        const bool tapped = c >= channels;
        const std::int64_t behind = node.timelineShift + (tapped ? 0 : node.latChain);
        float* const out = tapped ? node.beforeFx(c - channels) : node.channel(static_cast<int>(c));
        if (!out) continue;
        std::fill_n(out, n, 0.f);
        if (!transport.playing) continue;
        const auto copy = [&](std::int64_t first, std::uint32_t at, std::uint32_t count) SUPPLE_RT {
            const std::int64_t end = std::min(first + count, print.frames());
            for (std::int64_t frame = std::max<std::int64_t>(first, 0); frame < end;) {
                const auto run = print.run(c, frame, p.diskMiss);
                const std::int64_t to = std::min(end, run.to);
                if (run.data)
                    std::copy(run.data + (frame - run.from), run.data + (to - run.from),
                              out + at + (frame - first));
                frame = to;
            }
        };
        const auto place = [&](std::uint32_t i) SUPPLE_RT {
            return std::llround(p.printFrame(pos + i, behind, node.live));
        };
        if (!p.rateEnabled) {
            copy(place(0), 0, n);
            continue;
        }
        // A track is frozen at a playrate of 1. A glide to it may still be under way, and leaves
        // the song between two samples: each frame plays the nearest one.
        for (std::uint32_t from = 0; from < n;) {
            const std::int64_t first = place(from);
            std::uint32_t to = from + 1;
            while (to < n && place(to) == first + (to - from)) ++to;
            copy(first, from, to - from);
            from = to;
        }
    }
    if (transport.playing) retiringIntoPrint(p, node, pos, n);  // after a freeze
}

bool NodeBlock::run() SUPPLE_RT {
    forEachStage(node, [](Stage& st) {
        st.outEvents.clear();
        st.sourceIds.clear();
        st.releases = 0;
        st.processed = false;
    });
    sumInputs();
    // Monitored device input enters with the inputs; auto
    // monitoring plays the timeline instead while playing without recording.
    // Device state belongs to the callback; renderer-only nodes have no
    // monitored inputs and must not read it concurrently with liveRender().
    hearInput = (!node.monitorInputs.empty() || node.midiIn.has_value()) &&
                (!node.tapeAuto || !transport.playing || p.deviceRecording);
    if (!runInputFx()) return false;
    hearDevice();
    if (node.decodeInput) node.decoder.process(node.sum.l.data(), node.sum.r.data(), n);
    // Rack sends (ADR-0062): never encoded, so added after the decode, each
    // through its compensation delay.
    for (std::size_t ei : node.in)
        if (p.edges[ei].rackSend) addEdge(p, p.edges[ei], node.sum, song, n);
    sumAuxLinks();
    node.preFx.copyFrom(node.sum, n);  // what the items lie over, until they are all there
    if (node.recordRack) node.rackInput.copyFrom(node.sum, n);
    playItems();
    // Takes with chains or envelopes: through their chains, into the sum.
    for (TakeChain& tc : node.takeChains)
        if (!processTake(p, node, tc, pos, n, transport, self)) return false;
    silencePunch();
    smoothItems();
    cutItems();
    if (!node.postItems) node.preFx.copyFrom(node.sum, n);
    for (std::size_t c = 0; c < node.preFxMore.size(); ++c)
        std::copy_n(node.aux[c].begin(), n, node.preFxMore[c].begin());
    trackMidi();
    for (Stage& st : node.chain) automate(st);
    if (!runChain()) return false;
    // Polarity and mono (docs/specs/session-model.md), on the main pair after
    // the chain: before the fader and the console encode, as the pre-fader
    // taps hear it.
    if (node.frozenAudio) {
        playPrint();
    } else {
        node.utility.set(node.phaseInvert, node.mono, p.smoothFrames);
        if (!node.utility.transparent())
            node.utility.process(node.sum.l.data(), node.sum.r.data(), n);
    }
    const std::size_t channels = node.printSteps.size() / 2;
    for (std::size_t c = 0; c < channels; ++c) {
        node.printSteps[c].run(node.channel(static_cast<int>(c)), n);
        if (float* const tap = node.frozenAudio ? node.beforeFx(c) : nullptr)
            node.printSteps[channels + c].run(tap, n);
    }
    node.preFader.copyFrom(node.sum, n);
    stripFader(node, song, n, p.smoothFrames, postItems);
    if (node.master && n > 0) node.played = {node.post.l[n - 1], node.post.r[n - 1]};
    // Independent encoders run at the source, before PDC and frontier publication.
    for (std::size_t ei : node.out) {
        Edge& e = p.edges[ei];
        if (e.encode) sendFader(node, e, song, n, p.smoothFrames);
        if (!e.auxLinks.empty()) sendLinks(node, e, song, n, p.smoothFrames);
    }
    if (p.rateEnabled)
        for (const auto& clip : node.clips)
            if (clip.rateState && (clip.rateState->failed ||
                                   (clip.rateState->previous && clip.rateState->previous->failed)))
                return false;
    return true;
}

// A block in which it stays as it is: it brings nothing, and has nothing to report.
void waitNode(Plan& p, Node& node, std::uint32_t n) SUPPLE_RT {
    forEachStage(node, [](Stage& st) SUPPLE_RT { st.outEvents.clear(); });
    for (auto* stream : {&node.midiPreFx, &node.midiPostFx}) stream->clear();
    for (auto* origins : {&node.midiPreTimeline, &node.midiPostTimeline}) origins->clear();
    node.routedMidi.clear();
    for (float* level : {node.meterPeak, node.meterSumSq}) std::fill_n(level, 2, 0.0f);
    if (node.rack) waitRack(p, node, n);
}

}  // namespace

bool processNode(Plan& p, std::size_t index, std::int64_t pos, std::uint32_t n,
                 const host::Transport& transport, const void* self) SUPPLE_RT {
    // ADR-0012: FTZ/DAZ for the whole node, on whichever thread runs it; the
    // thread's own MXCSR is back when the node returns.
    dsp::DenormalGuard denormals;
    Node& node = p.nodes[index];
    if (p.waitsForPlace(node)) {
        waitNode(p, node, n);
        return true;
    }
    node.holds = node.heard ? Node::Holds::Heard : Node::Holds::Song;
    NodeBlock block(p, node, pos, n, transport, self);
    block.modulationIn();
    if (node.rack) return processRack(p, node, pos, n, transport, self);
    return block.run();
}

namespace {

// After a block of the nodes of `cls`.
void countStanding(Plan& p, NodeClass cls, std::uint32_t n, bool playing) SUPPLE_RT {
    for (const bool live : {false, true})
        if (inClass(cls, live)) {
            auto& stood = p.stood[live ? 1 : 0];
            stood = playing ? 0 : stood + n;
            p.ran[live ? 1 : 0] = true;
        }
}

}  // namespace

bool processBlock(Plan& p, std::int64_t pos, std::uint32_t n, bool playing,
                  const LoopRange* loop) SUPPLE_RT {
    const ReadSection reading(p.streams.reader.get());
    prepareRateWindow(p, pos, n, NodeClass::All, loop);
    syncMix(p, NodeClass::All);
    host::Transport transport = transportAt(p, pos, loop);
    transport.playing = playing;
    for (std::size_t i = 0; i < p.nodes.size(); ++i)
        if (!processNode(p, i, pos, n, transport, nullptr)) return false;
    countStanding(p, NodeClass::All, n, playing);
    return true;
}

namespace {

struct BlockRun {
    Plan* plan;
    std::int64_t pos;
    std::uint32_t frames;
    const host::Transport* transport;
    const std::vector<std::size_t>* nodes = nullptr;  // task -> node; null: identity
    const void* self = nullptr;
    std::atomic<bool> ok{true};
};

void runNode(void* ctx, std::uint32_t task) SUPPLE_RT {
    auto* b = static_cast<BlockRun*>(ctx);
    const std::size_t index = b->nodes ? (*b->nodes)[task] : task;
    if (!processNode(*b->plan, index, b->pos, b->frames, *b->transport, b->self))
        b->ok.store(false, std::memory_order_relaxed);
}

}  // namespace

bool processCallbackBlock(LiveWorkers* workers, Plan& p, std::int64_t pos, std::uint32_t n,
                          bool playing, bool split, const void* self, const LoopRange* loop,
                          std::int64_t* catchesUp) SUPPLE_RT {
    const ReadSection reading(p.streams.reader.get());
    prepareRateWindow(p, pos, n, split ? NodeClass::Live : NodeClass::All, loop);
    syncMix(p, split ? NodeClass::Live : NodeClass::All);
    host::Transport transport = transportAt(p, pos, loop, split);
    transport.playing = playing;
    if (playing && catchesUp)
        shareCatchUp(p, split ? NodeClass::Live : NodeClass::All, pos, *catchesUp);
    BlockRun run{&p, pos, n, &transport, split ? &p.liveNodes : nullptr, self};
    TaskGraph& graph = split ? *p.liveGraph : *p.graph;
    if (workers)
        workers->run(graph, &runNode, &run);
    else
        for (std::uint32_t i = 0; i < graph.size(); ++i) runNode(&run, i);
    countStanding(p, split ? NodeClass::Live : NodeClass::All, n, playing);
    return run.ok.load(std::memory_order_relaxed);
}

bool processRendererBlock(Workers* workers, Plan& p, std::int64_t pos, std::uint32_t n,
                          const void* self, const LoopRange* loop, bool playing) {
    const ReadSection reading(p.streams.reader.get());
    prepareRateWindow(p, pos, n, NodeClass::Rendered, loop);
    syncMix(p, NodeClass::Rendered);
    host::Transport transport = transportAt(p, pos, loop);
    transport.playing = playing;
    if (!workers || workers->helpers() == 0) {
        bool ok = true;
        for (std::size_t i : p.rendererNodes) ok = processNode(p, i, pos, n, transport, self) && ok;
        countStanding(p, NodeClass::Rendered, n, playing);
        return ok;
    }
    BlockRun run{&p, pos, n, &transport, &p.rendererNodes, self};
    workers->run(*p.rendererGraph, &runNode, &run);
    countStanding(p, NodeClass::Rendered, n, playing);
    return run.ok.load(std::memory_order_relaxed);
}

bool processBlockOn(Workers& workers, Plan& p, std::int64_t pos, std::uint32_t n,
                    const LoopRange* loop) {
    const ReadSection reading(p.streams.reader.get());
    prepareRateWindow(p, pos, n, NodeClass::All, loop);
    syncMix(p, NodeClass::All);
    const host::Transport transport = transportAt(p, pos, loop);
    BlockRun run{&p, pos, n, &transport, nullptr, nullptr};
    workers.run(*p.graph, &runNode, &run);
    countStanding(p, NodeClass::All, n, true);
    return run.ok.load(std::memory_order_relaxed);
}

}  // namespace supple::engine::detail
