// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
#include <supple/script.h>

#include "../../common/script/keyboard.h"
#include "../../common/script/note_name.h"
#include "../../common/script/room.h"
#include "bowed_string.h"

#include "body.h"
#include "performance.h"

#include "illustration.h"
#include "panel.h"

struct Canopy : Instrument {
    static constexpr Info info = {
        .name = "Canopy",
        .id = "com.suppleaudio.canopy",
        .vendor = "Supple Audio",
        .version = "1.0.0",
        .description =
            "Solo and section strings with bowed and pizzicato violin, viola, cello and double "
            "bass.",
        .features = {"com.suppleaudio:strings", "synthesizer", "stereo"},
        .channels = {2},
        .voices = 20,
    };

    Param instrument =
        choice("Instrument", {"Full strings", "Violin", "Viola", "Cello", "Bass"}, 0)
            .keys({"orchestra", "violin", "viola", "cello", "bass"})
            .in("Players")
            .help("Full strings assigns bass, cello, viola and violin by sounding pitch.");
    Param players = choice("Players", {"Solo", "Desk", "Section"}, 2)
                        .in("Players")
                        .help("One player, a pair, or three to five independent players per note.");
    Param stroke =
        choice("Stroke", {"Arco", "Pizzicato", "Spiccato", "Tremolo"}, 0)
            .in("Players")
            .help("Choose sustained bow, finger pluck, bouncing bow or repeated bow changes.");
    Param legato =
        toggle("Legato", false)
            .in("Players")
            .activeWhen(stroke, {"arco", "tremolo"})
            .help("Overlap notes to play one continuous line with the same bow and players.");
    Param shift =
        milliseconds("Shift", 0, 270, 35)
            .in("Players")
            .activeWhen(legato)
            .help("How long the hand slides between overlapping notes, longer for wider leaps.");
    Param dynamics =
        percent("Dynamics", 70)
            .in("Touch")
            .polyModulated()
            .help("Bow energy or plucking strength. Raise it during a note to swell and brighten.");
    Param sensitivity = percent("Velocity", 96)
                            .in("Touch")
                            .help("How far key velocity moves Dynamics around a medium strike.");
    Param contact =
        percent("Contact", 46)
            .in("Touch")
            .polyModulated()
            .help("Move the bow or finger from the fingerboard towards the bridge for more edge.");
    Param rosin = percent("Rosin", 38)
                      .in("Touch")
                      .polyModulated()
                      .activeUnless(stroke, {"pizzicato"})
                      .help("The grain of the bow hair at the catch and through each stroke.");
    Param attack = milliseconds("Attack", 14, 625, 118)
                       .in("Touch")
                       .activeWhen(stroke, {"arco", "tremolo"})
                       .help("Time for a medium stroke to speak. Softer strokes take longer.");
    Param bounce =
        milliseconds("Bounce", 50, 260, 135)
            .in("Touch")
            .activeWhen(stroke, {"spiccato"})
            .help("Time the bouncing bow stays in contact before the string rings free.");
    Param snap =
        percent("Snap", 45)
            .in("Touch")
            .activeWhen(stroke, {"pizzicato"})
            .help("Lift with a broad fingertip or let the string slip off a sharper edge.");
    Param damping =
        percent("Damping", 40)
            .in("Touch")
            .activeWhen(stroke, {"pizzicato", "spiccato"})
            .help("Rest more of the stopping finger on the string to shorten the ring.");
    Param release =
        milliseconds("Release", 42, 620, 145)
            .in("Touch")
            .activeUnless(stroke, {"spiccato"})
            .help("Approximate time for a lifted note to fall by 20 dB before the room tail.");
    Param vibrato =
        cents("Vibrato", 0, 48, 17)
            .in("Movement")
            .polyModulated()
            .activeWhen(stroke, {"arco", "tremolo"})
            .help("Finger vibrato after the note settles. The lowest open string moves less.");
    Param speed = frequency("Speed", 3.0, 8.5, 5.45)
                      .in("Movement")
                      .polyModulated()
                      .activeWhen(stroke, {"arco", "tremolo"})
                      .help("Vibrato rate around which each player's wrist moves independently.");
    Param bowTime = milliseconds("Bow time", 1000, 8500, 3800)
                        .in("Movement")
                        .polyModulated()
                        .activeWhen(stroke, {"arco"})
                        .help("Time for a medium stroke. A stronger bow runs out of hair sooner.");
    Param tremolo =
        frequency("Tremolo", 4.0, 18.0, 11.8)
            .in("Movement")
            .polyModulated()
            .activeWhen(stroke, {"tremolo"})
            .help("Bow strokes per second. The longer strings take a little more time.");
    Param scatter = percent("Scatter", 66)
                        .in("Movement")
                        .help("Spread the players in time and tuning, and let each hand drift.");
    Param bend = semitones("Bend range", 1, 24, 2)
                     .in("Movement")
                     .help("Pitch-wheel travel to either side of the fingered note.");
    Param room = percent("Room", 32)
                     .in("Stage")
                     .smoothed(20)
                     .help("Add the first reflections and diffuse decay of a chamber.");
    Param width =
        percent("Width", 100, 0, 140)
            .in("Stage")
            .smoothed(20)
            .help("Spread the pair of microphones from a mono sum to a wider stereo image.");
    Param output = decibels("Output", -48, 12, 0)
                       .in("Stage")
                       .smoothed(20)
                       .help("Level at the stereo outputs after the room.");
    Param peakL =
        decibels("Left peak", -96, 24, -96).in("Stage").meter().help("Left output peak in dBFS.");
    Param peakR =
        decibels("Right peak", -96, 24, -96).in("Stage").meter().help("Right output peak in dBFS.");

    void factoryPatches(Patches& p) {
        p.add("First light").set(instrument, "orchestra").route("modwheel>vibrato", 14);
        p.add("Concertmaster")
            .set(instrument, "violin")
            .set(players, "solo")
            .set(legato, true)
            .set(vibrato, 21)
            .set(attack, 95)
            .set(room, 23)
            .route("modwheel>vibrato", 20);
        p.add("High branches")
            .set(instrument, "violin")
            .set(attack, 186)
            .set(room, 45)
            .set(bowTime, 5650)
            .set(scatter, 82)
            .route("modwheel>dynamics", 28);
        p.add("Sul ponticello")
            .set(instrument, "violin")
            .set(contact, 89)
            .set(rosin, 63)
            .set(bowTime, 2170)
            .set(vibrato, 10)
            .set(room, 26)
            .route("modwheel>vibrato", 20);
        p.add("Violas in pairs")
            .set(instrument, "viola")
            .set(players, "desk")
            .set(contact, 34)
            .set(rosin, 27)
            .set(vibrato, 18)
            .set(room, 26);
        p.add("Flautando")
            .set(instrument, "viola")
            .set(contact, 11)
            .set(rosin, 22)
            .set(attack, 246)
            .set(bowTime, 6120)
            .set(vibrato, 13)
            .set(dynamics, 45)
            .set(sensitivity, 39)
            .set(room, 43)
            .route("expression>dynamics", 46);
        p.add("Cello cantabile")
            .set(instrument, "cello")
            .set(legato, true)
            .set(vibrato, 23)
            .set(shift, 61)
            .set(contact, 42)
            .route("aftertouch>dynamics", 19);
        p.add("On the low strings")
            .set(instrument, "bass")
            .set(vibrato, 6)
            .set(speed, 4.1)
            .set(scatter, 44)
            .set(room, 24);
        p.add("Pizzicato choir").set(stroke, "pizzicato").set(room, 40).set(release, 226);
        p.add("Walking bass")
            .set(instrument, "bass")
            .set(players, "solo")
            .set(stroke, "pizzicato")
            .set(contact, 33)
            .set(snap, 65)
            .set(room, 14)
            .set(release, 240);
        p.add("Velvet pizzicato")
            .set(instrument, "viola")
            .set(players, "desk")
            .set(stroke, "pizzicato")
            .set(contact, 25)
            .set(snap, 16)
            .set(damping, 68)
            .set(room, 21);
        p.add("Dancing bows")
            .set(stroke, "spiccato")
            .set(bounce, 103)
            .set(scatter, 49)
            .set(rosin, 46)
            .set(room, 29);
        p.add("Shivering air")
            .set(stroke, "tremolo")
            .set(tremolo, 13.4)
            .set(room, 44)
            .set(contact, 62)
            .set(dynamics, 52)
            .route("modwheel>dynamics", 46);
        p.add("Conduct with wheel")
            .set(sensitivity, 20)
            .set(dynamics, 21)
            .set(vibrato, 5)
            .route("modwheel>dynamics", 75)
            .route("modwheel>vibrato", 20)
            .route("expression>contact", 24);
    }

    Array<Desk, kVoices> desks;
    Array<Section, 5> sections;
    Bridge bridge;
    Buffer<double> load;
    Chamber hall;
    int serial = 0;
    int tick = 0;
    double dt = 0.0;
    double step = 0.0;
    double smoothing = 0.0;
    double fall = 0.0;
    double divide = 0.0;
    double settle = 0.0;
    double voices = 0.0;
    double heldL = 0.0;
    double heldR = 0.0;
    SharedArray<int, kVoices> sounding;
    SharedArray<int, kVoices> playingPart;
    SharedArray<double, kVoices> strength;
    SharedArray<double, kVoices> travel;

    void prepare() {
        const double rate = sampleRate();
        const int mirror = roundToInt(rate * 0.004);
        tick = max(8, roundToInt(rate * 0.001));
        dt = tick / rate;
        step = 1.0 / tick;
        smoothing = 1.0 - exp(-dt / 0.018);
        fall = exp(-1.0 / (rate * 0.28));
        divide = 1.0 - exp(-1.0 / (rate * 0.006));
        settle = 1.0 - exp(-1.0 / (rate * 0.094));
        for (Desk& d : desks) d.prepare(rate);
        for (int p = 0; p < sections.size(); ++p) sections[p].prepare(p, rate, mirror);
        bridge.prepare(maxBlockSize());
        load.resize(maxBlockSize());
        hall.prepare(rate);
        setTail(roundToInt(rate * 4.5));
    }

    void update() {
        const bool bowed = stroke.index() == kArco || stroke.index() == kTrem;
        setVoiceMode(legato.on() && bowed ? VoiceMode::Legato : VoiceMode::Poly);
        setBendRange(bend);
    }

    void expression(Touch& t, int v, double amount) {
        const double power = dynamics.forVoice(v) + sensitivity * (voiceVelocity(v) - 0.7);
        const double push = 0.32 * voicePressure(v) + 0.22 * voiceExpression(v);
        t.dynamic += amount * (unit(power + push) - t.dynamic);
        t.contact += amount * (unit(contact.forVoice(v) + 0.48 * voiceBrightness(v)) - t.contact);
        t.rosin += amount * (rosin.forVoice(v) - t.rosin);
        t.vibrato += amount * (vibrato.forVoice(v) + 27.0 * voiceVibrato(v) - t.vibrato);
        t.vibratoHz += amount * (speed.forVoice(v) - t.vibratoHz);
        t.bowTime += amount * (0.001 * bowTime.forVoice(v) - t.bowTime);
        t.tremoloHz += amount * (tremolo.forVoice(v) - t.tremoloHz);
        t.scatter += amount * (scatter - t.scatter);
        t.volume += amount * (voiceVolume(v) - t.volume);
        t.pan += amount * (2.0 * voicePan(v) - 1.0 - t.pan);
    }

    void startVoice(int v, bool retrigger) {
        Desk& d = desks[v];
        const int key = voiceKey(v);
        // A slur keeps the same hand, travelling waves and section even if
        // the melody crosses a split in the full strings layout.
        if (!retrigger && d.active && d.note.style == stroke.index()) {
            d.join(key, shift);
            return;
        }
        if (d.active) sections[d.note.part].retire(d.memory[d.latest()]);
        Touch first;
        expression(first, v, 1.0);
        first.pitch = voicePitch(v, 0);
        d.note.begin(instrument.index(), players.index(), stroke.index(), key, voiceVelocity(v),
                     attack, bounce, snap, damping);
        d.note.release = release * 0.001;
        // Keep key, stroke and chair in range through a long performance.
        serial = (serial + 1) & 0x1FFFF;
        d.start(2897 * key + 11003 * serial + 17, first);
    }

    void releaseVoice(int v) {
        Note& n = desks[v].note;
        n.lifting = 0.0;
        n.release = release * 0.001;
    }

    void stopVoice(int v) {
        Desk& d = desks[v];
        if (d.active) sections[d.note.part].retire(d.memory[d.latest()]);
        d.active = false;
        sounding[v] = 0;
        strength[v] = 0.0;
    }

    void follow(int v, int frame) {
        Desk& d = desks[v];
        Note& n = d.note;
        Touch& t = d.touch;
        const bool fresh = n.age == 0.0;
        expression(t, v, fresh ? 1.0 : smoothing);
        const double slide = n.journey > 0.0 ? ease(n.transit / n.journey) : 1.0;
        n.finger = lerp(n.startKey, n.key, slide);
        t.pitch = n.finger + (voicePitch(v, frame) - n.key);
        for (int k = 0; k < n.count; ++k) d.strings[k].follow(n, t, dt, step);

        const double balance = sections[n.part].balance(t.pitch);
        const double pluckGain = n.part <= kViolin ? 1.49 : (n.part == kBass ? 1.02 : 1.34);
        const double scale = n.style == kPizz ? pluckGain : (n.style == kArco ? 1.0 : 0.97);
        const double force = 0.071 * scale * n.trim * pow(0.035 + 0.965 * t.dynamic, n.exponent);
        const double weight = n.bowWeight(t.dynamic);
        const double fade = n.fade();
        const double amp = force * balance * weight * t.volume * fade;
        d.left.aim(amp * sqrt(1.0 - t.pan), step, fresh);
        d.right.aim(amp * sqrt(1.0 + t.pan), step, fresh);
        const double effort = unit(t.dynamic * weight * t.volume) * fade;
        const double energy = n.energy();
        d.effort.aim(effort * effort * energy, step, fresh);
        d.remaining = tick;
        n.advance(dt);
        sounding[v] = n.key + 1;
        playingPart[v] = max(kViolin, n.part);
        const double level = effort * sqrt(energy);
        strength[v] = level;
        const Player& first = d.strings[0];
        if (n.style == kSpic)
            travel[v] = 47.0 * first.direction * (ease(n.age / n.rise) - 0.5);
        else if (n.style == kPizz)
            travel[v] = 9.0 * level;
        else
            travel[v] = (n.style == kTrem ? 16.0 : 82.0) * first.direction * (first.change - 0.5);
    }

    int play(int v, int frames) {
        Desk& d = desks[v];
        int i = 0;
        while (i < frames) {
            if (d.remaining == 0) {
                if (d.note.fade() == 0.0) {
                    d.active = false;
                    voiceFinished(v);
                    sounding[v] = 0;
                    strength[v] = 0.0;
                    break;
                }
                follow(v, i);
            }
            const int run = min(d.remaining, frames - i);
            d.render(i, run, bridge);
            i += run;
        }
        return i;
    }

    void process(Block& io) {
        for (int p = 0; p < sections.size(); ++p) {
            int played = 0;
            for (int v = 0; v < kVoices; ++v) {
                if (desks[v].active && desks[v].note.part == p)
                    played = max(played, play(v, io.frames));
            }
            sections[p].radiate(io, bridge, load, played);
        }
        for (int i = 0; i < io.frames; ++i) {
            // As desks divide, each loud part gives up a little power.
            // The slow return preserves the tail of a ringing chord.
            voices += (load[i] - voices) * (load[i] > voices ? divide : settle);
            load[i] = 0.0;
            const double share = 1.0 / sqrt(1.0 + 0.126 * max(0.0, voices - 5.0));
            hall.hear(share * io[0][i], share * io[1][i], room.at(i), width.at(i));
            const double gain = dbToGain(output.at(i));
            io[0][i] = hall.l * gain;
            io[1][i] = hall.r * gain;
            heldL = max(heldL * fall, abs(io[0][i]));
            heldR = max(heldR * fall, abs(io[1][i]));
        }
        peakL.set(max(-96.0, gainToDb(heldL)));
        peakR.set(max(-96.0, gainToDb(heldR)));
    }

#include "editor.h"
};
