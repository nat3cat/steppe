// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
//
// Sound takes progressively more routes through four layers of broken rock.
// The three galleries beyond them exchange energy without favouring a side.
// See docs/specs/cavern.md for the path lengths, loss and launch level.

constexpr double kMetresPerMs = 0.343;
constexpr double kMaxSpan = 56.0;
constexpr double kMaxRise = 320.0;
constexpr double kMaxGap = 180.0;
constexpr double kLogThousand = 6.907755278982137;
constexpr double kInvRoot3 = 0.5773502691896258;
constexpr double kInvRoot8 = 0.3535533905932738;
constexpr double kBendMs = 4.1;
constexpr double kFastShare = 0.73;
constexpr double kSlowShare = 0.27;
constexpr int kWindStep = 32;

double firstArrival(double span) { return 0.43 + 0.077 * span / kMetresPerMs; }

// A fractional tap is also a filter. Inside a reverb it filters the same
// note over and over. Match value, slope and curvature at both ends using
// centred five-point differences to keep that loss out of the midrange
// and let the read head cross an integer without a kink.
double bendTap(const Ring& line, double delay) {
    const double point = clamp(delay, 3.0, line.size - 4.0);
    const int i = toInt(point);
    const double t = point - i;
    const double m = line.tap(i - 2), n = line.tap(i - 1);
    const double a = line.tap(i), b = line.tap(i + 1);
    const double c = line.tap(i + 2), d = line.tap(i + 3);
    // The even and odd parts of the quintic about the midpoint share
    // their second and third differences.
    const double delta = b - a, q = t * (1.0 - t);
    const double p = (a + b) - (n + c), v = 3.0 * delta - (c - n);
    const double even = 6.0 * p + (1.0 + 0.5 * q) * (m + d - (n + c) + 2.0 * p);
    const double odd = 2.0 * v + (1.0 + 2.5 * q) * (d - m + 5.0 * (v - delta));
    return (a + t * delta) + q * (1.0 / 24.0) * (even + (2.0 * t - 1.0) * odd);
}

// A cut moves between two stationary sets of paths. Sliding all the taps of a
// live room to their new positions would turn a size edit into a pitch bend.
struct Flight {
    int from = 1, to = 1;
    void length(double samples) {
        from = to;
        to = max(1, roundToInt(samples));
    }
    double read(const Ring& line, double cut) const {
        const double y = line.tap(to);
        if (cut == 1.0 || from == to) return y;
        return lerp(line.tap(from), y, cut);
    }
    double moving(const Ring& line, double cut, double offset, double held) const {
        if (held == 1.0 || offset == 0.0) return read(line, cut);
        double y = bendTap(line, to + offset);
        if (cut != 1.0 && from != to) y = lerp(bendTap(line, from + offset), y, cut);
        if (held == 0.0) return y;
        return lerp(y, read(line, cut), held);
    }
};

struct Field {
    Array<double, 8> v;

    // Two equal splits and one at a variable angle. The sign and order of
    // the exits break up paths which would otherwise retrace their steps.
    // c and s include the half needed for the first two splits.
    void scatter(double c, double s) {
        const double a = v[0] + v[4], b = v[1] + v[5];
        const double d = v[2] + v[6], e = v[3] + v[7];
        const double f = v[0] - v[4], h = v[1] - v[5];
        const double j = v[2] - v[6], k = v[3] - v[7];
        const double p = a + d, q = b + e, r = a - d, t = b - e;
        const double u = f + j, w = h + k, x = f - j, y = h - k;
        v[0] = c * u - s * w;
        v[1] = -s * p - c * q;
        v[2] = s * x + c * y;
        v[3] = c * r - s * t;
        v[4] = s * r + c * t;
        v[5] = -c * x + s * y;
        v[6] = c * p - s * q;
        v[7] = -s * u - c * w;
    }

    double left() const { return 0.5 * (v[0] - v[3] + v[5] + v[6]); }
    double right() const { return 0.5 * (v[1] + v[2] + v[4] - v[7]); }
};

// The bilinear one-pole's high-pass complement is in quadrature with its
// low-pass. Bounding both end gains therefore bounds every frequency.
double split(double x, double a, double& memory) {
    const double d = (x - memory) * a;
    const double low = memory + d;
    memory = low + d;
    return low;
}

double warp(double hz, double rate) { return tan(pi * min(hz / rate, 0.45)); }
double pole(double hz, double rate) {
    const double w = warp(hz, rate);
    return w / (1.0 + w);
}

// Long wavelengths wrap around the head. Give both ears a more nearly
// equal share at the bottom, keeping the total power of the ray the same.
struct EarPair {
    Flight close, shadow;
    double a = 0.0, nearGain = 0.0, farGain = 0.0, nearBass = 0.0, farBass = 0.0;
    double nearMemory = 0.0, farMemory = 0.0;

    void prepare(double rate, double side, double distance) {
        a = pole(980.0 + 650.0 * (1.0 - side), rate);
        const double high = 1.0 - 0.62 * side, low = 1.0 - 0.12 * side;
        nearGain = 0.55 / (1.0 + 2.0 * distance);
        farGain = nearGain * high;
        const double bass = nearGain * sqrt((1.0 + high * high) / (1.0 + low * low));
        nearBass = bass - nearGain;
        farBass = bass * low - farGain;
    }
    double nearer(double x) { return nearGain * x + nearBass * split(x, a, nearMemory); }
    double farther(double x) { return farGain * x + farBass * split(x, a, farMemory); }
};

struct Approach {
    Array<Ring, 2> source;
    Array<EarPair, 8> ray;
    Array<Ring, 32> walls;
    Array<Flight, 32> paths;
    Field field;
    double left = 0.0, right = 0.0;

    // Left and right emitters share a chamber, but very few paths. A ray
    // reaches the nearer ear first, the shadowed ear up to 0.58 ms later.
    Array<int, 8> emitter = {0, 1, 1, 0, 1, 0, 0, 1};
    Array<double, 8> lateral = {-0.72, 0.81, -0.45, 0.33, 0.93, -0.96, -0.17, 0.15};
    Array<double, 8> distance = {0.0, 0.036, 0.079, 0.124, 0.166, 0.235, 0.306, 0.402};

    // These are *additional* distances. The last two layers spread the
    // launch into the galleries, so Rise widens the onset without moving
    // the first reflection or changing the spacing of the late modes.
    Array<double, 32> spacing = {0.180, 0.045, 0.295, 0.106, 0.218, 0.078, 0.136, 0.027,
                                 0.051, 0.198, 0.032, 0.135, 0.089, 0.241, 0.063, 0.160,
                                 0.084, 0.021, 0.163, 0.041, 0.067, 0.026, 0.109, 0.052,
                                 0.013, 0.103, 0.064, 0.031, 0.121, 0.084, 0.046, 0.023};
    Array<double, 16> depth = {0.083, 0.551, 0.222, 0.346, 0.072, 0.169, 0.437, 0.029,
                               0.274, 0.018, 0.499, 0.140, 0.637, 0.047, 0.361, 0.104};

    double timeMs(int i, double span, double rise) const {
        const double drift = i < 16 ? 0.0 : depth[i - 16] * rise;
        return 0.31 + spacing[i] * (6.5 + span / kMetresPerMs) + drift;
    }

    void prepare(double spm) {
        const double longest = firstArrival(kMaxSpan) + distance[7] * kMaxSpan / kMetresPerMs;
        for (auto& line : source) line.prepare(ceilToInt((kMaxGap + longest + 1.0) * spm) + 2);
        for (int i = 0; i < 8; ++i) ray[i].prepare(1000.0 * spm, abs(lateral[i]), distance[i]);
        for (int i = 0; i < 32; ++i)
            walls[i].prepare(ceilToInt(timeMs(i, kMaxSpan, kMaxRise) * spm) + 2);
    }

    void shape(double spm, double gap, double span, double rise) {
        for (int i = 0; i < 8; ++i) {
            const double t = gap + firstArrival(span) + distance[i] * span / kMetresPerMs;
            ray[i].close.length(t * spm);
            ray[i].shadow.length((t + 0.58 * abs(lateral[i])) * spm);
        }
        for (int i = 0; i < 32; ++i) paths[i].length(timeMs(i, span, rise) * spm);
    }

    void layer(int start, double c, double s, double cut) {
        field.scatter(c, s);
        for (int i = 0; i < 8; ++i) {
            auto& line = walls[start + i];
            const double x = field.v[i];
            field.v[i] = paths[start + i].read(line, cut);
            line.push(x);
        }
    }

    void process(double l, double r, double amount, double cut) {
        left = 0.0;
        right = 0.0;
        for (int i = 0; i < 8; ++i) {
            const auto& line = source[emitter[i]];
            auto& path = ray[i];
            const double x = path.close.read(line, cut);
            const double close = path.nearer(x);
            const double shadow = path.farther(path.shadow.read(line, cut));
            left += lateral[i] < 0.0 ? close : shadow;
            right += lateral[i] < 0.0 ? shadow : close;
            field.v[i] = x;
        }
        source[0].push(l);
        source[1].push(r);

        const double first = 0.78 - 0.69 * amount;
        const double second = 0.59 - 0.28 * amount;
        const double third = sqrt(1.0 - first * first - second * second);
        const double s = 0.09 + (kInvRoot8 - 0.09) * amount;
        const double c = sqrt(0.25 - s * s);
        layer(0, c, s, cut);
        left = first * left + second * field.left();
        right = first * right + second * field.right();
        layer(8, c, s, cut);
        left += third * field.left();
        right += third * field.right();
        layer(16, c, s, cut);
        layer(24, c, s, cut);
    }
};

struct Slope {
    double value = 0.0, target = 0.0, step = 0.0;
    void aim(double x, int frames) {
        target = x;
        if (frames == 0) value = x;
        step = (target - value) / max(1, frames);
    }
    void advance(bool last) { value = last ? target : value + step; }
};

struct Loss {
    Slope bass, middle, top;
    double body = 0.0, air = 0.0;

    void aim(double logGain, double lowTime, double highTime, int frames) {
        bass.aim(exp(logGain / lowTime), frames);
        middle.aim(exp(logGain), frames);
        top.aim(exp(logGain * (1.0 / highTime - 1.0)), frames);
    }
    void advance(bool last) {
        bass.advance(last);
        middle.advance(last);
        top.advance(last);
    }
    double process(double x, double lowPole, double highPole) {
        const double base = split(x, lowPole, body);
        const double y = middle.value * x + (bass.value - middle.value) * base;
        const double low = split(y, highPole, air);
        return low + top.value * (y - low);
    }
};

// Two independent currents bend just one flight of each trio. The
// junction itself also moves, even with the paths locked to whole samples.
struct Current {
    double phase = 0.0, other = 0.0, speed = 1.0, slow = 1.0;
    Slope bend, spin;

    void start(int i) {
        phase = 0.31 + i * 2.39996;
        other = 0.52 + i * 1.41563;
        speed = 0.614 + 0.1259 * ((i * 3) & 7);
        slow = 0.273 + 0.0607 * ((i * 5) & 7);
    }

    void steer(double seconds, double spm, double depth, double hz, bool first) {
        const double step = twoPi * seconds * hz;
        phase += step * speed;
        other += step * slow;
        if (phase >= twoPi) phase -= twoPi;
        if (other >= twoPi) other -= twoPi;
        const double a = sin(phase), b = sin(other);
        const int frames = first ? 0 : kWindStep;
        bend.aim(spm * kBendMs * depth * depth * (kFastShare * a + kSlowShare * b), frames);
        spin.aim(kInvRoot3 + 0.39 * depth * (0.34 * a - 0.66 * b), frames);
    }

    void pass(double turn) {
        phase = fmod(phase + turn * speed, twoPi);
        other = fmod(other + turn * slow, twoPi);
    }
    void drift(double frames) {
        bend.value += frames * bend.step;
        spin.value += frames * spin.step;
    }

    void mix(double& x, double& y, double& z) {
        bend.value += bend.step;
        spin.value += spin.step;
        // A rotation around the common-pressure axis (1,1,1). Interpolate
        // tan(angle/2), then form the rotation, to keep every sample lossless.
        const double t = spin.value;
        const double a = 2.0 * t / (1.0 + t * t);
        const double b = a * t;
        const double s = a * kInvRoot3;
        const double mean = (x + y + z) * (1.0 / 3.0);
        const double u = x, v = y, w = z;
        x = u + b * (mean - u) + s * (w - v);
        y = v + b * (mean - v) + s * (u - w);
        z = w + b * (mean - w) + s * (v - u);
    }
};

struct Gallery {
    Array<Ring, 8> line;
    Array<Flight, 8> path, pickup;
    Array<Loss, 8> loss;
    Field wave, pressure;
};

double nominalFlight(double span) { return 9.1 + 5.35 * sqrt(span); }

struct Reservoir {
    Array<Gallery, 3> vault;
    Array<Current, 8> wind;
    Array<double, 24> factor = {0.5068, 1.0841, 0.7239, 1.4633, 0.8125, 1.2055, 0.6049, 1.3462,
                                1.5397, 0.6827, 1.0224, 0.4457, 1.1638, 0.9335, 1.2851, 0.7756,
                                0.9084, 1.6013, 1.1211, 0.5758, 1.4184, 0.8579, 0.9893, 1.2393};
    // Listen part way along each flight. At the junction every route
    // from a ray would arrive together again, reinforcing its round trip.
    Array<double, 24> position = {0.8578, 0.5720, 0.1940, 0.4860, 0.9282, 0.3130, 0.5050, 0.1680,
                                  0.3277, 0.5173, 0.8220, 0.8754, 0.7516, 0.2577, 0.8388, 0.3533,
                                  0.3643, 0.8658, 0.0806, 0.8950, 0.1920, 0.5977, 0.6540, 0.6066};
    Slope low, high, launch;
    int remaining = 0;
    double left = 0.0, right = 0.0;

    void prepare(double spm) {
        for (int g = 0; g < 3; ++g)
            for (int i = 0; i < 8; ++i) {
                const double ms = factor[g * 8 + i] * nominalFlight(kMaxSpan) + kBendMs;
                vault[g].line[i].prepare(ceilToInt(spm * ms) + 5);
            }
        for (int i = 0; i < 8; ++i) wind[i].start(i);
    }

    void shape(double spm, double span) {
        const double length = nominalFlight(span) * spm;
        for (int g = 0; g < 3; ++g)
            for (int i = 0; i < 8; ++i) {
                const double flight = length * factor[g * 8 + i];
                vault[g].path[i].length(flight);
                vault[g].pickup[i].length(flight * position[g * 8 + i]);
            }
    }

    void absorb(double rate, double decayMs, double bassTime, double trebleTime, double bassHz,
                double trebleHz, int frames) {
        remaining = frames;
        low.aim(pole(bassHz, rate), frames);
        high.aim(pole(trebleHz, rate), frames);
        const double exponent = -kLogThousand * 1000.0 / (decayMs * rate);
        double reflected = 0.0;
        for (auto& room : vault)
            for (int i = 0; i < 8; ++i) {
                auto& loss = room.loss[i];
                loss.aim(room.path[i].to * exponent, bassTime, trebleTime, frames);
                reflected += loss.middle.target * loss.middle.target;
            }
        // Put back the power lost on a pass. A longer sustain should not
        // force the mixer to keep pulling the return fader down.
        launch.aim(sqrt(1.0 - reflected / 24.0), frames);
    }

    void steer(double rate, double depth, double hz, bool first) {
        for (auto& jet : wind)
            jet.steer(first ? 0.0 : kWindStep / rate, rate * 0.001, depth, hz, first);
    }

    // So many steps of the wind at once, and `run` frames of the last.
    void blow(double steps, int run, double rate, double depth, double hz) {
        const double seconds = kWindStep / rate;
        for (auto& jet : wind) {
            jet.pass((steps - 1.0) * twoPi * seconds * hz);
            jet.steer(0.0, rate * 0.001, depth, hz, true);
            jet.steer(seconds, rate * 0.001, depth, hz, false);
            jet.drift(run);
        }
    }

    void advance() {
        const bool last = --remaining == 0;
        low.advance(last);
        high.advance(last);
        launch.advance(last);
        for (auto& room : vault)
            for (auto& polePair : room.loss) polePair.advance(last);
    }

    void process(const Field& source, double cut, double held) {
        if (remaining > 0) advance();
        auto& a = vault[0];
        auto& b = vault[1];
        auto& c = vault[2];
        for (int i = 0; i < 8; ++i) {
            a.wave.v[i] = a.path[i].read(a.line[i], cut);
            b.wave.v[i] = b.path[i].read(b.line[i], cut);
            const double returning = c.path[i].moving(c.line[i], cut, wind[i].bend.value, held);
            c.wave.v[i] = returning;
        }
        for (auto& room : vault)
            for (int i = 0; i < 8; ++i) room.pressure.v[i] = room.pickup[i].read(room.line[i], cut);
        left = (a.pressure.left() - b.pressure.right() + c.pressure.right()) * kInvRoot3;
        right = (a.pressure.right() + b.pressure.left() - c.pressure.left()) * kInvRoot3;

        for (auto& room : vault) {
            for (int i = 0; i < 8; ++i) {
                const double x = room.wave.v[i];
                const double y = room.loss[i].process(x, low.value, high.value);
                room.wave.v[i] = lerp(y, x, held);
            }
            room.wave.scatter(kInvRoot8, kInvRoot8);
        }

        const double send = launch.value * (1.0 - held);
        for (int i = 0; i < 8; ++i) {
            wind[i].mix(a.wave.v[i], b.wave.v[i], c.wave.v[i]);
            a.line[i].push(a.wave.v[i] + send * source.v[i]);
            b.line[i].push(b.wave.v[i] + ((i & 1) == 0 ? send : -send) * source.v[(i + 3) & 7]);
            c.line[i].push(c.wave.v[i] + ((i & 2) == 0 ? -send : send) * source.v[(5 * i + 1) & 7]);
        }
    }
};
