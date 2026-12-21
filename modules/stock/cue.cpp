// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
#include <supple/script.h>

struct Cue : Module {
    static constexpr ModuleInfo info = {.name = "Cue Sheet",
                                        .id = "com.suppleaudio.rack.cue",
                                        .vendor = "Supple Audio",
                                        .description =
                                            "Arrange eight timed cues, queue live jumps and "
                                            "preview the next scene before it arrives.",
                                        .tags = {"sequencer", "scenes", "arrangement"}};

    Param length = integer("Cues", 1, 8, 8)
                       .in("Score")
                       .help("How many cues to play in order, starting at the left.");
    Param ending = choice("End", {"Loop", "Hold", "Stop"}, 0)
                       .in("Score")
                       .help(
                           "After the last cue, loop, hold its scene gates or release them. Launch "
                           "or Reset restarts.");
    Param target =
        integer("Jump to", 1, 8, 1)
            .in("Score")
            .help("Cue number to queue with Launch. Numbers beyond Cues use the last active cue.");

    Param scene_1 = choice("Part 1", {"A", "B", "C", "D"}, 0)
                        .in("Scenes")
                        .help(
                            "Scene for this cue. Click its letter to cycle it. Each cue latches "
                            "its scene and length on entry.");
    Param scene_2 = scene_1.repeat("Part 2", "scene_2", "Scenes", 1);
    Param scene_3 = scene_1.repeat("Part 3", "scene_3", "Scenes", 0);
    Param scene_4 = scene_1.repeat("Part 4", "scene_4", "Scenes", 2);
    Param scene_5 = scene_1.repeat("Part 5", "scene_5", "Scenes", 1);
    Param scene_6 = scene_1.repeat("Part 6", "scene_6", "Scenes", 3);
    Param scene_7 = scene_1.repeat("Part 7", "scene_7", "Scenes", 2);
    Param scene_8 = scene_1.repeat("Part 8", "scene_8", "Scenes", 0);
    const Param& sceneAt(int k) {
        if (k == 0) return scene_1;
        if (k == 1) return scene_2;
        if (k == 2) return scene_3;
        if (k == 3) return scene_4;
        if (k == 4) return scene_5;
        if (k == 5) return scene_6;
        if (k == 6) return scene_7;
        return scene_8;
    }

    Param bars_1 = integer("Bars 1", 1, 64, 4)
                       .in("Durations")
                       .help(
                           "Length from 1 to 64 song bars, or external clocks. Drag the number "
                           "vertically or turn the wheel to change it.");
    Param bars_2 = bars_1.repeat("Bars 2", "bars_2", "Durations", 8);
    Param bars_3 = bars_1.repeat("Bars 3", "bars_3", "Durations", 8);
    Param bars_4 = bars_1.repeat("Bars 4", "bars_4", "Durations", 16);
    Param bars_5 = bars_1.repeat("Bars 5", "bars_5", "Durations", 8);
    Param bars_6 = bars_1.repeat("Bars 6", "bars_6", "Durations", 12);
    Param bars_7 = bars_1.repeat("Bars 7", "bars_7", "Durations", 16);
    Param bars_8 = bars_1.repeat("Bars 8", "bars_8", "Durations", 8);
    const Param& barsAt(int k) {
        if (k == 0) return bars_1;
        if (k == 1) return bars_2;
        if (k == 2) return bars_3;
        if (k == 3) return bars_4;
        if (k == 4) return bars_5;
        if (k == 5) return bars_6;
        if (k == 6) return bars_7;
        return bars_8;
    }
    Input clock = gateIn("Clock").help(
        "One tick per rise. With no cable start on play and count song bars in the current metre.");
    Input reset =
        gateIn("Reset").help("Rewind and clear queued jumps. A simultaneous clock plays cue one.");
    Input advance = gateIn("Next").help(
        "Queue an early end to this cue on the next clock. Takes priority over Hold.");
    Input hold = gateIn("Hold").help("While high stay at this count. Release to resume.");
    Input launch = gateIn("Launch").help(
        "Queue Jump to for the next clock, including a simultaneous one. Overrides Hold and Next.");

    Output scene = unipolarOut("Scene").help(
        "A, B, C and D as 0, one third, two thirds and 1. Cable to Select on Scenes.");
    Output next = unipolarOut("Preview").help(
        "Scene due after this cue, accounting for a queued jump. Same range as Scene.");
    Output progress = phaseOut("Phase").help(
        "Position through this cue from 0 toward 1, continuous on song bars, stepped on an "
        "external clock.");
    Output soon = gateOut("Last").help(
        "High for the final count of this cue or while an early transition is queued.");
    Output change = gateOut("Change").help(
        "A 1 ms pulse on entering any cue, even if two cues use the same scene.");
    Output first = gateOut("First").help("A 1 ms pulse on entering cue one.");
    Output done = gateOut("Done").help("A 1 ms pulse after the last cue, even when looping.");
    Output a = gateOut("A").help("High while scene A is playing.");
    Output b = gateOut("B").help("High while scene B is playing.");
    Output c = gateOut("C").help("High while scene C is playing.");
    Output d = gateOut("D").help("High while scene D is playing.");

    struct Voice {
        Trigger edge;
        Trigger rewind;
        Trigger skip;
        Trigger wait;
        Trigger jump;
        Pulse entered;
        Pulse head;
        Pulse finish;
        int cue = -1;
        int part = 0;
        int span = 1;
        int elapsed = 0;
        int queued = -1;
        int state = 0;
        bool early = false;
        bool playing = false;
        double phase = 0.0;
    };
    Array<Voice, 16> voices;
    Shared<int> current;
    Shared<int> queued;
    Shared<double> place;

    void enter(Voice& v, int k, int i, int ch) {
        v.cue = k;
        v.part = roundToInt(sceneAt(k).at(i, ch));
        v.span = roundToInt(barsAt(k).at(i, ch));
        v.elapsed = 0;
        v.phase = 0.0;
        v.state = 0;
        v.entered.fire();
        if (k == 0) v.head.fire();
    }
    void tick(Voice& v, int n, int i, int ch) {
        if (v.queued >= 0) {
            enter(v, min(v.queued, n - 1), i, ch);
        } else if (v.cue < 0) {
            enter(v, 0, i, ch);
        } else if (v.state == 0 && (!v.wait.high() || v.early)) {
            ++v.elapsed;
            if (v.elapsed >= v.span || v.early) {
                if (v.cue + 1 < n) {
                    enter(v, v.cue + 1, i, ch);
                } else {
                    v.finish.fire();
                    v.state = roundToInt(ending.at(i, ch));
                    if (v.state == 0)
                        enter(v, 0, i, ch);
                    else
                        v.phase = 1.0;
                }
            }
        }
        v.early = false;
        v.queued = -1;
    }
    void process(int frames) {
        const Transport t = gridTransport();
        double bar = 4.0 * max(1, t.timeSigNumerator) / max(1, t.timeSigDenominator);
        bool external = clock.connected();
        for (int ch = 0; ch < channels(); ++ch) {
            auto& v = voices[ch];
            for (int i = 0; i < frames; ++i) {
                int n = roundToInt(length.at(i, ch));
                double beat = t.beats + (t.offset + i) * t.tempo / 60.0 / sampleRate();
                double bars = (beat - t.barStart) / bar;
                double fraction = max(0.0, bars - floor(bars + 1.0e-10));
                bool step = v.edge.rose(external                      ? clock[ch][i]
                                        : t.playing && fraction < 0.5 ? 1.0
                                                                      : 0.0);
                if (!external && t.playing && !v.playing && v.cue < 0) step = true;
                v.playing = t.playing;
                v.wait.rose(hold[ch][i]);
                if (v.skip.rose(advance[ch][i])) v.early = true;
                if (v.jump.rose(launch[ch][i])) v.queued = roundToInt(target.at(i, ch)) - 1;
                if (v.rewind.rose(reset[ch][i])) {
                    v.cue = -1;
                    v.part = 0;
                    v.state = 0;
                    v.early = false;
                    v.queued = -1;
                    v.phase = 0.0;
                    v.entered.clear();
                    v.head.clear();
                    v.finish.clear();
                }
                if (step) tick(v, n, i, ch);
                bool active = v.cue >= 0 && (external || t.playing) && v.state != 2;
                if (active && v.state == 0 && !v.wait.high()) {
                    // After holding through a downbeat, let the song catch
                    // the held fraction before advancing the phase again.
                    double position = (v.elapsed + (external ? 0.0 : fraction)) / v.span;
                    v.phase = max(v.phase, position);
                }
                int future = v.cue + 1;
                if (future >= n) future = roundToInt(ending.at(i, ch)) == 0 ? 0 : v.cue;
                if (v.queued >= 0) future = min(v.queued, n - 1);
                bool pending = v.early || v.queued >= 0;
                scene[ch][i] = v.part / 3.0;
                next[ch][i] = roundToInt(sceneAt(future).at(i, ch)) / 3.0;
                progress[ch][i] = v.phase;
                soon[ch][i] =
                    active && v.state == 0 && (pending || v.elapsed + 1 == v.span) ? 1.0 : 0.0;
                change[ch][i] = v.entered.next();
                first[ch][i] = v.head.next();
                done[ch][i] = v.finish.next();
                a[ch][i] = active && v.part == 0 ? 1.0 : 0.0;
                b[ch][i] = active && v.part == 1 ? 1.0 : 0.0;
                c[ch][i] = active && v.part == 2 ? 1.0 : 0.0;
                d[ch][i] = active && v.part == 3 ? 1.0 : 0.0;
                if (ch == 0 && i == frames - 1) {
                    current.set(v.cue + 1);
                    queued.set(pending ? future + 1 : 0);
                    place.set(v.phase);
                }
            }
        }
    }
    void panel(Panel& p) {
        p.size(408, 450);
        p.display(8, 32, 392, 105);
        for (int k = 0; k < 8; ++k) {
            p.knob(sceneAt(k), 36 + 48 * k, 166);
            p.knob(barsAt(k), 36 + 48 * k, 230);
        }
        p.knob(length, 36, 294);
        p.knob(ending, 91, 294);
        p.knob(target, 146, 294);
        p.input(clock, 204, 294);
        p.input(reset, 246, 294);
        p.input(advance, 288, 294);
        p.input(hold, 330, 294);
        p.input(launch, 372, 294);
        p.output(scene, 36, 357);
        p.output(next, 92, 357);
        p.output(progress, 148, 357);
        p.output(soon, 204, 357);
        p.output(change, 260, 357);
        p.output(first, 316, 357);
        p.output(done, 372, 357);
        p.output(a, 96, 408);
        p.output(b, 168, 408);
        p.output(c, 240, 408);
        p.output(d, 312, 408);
    }
    int ink(int part) {
        if (part == 0) return Theme::accent;
        if (part == 1) return Theme::modulation;
        if (part == 2) return Theme::accent2;
        return Theme::text;
    }
    void draw(Canvas& g) {
        g.fillStyle(Theme::recess);
        g.fillRoundRect(8, 32, 392, 105, 6);
        g.align(TextAlign::Center, TextBaseline::Middle);
        int total = 0;
        for (int k = 0; k < length.index(); ++k) total += barsAt(k).index();
        double x = 12.0;
        for (int k = 0; k < 8; ++k) {
            int cx = 36 + 48 * k;
            int part = sceneAt(k).index();
            int duration = barsAt(k).index();
            bool live = current.get() == k + 1;
            g.globalAlpha(k < length.index() ? 1.0 : 0.3);
            g.fillStyle(live ? ink(part) : Theme::raised);
            g.fillRoundRect(cx - 21, 38, 42, 33, 4);
            g.fillStyle(live ? Theme::ground : ink(part));
            g.boldFont(15);
            if (part == 0) g.fillText("A", cx, 55);
            if (part == 1) g.fillText("B", cx, 55);
            if (part == 2) g.fillText("C", cx, 55);
            if (part == 3) g.fillText("D", cx, 55);
            g.monoFont(12);
            g.fillStyle(Theme::text);
            g.fillText(format("%d", duration), cx, 86);
            if (queued.get() == k + 1) g.fillRect(cx - 18, 97, 36, 2);
            if (k < length.index()) {
                double w = 384.0 * duration / max(1, total);
                g.fillStyle(ink(part));
                g.fillRect(x, 108, max(0.5, w - 1), 12);
                if (live) {
                    g.fillStyle(Theme::text);
                    g.fillCircle(x + place.get() * w, 127, 3);
                }
                x += w;
            }
        }
        g.globalAlpha(1.0);
    }
    int dragging = -1;
    double origin = 0.0;
    void pointer(const Pointer& p) {
        if (p.action() == PointerAction::Release) dragging = -1;
        if (dragging >= 0 && p.action() == PointerAction::Drag)
            barsAt(dragging).edit(clamp(roundToInt((origin - p.y()) / 3.0), 1, 64));
        if (!p.over(12, 34, 384, 98)) return;
        int k = floorToInt((p.x() - 12) / 48.0);
        if (p.action() == PointerAction::Press) {
            if (p.y() < 73)
                sceneAt(k).edit(wrap(sceneAt(k).index() + (p.shift() ? -1 : 1), 4));
            else if (p.y() < 103) {
                if (p.doubleClick())
                    barsAt(k).reset();
                else {
                    dragging = k;
                    origin = p.y() + 3.0 * barsAt(k).index();
                }
            } else {
                int total = 0;
                for (int j = 0; j < length.index(); ++j) total += barsAt(j).index();
                double mark = (p.x() - 12) * total / 384.0;
                for (int j = 0; j < length.index(); ++j) {
                    mark -= barsAt(j).index();
                    if (mark < 0.0) {
                        target.edit(j + 1);
                        break;
                    }
                }
            }
        }
        if (p.action() == PointerAction::Wheel) barsAt(k).edit(barsAt(k).index() + p.wheel());
    }
    void factoryPatches(Patches& p) {
        p.add("Four quick cuts")
            .set(length, 4)
            .set(bars_1, 2)
            .set(bars_2, 1)
            .set(bars_3, 2)
            .set(bars_4, 1)
            .set(scene_3, "c")
            .set(scene_4, "d");
        p.add("Open ending").set(ending, "hold").set(scene_8, "d").set(bars_8, 16);
        p.add("One movement")
            .set(ending, "stop")
            .set(bars_1, 16)
            .set(bars_2, 32)
            .set(bars_4, 24)
            .set(bars_6, 32)
            .set(bars_8, 16);
    }
};
