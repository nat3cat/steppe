// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
// LFOs that run on by themselves. Included in a script's namespace.

// A phase from 0 to 1 and the whole cycles before it, so many cycles later.
void pass(double& phase, int& cycle, double cycles) {
    const double at = phase + cycles;
    phase = at - floor(at);
    cycle += toInt(floor(at));
}

// An LFO all voices share: free-running, or on the beats of a playing song.
// It keeps a phase and the whole frames since, so where it is never depends
// on how the host cuts its blocks.
struct FreeLfo {
    double phase = 0.0;  // when its rate last changed, after `cycle` whole cycles
    int cycle = 0;
    double frames = 0.0;  // since then
    double rate = 0.0;    // Hz
    // On a playing song: a beat, the phase it is at, and the frames since.
    bool synced = false;
    double beat = 0.0;
    double beatPhase = 0.0;
    double beatFrames = 0.0;
    double tempo = 120.0;
    double span = 1.0;  // a cycle, in beats

    // At a block's start.
    void run(double hz, double fs) {
        if (hz == rate) return;
        const double total = freePhase(0, fs);
        const double whole = floor(total);
        phase = total - whole;
        cycle += toInt(whole);
        frames = 0.0;
        rate = hz;
    }

    // At a block's start, `beats` into a song playing at `bpm`.
    void follow(double beats, double bpm, double beatsPerCycle, double fs) {
        const double predicted = beat + beatFrames * tempo / 60.0 / fs;
        // Ignore host rounding below a billionth of a beat. A larger
        // difference is a seek or loop jump and takes the host's phase.
        const bool jump = !synced || abs(beats - predicted) > 1e-9;
        if (jump || beatsPerCycle != span || bpm != tempo) {
            // Carry the predicted beat through continuous changes too: a
            // division's automation event may split a differently sized block.
            const double anchor = jump ? beats : predicted;
            beatPhase = jump || beatsPerCycle != span ? anchor / beatsPerCycle : songPhase(0, fs);
            beat = anchor;
            tempo = bpm;
            span = beatsPerCycle;
            beatFrames = 0.0;
        }
        synced = true;
    }

    // Its phase i frames into the block, in cycles; a free one's after `cycle`.
    double freePhase(int i, double fs) const { return phase + rate * (frames + i) / fs; }
    double songPhase(int i, double fs) const {
        return beatPhase + (beatFrames + i) * tempo / 60.0 / fs / span;
    }

    // At a block's end, and for the frames that went by without one.
    void advance(double n) {
        frames += n;
        if (synced) beatFrames += n;
    }
};
