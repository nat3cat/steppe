// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
#include <supple/script.h>

// Time runs left to right inside each group of four channels. This keeps
// an entire memoryless patch at 4x without changing the rack scheduler.
struct Upsample : Module {
    static constexpr ModuleInfo info = {
        .name = "4x Send",
        .id = "com.suppleaudio.rack.upsample",
        .vendor = "Supple Audio",
        .description = "Oversample up to four voices for a memoryless shaper chain into 4x Return.",
        .tags = {"utility", "oversampling", "poly"}};

    Param oversample =
        toggle("4x", false)
            .help(
                "Patch Dry as well as Bus, then enable both 4x switches. Off passes the original "
                "channels at the project rate.");
    Input in =
        audioIn("In").help("One to four voices. For more, split the cable into groups first.");
    Output bus = audioOut("Bus").help(
        "Four successive samples per voice. Use lane-wise math or shapers without memory, then 4x "
        "Return.");
    Output dry = audioOut("Dry").help(
        "The input through matching resampling filters. Patch to Dry on 4x Return for parallel "
        "blends.");

    Array<Oversampler, 4> stages;
    Shared<int> width;

    void prepare() {
        for (auto& s : stages) s.prepare(4);
    }
    int running = 0;
    void process(int frames) {
        const int count = oversample.on() ? min(4, channels()) : 0;
        for (int c = count; c < running; ++c) stages[c].clear();
        running = count;
        if (count == 0) {
            width.set(in.channels());
            for (int c = 0; c < channels(); ++c)
                for (int i = 0; i < frames; ++i) {
                    bus[c][i] = in[c][i];
                    dry[c][i] = in[c][i];
                }
            return;
        }
        width.set(in.channels());
        bus.setChannels(count * 4);
        dry.setChannels(count);
        for (int c = 0; c < count; ++c) {
            auto& s = stages[c];
            for (int i = 0; i < frames; ++i) {
                s.up(in[c][i]);
                for (int k = 0; k < 4; ++k) bus[c * 4 + k][i] = s.sample(k);
                dry[c][i] = s.down();
            }
        }
    }
    void panel(Panel& p) {
        p.size(126, 154);
        p.display(8, 32, 110, 26);
        p.toggle(oversample, 14, 68, 44, 20);
        p.input(in, 87, 78);
        p.output(bus, 39, 121);
        p.output(dry, 87, 121);
    }
    void draw(Canvas& g) {
        const int n = width.get();
        g.fillStyle(Theme::recess);
        g.fillRoundRect(8, 32, 110, 26, 4);
        if (!oversample.on()) {
            g.fillStyle(Theme::textMuted);
            g.align(TextAlign::Center, TextBaseline::Middle);
            g.boldFont(10);
            g.fillText("Native rate", 63, 45);
        } else if (n > 4) {
            g.fillStyle(Theme::alert);
            g.align(TextAlign::Center, TextBaseline::Middle);
            g.boldFont(10);
            g.fillText("First 4 only", 63, 45);
        } else {
            for (int c = 0; c < 4; ++c) {
                g.fillStyle(c < n ? Theme::accent : Theme::lineLit);
                for (int k = 0; k < 4; ++k) g.fillRoundRect(13 + c * 26 + k * 5, 39, 3, 12, 1);
            }
        }
    }
};
