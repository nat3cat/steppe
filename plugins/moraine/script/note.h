// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio

constexpr int kVoices = 16;
struct Note {
    SampleRegion region;
    Stretch stretch;
    Cloud cloud;
    Filter left, right;
    Adsr env;
    Ramp ratio, levelL, levelR;
    double head = 0.0, travel = 0.0, weight = 0.0;
    double playL = 0.0, playR = 0.0, tailL = 0.0, tailR = 0.0;
    int kind = 0, repeatMode = 0, piece = -1, frame = 0, revision = 0, full = 0;
    bool shot = false, frozen = false, first = true;

    void stop() {
        env.kill();
        tailL += playL;
        tailR += playR;
        playL = 0.0;
        playR = 0.0;
    }
    void start(int seed, int hop) {
        stop();
        head = 0.0;
        frame = 0;
        first = true;
        stretch.start(hop);
        cloud.start(seed);
        if (region.count > 0) env.gate(true);
    }
    bool next(const AudioFile& f, double sr) {
        if (!env.active() || revision != f.revision()) return false;
        const double step = ratio.next();
        SamplePair out;
        if (kind == 0) {
            out.read(f, region, head, step);
            travel = step;
        } else if (kind == 1) {
            stretch.play(out, f, region, head, step, travel, sr);
        } else {
            cloud.play(out, f, region, head, step, travel);
        }
        const double amp = env.next();
        playL = amp * left.process(out.l) * levelL.next();
        playR = amp * right.process(out.r) * levelR.next();
        head = region.fold(head + travel);
        frame = (frame + 1) % kStep;
        return (region.mode != 0 || head < region.count) && env.active();
    }
    double location() const { return region.position(head); }
};
