#include <supple/script.h>

// Bend: generated from music code by music.module. Install the export
// again rather than editing this file: the same id replaces it. The component
// it runs, as checked:
//
//   struct Bend : Processor {
//       double process(double x) {
//           return tanh(1.6 * (x + delay(x, 0.004, 0.01, 0.3))) * 0.9;
//       }
//   };

struct MusicModule : Module {
    static constexpr ModuleInfo info = {
        .name = "Bend",
        .id = "com.suppleaudio.music-module.bend",
        .vendor = "Music code",
        .version = "1.0.0",
        .description =
            "The music code component Bend as a poly module: each channel keeps its own state.",
        .tags = {"music-code", "poly"}};

    Input in0 = audioIn("x").withKey("x").help("The component's x, per channel.");
    Output out =
        audioOut("Out").withKey("out").help("What Bend returns, one channel per input channel.");

    // Delay memory: one buffer per channel, one ring per delay call in it,
    // sized at the sample rate. A ring reads 0 past what was pushed into it.
    struct DelayLane {
        int base = 0;
        int length = 2;
        int write = 0;
        int fresh = 0;
        double longest = 1.0;
    };
    struct DelayPool {
        Array<double, 1> seconds = {0.01};
        Array<Buffer<double>, 16> memory;
        Array<DelayLane, 16> lanes;

        void prepare(double rate) {
            for (int v = 0; v < 16; ++v) {
                int at = 0;
                for (int k = 0; k < 1; ++k) {
                    DelayLane& l = lanes[v * 1 + k];
                    l.base = at;
                    l.length = ceilToInt(clamp(seconds[k] * rate, 1.0, 16777216.0)) + 1;
                    l.write = 0;
                    l.fresh = 0;
                    l.longest = l.length - 1;
                    at += l.length;
                }
                memory[v].resize(at);
            }
        }
        // Delay call k's signal `samples` ago on channel v: 1 is the sample
        // pushed last.
        double read(int v, int k, double samples) const {
            const DelayLane& l = lanes[v * 1 + k];
            const double d = samples == samples ? clamp(samples, 1.0, l.longest) : 1.0;
            const double whole = floor(d);
            const int w = toInt(whole);
            int a = l.write - w;
            if (a < 0) a += l.length;
            const int b = a == 0 ? l.length - 1 : a - 1;
            const double x0 = w <= l.fresh ? memory[v][l.base + a] : 0.0;
            const double x1 = w < l.fresh ? memory[v][l.base + b] : 0.0;
            return lerp(x0, x1, d - whole);
        }
        void push(int v, int k, double x) {
            DelayLane& l = lanes[v * 1 + k];
            memory[v][l.base + l.write] = isFinite(x) ? x : 0.0;
            l.write = l.write + 1 < l.length ? l.write + 1 : 0;
            if (l.fresh < l.length) l.fresh += 1;
        }
    };
    DelayPool delays;

    void prepare() { delays.prepare(sampleRate()); }

    void process(int frames) {
        const double rate = sampleRate();
        for (int c = 0; c < channels(); ++c) {
            for (int i = 0; i < frames; ++i) {
                const double m_in0 = (in0[c][i]);
                const double m_rate = (rate);
                const double m_d0 = max(min(0.004 * m_rate, 0.01 * m_rate), 0.0);
                const double m_3 = delays.read(c, 0, isFinite(m_d0) ? m_d0 : 0.0);
                const double m_w0 = m_in0 + clamp(0.3, -0.999, 0.999) * m_3;
                delays.push(c, 0, isFinite(m_w0) ? m_w0 : 0.0);
                const double m_4 = m_in0 + m_3;
                const double m_5 = 1.6 * m_4;
                const double m_6 = tanh(m_5);
                const double m_8 = m_6 * 0.9;
                const bool m_ok = isFinite(m_8);
                const double m_out = m_ok ? m_8 : 0.0;
                out[c][i] = m_out;
            }
        }
    }
};
