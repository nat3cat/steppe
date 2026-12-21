// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
#include <supple/script.h>

// Clock is a conductor. Subdivide the measured beat but never invent the
// next downbeat. Tap is the opposite gesture. Free keeps the new tempo
// after the player lets go. Both use the same beat and step ramps.
struct PulseBank : Module {
    static constexpr ModuleInfo info = {
        .name = "Pulse Bank",
        .id = "com.suppleaudio.rack.pulsebank",
        .vendor = "Supple Audio",
        .description = "Conduct a clock from the song, a tapped tempo or an external beat.",
        .tags = {"clock", "tempo", "phase", "tap"}};

    Param mode =
        choice("Source", {"Song", "Free"}, 0)
            .in("Source")
            .help("Follow song position or run at Tempo. A Clock cable takes over either.");
    Param enabled = toggle("Run", true)
                        .in("Source")
                        .help("Start or silence the clock. The Run input must also be high.");
    Param tapButton = toggle("Tap", false)
                          .in("Source")
                          .activeWhen(mode, {"Free"})
                          .help(
                              "Click once per beat in Free. Both toggle directions count as taps "
                              "while the rack runs.");
    Param tempo = continuous("Tempo", 20, 300, 120, Unit::Bpm)
                      .in("Source")
                      .help(
                          "Free tempo in BPM, also used until two Clock edges arrive. Moving it "
                          "forgets taps.");
    Param steps = integer("Steps", 1, 16, 4)
                      .in("Grid")
                      .help("Even ticks per beat, read at the start of the beat.");
    Param beats =
        integer("Beats", 1, 32, 4).in("Grid").help("Beats from one group downbeat to the next.");
    Param width =
        percent("Width", 40, 1, 95).in("Grid").help("Gate length as a share of each step.");

    Input clock = gateIn("Clock").help(
        "One rise per beat overrides Source. Subdivisions wait at the end of a missing beat.");
    Input tap = gateIn("Tap").help(
        "In Free, tap two beats at 20 to 300 BPM to set a tempo that keeps going.");
    Input run = gateIn("Run").normal(1.0).help(
        "Low silences the clock. High starts Free over or rejoins the song. High by default.");
    Input reset = gateIn("Reset").help(
        "Restart on a rise. With Clock, the next edge is beat one, including a simultaneous edge.");

    Output tick = gateOut("Tick").help("A 1 ms pulse at every step.");
    Output gate = gateOut("Gate").help("High for Width of each step.");
    Output beat = gateOut("Beat").help("A 1 ms pulse at the start of each beat.");
    Output down = gateOut("Down").help("A 1 ms pulse at the start of each group.");
    Output phase = phaseOut("Phase").help("Beat ramp from 0 to 1. Patch to Ratios or Shuffle.");
    Output stepPhase = phaseOut("Step").help("Step ramp from 0 to 1 between ticks.");

    Output running = gateOut("Run").help(
        "High while the clock is running. Patch with Phase to silence a follower when stopped.");

    struct Voice {
        Trigger external;
        Trigger tapping;
        Trigger enable;
        Trigger restart;
        Pulse pulse;
        Pulse first;
        Pulse group;
        int source = -1;
        int parts = 1;
        int step = -1;
        double index = 0.0;
        double fraction = 0.0;
        double origin = 0.0;
        int age = 0;
        int period = 0;
        int tapped = 0;
        double dial = 0.0;
        bool ready = false;
        bool tapState = false;

        void clear() {
            pulse.clear();
            first.clear();
            group.clear();
            index = 0.0;
            fraction = 0.0;
            origin = 0.0;
            step = -1;
            ready = false;
            age = 0;
            period = 0;
        }
    };
    Array<Voice, 16> voices;
    Shared<int> shownSource;
    Shared<int> shownBeat;
    Shared<int> shownSteps;
    Shared<int> shownBeats;
    Shared<double> shownTempo;
    Shared<double> shownPhase;

    void process(int frames) {
        const Transport t = gridTransport();
        const double minute = 60.0 * sampleRate();
        const double songStep = t.tempo / 60.0 / sampleRate();
        const int limit = roundToInt(60.0 * sampleRate());
        for (int c = 0; c < channels(); ++c) {
            Voice& v = voices[c];
            for (int i = 0; i < frames; ++i) {
                const bool edge = v.external.rose(clock[c][i]);
                const bool clicked = v.source >= 0 && v.tapState != tapButton.on();
                v.tapState = tapButton.on();
                const bool tapped = v.tapping.rose(tap[c][i]) || clicked;
                const bool restart = v.restart.rose(reset[c][i]);
                v.enable.rose(run[c][i]);
                const int source = clock.connected() ? 2 : roundToInt(mode.at(i, c));
                const bool on = enabled.on() && v.enable.high() && (source != 0 || t.playing);
                const double bpm = tempo.at(i, c);
                if (v.dial != bpm || source != v.source) v.tapped = 0;
                v.dial = bpm;
                if (restart || !on || source != v.source) v.clear();
                v.source = source;
                if (!on) {
                    if (c == 0) shownSource.set(0);
                    continue;
                }

                bool newBeat = false;
                double actual = bpm;
                if (source == 0) {
                    const double pos = t.beats + (t.offset + i) * t.tempo / 60.0 / sampleRate();
                    if (restart) v.origin = pos;
                    const double p = pos - v.origin;
                    const double at = abs(p - round(p)) < 1e-10 ? round(p) : p;
                    const double whole = floor(at);
                    v.fraction = at - whole;
                    newBeat = v.ready ? whole != v.index : v.fraction + 1e-10 < songStep;
                    v.index = whole;
                    actual = t.tempo;
                } else if (source == 1) {
                    if (tapped) {
                        if (v.age >= minute / 300.0 && v.age <= minute / 20.0) v.tapped = v.age;
                        v.age = 1;
                    } else if (v.age > 0) {
                        v.age = min(limit, v.age + 1);
                    }
                    if (v.tapped > 0) actual = minute / v.tapped;
                    if (v.ready) v.fraction += actual / minute;
                    if (tapped || v.fraction >= 1.0 - 1e-10 || !v.ready) {
                        if (v.ready && (!tapped || v.fraction >= 0.5)) v.index += 1.0;
                        v.fraction = tapped ? 0.0 : max(0.0, v.fraction - 1.0);
                        newBeat = true;
                    }
                } else {
                    if (edge) {
                        if (v.ready) {
                            v.index += 1.0;
                            v.period = v.age;
                        }
                        v.age = 0;
                        newBeat = true;
                    } else if (!v.ready) {
                        if (c == 0) shownSource.set(0);
                        continue;
                    }
                    if (v.period > 0) actual = minute / v.period;
                    v.fraction = min(1.0 - 1e-9, v.age * actual / minute);
                    v.age = min(limit, v.age + 1);
                }
                if (!v.ready || newBeat) v.parts = roundToInt(steps.at(i, c));
                const int span = roundToInt(beats.at(i, c));
                const int groupIndex = wrap(toInt(fmod(v.index, span)), span);
                const double x = v.fraction * v.parts;
                const double stepPos = abs(x - round(x)) < 1e-10 ? round(x) : x;
                const int part = min(v.parts - 1, floorToInt(stepPos));
                const double within = stepPos - part;
                if (newBeat) {
                    v.first.fire();
                    if (groupIndex == 0) v.group.fire();
                }
                if (newBeat || (v.ready ? part != v.step : within + 1e-10 < songStep * v.parts))
                    v.pulse.fire();
                v.step = part;
                v.ready = true;
                tick[c][i] = v.pulse.next();
                beat[c][i] = v.first.next();
                down[c][i] = v.group.next();
                gate[c][i] = within + 1e-10 < width.at(i, c) ? 1.0 : 0.0;
                running[c][i] = 1.0;
                phase[c][i] = v.fraction;
                stepPhase[c][i] = within;
                if (c == 0 && i == frames - 1) {
                    shownSource.set(source + 1);
                    shownBeat.set(groupIndex);
                    shownSteps.set(v.parts);
                    shownBeats.set(span);
                    shownTempo.set(actual);
                    shownPhase.set(v.fraction);
                }
            }
        }
    }

    void panel(Panel& p) {
        p.size(288, 302);
        p.display(12, 34, 264, 58);
        p.choice(mode, 12, 100, 126, 22);
        p.toggle(enabled, 146, 100, 61, 22);
        p.toggle(tapButton, 215, 100, 61, 22);
        p.knob(tempo, 39, 150);
        p.knob(steps, 109, 150);
        p.knob(beats, 179, 150);
        p.knob(width, 249, 150);
        p.input(clock, 39, 215);
        p.input(tap, 109, 215);
        p.input(run, 179, 215);
        p.input(reset, 249, 215);
        p.output(tick, 24, 264);
        p.output(gate, 64, 264);
        p.output(beat, 104, 264);
        p.output(down, 144, 264);
        p.output(phase, 184, 264);
        p.output(stepPhase, 224, 264);
        p.output(running, 264, 264);
    }
    void draw(Canvas& g) {
        const int source = shownSource.get();
        const int span = source == 0 ? beats.index() : max(1, shownBeats.get());
        const int parts = source == 0 ? steps.index() : max(1, shownSteps.get());
        g.fillStyle(Theme::recess);
        g.fillRoundRect(12, 34, 264, 58, 6);
        g.fillStyle(Theme::textMuted);
        g.boldFont(10);
        g.fillText(
            source == 3 ? "CLOCK" : (source == 2 ? "FREE" : (source == 1 ? "SONG" : "READY")), 22,
            51);
        g.monoFont(12);
        g.fillStyle(Theme::text);
        if (source > 0)
            g.fillText(format("%.1f BPM", shownTempo.get()), 95, 51);
        else if (mode.index() == 1)
            g.fillText(format("%.1f BPM", tempo.value()), 95, 51);
        g.fillText(format("%d x %d", span, parts), 211, 51);
        for (int j = 0; j < span; ++j) {
            const double w = 244.0 / span;
            g.fillStyle(source > 0 && j == shownBeat.get() ? Theme::accent : Theme::lineLit);
            g.fillRoundRect(22 + j * w, 59, w - 2, 7, 1.5);
        }
        for (int j = 0; j < parts; ++j) {
            const double w = 244.0 / parts;
            g.fillStyle(Theme::line);
            g.fillRect(22 + j * w, 73, w - 2, 7);
            if (source > 0) {
                g.fillStyle(Theme::accent2);
                g.fillRect(22 + j * w, 73, (w - 2) * clamp(shownPhase.get() * parts - j, 0.0, 1.0),
                           7);
            }
        }
    }
    void factoryPatches(Patches& p) {
        p.add("Triple steps").set(steps, 3).set(beats, 4).set(width, 25);
        p.add("Seven slow beats").set(steps, 2).set(beats, 7).set(width, 75);
        p.add("Free at 106").set(mode, "free").set(tempo, 106).set(steps, 4).set(width, 32);
    }
};
