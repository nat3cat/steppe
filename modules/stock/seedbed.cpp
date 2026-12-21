// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
#include <supple/script.h>

struct Seedbed : Module {
    static constexpr ModuleInfo info = {
        .name = "Seedbed",
        .id = "com.suppleaudio.rack.seedbed",
        .vendor = "Supple Audio",
        .description =
            "Grow melodies between four fixed notes and let a cycle of variations return home.",
        .tags = {"generative", "melody", "fractal", "song"}};

    Param anchorA =
        integer("A", -12, 12, 0)
            .withKey("a")
            .in("Anchors")
            .help("First note in semitones above Root. Drag its quarter of the graph up or down.");
    Param anchorB =
        integer("B", -12, 12, 7)
            .withKey("b")
            .in("Anchors")
            .help("Second fixed pitch in semitones. Changes take effect at the next pass.");
    Param anchorC =
        integer("C", -12, 12, 3)
            .withKey("c")
            .in("Anchors")
            .help("Third fixed pitch in semitones. The lower layers grow between these notes.");
    Param anchorD = integer("D", -12, 12, 10)
                        .withKey("d")
                        .in("Anchors")
                        .help("Last fixed pitch in semitones. The final span leads back to A.");
    Param layers =
        integer("Layers", 1, 4, 3)
            .in("Growth")
            .help("Double the steps with each layer. A pass contains 8, 16, 32 or 64 steps.");
    Param bend =
        semitones("Bend", 0, 12, 5)
            .in("Growth")
            .help("Maximum deviation of a midpoint in semitones, decreasing at each finer layer.");
    Param detail = percent("Detail", 85)
                       .in("Growth")
                       .help(
                           "Add notes from the widest spans down to the finest. Zero plays just "
                           "the four anchors.");
    Param limit = toggle("Palette", true)
                      .in("Growth")
                      .help(
                          "Use only the four anchor notes and their octaves. Switch off for "
                          "chromatic lines.");
    Param page =
        integer("Page", 1, 32, 1)
            .in("Cycle")
            .help("First variation to grow. The same page and project seed give the same line.");
    Param pages = integer("Pages", 1, 16, 4)
                      .in("Cycle")
                      .help(
                          "Number of variations before returning home. Set to 1 for a single "
                          "repeating melody.");
    Input clock = gateIn("Clock").help("Advance on rises, or play song eighths with no cable.");
    Input reset = gateIn("Reset").help(
        "Start at A on the first page on the next clock, including a simultaneous one.");
    Input freeze = gateIn("Freeze").help("High keeps the same page at the end of a pass.");
    Input root = pitchIn("Root").help("Transpose at each clock in octaves. Defaults to C4.");
    Output pitch =
        pitchOut("Pitch").help("Pitch in octaves from C4. Rests leave the last pitch in place.");
    Output gate = gateOut("Gate").help("Follow the clock high for each note admitted by Detail.");
    Output velocity = unipolarOut("Vel").help(
        "Velocity from 0 to 1. Anchors play strongest, finer details play more quietly.");
    Output curve = cvOut("Curve").help(
        "The underlying contour before rounding and rests, divided by 24 semitones.");
    Output layer = unipolarOut("Layer").help(
        "Detail level at this step, from 0 at anchors to 1 at the smallest midpoint.");
    Output anchor = gateOut("Anchor").help("A 1 ms pulse on each of the four fixed notes.");
    Output start = gateOut("Start").help("A 1 ms pulse on the first step of each variation.");
    Output variant = unipolarOut("Page").help(
        "Position in the cycle, 0 on the first page and 1 on the last, or 0 for a single page.");

    struct Voice {
        Trigger edge;
        Trigger rewind;
        Trigger lock;
        Pulse main;
        Pulse begins;
        Random random;
        int baseSeed = 0;
        Array<double, 64> shape;
        Array<double, 64> rank;
        Array<int, 64> tier;
        int size = 0;
        int depth = 1;
        int step = -1;
        int lap = 0;
        double note = 0.0;
        double force = 0.0;
        double position = 0.0;
    };
    Array<Voice, 16> voices;
    SharedArray<double, 64> terrain;
    Shared<int> shown;
    Shared<int> current;
    const Param& point(int k) {
        if (k == 0) return anchorA;
        if (k == 1) return anchorB;
        if (k == 2) return anchorC;
        return anchorD;
    }

    void prepare() {
        for (int c = 0; c < 16; ++c) voices[c].baseSeed = seed() ^ (c * 317);
    }

    // Generate coarse midpoints first. A deeper tree preserves the contour
    // at every old position and adds new material strictly between them.
    void grow(Voice& v, int i, int c) {
        int cycle = roundToInt(pages.at(i, c));
        if (v.step >= 0 && !v.lock.high()) ++v.lap;
        v.lap = wrap(v.lap, cycle);
        v.position = 1.0 * v.lap / max(1, cycle - 1);
        int number = wrap(roundToInt(page.at(i, c)) - 1 + v.lap, 32);
        v.random.seed(v.baseSeed ^ (number * 120811));
        v.depth = roundToInt(layers.at(i, c));
        int span = shl(1, v.depth);
        v.size = 4 * span;
        for (int k = 0; k < 4; ++k) {
            v.shape[k * span] = roundToInt(point(k).at(i, c));
            v.tier[k * span] = 0;
            v.rank[k * span] = 0.0;
        }
        double radius = bend.at(i, c);
        for (int level = 1; level <= v.depth; ++level) {
            for (int left = 0; left < v.size; left += span) {
                int mid = left + span / 2;
                int right = wrap(left + span, v.size);
                double centre = (v.shape[left] + v.shape[right]) * 0.5;
                double change = v.random.bipolar() * radius;
                double rank = v.random.next();
                v.shape[mid] = clamp(centre + change, -24.0, 24.0);
                v.tier[mid] = level;
                v.rank[mid] = rank;
            }
            span = span / 2;
            radius *= 0.63;
        }
        if (c == 0) {
            shown.set(v.size);
            for (int j = 0; j < v.size; ++j) terrain[j] = v.shape[j];
        }
        v.step = 0;
        v.begins.fire();
    }
    double tone(const Voice& v, double target) {
        if (!limit.on()) return round(target);
        double best = 0.0;
        double distance = 100.0;
        for (int k = 0; k < 4; ++k) {
            double base = v.shape[k * (v.size / 4)];
            double candidate = base + 12.0 * round((target - base) / 12.0);
            if (abs(candidate - target) < distance) {
                best = candidate;
                distance = abs(candidate - target);
            }
        }
        return best;
    }
    void process(int frames) {
        const Transport t = gridTransport();
        const bool song = t.playing && !clock.connected();
        const double stepPerFrame = 2.0 * t.tempo / 60.0 / sampleRate();
        for (int c = 0; c < channels(); ++c) {
            auto& v = voices[c];
            for (int i = 0; i < frames; ++i) {
                if (v.rewind.rose(reset[c][i])) {
                    v.step = -1;
                    v.lap = 0;
                    v.force = 0.0;
                    v.begins.clear();
                    v.main.clear();
                }
                v.lock.rose(freeze[c][i]);
                double clockLevel = clock[c][i];
                if (song) {
                    // Round sub-frame residue at exact boundaries. A locate only
                    // starts a step if its first frame crosses the song grid.
                    double beat = t.beats + (t.offset + i) * t.tempo / 60.0 / sampleRate();
                    double ticks = beat * 2.0 + 1.0e-10;
                    double phase = ticks - floor(ticks);
                    clockLevel =
                        phase < stepPerFrame || (v.edge.high() && phase < 0.65) ? 1.0 : 0.0;
                }
                if (v.edge.rose(clockLevel)) {
                    if (v.step < 0 || v.step + 1 >= v.size)
                        grow(v, i, c);
                    else
                        ++v.step;
                    int level = v.tier[v.step];
                    if (level == 0) v.main.fire();
                    bool sound =
                        level == 0 || level - 1 + v.rank[v.step] < detail.at(i, c) * v.depth;
                    v.force = sound ? 0.94 - 0.13 * level - 0.08 * v.rank[v.step] : 0.0;
                    if (sound) v.note = root[c][i] + tone(v, v.shape[v.step]) / 12.0;
                    if (c == 0) current.set(v.step);
                }
                pitch[c][i] = v.note;
                gate[c][i] = v.edge.high() && v.force > 0.0 ? 1.0 : 0.0;
                velocity[c][i] = v.force;
                curve[c][i] = v.step < 0 ? 0.0 : v.shape[v.step] / 24.0;
                layer[c][i] = v.step < 0 ? 0.0 : 1.0 * v.tier[v.step] / v.depth;
                anchor[c][i] = v.main.next();
                start[c][i] = v.begins.next();
                variant[c][i] = v.position;
            }
        }
    }
    void panel(Panel& p) {
        p.size(352, 412);
        p.display(8, 32, 336, 122);
        for (int k = 0; k < 4; ++k) p.knob(point(k), 56 + k * 80, 184);
        p.knob(layers, 32, 250);
        p.knob(bend, 88, 250);
        p.knob(detail, 144, 250);
        p.toggle(limit, 177, 239, 55, 22);
        p.knob(page, 264, 250);
        p.knob(pages, 320, 250);
        p.input(clock, 80, 311);
        p.input(reset, 144, 311);
        p.input(freeze, 208, 311);
        p.input(root, 272, 311);
        p.output(pitch, 29, 363);
        p.output(gate, 71, 363);
        p.output(velocity, 113, 363);
        p.output(curve, 155, 363);
        p.output(layer, 197, 363);
        p.output(anchor, 239, 363);
        p.output(start, 281, 363);
        p.output(variant, 323, 363);
    }
    void draw(Canvas& g) {
        g.fillStyle(Theme::recess);
        g.fillRoundRect(8, 32, 336, 122, 6);
        g.setStroke(Theme::lineLit, 1);
        g.strokeLine(16, 93, 336, 93);
        for (int k = 1; k < 4; ++k) g.strokeLine(16 + k * 80, 38, 16 + k * 80, 148);
        int n = shown.get();
        if (n > 0) {
            g.setStroke(Theme::modulation, 1.5);
            g.beginPath();
            for (int j = 0; j <= n; ++j) {
                double x = 16 + 320.0 * j / n;
                double y = 93 - 2.2 * terrain[wrap(j - n / 8, n)];
                if (j == 0)
                    g.moveTo(x, y);
                else
                    g.lineTo(x, y);
            }
            g.stroke();
            double cx = 56 + 320.0 * current.get() / n;
            if (cx > 335.0) cx -= 320.0;
            g.fillStyle(Theme::accent);
            g.fillCircle(cx, 93 - 2.2 * terrain[current.get()], 4);
        }
        g.setStroke(Theme::textMuted, 1);
        for (int k = 0; k < 4; ++k) {
            int x = 56 + k * 80;
            double y = 93 - point(k).value() * 2.2;
            if (k < 3) g.strokeLine(x, y, x + 80, 93 - point(k + 1).value() * 2.2);
            g.fillStyle(Theme::accent2);
            g.fillCircle(x, y, 4);
        }
    }
    int held = -1;
    void pointer(const Pointer& p) {
        if (p.action() == PointerAction::Release) held = -1;
        if (p.action() == PointerAction::Press && p.over(8, 32, 336, 122)) {
            held = clamp(floorToInt((p.x() - 16) / 80.0), 0, 3);
            if (p.doubleClick()) {
                point(held).reset();
                held = -1;
            }
        }
        if (held >= 0 && (p.action() == PointerAction::Press || p.action() == PointerAction::Drag))
            point(held).edit(clamp(roundToInt((93 - p.y()) / 2.2), -12, 12));
    }
    void factoryPatches(Patches& p) {
        p.add("High meadows")
            .set(anchorA, -5)
            .set(anchorB, 2)
            .set(anchorC, 9)
            .set(anchorD, 4)
            .set(layers, 4)
            .set(bend, 8)
            .set(detail, 77)
            .set(pages, 8);
        p.add("Close call")
            .set(anchorA, 3)
            .set(anchorB, 5)
            .set(anchorC, 0)
            .set(anchorD, 7)
            .set(bend, 2)
            .set(layers, 2)
            .set(page, 8)
            .set(limit, false);
        p.add("Four lights").set(detail, 0).set(layers, 2).set(pages, 1);
    }
};
