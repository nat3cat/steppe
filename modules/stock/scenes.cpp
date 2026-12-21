// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
#include <supple/script.h>

struct Scenes : Module {
    static constexpr ModuleInfo info = {
        .name = "Scenes",
        .id = "com.suppleaudio.rack.scenes",
        .vendor = "Supple Audio",
        .description =
            "Recall four banks of CV and let the lanes arrive together or chase one another.",
        .tags = {"controller", "scenes", "morph"}};

    Param scene =
        choice("Scene", {"A", "B", "C", "D"}, 0)
            .in("Recall")
            .help("Click a scene in the display to recall it. A Select cable takes priority.");
    Param fade = milliseconds("Fade", 0, 60000, 750)
                     .in("Recall")
                     .help(
                         "Total travel time in milliseconds, latched at a scene change. Zero cuts "
                         "immediately.");
    Param curve = choice("Shape", {"Linear", "Ease", "Slow in", "Slow out"}, 1)
                      .in("Recall")
                      .help("Shape of each lane's travel, set when a scene begins.");
    Param stagger = percent("Stagger", 0, -90, 90)
                        .in("Recall")
                        .help(
                            "Spread lane starts across this percentage of the fade. Positive leads "
                            "with lane 1, negative with lane 4.");

    Param bankA_1 = continuous("A 1", -1, 1, 0)
                        .in("Scene A")
                        .help(
                            "Destination for this lane in scene A, from -1 to 1. Edits to the "
                            "active scene stay live.");
    Param bankA_2 = bankA_1.repeat("A 2", "bank_a_2", "Scene A", -0.5);
    Param bankA_3 = bankA_1.repeat("A 3", "bank_a_3", "Scene A", 0.35);
    Param bankA_4 = bankA_1.repeat("A 4", "bank_a_4", "Scene A", -0.8);
    const Param& bankAAt(int k) {
        if (k == 0) return bankA_1;
        if (k == 1) return bankA_2;
        if (k == 2) return bankA_3;
        return bankA_4;
    }

    Param bankB_1 = continuous("B 1", -1, 1, 0.4)
                        .in("Scene B")
                        .help(
                            "Destination for this lane in scene B, from -1 to 1. Edits to the "
                            "active scene stay live.");
    Param bankB_2 = bankB_1.repeat("B 2", "bank_b_2", "Scene B", 0.6);
    Param bankB_3 = bankB_1.repeat("B 3", "bank_b_3", "Scene B", -0.4);
    Param bankB_4 = bankB_1.repeat("B 4", "bank_b_4", "Scene B", -0.3);
    const Param& bankBAt(int k) {
        if (k == 0) return bankB_1;
        if (k == 1) return bankB_2;
        if (k == 2) return bankB_3;
        return bankB_4;
    }

    Param bankC_1 = continuous("C 1", -1, 1, 0.7)
                        .in("Scene C")
                        .help(
                            "Destination for this lane in scene C, from -1 to 1. Edits to the "
                            "active scene stay live.");
    Param bankC_2 = bankC_1.repeat("C 2", "bank_c_2", "Scene C", 0.2);
    Param bankC_3 = bankC_1.repeat("C 3", "bank_c_3", "Scene C", 0.8);
    Param bankC_4 = bankC_1.repeat("C 4", "bank_c_4", "Scene C", 0.4);
    const Param& bankCAt(int k) {
        if (k == 0) return bankC_1;
        if (k == 1) return bankC_2;
        if (k == 2) return bankC_3;
        return bankC_4;
    }

    Param bankD_1 = continuous("D 1", -1, 1, -0.6)
                        .in("Scene D")
                        .help(
                            "Destination for this lane in scene D, from -1 to 1. Edits to the "
                            "active scene stay live.");
    Param bankD_2 = bankD_1.repeat("D 2", "bank_d_2", "Scene D", 0.9);
    Param bankD_3 = bankD_1.repeat("D 3", "bank_d_3", "Scene D", -0.8);
    Param bankD_4 = bankD_1.repeat("D 4", "bank_d_4", "Scene D", 1);
    const Param& bankDAt(int k) {
        if (k == 0) return bankD_1;
        if (k == 1) return bankD_2;
        if (k == 2) return bankD_3;
        return bankD_4;
    }
    Input select = unipolarIn("Select").help(
        "Select scenes A through D at 0, one third, two thirds and 1. Accepts Scene from Cue "
        "Sheet.");
    Input clock = gateIn("Clock").help(
        "Recall the selection only on a rising edge. With no cable follow it continuously.");
    Input reset = gateIn("Reset").help(
        "Snap to the selected scene immediately on a rise, even between clocks.");
    Input hold = gateIn("Hold").help(
        "Pause the transition clock while high. A newly selected scene starts at the held values.");
    Input snap =
        gateIn("Snap").help("High ends the fade immediately and cuts directly to any new scene.");
    Output a = cvOut("Lane 1").help("First scene value from -1 to 1.");
    Output b = cvOut("Lane 2").help("Second scene value from -1 to 1.");
    Output c = cvOut("Lane 3").help("Third scene value from -1 to 1.");
    Output d = cvOut("Lane 4").help("Fourth scene value from -1 to 1.");
    Output progress =
        unipolarOut("Travel").help("Linear travel from 0 at recall to 1 at the destination.");
    Output busy = gateOut("Moving").help("High throughout a fade, including any pause.");
    Output arrive = gateOut("Arrive").help(
        "A 1 ms pulse when a fade or cut reaches a new scene. Initial setup and Reset stay "
        "silent.");

    const Param& lane(int bank, int k) {
        if (bank == 0) return bankAAt(k);
        if (bank == 1) return bankBAt(k);
        if (bank == 2) return bankCAt(k);
        return bankDAt(k);
    }
    struct Voice {
        Trigger edge;
        Trigger rewind;
        Trigger paused;
        Trigger instant;
        Pulse ready;
        Array<double, 4> origin;
        Array<double, 4> values;
        int active = -1;
        int elapsed = 0;
        int duration = 0;
        double spread = 0.0;
        int shape = 0;
    };
    Array<Voice, 16> voices;
    SharedArray<double, 4> live;
    Shared<int> target;
    Shared<int> requested;
    Shared<double> travelled;

    double travel(const Voice& v, double t, int k) {
        double spread = abs(v.spread);
        int rank = v.spread >= 0.0 ? k : 3 - k;
        double x = clamp((t - spread * rank / 3.0) / (1.0 - spread), 0.0, 1.0);
        if (v.shape == 1) return x * x * (3.0 - 2.0 * x);
        if (v.shape == 2) return x * x;
        if (v.shape == 3) return 1.0 - (1.0 - x) * (1.0 - x);
        return x;
    }
    void process(int frames) {
        for (int ch = 0; ch < channels(); ++ch) {
            auto& v = voices[ch];
            for (int i = 0; i < frames; ++i) {
                bool take = v.edge.rose(clock[ch][i]);
                bool immediate = v.rewind.rose(reset[ch][i]) || v.active < 0;
                v.paused.rose(hold[ch][i]);
                v.instant.rose(snap[ch][i]);
                int selection = select.connected()
                                    ? roundToInt(3.0 * clamp(select[ch][i], 0.0, 1.0))
                                    : roundToInt(scene.at(i, ch));
                if (immediate) {
                    v.active = selection;
                    v.duration = 0;
                    v.elapsed = 0;
                    v.ready.clear();
                } else if ((!clock.connected() || take) && selection != v.active) {
                    for (int k = 0; k < 4; ++k) v.origin[k] = v.values[k];
                    v.active = selection;
                    v.elapsed = 0;
                    v.duration = roundToInt(fade.at(i, ch) * sampleRate() * 0.001);
                    v.spread = stagger.at(i, ch);
                    v.shape = roundToInt(curve.at(i, ch));
                    if (v.duration == 0) v.ready.fire();
                } else if (v.elapsed < v.duration && !v.paused.high()) {
                    ++v.elapsed;
                    if (v.elapsed == v.duration) v.ready.fire();
                }
                if (v.instant.high() && v.elapsed < v.duration) {
                    v.elapsed = v.duration;
                    v.ready.fire();
                }
                bool moving = v.elapsed < v.duration;
                double amount = moving ? 1.0 * v.elapsed / v.duration : 1.0;
                for (int k = 0; k < 4; ++k) {
                    double end = lane(v.active, k).at(i, ch);
                    v.values[k] = moving ? lerp(v.origin[k], end, travel(v, amount, k)) : end;
                }
                a[ch][i] = v.values[0];
                b[ch][i] = v.values[1];
                c[ch][i] = v.values[2];
                d[ch][i] = v.values[3];
                progress[ch][i] = amount;
                busy[ch][i] = moving ? 1.0 : 0.0;
                arrive[ch][i] = v.ready.next();
                if (ch == 0 && i == frames - 1) {
                    for (int k = 0; k < 4; ++k) live[k] = v.values[k];
                    target.set(v.active + 1);
                    requested.set(select.connected() ? selection + 1 : 0);
                    travelled.set(amount);
                }
            }
        }
    }
    void panel(Panel& p) {
        p.size(428, 420);
        p.display(8, 32, 200, 248);
        for (int j = 0; j < 4; ++j)
            for (int k = 0; k < 4; ++k) p.knob(lane(j, k), 238 + 52 * j, 56 + 64 * k);
        p.knob(scene, 32, 317);
        p.knob(fade, 86, 317);
        p.knob(curve, 140, 317);
        p.knob(stagger, 194, 317);
        p.input(select, 240, 317);
        p.input(clock, 280, 317);
        p.input(reset, 320, 317);
        p.input(hold, 360, 317);
        p.input(snap, 400, 317);
        p.output(a, 34, 379);
        p.output(b, 90, 379);
        p.output(c, 146, 379);
        p.output(d, 202, 379);
        p.output(progress, 274, 379);
        p.output(busy, 330, 379);
        p.output(arrive, 386, 379);
    }
    void draw(Canvas& g) {
        g.fillStyle(Theme::recess);
        g.fillRoundRect(8, 32, 200, 248, 6);
        g.align(TextAlign::Center, TextBaseline::Middle);
        g.boldFont(12);
        int selected = target.get() == 0 ? scene.index() : target.get() - 1;
        int waiting = requested.get() == 0 ? scene.index() : requested.get() - 1;
        for (int j = 0; j < 4; ++j) {
            int x = 60 + 96 * (j % 2);
            int y = 88 + 104 * (j / 2);
            g.fillStyle(Theme::raised);
            g.fillRoundRect(x - 44, y - 48, 88, 96, 5);
            if (selected == j) {
                g.setStroke(Theme::accent, 2);
                g.strokeRoundRect(x - 44, y - 48, 88, 96, 5);
            } else if (waiting == j) {
                g.fillStyle(Theme::accent2);
                g.fillCircle(x - 16, y - 33, 3.0);
            }
            g.fillStyle(selected == j ? Theme::accent : Theme::text);
            if (j == 0) g.fillText("A", x, y - 33);
            if (j == 1) g.fillText("B", x, y - 33);
            if (j == 2) g.fillText("C", x, y - 33);
            if (j == 3) g.fillText("D", x, y - 33);
            for (int k = 0; k < 4; ++k) {
                double amount = lane(j, k).value() * 27;
                int cx = x - 27 + k * 18;
                g.fillStyle(Theme::lineLit);
                g.fillRect(cx - 7, y + 10, 14, 1);
                g.fillStyle(amount >= 0.0 ? Theme::modulation : Theme::accent2);
                g.fillRoundRect(cx - 5, y + 10 - max(0.0, amount), 10, max(1.0, abs(amount)), 1);
                if (j == selected && target.get() != 0) {
                    g.fillStyle(Theme::text);
                    g.fillRect(cx - 6, y + 9 - live[k] * 27, 12, 2);
                }
            }
        }
        g.fillStyle(Theme::lineLit);
        g.fillRect(17, 258, 182, 6);
        g.fillStyle(Theme::accent);
        g.fillRect(17, 258, 182 * (target.get() == 0 ? 1.0 : travelled.get()), 6);
    }
    void pointer(const Pointer& p) {
        if (p.action() == PointerAction::Press && p.over(12, 36, 192, 208)) {
            int bank = (p.x() >= 108 ? 1 : 0) + (p.y() >= 140 ? 2 : 0);
            scene.edit(bank);
        }
    }
    void factoryPatches(Patches& p) {
        p.add("Delayed entrances").set(fade, 8000).set(stagger, 75).set(curve, "slow_in");
        p.add("In reverse order").set(fade, 3200).set(stagger, -80).set(curve, "slow_out");
        p.add("Four switches")
            .set(fade, 0)
            .set(bankA_1, 1)
            .set(bankA_2, 0)
            .set(bankA_3, 0)
            .set(bankA_4, 0)
            .set(bankB_1, 0)
            .set(bankB_2, 1)
            .set(bankB_3, 0)
            .set(bankB_4, 0)
            .set(bankC_1, 0)
            .set(bankC_2, 0)
            .set(bankC_3, 1)
            .set(bankC_4, 0)
            .set(bankD_1, 0)
            .set(bankD_2, 0)
            .set(bankD_3, 0)
            .set(bankD_4, 1);
    }
};
