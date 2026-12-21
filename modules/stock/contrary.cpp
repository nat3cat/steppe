// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
#include <supple/script.h>

struct Contrary : Module {
    static constexpr ModuleInfo info = {
        .name = "Contrary",
        .id = "com.suppleaudio.rack.contrary",
        .vendor = "Supple Audio",
        .description =
            "Reflect a melody in scale steps and let its answer enter on a different rhythm.",
        .tags = {"pitch", "counterpoint", "canon", "inversion"}};

    Param firstNote = toggle("First", false)
                          .in("Reflection")
                          .help("Measure Axis from the first note after Reset instead of C4.");
    Param reach = percent("Reach", 100, 0, 200)
                      .in("Reflection")
                      .help(
                          "100% mirrors each degree exactly. Contract to a pedal at zero or double "
                          "the distance at 200%.");
    Param shift = integer("Shift", -14, 14, 0)
                      .in("Reflection")
                      .help("Move the answer this many scale steps after reflection.");
    Param side = choice("Side", {"Free", "Below", "Above"}, 0)
                     .in("Answer")
                     .help(
                         "Let the parts cross or move the answer by octaves to keep it strictly "
                         "below or above the current melody.");
    Param lag =
        integer("Lag", 0, 8, 0)
            .in("Answer")
            .help("Answer a note this many attacks ago. Earlier notes adapt to the current scale.");

    Input in =
        pitchIn("In").help("Lead melody in octaves from C4. Each channel has independent memory.");
    Input strike = gateIn("Strike").help(
        "Write notes on each rise. Leave open to write on Clock or each change of scale degree.");
    Input touch = unipolarIn("Touch").normal(0.8).help(
        "Lead velocity, kept with the note it belongs to. Normally 0.8.");
    Input scale = pitchIn("Scale").help(
        "One shared set of pitches repeated every octave, in any order. Defaults to C major.");
    Input axis = pitchIn("Axis").help(
        "Centre of the reflection in octaves from C4, or from the first note when First is on.");
    Input clock = gateIn("Clock").help(
        "Answer on this gate, even between lead notes. Open answers each attack.");
    Input reset = gateIn("Reset").help(
        "Forget the first note and all delayed notes before processing new attacks.");
    Output pitch = pitchOut("Pitch").help("The reflected part in octaves from C4.");
    Output gate = gateOut("Gate").help(
        "Follows Clock or Strike once enough notes are stored. Without either, a 1 ms pulse on "
        "each answer.");
    Output velocity = unipolarOut("Vel").help("Velocity of the note being answered.");
    Output direct = pitchOut("Direct").help(
        "The remembered line before reflection, snapped to the same scale.");
    Output cross = gateOut("Cross").help(
        "A 1 ms pulse when the answer changes sides across the current lead, passing over "
        "unisons.");

    struct Scale {
        Array<double, 16> tones;
        int size = 0;
        void include(double pitchClass) {
            const double x = pitchClass - floor(pitchClass + 1.0e-9);
            int k = 0;
            while (k < size && tones[k] < x - 1.0e-9) ++k;
            if (k < size && abs(tones[k] - x) < 1.0e-9) return;
            for (int j = size; j > k; --j) tones[j] = tones[j - 1];
            tones[k] = x;
            ++size;
        }
        double note(int degree) {
            const int k = wrap(degree, size);
            return tones[k] + idiv(degree - k, size);
        }
        int nearest(double target) {
            const int octave = floorToInt(clamp(target, -32.0, 32.0));
            const double value = target - octave;
            int left = 0;
            int right = size;
            while (left < right) {
                const int middle = (left + right) / 2;
                if (tones[middle] < value)
                    left = middle + 1;
                else
                    right = middle;
            }
            const int next = octave * size + left;
            return 2.0 * target < note(next - 1) + note(next) - 1.0e-9 ? next - 1 : next;
        }
    };
    struct Part {
        Trigger key;
        Trigger reply;
        Trigger clear;
        Pulse impulse;
        Pulse change;
        Array<double, 9> line;
        Array<double, 9> levels;
        int count = 0;
        int latest = 0;
        int direction = 0;
        double first = 0.0;
        double lastInput = 0.0;
        double answer = 0.0;
        double source = 0.0;
        double strength = 0.0;
        bool ready = false;
    };
    Array<Part, 16> parts;
    int previousWidth = 0;

    Scale map;
    Array<double, 16> playedScale;
    int scaleWidth = -1;

    void read(int i) {
        const int width = scale.channels();
        bool changed = width != scaleWidth;
        for (int k = 0; k < width; ++k) {
            if (playedScale[k] != scale[k][i]) changed = true;
            playedScale[k] = scale[k][i];
        }
        if (!changed) return;
        scaleWidth = width;
        map.size = 0;
        if (width > 0) {
            for (int k = 0; k < width; ++k) map.include(playedScale[k]);
        } else {
            for (int k = 0; k < 7; ++k) map.include(((12 * k + 5) / 7) / 12.0);
        }
    }

    void answerNote(Part& v, int i, int c) {
        const int delay = roundToInt(lag.at(i, c));
        v.ready = v.count > delay;
        if (!v.ready) return;
        const int index = wrap(v.latest - delay, 9);
        const int original = map.nearest(v.line[index]);
        const int pivot = map.nearest(axis[c][i] + (firstNote.on() ? v.first : 0.0));
        const int distance = roundToInt((original - pivot) * reach.at(i, c));
        const int target = pivot - distance + roundToInt(shift.at(i, c));
        double note = map.note(target);
        const double lead = map.note(map.nearest(v.line[v.latest]));
        const int limit = roundToInt(side.at(i, c));
        if (limit == 1) note -= max(0.0, floor(note - lead + 1.0e-9) + 1.0);
        if (limit == 2) note += max(0.0, floor(lead - note + 1.0e-9) + 1.0);
        const int relation = abs(note - lead) < 1.0e-9 ? 0 : (note > lead ? 1 : -1);
        if (relation != 0) {
            if (v.direction != 0 && relation != v.direction) v.change.fire();
            v.direction = relation;
        }
        v.answer = note;
        v.source = map.note(original);
        v.strength = v.levels[index];
        v.impulse.fire();
    }

    void process(int frames) {
        const int n = max(1, max(max(in.channels(), strike.channels()),
                                 max(max(touch.channels(), axis.channels()), clock.channels())));
        if (n < previousWidth) {
            Part released;
            for (int c = n; c < previousWidth; ++c) parts[c] = released;
        }
        previousWidth = n;
        pitch.setChannels(n);
        gate.setChannels(n);
        velocity.setChannels(n);
        direct.setChannels(n);
        cross.setChannels(n);
        const bool free = !clock.connected() && !strike.connected();
        for (int i = 0; i < frames; ++i) {
            bool loaded = false;
            for (int c = 0; c < n; ++c) {
                Part& v = parts[c];
                const bool tick = v.reply.rose(clock[c][i]);
                const bool played = v.key.rose(strike[c][i]);
                if (v.clear.rose(reset[c][i])) {
                    v.count = 0;
                    v.ready = false;
                    v.direction = 0;
                    v.change.clear();
                    v.impulse.clear();
                }
                const bool respond = clock.connected() ? tick : played;
                if (!loaded && (free || respond)) {
                    read(i);
                    loaded = true;
                }
                bool write = strike.connected() ? played : tick;
                const double raw = in[c][i];
                if (free) {
                    const double current = map.note(map.nearest(raw));
                    write = v.count == 0 || abs(v.lastInput - current) > 1.0e-9;
                    v.lastInput = current;
                }
                if (write) {
                    if (v.count == 0) v.first = raw;
                    v.latest = (v.latest + 1) % 9;
                    v.count = min(9, v.count + 1);
                    v.line[v.latest] = raw;
                    v.levels[v.latest] = clamp(touch[c][i], 0.0, 1.0);
                }
                if (respond || (free && write)) answerNote(v, i, c);
                const bool high = clock.connected() ? v.reply.high() : v.key.high();
                pitch[c][i] = v.answer;
                const double trigger = v.impulse.next();
                gate[c][i] = v.ready ? (free ? trigger : (high ? 1.0 : 0.0)) : 0.0;
                velocity[c][i] = v.strength;
                direct[c][i] = v.source;
                cross[c][i] = v.change.next();
            }
        }
    }
    void factoryPatches(Patches& p) {
        p.add("Delayed inversion").set(firstNote, true).set(lag, 2).set(shift, 4);
        p.add("Quiet bass").set(side, 1).set(shift, -7).set(reach, 50);
        p.add("High pedal").set(side, 2).set(shift, 9).set(reach, 0);
        p.add("Wide mirror").set(firstNote, true).set(reach, 150);
    }
};
