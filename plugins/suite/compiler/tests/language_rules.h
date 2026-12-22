// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
//
// Ordinary C++ the compiler once refused or computed differently: when a
// constant is read, how a function may end, a reference into a Buffer that is
// then resized, the comma, a hook the script calls itself, and names the
// runtime has types by.
#include <supple/script.h>

enum class Size { Small = 2, Large };
constexpr Size kSize = Size::Large;
constexpr int kBase = 4;
enum class Offset { None = 1, Base = kBase, After };

struct Level {
    static constexpr float kTenth = 0.1;
};
constexpr double kFromStruct = Level::kTenth;

struct StepClock {
    double beat = 0.25;
    double step() { return beat += 1.0; }
};
enum class Group { Kick = 5, Snare };
double Pulse(double x) { return x * 2.0; }

struct LanguageRules : Effect {
    static constexpr Info info = {.name = "Rules", .id = "com.example.rules"};
    double early = kLate;  // initializers are read after the whole struct
    static constexpr float kLate = 0.1;
    static constexpr int kCount = 3;
    static constexpr Size kShape = Size::Small;
    Array<double, kCount> counted;
    Array<double, (kCount > 2 ? 5 : 1)> chosen;
    Buffer<double> grown;
    double kept = 0.0;
    double tuned = 0.0;
    StepClock clock;
    Group group = Group::Snare;

    void update() { tuned = 0.5; }
    void prepare() {
        update();
        kept = tuned;
        grown.resize(1);
        grown[0] = 1.0;
        auto& old = grown[0];
        grown.resize(100000);
        old = 2.0;
        kept += old;
    }
    double pick(int k) const {
        switch (k) {
            case 0:
                return 1.0;
            case 1: {
                if (k < 0) return 2.0;
                break;
            }
            default:
                return 3.0;
        }
        return 4.0;
    }
    int above(int n) const {
        for (;;) {
            if (n > 3) return n;
            ++n;
        }
    }
    double commas() const {
        int i = 0, j = 0, sum = 0;
        i = 1, j = 2;
        while (++i, i < 5) sum += i;
        for (i = 0, j += 1; i < 2; ++i, j *= 2) sum += j;
        return (sum += 100, sum + 0.5);
    }
    void process(Block& io) {
        io[0][0] = this->kCount;
        io[0][1] = this->sampleRate();
        io[0][2] = early;
        io[0][3] = kFromStruct;
        io[0][4] = static_cast<int>(kSize);
        io[0][5] = static_cast<int>(Offset::After);
        io[0][6] = kShape == Size::Small ? 1.0 : 0.0;
        io[0][7] = counted.size();
        io[0][8] = chosen.size();
        io[0][9] = pick(1);
        io[0][10] = above(0);
        io[0][11] = kept;
        io[0][12] = grown[0];
        io[0][13] = clock.step();
        io[0][14] = static_cast<int>(group);
        io[0][15] = Pulse(1.5);
        io[0][16] = commas();
    }
};
