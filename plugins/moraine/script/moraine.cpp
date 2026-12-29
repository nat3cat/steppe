// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio

#include <supple/script.h>

#include "../../common/script/blend.h"
#include "../../common/script/entry.h"
#include "../../common/script/gain_cache.h"
#include "../../common/script/hash.h"
#include "../../common/script/keyboard.h"
#include "../../common/script/lettering.h"
#include "../../common/script/note_name.h"
#include "../../common/script/sample_analysis.h"
#include "../../common/script/sample_region.h"
#include "../../common/script/voice_filter.h"

#include "surface.h"

#include "cloud.h"
#include "splice.h"

#include "note.h"

struct Moraine : Instrument {
    static constexpr Info info = {.name = "Moraine",
                                  .id = "com.suppleaudio.moraine",
                                  .vendor = "Supple Audio",
                                  .version = "1.0.0",
                                  .description =
                                      "Stereo sampler with waveform-matched stretching, granular "
                                      "chords, loop tuning and slice mapping.",
                                  .features = {"sampler", "granular", "stereo"},
                                  .channels = {2, 1},
                                  .voices = kVoices};

#include "bounds.h"
#include "controls.h"
#include "patches.h"

#include "panel.h"

#include "waveform.h"

#include "keys.h"
#include "transport.h"

#include "cuts.h"
#include "gestures.h"
#include "shortcuts.h"

    Array<Note, kVoices> note;
    GainCache amp;
    double silence = 0.0, meter = 0.0, heldL = 0.0, heldR = 0.0;
    int serial = 0, fileRevision = -1;
    Shared<double> peakL, peakR;
    SharedArray<int, kVoices> key;
    SharedArray<double, kVoices> weight, cursor;
    SharedArray<double, kVoices * kHeads> grains, light;

    void prepare() {
        silence = exp(-1.0 / (.00085 * sampleRate()));
        meter = exp(-1.0 / (.175 * sampleRate()));
        for (Note& n : note) n.env.setCurves(.21, .58);
    }
    void tail() {
        double frames = (.001 * release + .024) * sampleRate();
        if (once.on()) {
            // Reserve the longest one-shot allowed by bend or a clock route.
            const double span = engine.index() == 0 ? 64.0 * source.frames()
                                : timing.index() == 0
                                    ? 100.0 * source.frames()
                                    : exp2(timing.index() - 2.0) * 60.0 * sampleRate();
            frames = max(frames, span + .024 * sampleRate());
        }
        setTail(frames < 2147480000.0 ? ceilToInt(frames) : -1);
    }
    void update() {
        setBendRange(bend.index());
        for (Note& n : note) n.env.set(attack, decay, sustain, release);
        tail();
    }
    void noteNames(NoteNames& names) {
        if (map.index() == 0) {
            names.add(root.index(), "Root");
            return;
        }
        for (int i = 0; i < parts.index() && i + root.index() < 128; ++i)
            names.add(root.index() + i, format("Slice %d", i + 1));
    }
    void startVoice(int v) {
        Note& n = note[v];
        n.kind = engine.index();
        n.shot = once.on();
        n.revision = source.revision();
        n.piece = -1;
        n.weight = voiceVelocity(v);
        const bool slices = map.index() == 1;
        int from = inFrame(), to = outFrame();
        n.full = to - from;
        if (slices) {
            n.piece = voiceKey(v) - root.index();
            if (n.piece < 0 || n.piece >= parts.index())
                to = from;
            else {
                from = boundary(n.piece);
                to = boundary(n.piece + 1);
                if (choke.on()) {
                    for (int j = 0; j < kVoices; ++j)
                        if (j != v && voicePlaying(j) && note[j].piece >= 0) note[j].stop();
                }
            }
        }
        n.region.trim(from, to, backwards.on());
        if (!n.shot)
            n.region.repeat(loop.index(), slices ? from : roundToInt(loopIn * source.frames()),
                            slices ? to : roundToInt(loopOut * source.frames()),
                            n.kind == 0 ? .001 * splice * sampleRate() : 0.0);
        n.repeatMode = n.region.mode;
        serial = (serial + 1) % 65521;
        n.start(serial * 133 + voiceKey(v) * 701, roundToInt(.0005 * grain * sampleRate()));
    }
    void releaseVoice(int v) {
        if (!note[v].shot) note[v].env.gate(false);
    }
    void stopVoice(int v) { note[v].stop(); }

    void advance(int v, int i, double bpm) {
        Note& n = note[v];
        const double sr = sampleRate();
        envelope.set(v, n.env.level());
        const double transpose =
            pitch.forVoice(v) + .01 * fine.forVoice(v) + voicePitch(v, i) - voiceKey(v);
        const double base = n.piece < 0 ? (voiceKey(v) - root.index()) * follow : 0.0;
        const double step = exp2(clamp((base + transpose) / 12.0, -6.0, 6.0));
        n.ratio.aim(step, n.first);
        n.frozen = n.kind != 0 && !n.shot && freeze.on();
        // Freeze addresses the full trim, including material beyond a sustain loop.
        n.region.mode = n.frozen ? 0 : n.repeatMode;
        if (n.frozen) {
            const double target = scan.forVoice(v) * max(0, n.region.count - 1);
            n.head = n.region.sign > 0.0 ? target : n.region.count - 1.0 - target;
            n.travel = 0.0;
            if (n.first) {
                n.stretch.before = n.head;
                n.stretch.after = n.head;
            }
        } else {
            const double beats = exp2(timing.index() - 2.0);
            n.travel = timing.index() == 0 ? speed.forVoice(v) : n.full * bpm / (60.0 * beats * sr);
        }
        position.set(v, clamp((n.location() + .5) / max(1, n.region.count), 0.0, 1.0));
        if (n.kind == 2) {
            n.cloud.span = .001 * sr * grain;
            n.cloud.disperse = .001 * sr * spray.forVoice(v);
            n.cloud.detune = drift.forVoice(v);
            n.cloud.spread = width.forVoice(v);
            n.cloud.chord = harmony.index();
        }
        const double oct = touch * (n.weight - .5) + 2.0 * voiceBrightness(v) + voicePressure(v);
        const double hz = cutoff.forVoice(v) * exp2(oct);
        const double resonance = q.forVoice(v);
        n.left.set(hz, sr, resonance, filter.index(), n.first);
        n.right.set(hz, sr, resonance, filter.index(), n.first);
        const double vol = lerp(1.0, n.weight, velocity) * voiceVolume(v);
        const double pan = 2.0 * voicePan(v) - 1.0;
        n.levelL.aim(vol * min(1.0, 1.0 - pan), n.first);
        n.levelR.aim(vol * min(1.0, 1.0 + pan), n.first);
        n.first = false;
    }
    void process(Block& io) {
        if (source.revision() != fileRevision) {
            fileRevision = source.revision();
            tail();
        }
        const double bpm = io.transport.tempo > 0.0 ? clamp(io.transport.tempo, 1.0, 999.0) : 120.0;
        for (int i = 0; i < io.frames; ++i) {
            double l = 0.0, r = 0.0;
            for (int v = 0; v < kVoices; ++v) {
                Note& n = note[v];
                if (voicePlaying(v)) {
                    if (n.frame == 0) advance(v, i, bpm);
                    if (!n.next(source, sampleRate())) {
                        n.stop();
                        voiceFinished(v);
                    }
                }
                l += n.playL + n.tailL;
                r += n.playR + n.tailR;
                n.tailL *= silence;
                n.tailR *= silence;
            }
            const double db = output.routed(i);
            const double gain = db <= -60.0 ? 0.0 : amp.get(db);
            l *= gain;
            r *= gain;
            if (io.channels == 1)
                io[0][i] = .5 * (l + r);
            else {
                io[0][i] = l;
                io[1][i] = r;
            }
            heldL = max(abs(l), meter * heldL);
            heldR = max(abs(r), meter * heldR);
        }
        peakL.set(heldL);
        peakR.set(heldR);
        for (int v = 0; v < kVoices; ++v) {
            const Note& n = note[v];
            const double power = n.env.level() * n.weight;
            key[v] = voiceKey(v);
            weight[v] = power;
            cursor[v] = n.region.frame(n.location());
            for (int j = 0; j < kHeads; ++j) {
                const Grain& h = n.cloud.heads[j];
                light[v * kHeads + j] = power * h.window;
                grains[v * kHeads + j] = n.region.frame(h.location(n.region));
            }
        }
    }
};
