// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
#include <supple/script.h>

struct DegreeStack : Module {
    static constexpr ModuleInfo info = {
        .name = "Degree Stack",
        .id = "com.suppleaudio.rack.degrees",
        .vendor = "Supple Audio",
        .description =
            "Harmonize a line in any scale, with the player on top, inside or in the bass.",
        .tags = {"pitch", "chord", "scale", "harmony"}};

    Param voices = integer("Voices", 1, 6, 3)
                       .in("Stack")
                       .help("Chord size. Cable width changes on the 32-frame rack grid.");
    Param stride =
        integer("Stride", 1, 5, 2)
            .in("Stack")
            .help("Scale steps between voices. One stacks neighbours, two stacks thirds.");
    Param place =
        integer("Place", 1, 6, 1)
            .in("Stack")
            .help(
                "Position of the played note, counted from the bottom. Six always picks the top.");
    Param shift =
        integer("Shift", -14, 14, 0)
            .in("Stack")
            .help("Transpose the whole stack by this many scale steps after snapping In.");
    Param tilt = percent("Tilt", 0, -100, 100)
                     .in("Dynamics")
                     .help(
                         "Fade the bass towards +100% or the treble towards -100%. The other end "
                         "keeps Touch.");

    Input in = pitchIn("In").help("Melody in octaves from C4. The first channel plays the chord.");
    Input strike = gateIn("Strike").help(
        "Take a new chord at each rise. Leave open for live chords with a one-frame gap on "
        "changes.");
    Input touch =
        unipolarIn("Touch").normal(0.8).help("Attack strength on the first channel, normally 0.8.");
    Input scale = pitchIn("Scale").help(
        "One pitch per degree, in any order. Octave doubles merge. Defaults to C major.");
    Output pitch = pitchOut("Pitch").help("Chord from bass to top, one pitch per channel.");
    Output gate =
        gateOut("Gate").help("One gate per voice, following Strike or held for each live chord.");
    Output velocity = unipolarOut("Vel").help("Touch shaded across the voices by Tilt.");
    Output lead = pitchOut("Lead").help("The snapped and shifted melody by itself.");

    Array<double, 16> cached;
    Array<double, 16> tones;
    int width = -1;
    int count = 0;
    // Sort unique pitch classes only when the source of harmony changes.
    void readScale(int i) {
        const int n = scale.channels();
        bool changed = width != n;
        for (int k = 0; k < n; ++k) {
            const double p = scale[k][i];
            if (p != cached[k]) changed = true;
            cached[k] = p;
        }
        if (!changed) return;
        width = n;
        if (n == 0) {
            count = 7;
            for (int k = 0; k < count; ++k) tones[k] = ((12 * k + 5) / 7) / 12.0;
            return;
        }
        count = 0;
        for (int k = 0; k < n; ++k) {
            const double x = cached[k] - floor(cached[k] + 1.0e-9);
            int j = 0;
            while (j < count && tones[j] < x - 1.0e-9) ++j;
            if (j < count && abs(tones[j] - x) < 1.0e-9) continue;
            for (int s = count; s > j; --s) tones[s] = tones[s - 1];
            tones[j] = x;
            ++count;
        }
    }
    int nearest(double x) {
        const int oct = floorToInt(clamp(x, -32.0, 32.0));
        const double f = x - oct;
        int k = 0;
        while (k < count && tones[k] < f) ++k;
        const double low = k == 0 ? tones[count - 1] - 1.0 : tones[k - 1];
        const double high = k == count ? tones[0] + 1.0 : tones[k];
        return oct * count + k - (2.0 * f < low + high - 1.0e-9 ? 1 : 0);
    }
    double note(int degree) {
        const int k = wrap(degree, count);
        return tones[k] + idiv(degree - k, count);
    }

    int parts = 0;
    Trigger edge;
    Array<double, 6> chord;
    Array<double, 6> levels;
    double melody = 0.0;
    bool ready = false;
    bool open = false;

    void process(int frames) {
        const int previous = parts;
        if (parts == 0 || gridTransport().offset == 0) parts = roundToInt(voices.at(0, 0));
        pitch.setChannels(parts);
        gate.setChannels(parts);
        velocity.setChannels(parts);
        lead.setChannels(1);
        const bool played = strike.connected();
        for (int i = 0; i < frames; ++i) {
            const bool attack = edge.rose(strike[0][i]);
            bool change = i == 0 && previous != parts;
            if (!ready || !played || attack || change) {
                readScale(i);
                const int base = nearest(in[0][i]) + roundToInt(shift.at(i, 0));
                melody = note(base);
                const int pos = min(parts, roundToInt(place.at(i, 0))) - 1;
                const int jump = roundToInt(stride.at(i, 0));
                const double shade = tilt.at(i, 0);
                const double level = clamp(touch[0][i], 0.0, 1.0);
                for (int c = 0; c < parts; ++c) {
                    const double next = note(base + (c - pos) * jump);
                    if (abs(next - chord[c]) > 1.0e-9) change = true;
                    chord[c] = next;
                    const double fraction = parts > 1 ? c * 1.0 / (parts - 1) : 0.0;
                    const double quiet = shade > 0.0 ? 1.0 - fraction : fraction;
                    levels[c] = parts > 1 ? level * (1.0 - abs(shade) * quiet) : level;
                }
                ready = true;
            }
            open = played ? edge.high() : !(open && change);
            for (int c = 0; c < parts; ++c) {
                pitch[c][i] = chord[c];
                velocity[c][i] = levels[c];
                gate[c][i] = open ? 1.0 : 0.0;
            }
            lead[0][i] = melody;
        }
    }
    void factoryPatches(Patches& p) {
        p.add("Top line").set(place, 6).set(tilt, 45);
        p.add("Four fourths").set(voices, 4).set(stride, 3).set(place, 2);
        p.add("Close seconds").set(voices, 5).set(stride, 1).set(place, 3).set(tilt, -55);
        p.add("Third below").set(voices, 1).set(shift, -2);
    }
};
