// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
#include <supple/script.h>

// Read one row from left to right. A three-bit neighbourhood selects
// one of eight results for each cell of the next generation. The
// reader also sees an eight-bit shift register travelling around the row.
struct Garden : Module {
    static constexpr ModuleInfo info = {
        .name = "Cell Garden",
        .id = "com.suppleaudio.rack.garden",
        .vendor = "Supple Audio",
        .description =
            "Grow a drum score and a sliding melody from a row of cells and a local rule.",
        .tags = {"generative", "cellular", "shift-register", "automaton"}};
    Param initial = integer("Seed", 0, 65535, 137)
                        .help(
                            "Starting row. Paint the top strip. Bit 1 is the leftmost cell. Edits "
                            "recall the seed.");
    Param length = integer("Length", 1, 16, 16)
                       .help("Active cells per generation. A change restarts at the seed.");
    Param rule = integer("Rule", 0, 255, 30)
                     .help(
                         "Choose a result for each three-cell neighbourhood on the lower strip. "
                         "Rule 204 copies the row.");
    Param flip = percent("Flip", 0).help(
        "Chance of flipping each newly grown cell. Hold prevents changes for a locked loop.");
    Param offset = integer("Offset", 0, 15, 5)
                       .help("Distance to a second reader ahead in the row. Wraps at Length.");
    Param span = semitones("Span", -24, 36, 12)
                     .help("Interval traversed by the eight-bit value from empty to full.");
    Input clock =
        gateIn("Clock").help("Step once per rising edge. Pair with Pulse Bank or Necklace.");
    Input reset = gateIn("Reset").help(
        "Restore the seed and random sequence. A simultaneous clock reads the first cell.");
    Input hold =
        gateIn("Hold").help("Repeat this generation for as long as Hold is high at each wrap.");
    Input data = gateIn("Write").help(
        "Replace the cell being read with this gate. An empty jack leaves the pattern alone.");
    Input root =
        pitchIn("Root").help("Starting pitch of the melody. Feed the result through Key Ring.");
    Output pitch = pitchOut("Pitch").help("Root plus Span scaled by Value, held to the next step.");
    Output gate = gateOut("Gate").help("The clock passes on living cells.");
    Output velocity =
        unipolarOut("Vel").help("Stronger at the start of a group than inside a run.");
    Output reply = gateOut("Reply").help("Same rhythm read Offset steps ahead.");
    Output born =
        gateOut("New").help("The clock passes only on cells newly alive since last generation.");
    Output value = unipolarOut("Value").help(
        "A shift register reading eight cells cyclically, with the current cell most significant.");
    Output density = unipolarOut("Fill").help("Fraction of living cells in the row.");
    Output start = gateOut("Start").help("One millisecond at the start of each generation.");

    struct Row {
        int seedWord = -1, cells = 0, prior = 0, size = 0, at = -1;
        double note = 0.0, cv = 0.0, touch = 0.0;
        Random random;
        Trigger tick, clear, freeze, write;
        Pulse first;
    };
    Array<Row, 16> rows;
    SharedArray<int, 5> history;
    Shared<int> marker;
    void grow(Row& r, int i, int c) {
        const int code = roundToInt(rule.at(i, c));
        int word = 0;
        for (int k = 0; k < r.size; ++k) {
            const int triple = 4 * bit(r.cells, wrap(k - 1, r.size)) + 2 * bit(r.cells, k) +
                               bit(r.cells, imod(k + 1, r.size));
            const int next = bit(code, triple) ^ (r.random.next() < flip.at(i, c) ? 1 : 0);
            word = word | shl(next, k);
        }
        r.cells = word;
    }
    void process(int frames) {
        for (int c = 0; c < channels(); ++c) {
            auto& r = rows[c];
            for (int i = 0; i < frames; ++i) {
                const int n = roundToInt(length.at(i, c));
                const int word = roundToInt(initial.at(i, c)) & (shl(1, n) - 1);
                if (r.clear.rose(reset[c][i]) || r.size != n || r.seedWord != word) {
                    r.size = n;
                    r.seedWord = word;
                    r.cells = word;
                    r.at = -1;
                    r.prior = 0;
                    r.first.clear();
                    r.random.seed(seed() + 1931 * c);
                    r.note = root[c][i];
                    r.cv = 0.0;
                    r.touch = 0.0;
                    if (c == 0)
                        for (int k = 0; k < 5; ++k) history[k] = 0;
                }
                r.freeze.rose(hold[c][i]);
                r.write.rose(data[c][i]);
                if (r.tick.rose(clock[c][i])) {
                    ++r.at;
                    if (r.at == n) {
                        r.at = 0;
                        r.prior = r.cells;
                        if (!r.freeze.high()) grow(r, i, c);
                        if (c == 0)
                            for (int k = 4; k > 0; --k) history[k] = history[k - 1];
                    }
                    if (r.at == 0) r.first.fire();
                    if (data.connected()) {
                        const int mask = shl(1, r.at);
                        r.cells = r.write.high() ? r.cells | mask : r.cells & ~mask;
                    }
                    int byte = 0;
                    for (int k = 0; k < 8; ++k) byte = byte * 2 + bit(r.cells, imod(r.at + k, n));
                    r.cv = byte / 255.0;
                    r.note = root[c][i] + r.cv * span.at(i, c) / 12.0;
                    if (c == 0) history[0] = r.cells;
                    r.touch = bit(r.cells, wrap(r.at - 1, n)) != 0 ? 0.62 : 0.95;
                }
                const bool step = r.tick.high() && r.at >= 0;
                const bool alive = step && bit(r.cells, r.at) != 0;
                const int other = imod(max(0, r.at) + roundToInt(offset.at(i, c)), n);
                gate[c][i] = alive ? 1.0 : 0.0;
                reply[c][i] = step && bit(r.cells, other) != 0 ? 1.0 : 0.0;
                born[c][i] = alive && bit(r.prior, r.at) == 0 ? 1.0 : 0.0;
                pitch[c][i] = r.note;
                velocity[c][i] = r.touch;
                value[c][i] = r.cv;
                density[c][i] = 1.0 * popcount(r.cells) / n;
                start[c][i] = r.first.next();
            }
        }
        history[0] = rows[0].cells;
        marker.set(rows[0].at + 1);
    }
    void panel(Panel& p) {
        p.size(336, 338);
        p.display(8, 32, 320, 157);
        p.knob(initial, 33, 212, 30);
        p.knob(length, 87, 212, 30);
        p.knob(rule, 141, 212, 30);
        p.knob(flip, 195, 212, 30);
        p.knob(offset, 249, 212, 30);
        p.knob(span, 303, 212, 30);
        p.input(clock, 34, 261);
        p.input(reset, 101, 261);
        p.input(hold, 168, 261);
        p.input(data, 235, 261);
        p.input(root, 302, 261);
        p.output(pitch, 28, 303);
        p.output(gate, 68, 303);
        p.output(velocity, 108, 303);
        p.output(reply, 148, 303);
        p.output(born, 188, 303);
        p.output(value, 228, 303);
        p.output(density, 268, 303);
        p.output(start, 308, 303);
    }
    void draw(Canvas& g) {
        g.fillStyle(Theme::recess);
        g.fillRoundRect(8, 32, 320, 157, 4);
        for (int k = 0; k < 16; ++k) {
            const double x = 10 + k * 19.75;
            g.fillStyle(bit(initial.index(), k) != 0 ? Theme::accent : Theme::lineLit);
            g.fillRoundRect(x + 1, 37, 17, 16, 3);
            g.globalAlpha(k < length.index() ? 1.0 : 0.18);
            for (int row = 0; row < 5; ++row) {
                const int word = marker.get() == 0 && row == 0 ? initial.index() : history[row];
                g.fillStyle(bit(word, k) ? (row == 0 ? Theme::modulation : Theme::textMuted)
                                         : Theme::line);
                g.fillRoundRect(x + 2, 59 + row * 16, 15, 13, 2);
            }
            if (marker.get() == k + 1) {
                g.setStroke(Theme::accent, 1.7);
                g.strokeRoundRect(x, 57, 19, 17, 3);
            }
            g.globalAlpha(1.0);
        }
        for (int k = 0; k < 8; ++k) {
            const double x = 12 + k * 39.5;
            for (int j = 0; j < 3; ++j) {
                g.fillStyle(bit(k, 2 - j) ? Theme::text : Theme::line);
                g.fillRoundRect(x + 1 + 11 * j, 146, 9, 8, 2);
            }
            g.fillStyle(bit(rule.index(), k) ? Theme::accent : Theme::lineLit);
            g.fillRoundRect(x, 159, 33, 20, 4);
        }
    }
    int lane = 0;
    bool paint = false;
    void pointer(const Pointer& p) {
        if (p.action() == PointerAction::Release) lane = 0;
        const bool press = p.action() == PointerAction::Press;
        if (press) lane = p.over(9, 33, 318, 23) ? 1 : (p.over(9, 141, 318, 44) ? 2 : 0);
        if (lane == 0 || (!press && p.action() != PointerAction::Drag)) return;
        const int n = lane == 1 ? 16 : 8;
        const int k = clamp(floorToInt((p.x() - 10) * n / 316), 0, n - 1);
        const int word = lane == 1 ? initial.index() : rule.index();
        if (press) paint = bit(word, k) == 0;
        const int updated = paint ? word | shl(1, k) : word & ~shl(1, k);
        if (lane == 1)
            initial.edit(updated);
        else
            rule.edit(updated);
    }
    void factoryPatches(Patches& p) {
        p.add("Sentinel").set(initial, 1).set(rule, 90);
        p.add("Moving mirror").set(rule, 170).set(length, 13).set(initial, 1171);
        p.add("Loose register").set(rule, 204).set(flip, 8).set(length, 11);
    }
};
