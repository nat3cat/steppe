// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
#include <supple/script.h>

struct Desk : Module {
    static constexpr ModuleInfo info = {
        .name = "Four Faders",
        .id = "com.suppleaudio.rack.desk",
        .vendor = "Supple Audio",
        .description = "Mix four parts with a separate effects send and a pan position per voice.",
        .tags = {"routing", "mixer", "stereo", "send"}};

    Params<4> level = decibels("Level", -60, 12, 0)
                          .offAtMin()
                          .smoothed(10)
                          .in("Faders")
                          .help("Strip fader in dB. Turn fully down to silence this strip.");
    Params<4> pan = percent("Pan", 0, -100, 100)
                        .smoothed(10)
                        .in("Pan")
                        .help("Equal-power pan. A poly cable can place each voice separately.");
    Params<4> send = percent("Send", 0).smoothed(10).in("Aux").help(
        "Amount sent to the mono aux after this fader.");
    Params<4> mute =
        toggle("Mute", false).in("Mute").help("Fade this strip out of the mix and the aux.");
    Param master = decibels("Main", -60, 12, -6)
                       .offAtMin()
                       .smoothed(10)
                       .help(
                           "Left, right and mono output level. Channel one controls the master. "
                           "The aux stays independent.");
    Inputs<4> in = audioIn("In").help("An audio part. Each strip sums just its own voices.");
    Output left = audioOut("L").help("Left mix after Main.");
    Output right = audioOut("R").help("Right mix after Main.");
    Output mono = audioOut("Mono").help("All voices before panning, scaled by Main.");
    Output aux = audioOut("Send").help("Mono effects send independent of Main.");

    Array<double, 4> heard, peak;
    SharedArray<double, 4> levels;
    bool fresh = true;

    void process(int frames) {
        left.setChannels(1);
        right.setChannels(1);
        mono.setChannels(1);
        aux.setChannels(1);
        const double fade = 1.0 / (0.003 * sampleRate());
        const double fall = exp(-1.0 / (0.2 * sampleRate()));
        for (int i = 0; i < frames; ++i) {
            double l = 0.0, r = 0.0, sum = 0.0, wet = 0.0;
            for (int k = 0; k < 4; ++k) {
                const double target = mute[k].on() ? 0.0 : 1.0;
                heard[k] = fresh ? target : heard[k] + clamp(target - heard[k], -fade, fade);
                double strip = 0.0;
                for (int c = 0; c < in[k].channels(); ++c) {
                    const double db = level[k].at(i, c);
                    const double y = db <= -60.0 ? 0.0 : in[k][c][i] * dbToGain(db) * heard[k];
                    const double angle = (pan[k].at(i, c) + 1.0) * pi * 0.25;
                    l += y * cos(angle);
                    r += y * sin(angle);
                    strip += y;
                    wet += y * send[k].at(i, c);
                }
                sum += strip;
                peak[k] = max(abs(strip), peak[k] * fall);
            }
            const double db = master.at(i, 0);
            const double gain = db <= -60.0 ? 0.0 : dbToGain(db);
            left[0][i] = l * gain;
            right[0][i] = r * gain;
            aux[0][i] = wet;
            mono[0][i] = sum * gain;
            fresh = false;
        }
        for (int k = 0; k < 4; ++k) levels[k] = peak[k];
    }
    void panel(Panel& p) {
        p.size(254, 356);
        for (int k = 0; k < 4; ++k) {
            const double x = 33 + 63 * k;
            p.input(in[k], x, 49);
            p.knob(send[k], x, 97, 26);
            p.knob(pan[k], x, 147, 26);
            p.slider(level[k], x - 14, 185, 20, 76);
            p.display(x + 11, 185, 5, 76);
            p.toggle(mute[k], x - 23, 269, 46, 18);
        }
        p.knob(master, 33, 318, 28);
        p.output(left, 90, 318);
        p.output(right, 134, 318);
        p.output(mono, 178, 318);
        p.output(aux, 222, 318);
    }
    void draw(Canvas& g) {
        for (int k = 0; k < 4; ++k) {
            const double x = 44 + 63 * k;
            const double h = 76.0 * clamp((gainToDb(levels[k]) + 48.0) / 48.0, 0.0, 1.0);
            g.fillStyle(Theme::recess);
            g.fillRoundRect(x, 185, 5, 76, 2);
            g.fillStyle(levels[k] > 1.0 ? Theme::alert : Theme::modulation);
            if (h > 0.5) g.fillRoundRect(x, 261 - h, 5, h, 1);
        }
    }
    void factoryPatches(Patches& p) {
        p.add("Two stereo pairs")
            .set(pan[0], -100)
            .set(pan[1], 100)
            .set(pan[2], -100)
            .set(pan[3], 100);
        p.add("Stage")
            .set(pan[0], -65)
            .set(pan[1], -18)
            .set(pan[2], 18)
            .set(pan[3], 65)
            .set(send[0], 20)
            .set(send[3], 20);
    }
};
