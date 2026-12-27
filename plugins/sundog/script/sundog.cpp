// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio

#include <supple/script.h>

#include "../../common/script/entry.h"
#include "../../common/script/gain_cache.h"
#include "../../common/script/hash.h"
#include "../../common/script/keyboard.h"
#include "../../common/script/lettering.h"

#include "../../common/script/voice_filter.h"

#include "sun.h"

#include "contour.h"
#include "flight.h"
#include "sky.h"

#include "note.h"

#include "layout.h"

#include "horizon.h"

struct Sundog : Instrument {
    static constexpr Info info = {.name = "Sundog",
                                  .id = "com.suppleaudio.sundog",
                                  .vendor = "Supple Audio",
                                  .version = "1.0.0",
                                  .description =
                                      "Stereo additive synthesizer with a travelling spectrum, a "
                                      "subtractive centre and a sub oscillator.",
                                  .features = {"synthesizer", "stereo"},
                                  .channels = {2, 1},
                                  .voices = kVoices};

#include "controls.h"
#include "patches.h"

    Array<Note, kVoices> notes;
    Sun bank;
    Sky sky;
    GainCache gain;
    Array<double, kRays> spectrum;
    bool connected = false;
    int revision = 0, serial = 0;
    double silence = 0.0, meter = 0.0;
    double peakL = 0.0, peakR = 0.0;
    Shared<double> left, right, leader, moving;
    Shared<int> voices;
    SharedArray<double, kVoices> loudness;
    SharedArray<int, kVoices> keys;
    SharedArray<double, kRays> forward, back;

    void prepare() {
        bank.build();
        sky.prepare(sampleRate());
        silence = exp(-1.0 / (.00087 * sampleRate()));
        meter = exp(-1.0 / (.215 * sampleRate()));
    }
    void update() {
        const int style = play.index();
        setVoiceMode(style == 0   ? VoiceMode::Poly
                     : style == 1 ? VoiceMode::Mono
                                  : VoiceMode::Legato);
        setGlide(style == 1 || (style == 2 && connected) ? glide.value() : 0.0);
        setBendRange(bend.index());
        for (Note& n : notes) {
            n.amp.set(sampleRate(), attack, decay, sustain, release, bendA, bendD, bendR);
            n.contour.set(sampleRate(), rise, fall, hold, fade, bendRise, bendFall, bendFade);
        }
        double norm = 0.0;
        Array<double, kRays> shapeNow;
        for (int i = 0; i < kRays; ++i) {
            const double x = rays[i];
            shapeNow[i] = x * sqrt(x);
            norm += shapeNow[i] * shapeNow[i];
        }
        const double scale = 1.0 / sqrt(max(1.0, .72 * norm));
        bool changed = false;
        for (int i = 0; i < kRays; ++i) {
            const double value = shapeNow[i] * scale;
            if (spectrum[i] != value) changed = true;
            spectrum[i] = value;
        }
        if (changed) revision = (revision + 1) % 65536;
        sky.decay(.001 * time);
        setTail(ceilToInt((.001 * release + .002 * time + .16) * sampleRate()));
    }

    void startVoice(int v, bool retrigger) {
        Note& n = notes[v];
        if (retrigger) {
            serial = (serial + 1) % 65521;
            n.start(1177 * serial + voiceKey(v) * 245, scatter);
        }
        n.velocity = voiceVelocity(v);
        if (play.index() == 2) {
            connected = true;
            setGlide(glide);
        }
    }
    void disconnect(int v) {
        if (v != 0 || !connected) return;
        connected = false;
        setGlide(0.0);
    }
    void releaseVoice(int v) {
        disconnect(v);
        notes[v].amp.gate(false);
        notes[v].contour.gate(false);
    }
    void stopVoice(int v) {
        disconnect(v);
        notes[v].stop();
    }

    void move(int v, int frame, double bpm) {
        Note& n = notes[v];
        const double sr = sampleRate();
        shape.set(v, n.contour.level());
        amplitude.set(v, n.amp.level());
        n.motion(lfoRate.forVoice(v), sr, lfoWave.index());
        wave.set(v, n.lfo);
        const double amount = vibrato.forVoice(v) + 50.0 * voiceVibrato(v);
        const double key =
            voicePitch(v, frame) + pitch.forVoice(v) + .01 * (fine.forVoice(v) + amount * n.lfo);
        const double hz = mtof(clamp(key, -72.0, 180.0));
        n.sun.set(hz, sr, core.index(), level.forVoice(v), duty.forVoice(v), sub.forVoice(v),
                  n.first);
        Weather w;
        w.size = reach.index();
        w.level = halo.forVoice(v);
        w.spacing = interval.forVoice(v);
        const double bendNow = stiff.forVoice(v);
        w.stretch = .017 * bendNow * bendNow * bendNow;
        w.travel = travel.forVoice(v);
        w.angle = .5 * pi * turn.forVoice(v);
        const Array<double, 7> steps = {1., .5, 1., 2., 4., 3., 4. / 3.};
        w.speed = sync.index() == 0 ? speed.forVoice(v) : steps[sync.index()] * bpm / 60.0;
        w.detune = detune.forVoice(v);
        n.halo.set(spectrum, revision, w, hz, sr, n.first);

        const double oct =
            clamp(follow.forVoice(v) * (key - 60.0) / 12.0 + depth.forVoice(v) * n.contour.level() +
                      touch * (n.velocity - .5) + 2.0 * voiceBrightness(v) + voicePressure(v),
                  -16.0, 16.0);
        const double freq = cutoff.forVoice(v) * exp2(oct);
        const double q = resonance.forVoice(v);
        n.left.set(freq, sr, q, mode.index(), n.first);
        n.right.set(freq, sr, q, mode.index(), n.first);
        const double balance = 2.0 * voicePan(v) - 1.0;
        const double vol = voiceVolume(v) * lerp(1.0, n.velocity, velocity) *
                           (1.0 + .4 * voiceExpression(v) + .2 * voicePressure(v));
        n.levelL.aim(vol * min(1.0, 1.0 - balance), n.first);
        n.levelR.aim(vol * min(1.0, 1.0 + balance), n.first);
        n.width.aim(spread.forVoice(v), n.first);
        n.first = false;
    }

    void process(Block& io) {
        const double bpm = io.transport.tempo > 0 ? clamp(io.transport.tempo, 1.0, 990.0) : 120.0;
        for (int i = 0; i < 4; ++i) sky.phase[i] = fmod(sky.phase[i] + sky.step[i] * io.slept, 1.0);
        for (int i = 0; i < io.frames; ++i) {
            double l = 0.0, r = 0.0;
            for (int v = 0; v < kVoices; ++v) {
                Note& n = notes[v];
                if (voicePlaying(v)) {
                    if (n.divider == 0) move(v, i, bpm);
                    n.advance(bank);
                    if (!n.amp.active()) {
                        n.stop();
                        voiceFinished(v);
                    }
                }
                l += n.lastL + n.flyL;
                r += n.lastR + n.flyR;
                n.flyL *= silence;
                n.flyR *= silence;
            }
            sky.next(l, r, ensemble.routed(i), space.routed(i));
            const double db = output.routed(i);
            const double g = db <= -48.0 ? 0.0 : gain.get(db);
            l = sky.left * g;
            r = sky.right * g;
            if (io.channels == 1)
                io[0][i] = .5 * (l + r);
            else {
                io[0][i] = l;
                io[1][i] = r;
            }
            peakL = max(abs(l), meter * peakL);
            peakR = max(abs(r), meter * peakR);
        }
        int count = 0, best = 0;
        double high = 0.0;
        for (int v = 0; v < kVoices; ++v) {
            const Note& n = notes[v];
            if (voicePlaying(v)) ++count;
            keys[v] = voiceKey(v);
            const double weight = n.amp.level() * (.2 + .8 * n.velocity);
            loudness[v] = weight;
            if (weight > high) {
                high = weight;
                best = v;
            }
        }
        const Note& front = notes[best];
        for (int k = 0; k < kRays; ++k) {
            forward[k] = front.halo.ray[k].left.at * high;
            back[k] = front.halo.ray[k].right.at * high;
        }
        left.set(peakL);
        right.set(peakR);
        voices.set(count);
        moving.set(front.lfo);
        leader.set(high);
    }

#include "editor.h"
#include "gestures.h"
};
