// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
#include <supple/script.h>

#include "../../common/script/keyboard.h"
#include "../../common/script/room.h"

#include "scale.h"

#include "preparation.h"
#include "strings.h"

#include "body.h"

struct Key {
    Strings strings;
    Knuckle action;
    Knuckle shank;
    Knuckle heel;
    Random contact;
    double burst = 0.0;
    double rub = 0.;
    double rail = 0.0;
    double friction = 0.0;
    double fibre = 0., fibrePole = 0., pressure = 0., compress = 0.;
    double touchDown = 0.0;
    int foot = 0;
    int returnAt = -1;
    int restAt = -1;
    Buffer<double> memory;
    bool live = false;
    bool free = false;
    bool caught = false;
    bool repeated = false;
    bool resting = false;
    bool bare = false;
    bool touching = false;
    int age = 0;
    int note = 0;
    int bed = 0;
    int hit = 0;
    int past = 0;
    double gain = 0.0;
    double velocity = 0.0;
    double swell = 0.0;
    double bloom = 0.0;
    double balance = 0.0;
    double damperGain = 1.0;
    double shade = 0.0;
    double release = 0.0;
    double weight = 0.0;
    double recoil = 0.0;
    double level = 1.0;
    double pan = 0.0;
    double light = 0.0;
};

struct Linden : Instrument {
    static constexpr Info info = {.name = "Linden",
                                  .id = "com.suppleaudio.linden",
                                  .vendor = "Supple Audio",
                                  .version = "1.0.0",
                                  .description =
                                      "Acoustic and prepared piano. A grand, two uprights, three "
                                      "pedals and a movable microphone pair.",
                                  .features = {"com.suppleaudio:piano", "synthesizer", "stereo"},
                                  .voices = 64};

    Param piano = choice("Piano", {"Grand", "Old upright", "Studio upright"}, 0)
                      .keys({"grand", "old", "studio"})
                      .in("Instrument")
                      .help("Choose the frame, action and strings for the next notes.");
    Param voicing = percent("Voicing", 0, -100, 100)
                        .polyModulated()
                        .in("Instrument")
                        .help("Soften the felt to the left or harden the attack to the right.");
    Param touch = percent("Touch", 0, -100, 100)
                      .polyModulated()
                      .in("Instrument")
                      .help(
                          "A light action reaches forte sooner. A heavy action gives more room for "
                          "quiet playing.");
    Param character =
        percent("Character", 50)
            .polyModulated()
            .in("Instrument")
            .help("Open up the unisons and let the tuning and hammer blows vary more.");
    Param tuning = frequency("A4", 415, 466, 440)
                       .in("Tuning")
                       .help("Set the concert pitch of the next notes.");
    Param stretch =
        percent("Stretch", 100, 0, 150)
            .in("Tuning")
            .help("Tune bass notes lower and treble notes higher to match their stiff strings.");
    Param decay =
        percent("Decay", 100, 35, 200)
            .polyModulated()
            .in("Strings")
            .help("Scale the ringing time of new notes before a damper touches the strings.");
    Param release = milliseconds("Release", 90, 1350, 350)
                        .in("Strings")
                        .help("Time for a middle note to fall 60 dB under its damper.");
    Param sympathy = percent("Sympathy", 45)
                         .smoothed(20)
                         .in("Strings")
                         .help("Hear other open strings respond through the bridge.");
    Param body = percent("Soundboard", 50)
                     .smoothed(20)
                     .in("Strings")
                     .help("Bring out the wooden resonances behind the strings.");
    Param mechanics = percent("Action", 45)
                          .smoothed(20)
                          .in("Strings")
                          .help("Set the sound of the keys, returning dampers and pedal linkage.");
    Param distance =
        percent("Distance", 26)
            .smoothed(20)
            .in("Microphones")
            .help("Move the microphone pair away from the hammers and towards the room.");
    Param width = percent("Width", 100, 0, 160)
                      .smoothed(20)
                      .in("Microphones")
                      .help("Set the stereo spread from mono to a wide seat at the keyboard.");
    Param room =
        percent("Room", 17)
            .smoothed(20)
            .in("Microphones")
            .help("Blend the first reflections and the diffuse sound of the room into the pair.");
    Param level = decibels("Level", -36, 9, 0)
                      .smoothed(20)
                      .in("Microphones")
                      .help("Trim the stereo output after the microphones.");
    Param soft = percent("Soft", 0).in("Pedals").help(
        "CC67 or this pedal shifts the grand hammers or shortens upright travel.");
    Param sostenuto =
        toggle("Sostenuto", false)
            .in("Pedals")
            .help("Catch only the dampers of keys held now. MIDI CC66 works here too.");
    Param sustain = percent("Sustain", 0)
                        .in("Pedals")
                        .help(
                            "CC64 or this pedal lifts all dampers. Half pedal or "
                            "catch a fading chord.");
    Param preparation = choice("Preparation", {"Open", "Felt", "Harmonic", "Bolt", "Bead"}, 0)
                            .keys({"open", "felt", "harmonic", "bolt", "bead"})
                            .in("Workshop")
                            .help(
                                "Rest felt on the wires, touch a harmonic, clamp a bolt or let a "
                                "bead bounce. Applies at the next blow.");
    Param prepPoint =
        percent("Position", 50, 3, 97)
            .polyModulated()
            .activeUnless(preparation, {"open"})
            .in("Workshop")
            .help("Place the object along the wire, from the tuning pin towards the bridge.");
    Param prepDepth =
        percent("Amount", 65)
            .polyModulated()
            .activeUnless(preparation, {"open"})
            .in("Workshop")
            .help(
                "Set contact pressure or the mass of the object. At zero the strings play freely.");
    Param lowKey = integer("Low key", 21, 108, 21)
                       .in("Workshop")
                       .activeUnless(preparation, {"open"})
                       .help("First prepared MIDI key. The two limits may cross.");
    Param highKey = integer("High key", 21, 108, 108)
                        .in("Workshop")
                        .activeUnless(preparation, {"open"})
                        .help("Last prepared MIDI key, inclusive.");
    Param peakLeft = decibels("Left peak", -96, 12, -96)
                         .meter()
                         .in("Output")
                         .help("Left microphone peak in dBFS.");
    Param peakRight = decibels("Right peak", -96, 12, -96)
                          .meter()
                          .in("Output")
                          .help("Right microphone peak in dBFS.");

    void factoryPatches(Patches& p) {
        p.add("Open lid").set(piano, "grand");
        p.add("Front row")
            .set(piano, "grand")
            .set(voicing, 18)
            .set(distance, 78)
            .set(room, 61)
            .set(body, 58)
            .set(width, 119)
            .set(mechanics, 20)
            .set(sympathy, 68)
            .set(decay, 119)
            .set(level, -1);
        p.add("Blue hour")
            .set(piano, "grand")
            .set(voicing, -48)
            .set(soft, 39)
            .set(decay, 129)
            .set(release, 517)
            .set(room, 31)
            .set(distance, 39)
            .set(sympathy, 74)
            .set(level, 2);
        p.add("Close hammers")
            .set(piano, "grand")
            .set(distance, 4)
            .set(width, 125)
            .set(room, 5)
            .set(voicing, 29)
            .set(touch, -14)
            .set(mechanics, 66)
            .set(decay, 84)
            .set(release, 249);
        p.add("Old upright").set(piano, "old");
        p.add("Dance hall")
            .set(piano, "old")
            .set(voicing, 48)
            .set(character, 91)
            .set(touch, -16)
            .set(body, 62)
            .set(release, 236)
            .set(room, 24)
            .set(mechanics, 65);
        p.add("Sunday parlour")
            .set(piano, "old")
            .set(voicing, -27)
            .set(character, 35)
            .set(room, 9)
            .set(width, 64)
            .set(distance, 46)
            .set(decay, 109)
            .set(mechanics, 60);
        p.add("Radio miniature")
            .set(piano, "old")
            .set(distance, 73)
            .set(width, 0)
            .set(voicing, 11)
            .set(decay, 62)
            .set(body, 84)
            .set(room, 12)
            .set(character, 67);
        p.add("Studio upright").set(piano, "studio");
        p.add("Bare wood")
            .set(piano, "studio")
            .set(distance, 6)
            .set(room, 0)
            .set(width, 43)
            .set(body, 66)
            .set(mechanics, 78)
            .set(release, 208)
            .set(touch, -12)
            .set(decay, 85)
            .set(sympathy, 25)
            .set(voicing, 7);
        p.add("Felt rail")
            .set(piano, "studio")
            .set(preparation, "felt")
            .set(prepPoint, 11.)
            .set(prepDepth, 26.)
            .set(voicing, -56)
            .set(soft, 71)
            .set(level, 4)
            .set(touch, -20)
            .set(room, 21)
            .set(distance, 15)
            .set(mechanics, 53);
        p.add("Over the rooftops")
            .set(piano, "studio")
            .set(voicing, 33)
            .set(character, 64)
            .set(decay, 141)
            .set(sympathy, 77)
            .set(room, 51)
            .set(distance, 61)
            .set(width, 134)
            .set(release, 560);
        p.add("Under wool")
            .set(piano, "studio")
            .set(preparation, "felt")
            .set(prepPoint, 9.)
            .set(prepDepth, 74.)
            .set(soft, 31)
            .set(character, 39)
            .set(level, 4)
            .set(width, 87)
            .set(mechanics, 53)
            .set(room, 9)
            .set(sympathy, 16);
        p.add("Mute on the wheel")
            .set(preparation, "felt")
            .set(prepPoint, 16.)
            .set(prepDepth, 0.)
            .set(room, 6)
            .set(sympathy, 16)
            .route("modwheel>prep_depth", 100);
        p.add("Glass harmonics")
            .set(preparation, "harmonic")
            .set(prepPoint, 50.)
            .set(prepDepth, 95.)
            .set(voicing, 16)
            .set(mechanics, 32)
            .set(decay, 118)
            .set(room, 38)
            .set(distance, 38)
            .set(sympathy, 70)
            .set(level, 2);
        p.add("Thirds of a string")
            .set(piano, "old")
            .set(preparation, "harmonic")
            .set(prepPoint, 100. / 3.)
            .set(prepDepth, 93.)
            .set(highKey, 69)
            .set(body, 28)
            .set(voicing, 36)
            .set(touch, -23)
            .set(character, 40)
            .set(room, 24);
        p.add("Bell metal")
            .set(preparation, "bolt")
            .set(prepPoint, 32.)
            .set(prepDepth, 82.)
            .set(lowKey, 48)
            .set(character, 29)
            .set(voicing, 31)
            .set(decay, 135)
            .set(room, 29)
            .set(body, 31)
            .set(release, 620)
            .set(level, 1);
        p.add("Loose change")
            .set(piano, "old")
            .set(preparation, "bead")
            .set(prepPoint, 18.)
            .set(prepDepth, 64.)
            .set(lowKey, 33)
            .set(highKey, 85)
            .set(room, 7)
            .set(distance, 12)
            .set(voicing, -17)
            .set(release, 238)
            .set(body, 37);
    }

    Scales scales;
    Array<Course, 264> courses;
    Array<Key, 64> keys;
    Harp harp;
    Plate plate;
    Air air;
    Casework cabinet;
    Trapwork linkage;
    Buffer<double> spill;
    Random hand;
    bool started = false;
    double damperLift = 0.0, shiftLift = 0.0;
    SharedArray<double, 3> feet;
    bool sostenutoDown = false;
    bool softDown = false;
    bool pedalDown = false;
    int still = 0;  // frames since the last key's own strings came to rest
    bool moved = true;
    int history = 0;
    int here = 0;
    double sr = 48000.0;
    double rise = 0.0;
    double fall = 0.0;
    double smooth = 0.0;
    double mute = 0.0;
    double slow = 0.0;
    double pl = 0.0;
    double pr = 0.0;
    SharedArray<float, 88> energy;
    SharedArray<float, 88> down;
    SharedArray<float, 1> liftHeight;

    void prepare() {
        sr = sampleRate();
        hand.seed(1771);
        for (int i = 0; i < 88; ++i) {
            courses[i].cut(scales.concert, i + 21, 0);
            courses[i + 88].cut(scales.parlour, i + 21, 1);
            courses[i + 176].cut(scales.console, i + 21, 2);
        }
        history = roundToInt(0.0023 * sr);
        spill.resize(2 * history);
        for (Key& k : keys) {
            k.strings.hammer.prepare(sr);
            k.strings.crown.prepare(sr);
            k.memory.resize(2 * history);
        }
        plate.prepare(sr);
        air.prepare(sr);
        cabinet.prepare(sr);
        linkage.set(sr);
        smooth = 1 - exp(-1.0 / (sr * 0.006));
        mute = 1 - exp(-1.0 / (sr * 0.0038));
        rise = exp(-6.90776 / (sr * 0.36));
        fall = exp(-1.0 / (0.22 * sr));
    }

    void pedalChange(int number, int value) {
        feet[number == 67 ? 0 : number == 66 ? 1 : 2] = value / 127.0;
        moveRail();
    }

    // The controller and the drawing can each hold a pedal away from its stop.
    void moveRail() {
        const double lift = max(sustain.value(), feet[2]);
        if (lift != damperLift) moved = true;
        damperLift = lift;
        shiftLift = max(soft.value(), feet[0]);
        const bool latch = sostenuto.on() || feet[1] > .5;
        if (latch != sostenutoDown) {
            for (Key& k : keys) k.caught = latch && k.live && !k.free;
            sostenutoDown = latch;
            moved = true;
            if (started) linkage.move(latch ? 0.0017 : -0.0015);
        }
        const bool shift = shiftLift > (softDown ? 0.47 : 0.53);
        if (shift != softDown && started) linkage.move(shift ? 0.0013 : -0.0011);
        softDown = shift;
        const bool lifted = damperLift > (pedalDown ? 0.47 : 0.53);
        if (lifted != pedalDown && started) linkage.move(lifted ? 0.0042 : -0.0037);
        pedalDown = lifted;
        slow = (1 - exp(-6.90776 / (sr * release * 0.001))) * (1 - damperLift) * (1 - damperLift) *
               (1 - damperLift);
    }

    void update() {
        moveRail();
        if (piano.changed() || tuning.changed() || stretch.changed()) moved = true;
    }

    // One physical key owns the damper even under repeated notes. Let the
    // old motion run out alongside the new blow instead of starting cold.
    void startVoice(int v) {
        const int key = voiceKey(v);
        if (key < 21 || key > 108) {
            voiceFinished(v);
            return;
        }
        bool caught = false;
        for (Key& old : keys) {
            if (old.live && old.note == key) {
                old.repeated = true;
                if (old.caught) caught = true;
            }
        }
        Key& k = keys[v];
        const int model = piano.index();
        const Course& a = courses[model * 88 + key - 21];
        const double force = pow(max(0.0001, voiceVelocity(v)), exp2(touch.forVoice(v) * 0.85));
        const double variation = hand.bipolar();
        const double age = 2 * character.forVoice(v);
        const double reach = shiftLift * (model == 0 ? 0.23 : 0.38);
        const double speed = force * (1 - reach);
        const double root =
            mtof(key) * tuning / 440.0 * exp2((a.pitch * stretch + a.pin * age) / 1200);
        const double travelTime = model == 0 ? .0022 : (model == 1 ? .00088 : .00145);
        const int flight = roundToInt(sr * (travelTime + .0021 * (1 - force)));
        k.note = key;
        k.live = true;
        k.free = false;
        k.caught = caught;
        k.repeated = false;
        k.resting = false;
        k.touching = false;
        k.bare = key >= (model == 1 ? 86 : 89);
        k.age = 0;
        k.past = 0;
        k.hit = flight;
        k.bed = flight + roundToInt(sr * (0.0043 + 0.0046 * (1 - speed)));
        k.velocity = speed;
        k.swell = 1.0;
        const double upper = span(key, 70, 103);
        const double middle = span(key, 37, 52) * (1 - span(key, 69, 84));
        const double spread = model == 1 ? 0.0059 * middle : (model == 2 ? -0.0018 * middle : 0.0);
        k.bloom = exp(-1.0 / (sr * (0.0047 - 0.0026 * upper + spread + 0.33 / root)));
        k.balance = (model == 0 ? 0.198 : 0.06) * clamp((key - 59.0) / 40, -1.0, 1.0);
        k.damperGain = 1.0;
        k.shade = 0.0;
        k.release = (0.60 + 0.81 * span(key, 25, 86)) * (model == 1 ? 0.79 : 1.0);
        const double felt = span(key, 65, 83) * (1 - span(key, 92, 105));
        const double response =
            model == 2
                ? 1.37 + 0.84 * speed * span(key, 31, 61) + 0.57 * upper + 0.69 * (1 - speed) * felt
                : (model == 1 ? 1.21 + 0.26 * upper
                              : 1.08 + 0.45 * span(key, 45, 78) + 0.39 * upper);
        k.gain = 0.047 * a.weight * pow(speed, response) * (1 + 0.022 * variation * age);
        k.level = voiceVolume(v);
        k.pan = voicePan(v) * 2 - 1;
        k.light = speed;
        k.weight = (0.25 + 0.75 * speed) * (model == 1 ? 0.0089 : 0.0051) *
                   (1 + 1.07 * span(key, 73, 106));
        const double friction = model == 1 ? 1.23 : (model == 2 ? 0.85 : 1.0);
        k.action.set(sr, (132 + 1.13 * key + 25 * variation) * friction, 2.27,
                     0.024 * (1 + 0.19 * variation), hand.below(300000) + 6);
        k.action.knock((model == 0 ? .039 : (model == 2 ? .31 : .5)) * k.weight, .19 + speed * .18);
        const int seed = hand.below(201883);
        k.contact.seed(seed + 32);
        k.heel.set(sr, (model == 0 ? 87 : (model == 1 ? 137 : 106)) + 12 * variation, 2.27,
                   (model == 2 ? .094 : .083) * (1. - .36 * upper * (1. - speed)), seed + 89);
        // On a quiet high note the short wooden shank is often louder
        // than the wire. Its flexing depends on travel as well as speed.
        const double wood = span(key, 66, 92);
        const double flex = (model == 0 ? 792 + 192 * wood : 468 + 168 * wood) + 21 * variation;
        const double stock = model == 0 ? 0.014 : (model == 1 ? 0.016 : 0.038);
        const double shortKey = span(key, 76, 102) * (1. - speed);
        const double flexTime = (model == 2 ? .021 : .018) * (1. - .265 * shortKey);
        k.shank.set(sr, flex, model == 0 ? .61 : 1.53, flexTime, seed + 157);
        k.recoil = stock * wood * pow(speed, model == 2 ? 0.42 : 0.56) * (1 + variation * .14) *
                   (1. + .31 * shortKey);
        k.foot = k.bed + roundToInt(sr * (0.009 + 0.004 * variation + 0.012 * (1 - speed)));
        k.returnAt = -1;
        k.restAt = -1;
        k.friction = exp(-1 / (sr * (0.017 + 0.0036 * variation)));
        // The jack moves first. The hammer packs the felt as it meets
        // the wire. Both the rate and the texture depend on the action.
        k.pressure = model == 0 ? .024 : (model == 2 ? .17 : .26);
        k.compress = 1 - exp(-1 / (sr * (.00062 + .00083 * (1 - speed))));
        k.fibre = 0.;
        const double cutoff = model == 2 ? 515 + 9070 * span(key, 67, 91) : 12400;
        k.fibrePole = 1 - exp(-twoPi * cutoff / sr);
        const double caseSize = model == 0 ? 0.81 : (model == 1 ? 1.08 : 1.65);
        const double oak = model == 0 ? .43 : (model == 1 ? .28 : .27);
        const double corner = span(key, 66, 87) * speed;
        k.touchDown = (oak - .19 * span(key, 54, 82) + .29 * corner) * caseSize * k.gain *
                      (1.13 - .32 * speed);
        // The heel still meets the key bed over a very quiet, short wire.
        const double heel = (model == 0 ? .39 : (model == 2 ? .37 : .22)) * (1 - speed);
        k.touchDown += k.weight * heel * span(key, 77, 105);
        const double lift = span(key, 48, 106);
        const double depth = model == 2 ? 1.21 + 0.65 * (1 - speed) : 1.0;
        const double bass = 1 + 0.47 * (1 - span(key, 24, 40)) * speed;
        const double knock = (0.69 + 0.38 * speed) * (1.28 + 1.47 * lift * lift) * depth * bass;
        // On a short wire the shank pushes against its bushing even
        // when the hammer only grazes the string.
        k.rub = shortKey * k.recoil * (model == 0 ? 1.47 : .55) * sqrt(sr / 48000.);
        k.burst = k.gain * knock * caseSize * sqrt(sr / 48000.0);
        const double steel = model == 0 ? .109 : (model == 1 ? .255 : .014);
        const double top = span(key, 87, 108);
        const double winding = 1 - span(key, 29, 47);
        const double edge = .012 + steel * span(key, 38, 69) + top * top * .47 +
                            winding * (model == 0 ? .084 : (model == 1 ? .23 : .007));
        k.rail =
            (edge * speed * speed + (model == 2 ? .065 : .14) * shortKey) * (1 - .54 * shiftLift);
        Preparation prep;
        const int left = roundToInt(lowKey.value()), right = roundToInt(highKey.value());
        if (preparation.index() && key >= min(left, right) && key <= max(left, right))
            prep.place(preparation.index(), key, prepPoint.forVoice(v), prepDepth.forVoice(v));
        const double power =
            model == 0 ? scales.concert.compression
                       : (model == 1 ? scales.parlour.compression : scales.console.compression);
        // Delay the first vibration at the bridge. The sound of the action
        // reaches the case immediately, ahead of the bass note.
        const int travel = roundToInt(sr * (model == 1 ? 0.28 : 0.22) / root);
        k.strings.strike(a, key, model, sr, root, speed, shiftLift, voicing.forVoice(v), age,
                         decay.forVoice(v), variation, power, flight + travel, prep);
        moved = true;
    }

    void releaseVoice(int v) {
        Key& k = keys[v];
        if (!k.live || k.free) return;
        k.free = true;
        k.resting = false;
        k.action.knock(-k.weight * 0.27, 0.12);
        const double returnTravel = k.contact.bipolar();
        k.returnAt = k.age + roundToInt((0.042 + 0.018 * returnTravel) * sr);
        k.restAt = k.age + roundToInt((0.128 + 0.041 * returnTravel) * sr);
        moved = true;
    }

    // A stolen voice leaves a short reflected end of its own signal. The
    // ring is shared so a full chord can be stolen on one sample.
    void stopVoice(int v) {
        Key& k = keys[v];
        if (!k.live) return;
        const int end = min(k.age, history);
        int write = here;
        int read = k.past;
        for (int i = 0; i < end; ++i) {
            if (--read < 0) read = history - 1;
            const double t = 1.0 - static_cast<double>(i) / end;
            const double fade = t * t * (3.0 - 2.0 * t);
            spill[write] += fade * k.memory[read];
            spill[write + history] += fade * k.memory[read + history];
            if (++write == history) write = 0;
        }
        k.live = false;
        moved = true;
    }

    void dampers() {
        harp.open.fill(0.0);
        for (const Key& k : keys)
            if (k.live && (!k.free || k.caught)) harp.lift(k.note);
        if (piano.index() == 0)
            harp.losses(sr, damperLift, tuning, stretch, scales.concert, 89);
        else if (piano.index() == 1)
            harp.losses(sr, damperLift, tuning, stretch, scales.parlour, 86);
        else
            harp.losses(sr, damperLift, tuning, stretch, scales.console, 89);
        moved = false;
    }

    // A pedal may hold a note for ever, so no end is known while a key's own
    // strings move. After the last of them the open strings, the case and the
    // room go on, for as long as the pedal lets the strings.
    void ringOut(int frames) {
        bool live = false;
        for (const Key& k : keys) live = live || k.live;
        const double damped = 1.0 - damperLift;
        const int left = roundToInt(sr * (4.0 + 18.0 / (1.3 + 48.0 * damped * damped)));
        still = live ? 0 : min(still + frames, left);
        setTail(still < left ? -1 : left);
        setSettling(left);
    }

    void display() {
        double bounce = 0.;
        for (int i = 0; i < 88; ++i) {
            down[i] = 0.0f;
            energy[i] = 0.0f;
        }
        for (const Key& k : keys) {
            if (!k.live) continue;
            const int j = k.note - 21;
            if (!k.free) down[j] = static_cast<float>(k.velocity);
            energy[j] = static_cast<float>(max(energy[j], k.light));
            if (k.strings.rolling && !k.resting)
                bounce = max(bounce, k.strings.bead.height * k.damperGain);
        }
        liftHeight[0] = static_cast<float>(bounce);
        peakLeft.set(clamp(gainToDb(pl), -96.0, 12.0));
        peakRight.set(clamp(gainToDb(pr), -96.0, 12.0));
    }

    void process(Block& io) {
        started = true;
        Array<int, 64> active;
        int count = 0;
        for (int v = 0; v < 64; ++v)
            if (keys[v].live) active[count++] = v;
        for (int i = 0; i < io.frames; ++i) {
            if (moved) dampers();
            const double proximity = distance.at(i);
            const double noise = mechanics.at(i) * 2;
            const double amount = noise * noise * (1.08 - 0.58 * proximity);
            double impact = 0.0;
            double shock = 0.;
            double tap = 0.0;
            double m = spill[here] + amount * linkage.advance();
            double s = spill[here + history];
            spill[here] = 0.0;
            spill[here + history] = 0.0;
            if (++here == history) here = 0;
            for (int j = 0; j < count; ++j) {
                const int v = active[j];
                Key& k = keys[v];
                if (!k.live) continue;
                if (k.resting) {
                    // A silent key still holds a damper off the strings.
                    // Keep that information for the bridge and sostenuto.
                    if (k.repeated || (k.free && !k.caught)) {
                        k.live = false;
                        voiceFinished(v);
                        moved = true;
                    }
                    continue;
                }
                if ((k.age & 31) == 0) k.strings.tune(voicePitch(v, i) - k.note);
                if (k.age == k.hit) {
                    if (k.recoil > 0) k.shank.knock(k.recoil, 0.072);
                    k.action.knock(.41 * k.weight, .40);
                }
                if (k.age == k.bed) {
                    k.action.knock(-(.34 + .43 * k.velocity) * k.weight, .26);
                    if (k.recoil > 0) k.shank.knock(-0.39 * k.recoil * k.velocity, 0.064);
                }
                if (k.age == k.foot) k.heel.knock(k.touchDown, 0.12);
                if (k.age == k.returnAt) k.heel.knock(-0.38 * k.weight, 0.21);
                if (k.age == k.restAt) {
                    k.heel.knock(0.41 * k.weight, 0.13);
                    k.action.knock(-0.64 * k.weight, 0.11);
                }
                if (k.burst + k.rub > 0.00000009) {
                    if (k.age >= k.hit) k.pressure += k.compress * (1. - k.pressure);
                    const double grain = k.contact.bipolar();
                    k.fibre += k.fibrePole * (grain - k.fibre);
                    k.rub *= k.friction;
                    const double brush =
                        (k.burst + amount * k.rub) * k.pressure * k.fibre * k.level;
                    impact += brush;
                    if (k.age >= k.hit) tap += k.rail * brush;
                    k.burst *= k.friction;
                }
                const bool closed = k.free && !k.caught && !k.bare;
                const bool touching = closed && !pedalDown;
                if (touching && !k.touching && !k.repeated)
                    k.action.knock(0.36 * k.weight * (1 - damperLift), 0.32);
                k.touching = touching;
                const double damping = closed ? slow * k.release : 0.0;
                k.shade += mute * (damping - k.shade);
                if (k.shade < 1.0e-14) k.shade = 0.0;
                k.strings.advance(k.shade);
                shock += k.level * k.gain * k.damperGain * k.strings.shock;
                k.damperGain *= k.repeated ? rise : 1 - k.shade;
                k.level += smooth * (voiceVolume(v) - k.level);
                k.pan += smooth * (2 * voicePan(v) - 1 - k.pan);
                k.swell = k.swell < 0.000000001 ? 0.0 : k.swell * k.bloom;
                const double gain = k.damperGain * k.gain * (1 - k.swell);
                const double action = k.action.advance();
                const double shaft = k.shank.advance();
                const double foot = k.heel.advance();
                const double x =
                    k.level * (gain * k.strings.mid + amount * (action + shaft + foot));
                const double y = k.level * gain * k.strings.side + x * (k.balance + k.pan);
                m += x;
                s += y;
                k.memory[k.past] = x;
                k.memory[k.past + history] = y;
                if (++k.past == history) k.past = 0;
                ++k.age;
                if ((k.age & 511) == 0 && !k.strings.contacting()) {
                    const double energyLeft = k.strings.prune(gain);
                    k.light = min(1.0, sqrt(sqrt(energyLeft)) * 3.25);
                    k.resting = k.strings.quiet() && k.action.left == 0 && k.shank.left == 0 &&
                                k.heel.left == 0;
                }
            }
            const double board = body.at(i);
            // Most of the sustained motion goes through the bridge. Only
            // a small part feeds the narrow resonances in the case.
            cabinet.advance((0.67 + 0.39 * amount) * impact + 0.057 * m, tap);
            const double incidental = 0.86 * sqrt(2 * board);
            m += incidental * cabinet.mid;
            s += incidental * cabinet.side;
            harp.advance(m, shock);
            const double ring = sympathy.at(i) * 0.49;
            m += ring * harp.mid;
            s += ring * harp.side;
            plate.advance(m, s);
            const double wood = board * (0.31 + 0.38 * proximity);
            m += wood * plate.mid;
            s += wood * plate.side;
            air.advance(m, s, proximity, room.at(i));
            const double spread = air.side * width.at(i);
            // Leave room for a full two-hand chord with the pedal down.
            const double output = 0.72 * dbToGain(level.at(i));
            const double l = (air.mid - spread) * output;
            const double r = (air.mid + spread) * output;
            pl = max(pl * fall, abs(l));
            pr = max(pr * fall, abs(r));
            io[0][i] = l;
            io[1][i] = r;
        }
        ringOut(io.frames);
        display();
    }

#include "editor.h"
};
