// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
#include <supple/script.h>

struct TriadMoves : Module {
    static constexpr ModuleInfo info = {
        .name = "Triad Moves",
        .id = "com.suppleaudio.rack.pivot",
        .vendor = "Supple Audio",
        .description =
            "Change one note of a triad at a time and see where each move would take it.",
        .tags = {"pitch", "chord", "tonnetz", "harmony"}};

    Param move = choice("Move", {"Parallel", "Relative", "Exchange", "Repeat"}, 1)
                     .help(
                         "Move on each Clock after the opening chord. Dedicated gates add moves "
                         "from left to right.");
    Param startMinor = toggle("Minor", false).help("Begin in minor on startup and Reset.");
    Param tie =
        toggle("Tie", true).help("Keep overlapping gates joined on voices that stay in place.");
    Param length = milliseconds("Length", 5, 4000, 450)
                       .help("How long each chord rings in ms. Another move renews the time.");

    Input root =
        pitchIn("Root").help("Transpose the whole path from C4 using the first pitch channel.");
    Input touch =
        unipolarIn("Touch").normal(0.8).help("Attack velocity for the three parts, normally 0.8.");
    Input clock = gateIn("Clock").help(
        "First rise plays the starting chord. Further rises take the selected move.");
    Input reset = gateIn("Reset").help(
        "Play the starting chord and begin again. Takes priority over simultaneous moves.");
    Input parallel =
        gateIn("Parallel").help("Move the third by a semitone to switch between major and minor.");
    Input relative =
        gateIn("Rel").help("Move one voice by a whole tone to the relative major or minor.");
    Input exchange = gateIn("Exch").help(
        "Trade the root of a major chord or fifth of a minor chord for its semitone neighbour.");
    Output pitch = pitchOut("Pitch").help(
        "Three voices kept on their own channels. A moving voice wraps inside two octaves around "
        "Root.");
    Output gate =
        gateOut("Gate").help("Three note gates. Overlapping new attacks leave one low frame.");
    Output velocity = unipolarOut("Vel").help("Each part remembers its own attack strength.");
    Output tonic = pitchOut("Tonic").help(
        "Chord root in the octave beginning at Root, even through inversions.");
    Output moved = gateOut("Moved").help(
        "A 1 ms trigger on each moving voice. All three fire on the opening chord.");
    Output quality =
        gateOut("Minor").withKey("minor").help("High for a minor chord, low for major.");

    struct Voice {
        int step = 0;
        Pulse lengthGate;
        Pulse change;
        bool open = false;
        double level = 0.0;
    };
    Array<Voice, 3> part;
    int key = 0;
    bool dark = false;
    bool started = false;
    Trigger beat;
    Trigger restart;
    Trigger pEdge;
    Trigger rEdge;
    Trigger lEdge;

    void home() {
        key = 0;
        dark = startMinor.on();
        part[0].step = 0;
        part[1].step = dark ? 3 : 4;
        part[2].step = 7;
    }

    // The other two pitches stay on the very same wires, even across inversions.
    void turn(int action) {
        if (action == 3) return;
        int find = dark ? 3 : 4;
        int motion = dark ? 1 : -1;
        int distance = 0;
        if (action == 1) {
            find = dark ? 0 : 7;
            motion = dark ? -2 : 2;
            distance = dark ? 3 : -3;
        } else if (action == 2) {
            find = dark ? 7 : 0;
            distance = dark ? -4 : 4;
        }
        for (int k = 0; k < 3; ++k) {
            if (wrap(part[k].step - key, 12) != find) continue;
            int next = part[k].step + motion;
            if (next > 12) next -= 12;
            if (next < -12) next += 12;
            part[k].step = next;
            break;
        }
        dark = !dark;
        key = wrap(key + distance, 12);
    }

    Shared<int> heard;
    Shared<int> kind;
    Shared<int> recent;

    void process(int frames) {
        pitch.setChannels(3);
        gate.setChannels(3);
        velocity.setChannels(3);
        moved.setChannels(3);
        tonic.setChannels(1);
        quality.setChannels(1);
        if (!started) home();
        for (int i = 0; i < frames; ++i) {
            const bool first = restart.rose(reset[0][i]);
            const bool tick = beat.rose(clock[0][i]);
            const bool p = pEdge.rose(parallel[0][i]);
            const bool r = rEdge.rose(relative[0][i]);
            const bool l = lEdge.rose(exchange[0][i]);
            const bool play = tick || first || p || r || l;
            const bool opening = first || !started;
            Array<int, 3> before;
            if (play) {
                for (int c = 0; c < 3; ++c) before[c] = part[c].step;
                int last = 3;
                if (first) {
                    home();
                } else {
                    if (tick && started) {
                        last = roundToInt(move.at(i, 0));
                        turn(last);
                    }
                    if (p) {
                        turn(0);
                        last = 0;
                    }
                    if (r) {
                        turn(1);
                        last = 1;
                    }
                    if (l) {
                        turn(2);
                        last = 2;
                    }
                }
                started = true;
                recent.set(last + 1);
            }
            const double origin = root[0][i];
            tonic[0][i] = origin + key / 12.0;
            quality[0][i] = dark ? 1.0 : 0.0;
            for (int c = 0; c < 3; ++c) {
                Voice& v = part[c];
                bool gap = false;
                if (play) {
                    const bool changed = opening || before[c] != v.step;
                    if (changed) v.change.fire();
                    if (changed || !v.open || !tie.on()) {
                        gap = v.open;
                        v.level = clamp(touch[c][i], 0.0, 1.0);
                    }
                    v.lengthGate.fire(roundToInt(sampleRate() * 0.001 * length.at(i, c)));
                }
                const double high = gap ? 0.0 : v.lengthGate.next();
                v.open = high > 0.0;
                pitch[c][i] = origin + v.step / 12.0;
                gate[c][i] = high;
                velocity[c][i] = v.level;
                moved[c][i] = v.change.next();
            }
        }
        heard.set(wrap(roundToInt(tonic[0][frames - 1] * 12.0), 12));
        kind.set(started ? (dark ? 2 : 1) : 0);
    }

    void panel(Panel& p) {
        p.size(272, 350);
        p.display(8, 32, 256, 114);
        p.choice(move, 10, 166, 100, 24);
        p.toggle(startMinor, 116, 166, 44, 24);
        p.toggle(tie, 166, 166, 38, 24);
        p.knob(length, 236, 177);
        p.input(parallel, 34, 229);
        p.input(relative, 92, 229);
        p.input(exchange, 150, 229);
        p.input(clock, 204, 229);
        p.input(reset, 246, 229);
        p.input(root, 34, 275);
        p.input(touch, 92, 275);
        p.output(tonic, 150, 275);
        p.output(quality, 204, 275);
        p.output(moved, 246, 275);
        p.output(pitch, 34, 317);
        p.output(gate, 92, 317);
        p.output(velocity, 150, 317);
    }
    void draw(Canvas& g) {
        Array<const char*, 12> names;
        names[0] = "C";
        names[1] = "Db";
        names[2] = "D";
        names[3] = "Eb";
        names[4] = "E";
        names[5] = "F";
        names[6] = "Gb";
        names[7] = "G";
        names[8] = "Ab";
        names[9] = "A";
        names[10] = "Bb";
        names[11] = "B";
        const int homeKey = heard.get();
        const bool m = kind.get() == 0 ? startMinor.on() : kind.get() == 2;
        g.shadedWell(8, 32, 256, 114, Theme::ground, Theme::recess);
        g.align(TextAlign::Center, TextBaseline::Middle);
        Array<double, 12> x;
        Array<double, 12> y;
        for (int k = 0; k < 12; ++k) {
            const double angle = (k * 7 % 12) * twoPi / 12.0;
            x[k] = 65.0 + 40.0 * sin(angle);
            y[k] = 89.0 - 40.0 * cos(angle);
        }
        const int third = (homeKey + (m ? 3 : 4)) % 12;
        const int fifth = (homeKey + 7) % 12;
        g.beginPath();
        g.moveTo(x[homeKey], y[homeKey]);
        g.lineTo(x[third], y[third]);
        g.lineTo(x[fifth], y[fifth]);
        g.closePath();
        g.setStroke(Theme::accent, 1.5);
        g.stroke();
        g.fillStyle(Theme::accent);
        g.globalAlpha(0.16);
        g.fill();
        g.globalAlpha(1.0);
        g.monoFont(10);
        for (int k = 0; k < 12; ++k) {
            const bool on = k == homeKey || k == third || k == fifth;
            if (on) {
                g.fillStyle(k == homeKey ? Theme::accent : Theme::modulation);
                g.fillCircle(x[k], y[k], 9);
            }
            g.fillStyle(on ? Theme::ground : Theme::textMuted);
            g.fillText(names[k], x[k], y[k]);
        }
        g.boldFont(13);
        g.fillStyle(Theme::text);
        g.fillText(names[homeKey], 156, 52);
        g.fillText(m ? "minor" : "major", 199, 52);
        g.setStroke(Theme::line, 1);
        g.strokeLine(132, 65, 251, 65);
        for (int j = 0; j < 3; ++j) {
            const int target =
                wrap(homeKey + (j == 0 ? 0 : (j == 1 ? (m ? 3 : -3) : (m ? -4 : 4))), 12);
            const double row = 80.0 + j * 22.0;
            g.font(10);
            g.fillStyle(recent.get() == j + 1 ? Theme::accent : Theme::textMuted);
            g.fillText(j == 0 ? "Parallel" : (j == 1 ? "Relative" : "Exchange"), 162, row);
            g.monoFont(11);
            g.fillStyle(Theme::text);
            g.fillText(names[target], 207, row);
            g.fillText(m ? "maj" : "min", 235, row);
        }
    }
    void factoryPatches(Patches& p) {
        p.add("Light and shade").set(move, 0).set(length, 1800);
        p.add("Exchange in minor")
            .set(move, 2)
            .set(startMinor, true)
            .set(tie, false)
            .set(length, 230);
    }
};
