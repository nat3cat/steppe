// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
#include <supple/script.h>

struct ChordPull : Module {
    static constexpr ModuleInfo info = {
        .name = "Chord Pull",
        .id = "com.suppleaudio.rack.chordtones",
        .vendor = "Supple Audio",
        .description =
            "Draw a melody into a chord, or let each suspension resolve on a later beat.",
        .tags = {"pitch", "quantizer", "chord", "suspension"}};

    Param aim = choice("Aim", {"Near", "Down", "Up"}, 0)
                    .help("Resolve to the nearest tone, down or up. A tie goes up.");
    Param pull =
        percent("Pull", 100)
            .help("How far to move from the original pitch towards the selected chord tone.");
    Param voiced =
        toggle("Voiced", false)
            .help("Use the exact registers in Chord. Otherwise every octave is available.");
    Param window =
        cents("Window", 0, 100, 15)
            .help("A match within this many cents opens Inside, even while waiting to resolve.");

    Input in = pitchIn("In").help(
        "Melody in octaves from C4, mono or poly. Its voices are independent of Chord.");
    Input strike = gateIn("Strike").help(
        "Take In and Touch on a rise. Leave open for continuous pitch tracking.");
    Input touch = unipolarIn("Touch").normal(0.8).help("Melody velocity, normally 0.8.");
    Input chord = pitchIn("Chord").help(
        "One pitch per channel, including microtones. Defaults to a C major triad.");
    Input active = gateIn("Active").normal(1.0).help(
        "Held channels of Chord. Leave open to use all. An empty chord admits no new notes.");
    Input resolve = gateIn("Resolve").help(
        "Play In first and resolve on the next rise. High at the attack resolves immediately. "
        "Without Strike, high engages Pull.");
    Output pitch =
        pitchOut("Pitch").help("The melody pulled into the harmony, one channel per melody voice.");
    Output gate = gateOut("Gate").help(
        "Strike with a one-frame break at resolution, or a 1 ms trigger on change without Strike.");
    Output velocity =
        unipolarOut("Vel").help("Touch from the original attack, kept through its resolution.");
    Output inside = gateOut("Inside").help(
        "High when the source note is already within Window of a chord tone.");
    Output interval =
        pitchOut("Move").help("Full distance to the target in signed octaves, before Pull.");

    struct Part {
        Trigger key;
        Trigger release;
        Pulse pulse;
        bool ready = false;
        bool valid = false;
        bool open = false;
        double source = 0.0;
        double strength = 0.0;
        double note = 0.0;
        double delta = 0.0;
        double distance = 0.0;
    };
    Array<Part, 16> parts;
    int previousWidth = 0;
    Array<Trigger, 16> held;
    Array<double, 16> tones;

    int collect(int i) {
        const int n = chord.connected() ? chord.channels() : 3;
        int count = 0;
        for (int k = 0; k < n; ++k) {
            held[k].rose(active[k][i]);
            if (!held[k].high()) continue;
            tones[count] =
                chord.connected() ? chord[k][i] : (k == 0 ? 0.0 : (k == 1 ? 4.0 : 7.0) / 12.0);
            ++count;
        }
        return count;
    }

    void select(Part& v, int count, int direction) {
        double low = 0.0;
        double high = 0.0;
        bool below = false;
        bool above = false;
        for (int k = 0; k < count; ++k) {
            const double d = tones[k] - v.source;
            const double down = voiced.on() ? d : d - ceil(d - 1.0e-10);
            const double up = voiced.on() ? d : d - floor(d + 1.0e-10);
            if (down <= 1.0e-10 && (!below || down > low)) {
                low = down;
                below = true;
            }
            if (up >= -1.0e-10 && (!above || up < high)) {
                high = up;
                above = true;
            }
        }
        const bool nearLow = below && (!above || -low < high - 1.0e-10);
        v.distance = abs(nearLow ? low : high);
        const bool useLow = direction == 0 ? nearLow : below && (direction == 1 || !above);
        v.delta = useLow ? low : high;
    }

    void process(int frames) {
        const int lines = max(1, max(max(in.channels(), strike.channels()),
                                     max(touch.channels(), resolve.channels())));
        if (lines < previousWidth) {
            Part released;
            for (int c = lines; c < previousWidth; ++c) parts[c] = released;
        }
        previousWidth = lines;
        pitch.setChannels(lines);
        gate.setChannels(lines);
        velocity.setChannels(lines);
        inside.setChannels(lines);
        interval.setChannels(lines);
        const bool played = strike.connected();
        for (int i = 0; i < frames; ++i) {
            const int count = collect(i);
            for (int c = 0; c < lines; ++c) {
                Part& v = parts[c];
                const bool attack = v.key.rose(strike[c][i]);
                const bool answer = v.release.rose(resolve[c][i]);
                bool change = false;
                if (!played || attack || (answer && v.key.high())) {
                    if (!played || attack) {
                        v.source = in[c][i];
                        v.strength = clamp(touch[c][i], 0.0, 1.0);
                    }
                    v.valid = count > 0;
                    if (v.valid) {
                        select(v, count, roundToInt(aim.at(i, c)));
                        const bool now = !resolve.connected() || v.release.high();
                        const double next = v.source + (now ? pull.at(i, c) * v.delta : 0.0);
                        change = !v.ready || abs(next - v.note) > 1.0e-9;
                        v.note = next;
                        v.ready = true;
                        if (!played && change) v.pulse.fire();
                    } else {
                        v.ready = false;
                        v.pulse.clear();
                    }
                }
                const double onset = v.pulse.next();
                v.open = played ? v.valid && v.key.high() && !(v.open && change) : onset > 0.0;
                pitch[c][i] = v.note;
                gate[c][i] = v.open ? 1.0 : 0.0;
                velocity[c][i] = v.strength;
                inside[c][i] = v.valid && (!played || v.key.high()) &&
                                       v.distance * 1200.0 <= window.at(i, c) + 1.0e-7
                                   ? 1.0
                                   : 0.0;
                interval[c][i] = v.valid ? v.delta : 0.0;
            }
        }
    }

    void factoryPatches(Patches& p) {
        p.add("Fall into place").set(aim, 1);
        p.add("Between the keys").set(pull, 65).set(window, 35);
        p.add("Inside the voicing").set(voiced, true);
    }
};
