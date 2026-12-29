// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio

#include <supple/script.h>

#include "../../common/script/blend.h"
#include "../../common/script/gain_cache.h"
#include "../../common/script/keyboard.h"
#include "../../common/script/note_name.h"
#include "../../common/script/paint.h"
#include "../../common/script/room.h"
#include "grip.h"
#include "modes.h"

#include "edge.h"
#include "hand.h"
#include "plate.h"
#include "space.h"

constexpr int kPolyphony = 10;
constexpr int kPlot = 8;

constexpr int kFlex = 6;
constexpr int kRing = 7;
constexpr int kCatch = 8;
constexpr int kSpace = 9;
constexpr int kTuning = 10;
constexpr int kWidth = 11;
constexpr int kOutput = 12;
constexpr int kPoint = 13;
constexpr int kPressure = 14;
constexpr int kReturn = 15;
constexpr int kPitch = 16;
constexpr int kSurface = 19;
constexpr int kTool = 23;
constexpr int kPlate = 27;
constexpr int kPiano = 28;
constexpr int kListen = 29;

struct Player {
    Hand hand;
    int key = 0, keys = 0;
    double level = 0.0, pan = 0.0, power = 0.0, rest = 0.0, gain = 0.0;
    Array<double, 512> left, right;
    int writeAt = 0;
};

struct Rime : Instrument {
    static constexpr Info info = {
        .name = "Rime",
        .id = "com.suppleaudio.rime",
        .vendor = "Supple Audio",
        .version = "1.0.0",
        .description =
            "Bowed, rubbed, scraped and struck percussion. Move two contacts across a cymbal, "
            "gong, drum skin or steel ring.",
        .features = {"com.suppleaudio:percussion", "synthesizer", "stereo"},
        .voices = kPolyphony};

    Param surface = choice("Surface", {"Cymbal", "Gong", "Skin", "Ring"}, 0)
                        .in("Body")
                        .help(
                            "Choose a suspended cymbal, deep tam-tam, drum membrane or steel ring "
                            "for the next note.");
    Param tool =
        choice("Tool", {"Bow", "Rubber", "Scraper", "Mallet"}, 0)
            .in("Body")
            .help("Start the next note with a bow, a rubber tip, a toothed edge or a single blow.");
    Param pitch = choice("Pitch", {"Tuned", "Natural", "Fixed"}, 0)
                      .in("Body")
                      .help(
                          "Tune the main mode to each key, transpose the original from C4, or use "
                          "the original on all keys. Pitch bend works in all three.");
    Param point = percent("Point", 47)
                      .in("Hand")
                      .polyModulated()
                      .help(
                          "Move along the surface. Each resonance has hot spots and points where "
                          "it hardly moves.");
    Param pressure = percent("Pressure", 51)
                         .in("Hand")
                         .polyModulated()
                         .help(
                             "Press the tool harder against the moving surface. Note pressure adds "
                             "to the load. Sets the force of the next mallet blow.");
    Param speed = percent("Speed", 54)
                      .in("Hand")
                      .polyModulated()
                      .activeWhen(tool, {"bow", "rubber", "scraper"})
                      .help(
                          "Set the speed across the surface. Slow, firm strokes can stick. Faster "
                          "scrapes cross more ridges.");
    Param ribbon = percent("Span", 52)
                       .in("Hand")
                       .polyModulated()
                       .activeWhen(tool, {"bow", "rubber", "scraper"})
                       .help("Set the distance between the two contacts or the reach of a scrape.");
    Param stroke = milliseconds("Stroke", 40, 6000, 520)
                       .in("Hand")
                       .polyModulated()
                       .activeWhen(tool, {"bow", "rubber", "scraper"})
                       .help(
                           "Time to reach full pressure, travel across the surface with a scraper "
                           "or complete a pass on repeated strokes.");
    Param alternate =
        toggle("Return", false)
            .in("Hand")
            .activeWhen(tool, {"bow", "rubber", "scraper"})
            .help(
                "Keep changing direction while the key is down. Pressure eases as the tool turns.");
    Param motion = percent("Motion", 38)
                       .in("Hand")
                       .polyModulated()
                       .help(
                           "Vary the hand position, the reach of a rub and how freely a metal "
                           "surface swings on its support.");
    Param colour = percent("Colour", 62)
                       .in("Contact")
                       .polyModulated()
                       .help(
                           "Turn the tool to favour fine ripples and harder attacks. Note "
                           "brightness adds to this.");
    Param grain = percent("Grain", 44)
                      .in("Contact")
                      .polyModulated()
                      .help(
                          "Feel the surface under the tool. Adds slip noise, rougher teeth or the "
                          "sound of a striking tip.");
    Param flex = percent("Flex", 29)
                     .in("Response")
                     .polyModulated()
                     .help(
                         "Bend the surface and couple its vibrations. A high note can set a lower "
                         "one ringing.");
    Param ring = percent("Ring", 100, 10, 225)
                     .in("Response")
                     .polyModulated()
                     .help("Scale the natural time taken by the different modes to die away.");
    Param damping = percent("Catch", 23)
                        .in("Response")
                        .polyModulated()
                        .help(
                            "Catch the vibrating edge when you release the key or pedal. Zero lets "
                            "it ring freely.");
    Param space = percent("Space", 24)
                      .in("Response")
                      .smoothed(31)
                      .help(
                          "Bring in the first reflections and a longer room sound. Zero leaves the "
                          "direct microphones alone.");
    Param tuning =
        cents("Tuning", -100, 100, 0)
            .in("Output")
            .smoothed(12)
            .help("Fine pitch adjustment for all the surfaces, including notes already sounding.");
    Param width = percent("Width", 100, 0, 175)
                      .in("Output")
                      .smoothed(12)
                      .help("Set the width of the microphone pair, down to a mono sum at zero.");
    Param volume = decibels("Output", -48, 6, -10)
                       .in("Output")
                       .smoothed(12)
                       .help("Level after mixing the voices, before the soft peak ceiling.");
    Param peakL = decibels("Left Peak", -110, 0, -110)
                      .meter()
                      .in("Output")
                      .help("Peak of the left channel in dBFS.");
    Param peakR = decibels("Right Peak", -110, 0, -110)
                      .meter()
                      .in("Output")
                      .help("Peak of the right channel in dBFS.");

    Array<Player, kPolyphony> players;
    Array<double, 512> tailsL, tailsR;
    int tailLength = 0, tailAt = 0, serial = 0;
    double dcL = 0.0, dcR = 0.0, blocker = 0.0, leftPeak = 0.0, rightPeak = 0.0;
    double fall = 0.0, lag = 0.0, envelope = 0.0, ceiling = 1.0, pull = 0.0;
    GainCache output;
    Chamber room;
    SharedArray<int, kPolyphony> keys;
    SharedArray<double, kPolyphony> light, place, mode, tone;
    SharedArray<double, kPlot * kPolyphony> bands;
#include "patches.h"

    void prepare() {
        const double sr = sampleRate();
        room.prepare(sr);
        for (Player& p : players) p.hand.prepare(sr);
        tailLength = min(512, roundToInt(0.0028 * sr));
        fall = exp(-1.0 / (0.316 * sr));
        lag = 1.0 - exp(-1.0 / (0.004 * sr));
        envelope = exp(-1.0 / (0.074 * sr));
        blocker = 1.0 - exp(-twoPi * 12.0 / sr);
        pull = 1.0 - exp(-1.0 / (0.0017 * sr));
        setTail(roundToInt(180.0 * sr));
    }

    void startVoice(int v) {
        Player& p = players[v];
        p.key = voiceKey(v);
        p.keys = pitch.index();
        p.level = voiceVolume(v);
        p.pan = 2.0 * voicePan(v) - 1.0;
        p.power = 0.0;
        p.rest = 0.0;
        p.writeAt = 0;
        const int seed = 10243 + serial * 1637;
        serial = (serial + 1) & 524287;
        Hand& h = p.hand;
        h.begin(surface.index(), tool.index(), voiceVelocity(v), seed);
        h.material.anchored = p.keys == 0;
        const double weight = 0.17 + 0.83 * sqrt(voiceVelocity(v));
        p.gain = weight * (h.tool < 2 ? 0.743 : (h.tool == 2 ? 1.59 : 1.23));
        keys[v] = p.key + 128 * h.body;
        light[v] = 0.0;
    }

    void releaseVoice(int v) { players[v].hand.lifted = true; }

    void stopVoice(int v) {
        Player& p = players[v];
        // Join the stolen note to a taper of the preceding vibration.
        const int n = min(p.hand.count, tailLength);
        for (int i = 0; i < n; ++i) {
            const int readAt = (p.writeAt - 1 - i) & 511;
            const int to = (tailAt + i) & 511;
            const double fade = sq(1.0 - i / double(n));
            tailsL[to] += fade * p.left[readAt];
            tailsR[to] += fade * p.right[readAt];
        }
        light[v] = 0.0;
    }

    void guide(int v, int i) {
        Player& p = players[v];
        Hand& h = p.hand;
        Touch a;
        a.point = point.forVoice(v);
        a.press = clamp(pressure.forVoice(v) + 0.33 * voicePressure(v), 0.0, 1.0);
        a.speed = clamp(speed.forVoice(v) + 0.29 * voiceExpression(v), 0.0, 1.0);
        a.ribbon = ribbon.forVoice(v);
        a.grain = grain.forVoice(v);
        a.drift = motion.forVoice(v);
        a.colour = clamp(colour.forVoice(v) + 0.31 * voiceBrightness(v), 0.0, 1.0);
        a.duration = 0.001 * stroke.forVoice(v);
        a.repeat = alternate.on();
        a.bend = flex.forVoice(v);
        a.ring = ring.forVoice(v);
        a.catchAt = damping.forVoice(v);
        const double note = voicePitch(v, i) + 0.01 * tuning.at(i);
        const double root = p.keys == 2 ? p.key : 60.0;
        const double base = h.material.base;
        const double ratio = p.keys == 0 ? mtof(note) / base : exp2((note - root) / 12.0);
        const double high = min(42.0, 0.386 * sampleRate() / base);
        h.aim(a, clamp(ratio, 0.014, high));
    }

    void publish(int v) {
        Player& p = players[v];
        const Surface& s = p.hand.material;
        double best = 0.0;
        int loud = 0;
        Array<double, kPlot> power;
        for (int i = 0; i < s.count; ++i) {
            const Wave& w = s.waves[i];
            const double e = (sq(w.x) + sq(w.y)) * sq(w.outgoing * sq(w.projection));
            power[i % kPlot] += e;
            if (e > best) {
                best = e;
                loud = i;
            }
        }
        for (int i = 0; i < kPlot; ++i) bands[kPlot * v + i] = sqrt(power[i]) * p.hand.fading;
        place[v] = p.hand.travel;
        mode[v] = loud;
        tone[v] = atan2(s.waves[loud].s, s.waves[loud].c) * s.rate / twoPi;
        light[v] = min(1.0, 2.3 * p.power);
    }

    void play(int v, Block& io) {
        Player& p = players[v];
        Hand& h = p.hand;
        const double level = voiceVolume(v);
        const double pan = 2.0 * voicePan(v) - 1.0;
        for (int i = 0; i < io.frames; ++i) {
            // Lock the contact grid to the age of the note. Host
            // block boundaries never move a friction calculation.
            if ((h.count & (kHop - 1)) == 0) {
                guide(v, i);
                if (h.lifted || h.tool == 3 ||
                    (h.tool == 2 && !alternate.on() && h.stroke >= 1.0)) {
                    p.rest += kHop * h.dt;
                    if ((p.rest > 0.14 && p.power < 0.0000018) || h.fading < 0.0000008 ||
                        p.rest > 179.8) {
                        light[v] = 0.0;
                        voiceFinished(v);
                        return;
                    }
                } else
                    p.rest = 0.0;
            }
            h.next();
            p.level += lag * (level - p.level);
            p.pan += lag * (pan - p.pan);
            const double gain = p.gain * p.level;
            const double l = (h.middle + h.side) * gain * (1.0 - p.pan);
            const double r = (h.middle - h.side) * gain * (1.0 + p.pan);
            io[0][i] += l;
            io[1][i] += r;
            p.left[p.writeAt] = l;
            p.right[p.writeAt] = r;
            p.writeAt = (p.writeAt + 1) & 511;
            p.power = max(max(abs(l), abs(r)), p.power * envelope);
        }
        publish(v);
    }

    double peak(double x) {
        const double over = abs(x) - 0.82;
        if (over <= 0.0) return x;
        return sign(x) * (0.82 + over / (1.0 + over / 0.18));
    }

    void process(Block& io) {
        for (int v = 0; v < kPolyphony; ++v)
            if (voicePlaying(v)) play(v, io);
        for (int i = 0; i < io.frames; ++i) {
            const double a = io[0][i] + tailsL[tailAt] - dcL;
            const double b = io[1][i] + tailsR[tailAt] - dcR;
            tailsL[tailAt] = 0.0;
            tailsR[tailAt] = 0.0;
            tailAt = (tailAt + 1) & 511;
            dcL += blocker * a;
            dcR += blocker * b;
            if (abs(dcL) < 1e-26) dcL = 0.0;
            if (abs(dcR) < 1e-26) dcR = 0.0;
            const double gain = 0.5 * output.get(volume.at(i)) * (1.0 - 0.5 * blocker);
            const double field = space.at(i);
            room.next(a, b);
            const double direct = 1.0 - 0.69 * field * field;
            const double mid = (direct * (a + b) + field * (room.left + room.right)) * gain;
            const double side =
                (direct * (a - b) + field * (room.left - room.right)) * gain * width.at(i);
            const double l = mid + side;
            const double r = mid - side;
            const double hot = max(abs(l), abs(r));
            ceiling = max(1.0, max(hot, ceiling * envelope));
            const double target = 1.0 / ceiling;
            trim += pull * (target - trim);
            const double x = peak(l * trim);
            const double y = peak(r * trim);
            io[0][i] = x;
            io[1][i] = y;
            leftPeak = max(leftPeak * fall, abs(x));
            rightPeak = max(rightPeak * fall, abs(y));
        }
        peakL.set(max(-110.0, gainToDb(leftPeak)));
        peakR.set(max(-110.0, gainToDb(rightPeak)));
    }
    double trim = 1.0;

#include "editor.h"
};
