// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio

// A horn faces the back of the chamber. More of its pressure reaches
// us by reflection. Keep the direction of each bell through a patch
// change and the end of a stolen note.
struct Seats {
    Buffer<double> l, r, wall;
    int head = 0, mask = 0;

    void prepare(int frames) {
        int n = 64;
        while (n < frames) n *= 2;
        l.resize(n);
        r.resize(n);
        wall.resize(n);
        mask = n - 1;
    }

    void add(int ahead, double x, double y, double angle) {
        const int pos = (head + ahead) & mask;
        l[pos] += x;
        r[pos] += y;
        wall[pos] += 0.5 * angle * (x + y);
    }

    void advance() {
        l[head] = 0.0;
        r[head] = 0.0;
        wall[head] = 0.0;
        head = (head + 1) & mask;
    }
};

// A stolen note can be in the middle of a steep pressure front. Play
// back its recent path into a short fade while its slot is already free.
struct History {
    Buffer<double> l, r;
    int mask = 0, head = 0, used = 0;

    void prepare(int n) {
        l.resize(n);
        r.resize(n);
        mask = n - 1;
    }

    void remember(double x, double y) {
        l[head] = x;
        r[head] = y;
        head = (head + 1) & mask;
        used = min(used + 1, mask);
    }

    void spill(Seats& seats, double angle) {
        for (int i = 0; i < used; ++i) {
            const int src = (head - 1 - i) & mask;
            const double a = ease(1.0 - i / (used + 0.0));
            seats.add(i, a * l[src], a * r[src], angle);
        }
        used = 0;
    }
};

struct Note {
    Array<Player, 3> desk;
    History history;
    Phrase p;
    int tick = 0, key = 0;
    double envelope = 0.0, angle = 0.0;

    bool shape(int frames, double rate) {
        envelope = 0.0;
        bool playing = false;
        for (int j = 0; j < p.players; ++j) {
            Player& a = desk[j];
            a.shape(p, frames, rate);
            playing = playing || !a.done;
            envelope = max(envelope, a.strength);
        }
        tick = frames;
        return playing;
    }
};

struct Stage {
    RoomDelays room;
    Buffer<double> back;
    Array<int, 4> path;
    Array<double, 8> filter, decay;
    double damping = 0.0;
    double left = 0.0, right = 0.0;

    void prepare(double rate) {
        room.prepare(0.09 * rate, 0.07 * rate);
        back.resize(room.earlyMask + 1);
        path[0] = roundToInt(rate * 0.0043);
        path[1] = roundToInt(rate * 0.00694);
        path[2] = roundToInt(rate * 0.01386);
        path[3] = roundToInt(rate * 0.01837);
        const Array<double, 12> taps = {8.7,  13.2,  15.95, 20.3, 24.1, 29.85,
                                        33.4, 37.05, 46.3,  52.8, 61.7, 72.45};
        const Array<double, 8> paths = {28.1, 30.7, 34.3, 37.9, 42.7, 47.3, 53.9, 59.1};
        for (int i = 0; i < 12; ++i) {
            const double t = taps[i];
            room.tapL[i] = roundToInt(rate * 0.001 * t);
            room.tapR[i] = roundToInt(rate * 0.001 * (t + 3.5 * cos(i * 1.7)));
            room.gainL[i] = 0.56 * exp(-t * 0.025) * (i % 3 == 1 ? -1.0 : 1.0);
            room.gainR[i] = 0.54 * exp(-t * 0.024) * (i % 4 == 2 ? -1.0 : 1.0);
        }
        for (int i = 0; i < 8; ++i) {
            room.length[i] = roundToInt(rate * 0.001 * paths[i]);
            decay[i] = exp(-6.91 * 0.001 * paths[i] / 1.335);
        }
        damping = 1.0 - exp(-twoPi * 4700.0 / rate);
    }

    double echo(int j) { return back[(room.earlyAt - path[j]) & room.earlyMask]; }

    void play(Seats& seats, double mix) {
        const int i = seats.head;
        const double l = seats.l[i], r = seats.r[i];
        room.reflect(l, r);
        // Only the difference between the two paths to each ear is
        // missing from the centred room. It vanishes towards DC and
        // leaves the balance of the bell intact when folded to mono.
        back[room.earlyAt] = seats.wall[i];
        const double side = 1.13 * (1.0 - mix) * (echo(0) - echo(1) + 0.61 * (echo(2) - echo(3)));
        seats.advance();
        Array<double, 8> output;
        for (int j = 0; j < 8; ++j) {
            filter[j] += damping * (room.line(j) - filter[j]);
            output[j] = decay[j] * filter[j];
        }
        room.feed(output, 0.124 * (l + r + room.el + room.er), 0.16 * (l - r + room.el - room.er));
        // Close to the bell the first reflections dominate. Only
        // deeper in the room do the diffuse arrivals catch up.
        const double late = .305 + .695 * ease(mix);
        left = (1.0 - 0.58 * mix) * l + mix * (room.el + late * room.tl + side);
        right = (1.0 - 0.58 * mix) * r + mix * (room.er + late * room.tr - side);
    }
};

double protect(double x) {
    const double a = abs(x);
    if (a < 0.84) return x;
    return sign(x) * (1.0 - 0.16 / (1.0 + 6.25 * (a - 0.84)));
}
