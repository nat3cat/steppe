// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
#include <supple/script.h>

#include "../../common/script/blend.h"
#include "../../common/script/gain_cache.h"
#include "../../common/script/keyboard.h"
#include "../../common/script/note_name.h"
#include "../../common/script/paint.h"
#include "../../common/script/room.h"

#include "bore.h"
#include "column.h"
#include "player.h"
#include "stage.h"

#include "engraving.h"

#include "console.h"

struct Zephyr : Instrument {
    static constexpr Info info = {
        .name = "Zephyr",
        .id = "com.suppleaudio.zephyr",
        .vendor = "Supple Audio",
        .version = "1.0.0",
        .description =
            "Orchestral woodwinds with a breathing jet or reed. Play piccolo, flute, oboe, "
            "clarinet or bassoon.",
        .features = {"com.suppleaudio:woodwinds", "synthesizer", "stereo"},
        .voices = kVoices,
    };

    Param instrument = choice("Instrument", {"Flute", "Piccolo", "Clarinet", "Oboe", "Bassoon"}, 0)
                           .in("Player")
                           .help("Choose the pipe for new notes. All five play at concert pitch.");
    Param playing = choice("Playing", {"Poly", "Legato", "Short"}, 0)
                        .in("Player")
                        .help(
                            "Play independent parts, slur overlapping keys in one breath, or "
                            "tongue short notes.");
    Param pressure =
        percent("Pressure", 65)
            .polyModulated()
            .in("Breath")
            .help("Air supply. Raising it on a held note builds both volume and upper harmonics.");
    Param touch = percent("Touch", 90)
                      .in("Breath")
                      .help(
                          "How far velocity moves the pressure. At zero a controller can shape "
                          "every note alike.");
    Param tongue =
        percent("Tongue", 55)
            .in("Breath")
            .help("A soft entry at the low end, a faster, firmer tongue stroke at the high end.");
    Param air = percent("Air", 50).polyModulated().in("Breath").help(
        "Turbulence at the aperture, from a quiet embouchure to an audible rush of breath.");
    Param focus =
        percent("Focus", 50)
            .polyModulated()
            .in("Breath")
            .help("Tighten the lips on the reed or narrow the air jet to bring out higher modes.");
    Param keys = percent("Key Noise", 35)
                     .in("Breath")
                     .help("The sound of pads seating and lifting as the fingering changes.");
    Param connection = milliseconds("Connection", 4.0, 85.0, 24.0)
                           .in("Player")
                           .activeWhen(playing, {"Legato"})
                           .help("How long the old and new fingerings overlap under a slur.");
    Param length = milliseconds("Length", 65.0, 480.0, 200.0)
                       .in("Player")
                       .activeWhen(playing, {"Short"})
                       .help(
                           "Short stroke length on flute. Reeds and piccolo follow their own "
                           "natural proportions.");
    Param release =
        milliseconds("Release", 28.0, 360.0, 118.0)
            .in("Player")
            .activeUnless(playing, {"Short"})
            .help("Time for the unsupported wave to fall by 20 dB, scaled to the pipe.");
    Param vibrato = percent("Vibrato", 32)
                        .polyModulated()
                        .in("Expression")
                        .help(
                            "Depth of the player's pulse in pitch, pressure and colour. A slur "
                            "carries it through.");
    Param rate = frequency("Rate", 3.1, 8.2, 5.1)
                     .in("Expression")
                     .help("Vibrato speed. Motion lets it wander around this rate.");
    Param delay = milliseconds("Delay", 0.0, 1600.0, 260.0)
                      .in("Expression")
                      .help("How far into each breath vibrato starts to bloom.");
    Param motion = percent("Motion", 50)
                       .in("Expression")
                       .help(
                           "Small changes in air support, pitch, timing and the character of "
                           "repeated attacks.");
    Param room =
        percent("Room", 45)
            .smoothed(20)
            .in("Stage")
            .help(
                "Add the width of a microphone pair, early reflections and a short chamber decay.");
    Param tune =
        cents("Tune", -100.0, 100.0, 0.0)
            .in("Stage")
            .help("Fine tuning around concert pitch. Pitch bend reaches two semitones either way.");
    Param volume = decibels("Volume", -54.0, 6.0, 0.0)
                       .smoothed(20)
                       .in("Stage")
                       .help("Level of the complete instrument, including the room.");

    Param airflow = percent("Airflow", 0)
                        .meter()
                        .in("Monitor")
                        .help("Strength of the leading air column after tonguing and release.");
    Param peakL = decibels("Left Peak", -100.0, 12.0, -100.0)
                      .meter()
                      .in("Monitor")
                      .help("Left output peak with a slow fall.");
    Param peakR = decibels("Right Peak", -100.0, 12.0, -100.0)
                      .meter()
                      .in("Monitor")
                      .help("Right output peak with a slow fall.");

#include "patches.h"

    Array<Player, kVoices> players;
    Chamber stage;
    GainCache output;
    int sequence = 0;
    double peakFall = 0.0;
    double section = 0.0;
    double gather = 0.0;
    double leftPeak = 0.0;
    double rightPeak = 0.0;
    SharedArray<int, kVoices> fingering;
    SharedArray<double, kVoices> strength;

    void prepare() {
        for (Player& p : players) p.prepare(sampleRate());
        stage.prepare(sampleRate());
        peakFall = exp(-1.0 / (0.23 * sampleRate()));
        gather = 1.0 - exp(-1.0 / (0.004 * sampleRate()));
        setTail(ceilToInt(3.5 * sampleRate()));
    }

    void update() {
        setVoiceMode(playing.index() == 1 ? VoiceMode::Legato : VoiceMode::Poly);
        setBendRange(2.0);
    }

    void startVoice(int v, bool retrigger) {
        // Keep the note counter inside the signed seed arithmetic, even
        // in a long arpeggiated passage.
        sequence = (sequence + 1) % 25013;
        const int note = voiceKey(v);
        players[v].begin(instrument.index(), note, voiceVelocity(v), !retrigger,
                         playing.index() == 2, tongue, length * 0.001, connection * 0.001, motion,
                         23711 + sequence * 79873 + note * 6113);
    }
    void releaseVoice(int v) { players[v].lift(release * 0.001); }
    void stopVoice(int v) { players[v].retire(0.005); }

    void gesture(int v, int i) {
        Player& p = players[v];
        Gesture g;
        const double dynamic = pressure.forVoice(v) * (1.0 + touch * (p.velocity / 0.65 - 1.0));
        g.mouth = clamp(dynamic + 0.30 * voicePressure(v) + 0.20 * voiceExpression(v), 0.0, 1.0);
        g.vibrato = min(1.0, vibrato.forVoice(v) + voiceVibrato(v));
        g.focus = min(1.0, focus.forVoice(v) + voiceBrightness(v) * 0.5);
        g.air = air.forVoice(v);
        g.note = voicePitch(v, i) + tune * 0.01;
        g.pan = 2.0 * voicePan(v) - 1.0;
        g.volume = voiceVolume(v);
        g.motion = motion;
        g.speed = rate;
        g.delay = delay * 0.001;
        g.keys = keys;
        p.control(g);
    }

    void process(Block& io) {
        for (int i = 0; i < io.frames; ++i) {
            const double space = room.at(i);
            const double wet = space * (1.0 + 0.62 * (1.0 - space));
            double l = 0.0;
            double r = 0.0;
            double weight = 0.0;
            for (int v = 0; v < kVoices; ++v) {
                Player& p = players[v];
                if (p.active && p.tick == 0) {
                    if (p.done()) {
                        p.retire(0.005);
                        voiceFinished(v);
                    } else
                        gesture(v, i);
                }
                if (!p.sounding()) continue;
                if (p.active) weight += square(p.pressure);
                p.next(wet);
                l += p.left;
                r += p.right;
            }
            // Leave solos and duets alone. Make room for a section by
            // its combined blowing energy, including keys in release.
            section += gather * (weight - section);
            const double seating = 1.0 / sqrt(1.0 + 0.40 * max(0.0, section - 2.2));
            stage.next(l * seating, r * seating, space);
            const double gain = output.get(volume.at(i));
            l = stage.left * gain;
            r = stage.right * gain;
            leftPeak = max(abs(l), leftPeak * peakFall);
            rightPeak = max(abs(r), rightPeak * peakFall);
            io[0][i] = l;
            io[1][i] = r;
        }
        double leading = 0.0;
        for (int v = 0; v < kVoices; ++v) {
            const Player& p = players[v];
            const double value = p.active ? min(1.0, p.pressure) : 0.0;
            fingering[v] = p.key;
            strength[v] = value;
            leading = max(leading, value);
        }
        airflow.set(leading);
        peakL.set(clamp(gainToDb(leftPeak), -100.0, 12.0));
        peakR.set(clamp(gainToDb(rightPeak), -100.0, 12.0));
    }

#include "editor.h"
};
