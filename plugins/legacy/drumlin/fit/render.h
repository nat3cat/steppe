// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
// Renders with Drumlin's own engine.
#pragma once

#include "spec.h"

namespace {

// What one thread needs to render: its own script instance (the runtime's
// objects read the rate from it), the engine and the room.
struct Context {
    D::Instance instance;
    std::unique_ptr<E::Engine> engine = std::make_unique<E::Engine>();
    E::Room room;
    Context() {
        instance.sampleRate = kRate;
        instance.maxBlockSize = 4096;
        D::CurrentScope scope(&instance);
        E::sizeRoom(room, kRate);
        // Every sheet at its largest, as a fit moves its partials' count.
        E::sizeSheets(*engine, *std::make_unique<E::Kit>(), kRate, true);
    }
};

// The room as a new one, but for its sizes.
void clearRoom(E::Room& r) {
    for (int i = 0; i < r.early.size(); ++i) r.early[i] = 0.0;
    for (int i = 0; i < r.lines.size(); ++i) r.lines[i] = 0.0;
    for (E::Line& ln : r.line) {
        ln.state = 0.0;
        ln.out = 0.0;
    }
    r.inL = 0.0;
    r.inR = 0.0;
    r.lowL = 0.0;
    r.lowR = 0.0;
    r.earlyAt = 0;
    r.lineAt = 0;
    r.quiet = 1 << 20;
}

// How much the drums answer each other in a render (--sympathetic): 0 for a
// fit, as a recording's guests are fitted as its own.
double gSympathetic = 0.0;

// An articulation's layer at its own velocity, `frames` long from the
// stroke, in the studio room, with no variation: as the kit plays it but for
// its level, which is the recordings'. `mute` leaves out the bands whose
// place in it is set (the seeding's background).
Sound render(Context& c, E::Kit& kit, int recipe, int layer, double open, int frames,
             const std::vector<char>* mute = nullptr, bool only = false) {
    D::CurrentScope scope(&c.instance);
    E::Recipe& r = kit.recipe[recipe];
    const int o = r.object;
    E::Layer& l = r.layer[layer];
    const E::Layer kept = l;
    if (mute) {
        // Without the listed bands, or with `only` them: no others and no modes.
        for (int b = 0; b < E::kBands; ++b)
            if (((*mute)[b] != 0) != only) l.fast[b] = l.slow[b] = l.turb[b] = -120.0;
        if (only) l.mode.fill(-120.0);
    }
    E::Controls ctl;
    ctl.humanize = 0.0;
    ctl.sympathetic = gSympathetic;
    ctl.dynamics = 0.0;
    E::Engine& e = *c.engine;
    E::prepareEngine(e, kit, ctl, kRate);
    clearRoom(c.room);
    E::setRoom(c.room, kit, 0, 1.0, kRate);
    e.obj[o].open = open;
    e.obj[o].openTo = open;
    E::stroke(e, kit, ctl, 0, recipe, -1.0, l.vel, l.vel, 0.0, false);
    l = kept;
    Sound y;
    y.l.assign(frames, 0.0);
    y.r.assign(frames, 0.0);
    for (int at = 0; at < frames; at += e.tick) {
        E::tickEngine(e, kit, ctl);
        const int n = std::min(e.tick, frames - at);
        S::Array<E::Frame, E::kMaxTick> dry;
        for (int other = 0; other < E::kObjects; ++other) {
            // The piece itself, and the drums that answer it if they may.
            if (!e.obj[other].ringing || (other != o && gSympathetic <= 0.0)) continue;
            E::renderObject(e, kit, other, 0, n);
            for (int i = 0; i < n; ++i) {
                dry[i].l += e.out[i].l;
                dry[i].r += e.out[i].r;
            }
        }
        for (int s = 0; s < E::kSheetBuses; ++s) E::renderSheetBus(e, s, dry, 0, n);
        S::Array<E::Frame, E::kMaxTick> wet = dry;
        E::runRoom(c.room, wet, n);
        for (int i = 0; i < n; ++i) {
            y.l[at + i] = dry[i].l + wet[i].l;
            y.r[at + i] = dry[i].r + wet[i].r;
        }
    }
    return y;
}

}  // namespace
