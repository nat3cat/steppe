// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
#include <supple/script.h>

// The return's upsampler only opens its work buffer. The bus replaces
// every high-rate sample before the anti-alias filter decimates it.
struct Downsample : Module {
    static constexpr ModuleInfo info = {
        .name = "4x Return",
        .id = "com.suppleaudio.rack.downsample",
        .vendor = "Supple Audio",
        .description = "Filter and unpack a 4x Send bus, with an aligned dry blend.",
        .tags = {"utility", "oversampling", "poly"}};

    Param oversample =
        toggle("4x", false)
            .help(
                "Patch Dry as well as Bus, then enable both 4x switches. Off passes the original "
                "channels at the project rate.");
    Param mix = percent("Mix", 100)
                    .smoothed(8)
                    .help("Blend the processed signal with the Dry jack of 4x Send.");
    Input bus = audioIn("Bus").help(
        "The processed bus, four lanes per voice. Incomplete groups silence the wet path.");
    Input dry = audioIn("Dry").help(
        "Use Dry from 4x Send to keep the original voice count while switching. On a mismatch only "
        "Dry passes.");
    Output out = audioOut("Out").help("One voice for each group of four lanes.");
    Output fault = gateOut("Width").help(
        "High when the voice count disagrees with Dry or a 4x group is incomplete.");

    Array<Oversampler, 4> stages;
    void prepare() {
        for (auto& s : stages) s.prepare(4);
    }
    int running = 0;
    Shared<bool> mismatch;
    void process(int frames) {
        // Patching Dry also identifies the original voice count. During a
        // switch the two panels can briefly disagree. Never let the four
        // phases reach a mixer as four copies of the same voice.
        const bool enable = oversample.on();
        const int step = enable ? 4 : 1;
        const bool wrong =
            imod(bus.channels(), step) != 0 ||
            (dry.connected() && bus.connected() && bus.channels() != dry.channels() * step);
        const int count = enable && !wrong ? bus.channels() / 4 : 0;
        for (int c = count; c < running; ++c) stages[c].clear();
        running = count;
        fault.setChannels(1);
        mismatch.set(wrong);
        if (wrong) {
            const int voices = max(1, dry.channels());
            out.setChannels(voices);
            for (int i = 0; i < frames; ++i) fault[0][i] = 1.0;
            for (int c = 0; c < voices; ++c)
                for (int i = 0; i < frames; ++i) out[c][i] = dry[c][i];
            return;
        }
        if (count == 0) {
            for (int c = 0; c < channels(); ++c)
                for (int i = 0; i < frames; ++i)
                    out[c][i] = lerp(dry[c][i], bus[c][i], mix.at(i, c));
            return;
        }
        out.setChannels(count);
        for (int c = 0; c < count; ++c) {
            auto& s = stages[c];
            for (int i = 0; i < frames; ++i) {
                s.up(0.0);
                for (int k = 0; k < 4; ++k) s.set(k, bus[c * 4 + k][i]);
                out[c][i] = lerp(dry[c][i], s.down(), mix.at(i, c));
            }
        }
    }
    void panel(Panel& p) {
        p.size(126, 216);
        p.display(8, 32, 110, 26);
        p.toggle(oversample, 14, 72, 44, 20);
        p.knob(mix, 89, 82);
        p.input(bus, 39, 135);
        p.input(dry, 87, 135);
        p.output(out, 39, 181);
        p.output(fault, 87, 181);
    }
    void draw(Canvas& g) {
        g.fillStyle(Theme::recess);
        g.fillRoundRect(8, 32, 110, 26, 4);
        g.fillStyle(mismatch.get()    ? Theme::alert
                    : oversample.on() ? Theme::accent
                                      : Theme::textMuted);
        g.align(TextAlign::Center, TextBaseline::Middle);
        g.boldFont(10);
        if (mismatch.get())
            g.fillText("Check 4x bus", 63, 45);
        else if (oversample.on())
            g.fillText("4x return", 63, 45);
        else
            g.fillText("Native rate", 63, 45);
    }
};
