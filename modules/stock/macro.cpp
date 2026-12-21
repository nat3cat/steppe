// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
#include <supple/script.h>

struct Macro : Module {
    static constexpr ModuleInfo info = {
        .name = "Macro",
        .id = "com.suppleaudio.rack.macro",
        .vendor = "Supple Audio",
        .description = "Eight performance knobs you can play together by drawing across the strip.",
        .tags = {"controller", "macro", "automation"}};

    Params<8> macro =
        percent("Macro", 0)
            .in("Controls")
            .help(
                "Turn this knob or paint across the strip to move several outputs in one gesture.");
    Param range = choice("Range", {"Unipolar", "Bipolar"}, 0)
                      .in("Response")
                      .help("Use 0 to 1 for levels or -1 to 1 for sweeps centred at 50%.");
    Param smooth =
        milliseconds("Smooth", 0, 2000, 20)
            .in("Response")
            .help(
                "Glide time in ms to move 63% of the way to a new value. Zero jumps immediately.");
    Outputs<8> out = cvOut("Out").help(
        "The matching knob after range and glide. Poly cables move each voice separately.");

    struct Bank {
        Array<double, 8> value;
        bool ready = false;
    };
    Array<Bank, 16> bank;
    SharedArray<double, 8> heard;
    Shared<bool> running;

    void process(int frames) {
        for (int c = 0; c < channels(); ++c) {
            Bank& b = bank[c];
            for (int i = 0; i < frames; ++i) {
                const double ms = smooth.at(i, c);
                const double lag = b.ready && ms > 0.0 ? exp(-1000.0 / (sampleRate() * ms)) : 0.0;
                const bool bipolar = range.at(i, c) >= 0.5;
                for (int k = 0; k < 8; ++k) {
                    const double x = macro[k].at(i, c);
                    const double target = bipolar ? 2.0 * x - 1.0 : x;
                    b.value[k] = target + lag * (b.value[k] - target);
                    out[k][c][i] = b.value[k];
                }
                b.ready = true;
            }
        }
        for (int k = 0; k < 8; ++k) heard[k] = bank[0].value[k];
        running.set(true);
    }

    void panel(Panel& p) {
        p.size(224, 366);
        p.display(8, 32, 208, 64);
        for (int k = 0; k < 8; ++k) {
            const double x = 31.0 + (k % 4) * 54.0;
            const double y = k < 4 ? 122.0 : 225.0;
            p.knob(macro[k], x, y);
            p.output(out[k], x, y + 48.0);
        }
        p.choice(range, 12, 314, 140, 24);
        p.knob(smooth, 190, 326);
    }

    void draw(Canvas& g) {
        g.shadedWell(8, 32, 208, 64, Theme::ground, Theme::recess);
        const bool bipolar = range.index() == 1;
        const double base = bipolar ? 59.0 : 80.0;
        g.monoFont(9);
        g.align(TextAlign::Center, TextBaseline::Middle);
        for (int k = 0; k < 8; ++k) {
            const double x = 21.0 + 26.0 * k;
            const double y = 80.0 - 42.0 * macro[k].value();
            const double now = bipolar ? (1.0 + heard[k]) * 0.5 : heard[k];
            const double head = running.get() ? 80.0 - 42.0 * clamp(now, 0.0, 1.0) : y;
            g.fillStyle(Theme::raised);
            g.fillRoundRect(x - 9, 38, 18, 42, 3);
            g.fillStyle(y > base ? Theme::accent2 : Theme::modulation);
            g.globalAlpha(0.5);
            g.fillRect(x - 8, min(y, base), 16, abs(y - base));
            g.globalAlpha(1.0);
            g.fillRoundRect(x - 9, y - 1.5, 18, 3, 1.5);
            g.fillStyle(Theme::text);
            g.fillCircle(x, head, 2);
            g.fillStyle(Theme::textMuted);
            g.fillText(format("%d", k + 1), x, 88);
        }
    }

    int previous = -1;
    double height = 0.0;

    void pointer(const Pointer& p) {
        if (p.action() == PointerAction::Release) previous = -1;
        const bool press = p.action() == PointerAction::Press;
        if (press && !p.over(8, 32, 208, 64)) return;
        if (!press && (previous < 0 || p.action() != PointerAction::Drag)) return;
        const int column = clamp(floorToInt((p.x() - 8.0) / 26.0), 0, 7);
        const double y = clamp((80.0 - p.y()) / 42.0, 0.0, 1.0);
        // A fast sweep may skip several lanes between mouse events.
        if (!press && previous != column) {
            const int d = column > previous ? 1 : -1;
            for (int k = previous + d; k != column; k += d) {
                const double along = (k - previous) * 1.0 / (column - previous);
                macro[k].editNormalized(lerp(height, y, along));
            }
        }
        macro[column].editNormalized(y);
        previous = column;
        height = y;
    }
};
