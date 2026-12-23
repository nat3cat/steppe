// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio

// Four partially overlapping grains. A second generation can start
// before a change of size has faded out the previous one.
constexpr int kHeads = 8;
struct Grain {
    double age = 1.0, delta = 0.0, position = 0.0, ratio = 1.0;
    double left = 1.0, right = 1.0, window = 0.0;
    void spawn(double head, double span, double initial, double pitch, double rate, double pan) {
        age = initial;
        delta = 1.0 / span;
        ratio = pitch;
        position = head + (initial - .5) * span * rate * pitch;
        left = sqrt(1.0 - pan);
        right = sqrt(1.0 + pan);
    }
    double location(const SampleRegion& region) const {
        const double u = region.position(abs(position));
        const double last = region.count - 1.0;
        if (last <= 0.0) return 0.0;
        return u <= last ? u : last - abs(fmod(u, 2.0 * last) - last);
    }
    void render(SamplePair& out, const AudioFile& f, const SampleRegion& region, double rate) {
        window = 0.0;
        if (age >= 1.0) return;
        // Smooth to zero at both ends. Read through a turn in the
        // trajectory without ever sampling across the trim.
        const double shape = 4.0 * age * (1.0 - age);
        window = shape * shape;
        const double step = clamp(rate * ratio, .001, 64.0);
        const double u = location(region);
        const double l = region.channel(f, 0, u, step);
        const double r = f.channels() == 1 ? l : region.channel(f, 1, u, step);
        out.l += l * left * window;
        out.r += r * right * window;
        position += step;
        age += delta;
    }
};

struct Cloud {
    Array<Grain, kHeads> heads;
    int seed = 0, lane = 0, pause = 0;
    bool first = true;
    double span = 0.0, disperse = 0.0, detune = 0.0, spread = 0.0;
    int chord = 0;

    void start(int n) {
        seed = n;
        for (Grain& grain : heads) {
            grain.age = 1.0;
            grain.window = 0.0;
        }
        lane = 0;
        pause = 0;
        first = true;
    }
    double interval() const {
        const int i = lane % 4;
        if (chord == 0 || i == 0) return 0.0;
        if (chord == 1) return i == 2 ? 12.0 : 0.0;
        if (chord == 2) return i == 2 ? 7.0 : i == 3 ? -12.0 : 0.0;
        if (chord == 3) return i == 1 ? 3.0 : i == 2 ? 7.0 : 14.0;
        if (chord == 4) return i == 1 ? 4.0 : i == 2 ? 11.0 : 19.0;
        return i == 1 ? 7.0 : i == 2 ? 14.0 : 21.0;
    }
    void spawn(const SampleRegion& region, double clock, double rate, double speed) {
        seed = (seed + 353) % 65521;
        const double pitch = exp2((interval() + detune * .01 * hashUnit(seed + 31)) / 12.0);
        const double initial = first ? .5 : 0.0;
        const double frames = max(8.0, span * (1.0 + .125 * spread * hashUnit(seed + 474)));
        const double where = clock + (.5 - initial) * speed * frames + disperse * hashUnit(seed);
        double head = max(0.0, where);
        if (region.mode == 0) head = min(region.count - 1.0, head);
        heads[lane].spawn(head, frames, initial, pitch, rate, spread * hashUnit(seed + 1057));
        lane = (lane + 1) % kHeads;
        pause = max(1, roundToInt(frames * .25));
        first = false;
    }
    void play(SamplePair& out, const AudioFile& f, const SampleRegion& region, double clock,
              double rate, double speed) {
        if (pause <= 0 && heads[lane].age >= 1.0) spawn(region, clock, rate, speed);
        if (pause > 0) --pause;
        double power = 0.0, sum = 0.0;
        out.l = 0.0;
        out.r = 0.0;
        for (Grain& grain : heads) {
            grain.render(out, f, region, rate);
            power += grain.window * grain.window;
            sum += grain.window;
        }
        const double factor = 1.0 / max(.85, lerp(sum, sqrt(power), .69));
        out.l *= factor;
        out.r *= factor;
    }
};
