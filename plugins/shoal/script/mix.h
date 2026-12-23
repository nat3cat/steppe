// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio

Array<double, kZones> light;
double meterL = 0.0, meterR = 0.0;

void process(Block& io) {
    bool change = false;
    for (int z = 0; z < kZones; ++z) {
        const int current = fileAt(z).revision();
        if (current == revision[z]) continue;
        revision[z] = current;
        change = true;
    }
    if (change) tail();
    // A replacement invalidates only the layer playing that slot. Its
    // last sample fades on the original output, as on a voice steal.
    for (Head& h : heads)
        if (h.voice >= 0 && (h.revision != revision[h.slot] || h.gate <= 0.0)) retire(h);
    for (int v = 0; v < kPlayers; ++v)
        if (playing[v] == 0 && voicePlaying(v)) voiceFinished(v);
    for (int i = 0; i < io.frames; ++i) {
        for (StereoBus& pair : mix) pair.start(damping);
        for (double& p : light) p *= fall;
        for (Head& h : heads) {
            if (h.voice < 0) continue;
            const int zone = h.slot;
            if (h.clock == 0 && h.delay == 0) advance(h, i);
            const bool keep = h.next(fileAt(zone));
            StereoBus& pair = mix[h.bus];
            pair.l += h.lastL;
            pair.r += h.lastR;
            const double peak = max(abs(h.lastL), abs(h.lastR));
            light[zone] = max(light[zone], peak);
            if (!keep || h.sustain < .0000001) {
                const int v = h.voice;
                retire(h);
                if (playing[v] == 0) voiceFinished(v);
            }
        }
        if (phase == 0) {
            blendPairs.aim(mirror.on() ? 1.0 : 0.0, firstMix);
            firstMix = false;
        }
        phase = (phase + 1) % kStep;
        const double copy = blendPairs.next();
        const double db = output.at(i);
        const double gain = db <= -60.0 ? 0.0 : volume.get(db);
        double l = mix[0].l, r = mix[0].r;
        for (int b = 1; b < kBuses; ++b) {
            const StereoBus& pair = mix[b];
            l += pair.l * copy;
            r += pair.r * copy;
            io.output(b - 1, 0)[i] = pair.l * gain;
            io.output(b - 1, 1)[i] = pair.r * gain;
        }
        io[0][i] = l * gain;
        io[1][i] = r * gain;
        meterL = max(abs(l) * gain, meterL * fall);
        meterR = max(abs(r) * gain, meterR * fall);
    }
    peakL.set(meterL);
    peakR.set(meterR);
    Array<int, kZones> newest;
    newest.fill(65522);
    for (int z = 0; z < kZones; ++z) {
        pulse[z] = light[z];
        playhead[z] = -1.0;
    }
    for (const Head& h : heads) {
        if (h.voice < 0 || h.delay > 0) continue;
        const int age = wrap(serial - h.order, 65521);
        if (age >= newest[h.slot]) continue;
        newest[h.slot] = age;
        playhead[h.slot] = h.region.frame(h.region.position(h.at));
    }
}
