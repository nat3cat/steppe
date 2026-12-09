// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
//
// drumlin-fit: fits Drumlin's kit to recordings of a drum kit.
//
// It renders with Drumlin's own engine (the script, compiled here as C++, as
// the stock plugin compiles it), so what it fits is exactly what the plugin
// plays. A spec file names the kit's fields to set, the free ones with their
// ranges, and the targets: an articulation's dynamic layer with the set of
// recordings of it (its round-robin hits, 48 kHz stereo). A render is scored
// against the whole set, part by part: the hit's and the body's level over
// time and frequency, the level's envelope, the waveform at the hit, the fine
// spectrum, the crest factor, the stereo image, and the narrow tones it rings
// with that none of the recordings does. See plugins/drumlin/fit/README.md.
//
//   drumlin-fit seed <spec> [--rounds N] [--moderounds N] [--parts 012] [--taus 0|1]
//                           [--modes 0|1] [--blooms 0|1] [--threads T]
//   drumlin-fit fit <spec> [--evals N] [--seed S] [--sigma X] [--threads T]
//   drumlin-fit score <spec> [--sympathetic X]
//                                      the kit as the spec leaves it, scored
//   drumlin-fit render <spec> <dir>    its renders, as WAVs
//   drumlin-fit listen <spec> <dir>    a recording, then the render, twice over, as WAVs
//   drumlin-fit floor <spec>           each recording scored against the next
//   drumlin-fit judge <spec> <dir>     other renders (r<recipe>_l<layer>.wav) scored as its own
//   drumlin-fit passive <spec> [--seconds S]
//                                      the plate's passivity, checked
//   drumlin-fit cuts <spec> [--seconds S]
//                                      a tick cut in two plays the same, checked
//   drumlin-fit emit <spec>            the kit as the script's code
//   drumlin-fit bench <spec> [--rate Hz] [--block frames] [--seconds S]
//                                      what the engine costs, a block at a time
//
// The recordings never leave the machine they are on: nothing here copies
// them anywhere but into memory, and the kit's numbers are all that is kept.

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <complex>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <functional>
#include <map>
#include <memory>
#include <random>
#include <set>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

#define DR_WAV_IMPLEMENTATION
#include <dr_wav.h>
#include <pocketfft_hdronly.h>

#include "supple/script_native.h"

namespace supple::script::drumlin_fit {
#include "../script/drumlin.cpp"
}

namespace {

namespace S = supple::script;
namespace D = S::detail;
namespace E = S::drumlin_fit;

constexpr double kRate = 48000.0;  // the recordings' rate: renders are made at it
constexpr double kPi = 3.14159265358979323846;
constexpr double kSilent = -119.0;  // an amount below this is none

// --- files -----------------------------------------------------------------------------------

struct Sound {
    std::vector<double> l, r;
    int size() const { return static_cast<int>(l.size()); }
};

Sound readWav(const std::string& path) {
    unsigned channels = 0, rate = 0;
    drwav_uint64 frames = 0;
    float* data =
        drwav_open_file_and_read_pcm_frames_f32(path.c_str(), &channels, &rate, &frames, nullptr);
    if (!data) {
        std::fprintf(stderr, "cannot read %s\n", path.c_str());
        std::exit(1);
    }
    if (rate != 48000)
        std::fprintf(stderr, "warning: %s is %u Hz, not 48000\n", path.c_str(), rate);
    Sound x;
    x.l.resize(frames);
    x.r.resize(frames);
    for (drwav_uint64 i = 0; i < frames; ++i) {
        x.l[i] = data[i * channels];
        x.r[i] = data[i * channels + (channels > 1 ? 1 : 0)];
    }
    drwav_free(data, nullptr);
    return x;
}

void writeWav(const std::string& path, const Sound& x) {
    drwav_data_format f{};
    f.container = drwav_container_riff;
    f.format = DR_WAVE_FORMAT_IEEE_FLOAT;
    f.channels = 2;
    f.sampleRate = 48000;
    f.bitsPerSample = 32;
    drwav w;
    if (!drwav_init_file_write(&w, path.c_str(), &f, nullptr)) {
        std::fprintf(stderr, "cannot write %s\n", path.c_str());
        return;
    }
    std::vector<float> y(static_cast<size_t>(x.size()) * 2);
    for (int i = 0; i < x.size(); ++i) {
        y[static_cast<size_t>(i) * 2] = static_cast<float>(x.l[i]);
        y[static_cast<size_t>(i) * 2 + 1] = static_cast<float>(x.r[i]);
    }
    drwav_write_pcm_frames(&w, static_cast<drwav_uint64>(x.size()), y.data());
    drwav_uninit(&w);
}

std::vector<double> monoOf(const Sound& x) {
    std::vector<double> m(x.l.size());
    for (size_t i = 0; i < m.size(); ++i) m[i] = 0.5 * (x.l[i] + x.r[i]);
    return m;
}

// --- the kit's fields by name ------------------------------------------------------------------

struct Field {
    double* number = nullptr;
    int* whole = nullptr;
    explicit operator bool() const { return number || whole; }
};

std::vector<std::string> split(const std::string& s, char by) {
    std::vector<std::string> out;
    std::string word;
    std::istringstream in(s);
    while (std::getline(in, word, by)) out.push_back(word);
    return out;
}

// "mode3" with prefix "mode" is 3; -1 when s is not the prefix and a number.
int indexed(const std::string& s, const char* prefix) {
    const size_t n = std::strlen(prefix);
    if (s.size() <= n || s.compare(0, n, prefix) != 0) return -1;
    for (size_t i = n; i < s.size(); ++i)
        if (s[i] < '0' || s[i] > '9') return -1;
    return std::atoi(s.c_str() + n);
}

Field fieldOf(E::Kit& k, const std::string& name) {
    const auto p = split(name, '.');
    if (p.empty()) return {};
    int a = 0, b = 0;
    if ((a = indexed(p[0], "m")) >= 0 && a < E::kObjects && p.size() >= 2) {
        E::Model& m = k.model[a];
        const std::string& f = p[1];
        if (p.size() == 2) {
            if (f == "modes") return {nullptr, &m.modes};
            if (f == "bands") return {nullptr, &m.bands};
            if (f == "hp") return {&m.hp, nullptr};
            if (f == "lidHz") return {&m.lidHz, nullptr};
            if (f == "lidMs") return {&m.lidMs, nullptr};
            if (f == "pan") return {&m.pan, nullptr};
            if (f == "offsetMs") return {&m.offsetMs, nullptr};
            if (f == "offsetSpread") return {&m.offsetSpread, nullptr};
            if (f == "shimmer") return {&m.shimmer, nullptr};
            if (f == "shimmerHz") return {&m.shimmerHz, nullptr};
            if (f == "chokeMs") return {&m.chokeMs, nullptr};
            if (f == "grab") return {&m.grab, nullptr};
            if (f == "plateMs") return {&m.plateMs, nullptr};
            if (f == "plateStiff") return {&m.plateStiff, nullptr};
            if (f == "plateLowMs") return {&m.plateLowMs, nullptr};
            if (f == "plateMidMs") return {&m.plateMidMs, nullptr};
            if (f == "plateHighMs") return {&m.plateHighMs, nullptr};
            if (f == "plateAirMs") return {&m.plateAirMs, nullptr};
            if (f == "plateUneven") return {&m.plateUneven, nullptr};
            if (f == "plateDriveMs") return {&m.plateDriveMs, nullptr};
            if (f == "plateIldLow") return {&m.plateIldLow, nullptr};
            if (f == "plateIldHigh") return {&m.plateIldHigh, nullptr};
            if (f == "plateCommon") return {&m.plateCommon, nullptr};
            if (f == "plateWander") return {&m.plateWander, nullptr};
            if (f == "plateWanderHz") return {&m.plateWanderHz, nullptr};
            if (f == "plateHeatMs") return {&m.plateHeatMs, nullptr};
            if (f == "plateHeatHz") return {&m.plateHeatHz, nullptr};
            if (f == "plateSimmerTilt") return {&m.plateSimmerTilt, nullptr};
            if (f == "tipHz") return {&m.tipHz, nullptr};
            if (f == "tipQ") return {&m.tipQ, nullptr};
            if (f == "tipMs") return {&m.tipMs, nullptr};
            if (f == "modeLiveDb") return {&m.modeLiveDb, nullptr};
            if (f == "modeVaryDb") return {&m.modeVaryDb, nullptr};
            if (f == "cloudShare") return {&m.cloudShare, nullptr};
            if (f == "cloudMinHz") return {&m.cloudMinHz, nullptr};
            if (f == "cloudMaxHz") return {&m.cloudMaxHz, nullptr};
            if (f == "cloudDensLow") return {&m.cloudDensLow, nullptr};
            if (f == "cloudDensHigh") return {&m.cloudDensHigh, nullptr};
            if (f == "cloudBwHz") return {&m.cloudBwHz, nullptr};
            if (f == "cloudGainDb") return {&m.cloudGainDb, nullptr};
            if (f == "cloudPanDb") return {&m.cloudPanDb, nullptr};
            if (f == "cloudCoh") return {&m.cloudCoh, nullptr};
            if ((b = indexed(f, "ildFast")) >= 0 && b < E::kParts) return {&m.ildFast[b], nullptr};
            if ((b = indexed(f, "ildSlow")) >= 0 && b < E::kParts) return {&m.ildSlow[b], nullptr};
            if ((b = indexed(f, "common")) >= 0 && b < E::kParts) return {&m.common[b], nullptr};
            if ((b = indexed(f, "choke")) >= 0 && b < E::kParts) return {&m.choke[b], nullptr};
            return {};
        }
        const std::string& g = p[2];
        if ((b = indexed(f, "mode")) >= 0 && b < E::kModes) {
            if (g == "hz") return {&m.hz[b], nullptr};
            if (g == "ms") return {&m.ms[b], nullptr};
            if (g == "phase") return {&m.phase[b], nullptr};
            if (g == "wire") return {&m.wire[b], nullptr};
            if (g == "side") return {&m.side[b], nullptr};
            if (g == "glide") return {&m.glide[b], nullptr};
            if (g == "early") return {&m.early[b], nullptr};
            if (g == "turn") return {&m.turn[b], nullptr};
            if (g == "beat") return {&m.beat[b], nullptr};
        }
        if ((b = indexed(f, "band")) >= 0 && b < E::kBands) {
            if (g == "hz") return {&m.bandHz[b], nullptr};
            if (g == "q") return {&m.bandQ[b], nullptr};
            if (g == "fastMs") return {&m.fastMs[b], nullptr};
            if (g == "slowMs") return {&m.slowMs[b], nullptr};
            if (g == "part") return {nullptr, &m.part[b]};
        }
        return {};
    }
    if ((a = indexed(p[0], "r")) >= 0 && a < E::kRecipes && p.size() >= 2) {
        E::Recipe& r = k.recipe[a];
        const std::string& f = p[1];
        if (p.size() == 2) {
            if (f == "object") return {nullptr, &r.object};
            if (f == "layers") return {nullptr, &r.layers};
            if (f == "wires") return {nullptr, &r.wires};
            if (f == "track") return {&r.track, nullptr};
            return {};
        }
        if ((b = indexed(f, "l")) < 0 || b >= E::kLayers) return {};
        E::Layer& l = r.layer[b];
        const std::string& g = p[2];
        int c = 0;
        if (g == "vel") return {&l.vel, nullptr};
        if (g == "level") return {&l.level, nullptr};
        if (g == "volume") return {&l.volume, nullptr};
        if (g == "contact") return {&l.contact, nullptr};
        if (g == "bend") return {&l.bend, nullptr};
        if (g == "bendMs") return {&l.bendMs, nullptr};
        if (g == "damp") return {&l.damp, nullptr};
        if (g == "dampMs") return {&l.dampMs, nullptr};
        if (g == "thump") return {&l.thump, nullptr};
        if (g == "thumpMs") return {&l.thumpMs, nullptr};
        if (g == "strike") return {&l.strike, nullptr};
        if (g == "place") return {&l.place, nullptr};
        if (g == "heat") return {&l.heat, nullptr};
        if (g == "simmer") return {&l.simmer, nullptr};
        if (g == "simmerMs") return {&l.simmerMs, nullptr};
        if (g == "tip") return {&l.tip, nullptr};
        if ((c = indexed(g, "bloomRing")) >= 0 && c < E::kParts) return {&l.bloomRing[c], nullptr};
        if ((c = indexed(g, "ring")) >= 0 && c < E::kBands) return {&l.ring[c], nullptr};
        if ((c = indexed(g, "bloomFast")) >= 0 && c < E::kParts) return {&l.bloomFast[c], nullptr};
        if ((c = indexed(g, "bloomSlow")) >= 0 && c < E::kParts) return {&l.bloomSlow[c], nullptr};
        if ((c = indexed(g, "mode")) >= 0 && c < E::kModes) return {&l.mode[c], nullptr};
        if ((c = indexed(g, "fast")) >= 0 && c < E::kBands) return {&l.fast[c], nullptr};
        if ((c = indexed(g, "slow")) >= 0 && c < E::kBands) return {&l.slow[c], nullptr};
        return {};
    }
    if (p[0] == "hat" && p.size() == 3) {
        b = std::atoi(p[2].c_str());
        if (b < 0 || b >= E::kBands) return {};
        if ((a = indexed(p[1], "fast")) >= 0 && a < E::kSteps)
            return {&k.hatFast[a * E::kBands + b], nullptr};
        if ((a = indexed(p[1], "slow")) >= 0 && a < E::kSteps)
            return {&k.hatSlow[a * E::kBands + b], nullptr};
        return {};
    }
    if (p[0] == "hat" && p.size() == 2 && (a = indexed(p[1], "modeMs")) >= 0 && a < E::kSteps)
        return {&k.hatModeMs[a], nullptr};
    if (p[0] == "hat" && p.size() == 2 && (a = indexed(p[1], "plateMs")) >= 0 && a < E::kSteps)
        return {&k.hatPlateMs[a], nullptr};
    if (p[0] == "room" && p.size() == 2) {
        if (p[1] == "low") return {&k.roomLow, nullptr};
        if (p[1] == "high") return {&k.roomHigh, nullptr};
        if (p[1] == "wet") return {&k.roomWet, nullptr};
        if (p[1] == "cut") return {&k.roomCut, nullptr};
        if (p[1] == "floor") return {&k.roomFloor, nullptr};
        return {};
    }
    if ((a = indexed(p[0], "tap")) >= 0 && a < E::kTaps && p.size() == 2) {
        if (p[1] == "ms") return {&k.tapMs[a], nullptr};
        if (p[1] == "db") return {&k.tapDb[a], nullptr};
        return {};
    }
    if (p[0] == "sym" && p.size() == 3) {
        a = std::atoi(p[1].c_str());
        b = std::atoi(p[2].c_str());
        if (a >= 0 && a < E::kDrums && b >= 0 && b < E::kDrums)
            return {&k.symDb[a * E::kDrums + b], nullptr};
        return {};
    }
    if (p[0] == "wiresym" && p.size() == 3) {
        a = std::atoi(p[1].c_str());
        b = std::atoi(p[2].c_str());
        if (a >= 0 && a < E::kDrums && b >= 0 && b < 2) return {&k.wireSymDb[a * 2 + b], nullptr};
        return {};
    }
    if (p[0] == "human" && p.size() == 2) {
        if ((a = indexed(p[1], "level")) >= 0 && a < E::kFamilies)
            return {&k.humanLevel[a], nullptr};
        if ((a = indexed(p[1], "hit")) >= 0 && a < E::kFamilies) return {&k.humanHit[a], nullptr};
        if ((a = indexed(p[1], "body")) >= 0 && a < E::kFamilies) return {&k.humanBody[a], nullptr};
        if ((a = indexed(p[1], "bands")) >= 0 && a < E::kFamilies)
            return {&k.humanBands[a], nullptr};
        if ((a = indexed(p[1], "decay")) >= 0 && a < E::kFamilies)
            return {&k.humanDecay[a], nullptr};
        if ((a = indexed(p[1], "pitch")) >= 0 && a < E::kFamilies)
            return {&k.humanPitch[a], nullptr};
        if ((a = indexed(p[1], "place")) >= 0 && a < E::kFamilies)
            return {&k.humanPlace[a], nullptr};
    }
    return {};
}

bool setField(E::Kit& k, const std::string& name, double v) {
    const Field f = fieldOf(k, name);
    if (f.number) *f.number = v;
    if (f.whole) *f.whole = static_cast<int>(std::lround(v));
    return static_cast<bool>(f);
}

double getField(const E::Kit& k, const std::string& name) {
    const Field f = fieldOf(const_cast<E::Kit&>(k), name);
    return f.number ? *f.number : (f.whole ? *f.whole : 0.0);
}

std::string numbered(const char* a, int i, const char* b = "") {
    return std::string(a) + std::to_string(i) + b;
}

// The names of a piece's fields, of an articulation's, and of the kit's own.
void modelNames(const E::Kit& k, int o, std::vector<std::string>& out) {
    const E::Model& m = k.model[o];
    const std::string pre = numbered("m", o, ".");
    for (const char* f : {"modes", "bands", "hp", "pan", "offsetMs", "offsetSpread", "shimmer",
                          "shimmerHz", "chokeMs", "grab", "lidHz", "lidMs"})
        out.push_back(pre + f);
    for (int g = 0; g < E::kParts; ++g)
        for (const char* f : {"ildFast", "ildSlow", "common", "choke"})
            out.push_back(pre + numbered(f, g));
    if (E::plateOf(o) >= 0)
        for (const char* f :
             {"plateMs",         "plateStiff",  "plateLowMs",    "plateMidMs",  "plateHighMs",
              "plateAirMs",      "plateUneven", "plateDriveMs",  "plateIldLow", "plateIldHigh",
              "plateCommon",     "plateWander", "plateWanderHz", "plateHeatMs", "plateHeatHz",
              "plateSimmerTilt", "tipHz",       "tipQ",          "tipMs",       "modeLiveDb",
              "modeVaryDb",      "cloudShare",  "cloudMinHz",    "cloudMaxHz",  "cloudDensLow",
              "cloudDensHigh",   "cloudBwHz",   "cloudGainDb",   "cloudPanDb",  "cloudCoh"})
            out.push_back(pre + f);
    for (int j = 0; j < m.modes; ++j)
        for (const char* f : {"hz", "ms", "phase", "wire", "side", "glide", "early"})
            out.push_back(pre + numbered("mode", j, ".") + f);
    if (E::plateOf(o) >= 0)
        for (int j = 0; j < m.modes; ++j) {
            out.push_back(pre + numbered("mode", j, ".") + "turn");
            out.push_back(pre + numbered("mode", j, ".") + "beat");
        }
    for (int b = 0; b < m.bands; ++b)
        for (const char* f : {"part", "hz", "q", "fastMs", "slowMs"})
            out.push_back(pre + numbered("band", b, ".") + f);
    if (o == E::kHat) {
        for (int s = 0; s < E::kSteps; ++s) {
            out.push_back(numbered("hat.modeMs", s));
            out.push_back(numbered("hat.plateMs", s));
            for (int b = 0; b < m.bands; ++b) {
                out.push_back(numbered("hat.fast", s, ".") + std::to_string(b));
                out.push_back(numbered("hat.slow", s, ".") + std::to_string(b));
            }
        }
    }
}

void recipeNames(const E::Kit& k, int i, std::vector<std::string>& out) {
    const E::Recipe& r = k.recipe[i];
    const E::Model& m = k.model[r.object];
    const std::string pre = numbered("r", i, ".");
    for (const char* f : {"object", "layers", "wires", "track"}) out.push_back(pre + f);
    for (int n = 0; n < r.layers; ++n) {
        const std::string lp = pre + numbered("l", n, ".");
        for (const char* f : {"vel", "level", "volume", "contact", "bend", "bendMs", "damp",
                              "dampMs", "thump", "thumpMs"})
            out.push_back(lp + f);
        for (int g = 0; g < E::kParts; ++g) {
            out.push_back(lp + numbered("bloomFast", g));
            out.push_back(lp + numbered("bloomSlow", g));
        }
        for (int j = 0; j < m.modes; ++j) out.push_back(lp + numbered("mode", j));
        for (int b = 0; b < m.bands; ++b) {
            out.push_back(lp + numbered("fast", b));
            out.push_back(lp + numbered("slow", b));
        }
        if (E::plateOf(r.object) >= 0) {
            out.push_back(lp + "strike");
            out.push_back(lp + "place");
            out.push_back(lp + "heat");
            out.push_back(lp + "simmer");
            out.push_back(lp + "simmerMs");
            out.push_back(lp + "tip");
            for (int g = 0; g < E::kParts; ++g) out.push_back(lp + numbered("bloomRing", g));
            for (int b = 0; b < m.bands; ++b) out.push_back(lp + numbered("ring", b));
        }
    }
}

void kitNames(std::vector<std::string>& out) {
    for (const char* f : {"room.low", "room.high", "room.wet", "room.cut", "room.floor"})
        out.push_back(f);
    for (int j = 0; j < E::kTaps; ++j) {
        out.push_back(numbered("tap", j, ".ms"));
        out.push_back(numbered("tap", j, ".db"));
    }
    for (int a = 0; a < E::kDrums; ++a) {
        for (int b = 0; b < E::kDrums; ++b)
            out.push_back(numbered("sym.", a, ".") + std::to_string(b));
        for (int s = 0; s < 2; ++s) out.push_back(numbered("wiresym.", a, ".") + std::to_string(s));
    }
    for (int f = 0; f < E::kFamilies; ++f)
        for (const char* h : {"level", "hit", "body", "bands", "decay", "pitch", "place"})
            out.push_back(std::string("human.") + numbered(h, f));
}

// `*` in a pattern stands for any run of characters.
bool matches(const char* pattern, const char* s) {
    if (*pattern == 0) return *s == 0;
    if (*pattern == '*') {
        for (const char* t = s;; ++t) {
            if (matches(pattern + 1, t)) return true;
            if (*t == 0) return false;
        }
    }
    return *pattern == *s && matches(pattern + 1, s + 1);
}

// --- the spec ----------------------------------------------------------------------------------

struct Free {
    std::string name;
    double lo = 0.0, hi = 1.0;
    bool log = false;
    // [0, 1] (CMA-ES's box) to the value, and back.
    double value(double u) const {
        u = std::clamp(u, 0.0, 1.0);
        return log ? lo * std::pow(hi / lo, u) : lo + (hi - lo) * u;
    }
    double unit(double v) const {
        v = std::clamp(v, lo, hi);
        return log ? std::log(v / lo) / std::log(hi / lo) : (v - lo) / (hi - lo);
    }
};

struct Target {
    int recipe = 0, layer = 0;
    double open = 0.0;  // the hi-hat's pedal, for its articulations
    double weight = 1.0;
    std::vector<std::string> paths;
    std::vector<Sound> hits;
};

// The ring's slack by rank (dB): what a recording left out of its own set
// stays under.
constexpr double kRankSlack = 6.0;

struct Spec {
    std::string path;
    E::Kit kit;
    std::vector<int> objects, recipes;  // what its .best holds
    bool kitFields = false;             // ... and whether the kit's own fields too
    std::vector<Free> free;
    std::vector<Target> targets;
    // The score's parts: the six that average, the ring, the velocity curves.
    double wHit = 1.0, wBody = 1.0, wLevel = 1.0, wFine = 1.0, wCrest = 1.0, wStereo = 1.0;
    double wRing = 1.0, wVelocity = 0.5, wWave = 0.0, wTone = 0.0;
    double wTexture = 0.0, wTail = 0.0;  // ... and two more that average, for a plate's ring
    // ... and three more: the stroke's first 15 ms, the wash and the flutter
    double wAttack = 0.0, wWash = 0.0, wFlutter = 0.0;
    double rankSlack = -1.0;  // the ring's rule by rank, when not negative: its slack (dB)
    double before = 0.010;    // seconds compared before the hit
    double longest = 2.0;     // ... and after it, at most
};

std::string trim(const std::string& s) {
    const auto a = s.find_first_not_of(" \t\r\n");
    if (a == std::string::npos) return "";
    return s.substr(a, s.find_last_not_of(" \t\r\n") - a + 1);
}

// The files a path with `*` in its last part names, sorted.
std::vector<std::string> expand(const std::string& path) {
    if (path.find('*') == std::string::npos) return {path};
    const std::filesystem::path p(path);
    const std::string pattern = p.filename().string();
    std::vector<std::string> out;
    std::error_code ec;
    for (const auto& entry : std::filesystem::directory_iterator(p.parent_path(), ec))
        if (matches(pattern.c_str(), entry.path().filename().string().c_str()))
            out.push_back(entry.path().string());
    std::sort(out.begin(), out.end());
    return out;
}

std::vector<std::string> specNames(const Spec& spec) {
    std::vector<std::string> names;
    for (int o : spec.objects) modelNames(spec.kit, o, names);
    for (int i : spec.recipes) recipeNames(spec.kit, i, names);
    if (spec.kitFields) kitNames(names);
    return names;
}

// Lines: `object <n>`, `recipe <n>`, `kit` (what the fit's .best file holds);
// `set <field> <value>`; `load <file>` (a .best: fields and values);
// `free <fields> <lo> <hi> [log]` and `near <fields> <minus> <plus>` or
// `near <fields> <ratio> log` (a range about the value as set and loaded;
// `*` matches any run of characters, and silent amounts stay silent);
// `target <recipe> <layer> [open=<0..1>] [weight=<w>] <wav> [<wav> ...]` (a
// `*` in a file's name takes every match); `weights hit body level fine crest
// stereo ring velocity [wave [tone]]`; `window <before s> <longest s>`;
// `texture <weight>` and `tail <weight>` (two more parts that average, for a
// plate's ring); `ring rank [<slack dB>]` (the ring allows what stands out
// as far as the recordings' peaks of the same rank in its third octave, not
// only at the same bin) or `ring bin`. `#` starts a comment. Paths are
// relative to the spec's folder unless absolute.
Spec readSpec(const std::string& path, bool sounds) {
    Spec spec;
    spec.path = path;
    E::fittedKit(spec.kit);
    std::ifstream in(path);
    if (!in) {
        std::fprintf(stderr, "cannot read %s\n", path.c_str());
        std::exit(1);
    }
    const std::string dir =
        path.find('/') == std::string::npos ? "." : path.substr(0, path.rfind('/'));
    const auto resolve = [&](const std::string& p) {
        return p.empty() || p[0] == '/' ? p : dir + "/" + p;
    };
    std::string line;
    int number = 0;
    const auto fail = [&](const std::string& what) {
        std::fprintf(stderr, "%s:%d: %s\n", path.c_str(), number, what.c_str());
        std::exit(1);
    };
    while (std::getline(in, line)) {
        ++number;
        if (auto hash = line.find('#'); hash != std::string::npos) line = line.substr(0, hash);
        line = trim(line);
        if (line.empty()) continue;
        std::istringstream words(line);
        std::string verb;
        words >> verb;
        if (verb == "object" || verb == "recipe") {
            int n = 0;
            while (words >> n) (verb == "object" ? spec.objects : spec.recipes).push_back(n);
        } else if (verb == "kit") {
            spec.kitFields = true;
        } else if (verb == "set") {
            std::string name;
            double v = 0.0;
            words >> name >> v;
            if (!setField(spec.kit, name, v)) fail("no such field: " + name);
        } else if (verb == "load") {
            std::string file;
            words >> file;
            std::ifstream best(resolve(file));
            if (!best) fail("cannot read " + file);
            std::string name;
            double v = 0.0;
            while (best >> name >> v) setField(spec.kit, name, v);
        } else if (verb == "free" || verb == "near") {
            std::string pattern, mode;
            double a = 0.0, b = 0.0;
            words >> pattern >> a;
            if (!(words >> b)) {
                words.clear();
                words >> mode;
            } else {
                words >> mode;
            }
            if (mode == "log" && verb == "near" && b == 0.0) b = a;
            std::vector<std::string> names;
            if (pattern.find('*') == std::string::npos) {
                names.push_back(pattern);
            } else {
                for (const auto& n : specNames(spec))
                    if (matches(pattern.c_str(), n.c_str())) names.push_back(n);
            }
            int added = 0;
            for (const auto& n : names) {
                const Field f = fieldOf(spec.kit, n);
                if (!f.number) {
                    if (names.size() == 1) fail("no such number field: " + n);
                    continue;
                }
                const double v = *f.number;
                // An amount that is silent stays so.
                const auto last = n.substr(n.rfind('.') + 1);
                const bool amount =
                    n[0] == 'r' &&
                    (last.rfind("mode", 0) == 0 || last.rfind("fast", 0) == 0 ||
                     last.rfind("slow", 0) == 0 || last.rfind("ring", 0) == 0 || last == "strike");
                if (amount && v < kSilent) continue;
                Free fr;
                fr.name = n;
                fr.log = mode == "log";
                if (verb == "free") {
                    fr.lo = a;
                    fr.hi = b;
                } else if (fr.log) {
                    fr.lo = v / a;
                    fr.hi = v * b;
                } else {
                    fr.lo = v - a;
                    fr.hi = v + b;
                }
                if (!(fr.hi > fr.lo) || (fr.log && fr.lo <= 0.0)) continue;
                bool had = false;
                for (auto& old : spec.free)
                    if (old.name == n) {
                        old = fr;
                        had = true;
                    }
                if (!had) spec.free.push_back(fr);
                ++added;
            }
            if (added == 0) std::fprintf(stderr, "%s:%d: nothing matched\n", path.c_str(), number);
        } else if (verb == "target") {
            Target t;
            std::string word;
            words >> t.recipe >> t.layer;
            while (words >> word) {
                if (word.rfind("open=", 0) == 0) {
                    t.open = std::atof(word.c_str() + 5);
                } else if (word.rfind("weight=", 0) == 0) {
                    t.weight = std::atof(word.c_str() + 7);
                } else {
                    for (const auto& file : expand(resolve(word))) t.paths.push_back(file);
                }
            }
            if (t.recipe < 0 || t.recipe >= E::kRecipes || t.layer < 0 || t.layer >= E::kLayers)
                fail("no such articulation or layer");
            if (t.paths.empty()) fail("a target needs recordings");
            spec.targets.push_back(t);
        } else if (verb == "weights") {
            words >> spec.wHit >> spec.wBody >> spec.wLevel >> spec.wFine >> spec.wCrest >>
                spec.wStereo >> spec.wRing >> spec.wVelocity;
            if (!(words >> spec.wWave)) spec.wWave = 0.0;
            if (!(words >> spec.wTone)) spec.wTone = 0.0;
        } else if (verb == "window") {
            words >> spec.before >> spec.longest;
        } else if (verb == "texture") {
            words >> spec.wTexture;
        } else if (verb == "tail") {
            words >> spec.wTail;
        } else if (verb == "attack") {
            words >> spec.wAttack;
        } else if (verb == "wash") {
            words >> spec.wWash;
        } else if (verb == "flutter") {
            words >> spec.wFlutter;
        } else if (verb == "ring") {
            std::string how;
            double slack = 0.0;
            words >> how;
            if (how == "bin") {
                spec.rankSlack = -1.0;
            } else if (how == "rank") {
                spec.rankSlack = words >> slack ? slack : kRankSlack;
            } else {
                fail("ring is `bin` or `rank [<slack dB>]`");
            }
        } else {
            fail("unknown line");
        }
    }
    if (sounds)
        for (auto& t : spec.targets)
            for (const auto& file : t.paths) t.hits.push_back(readWav(file));
    return spec;
}

E::Kit kitAt(const Spec& spec, const std::vector<double>& u) {
    E::Kit k = spec.kit;
    for (size_t i = 0; i < spec.free.size(); ++i)
        *fieldOf(k, spec.free[i].name).number = spec.free[i].value(u[i]);
    return k;
}

void writeBest(const std::string& path, const Spec& spec, const E::Kit& k) {
    std::ofstream out(path);
    out.precision(9);
    const auto names = specNames(spec);
    for (const auto& n : names) out << n << " " << getField(k, n) << "\n";
    // And whatever else the fit moved (a kit field named by itself).
    for (const auto& f : spec.free)
        if (std::find(names.begin(), names.end(), f.name) == names.end())
            out << f.name << " " << getField(k, f.name) << "\n";
}

// --- rendering ---------------------------------------------------------------------------------

// What one thread needs to render: its own script instance (the runtime's
// objects read the rate from it), the engine and the room.
struct Context {
    D::Instance instance;
    std::unique_ptr<E::Engine> engine = std::make_unique<E::Engine>();
    E::Room room;
    Context() {
        instance.sampleRate = kRate;
        instance.maxBlockSize = 4096;
        D::CurrentScope scope(&instance);
        E::sizeRoom(room, kRate);
        // Every plate at its longest, as a fit moves their lengths.
        E::sizePlates(*engine, *std::make_unique<E::Kit>(), kRate, true);
    }
};

// How much the drums answer each other in a render (--sympathetic): 0 for a
// fit, as a recording's guests are fitted as its own.
double gSympathetic = 0.0;

// An articulation's layer at its own velocity, `frames` long from the
// stroke, in the studio room, with no variation: as the kit plays it but for
// its level, which is the recordings'. `mute` leaves out the bands whose
// place in it is set (the seeding's background).
Sound render(Context& c, E::Kit& kit, int recipe, int layer, double open, int frames,
             const std::vector<char>* mute = nullptr, bool only = false) {
    D::CurrentScope scope(&c.instance);
    E::Recipe& r = kit.recipe[recipe];
    const int o = r.object;
    E::Layer& l = r.layer[layer];
    const E::Layer kept = l;
    if (mute) {
        // Without the listed bands, or with `only` them: no others and no modes.
        for (int b = 0; b < E::kBands; ++b)
            if (((*mute)[b] != 0) != only) l.fast[b] = l.slow[b] = -120.0;
        if (only) l.mode.fill(-120.0);
    }
    E::Controls ctl;
    ctl.humanize = 0.0;
    ctl.sympathetic = gSympathetic;
    ctl.dynamics = 0.0;
    E::Engine& e = *c.engine;
    E::prepareEngine(e, kit, ctl, kRate);
    E::clearRoom(c.room);
    E::setRoom(c.room, kit, 0, 1.0, kRate);
    e.obj[o].open = open;
    e.obj[o].openTo = open;
    E::stroke(e, kit, ctl, 0, recipe, -1.0, l.vel, l.vel, 0.0, false);
    l = kept;
    Sound y;
    y.l.assign(frames, 0.0);
    y.r.assign(frames, 0.0);
    for (int at = 0; at < frames; at += e.tick) {
        E::tickEngine(e, kit, ctl);
        const int n = std::min(e.tick, frames - at);
        S::Array<E::Frame, E::kMaxTick> dry;
        for (int other = 0; other < E::kObjects; ++other) {
            // The piece itself, and the drums that answer it if they may.
            if (!e.obj[other].ringing || (other != o && gSympathetic <= 0.0)) continue;
            E::renderObject(e, kit, other, 0, n);
            for (int i = 0; i < n; ++i) {
                dry[i].l += e.out[i].l;
                dry[i].r += e.out[i].r;
            }
        }
        S::Array<E::Frame, E::kMaxTick> wet = dry;
        E::runRoom(c.room, wet, n);
        for (int i = 0; i < n; ++i) {
            y.l[at + i] = dry[i].l + wet[i].l;
            y.r[at + i] = dry[i].r + wet[i].r;
        }
    }
    return y;
}

// --- the score's measures ------------------------------------------------------------------------

using Spectrum = std::vector<std::complex<double>>;

void fft(const std::vector<double>& in, Spectrum& out) {
    const size_t n = in.size();
    out.resize(n / 2 + 1);
    const pocketfft::shape_t shape{n};
    const pocketfft::stride_t sIn{sizeof(double)}, sOut{sizeof(std::complex<double>)};
    pocketfft::r2c(shape, sIn, sOut, 0, true, in.data(), out.data(), 1.0);
}

int floorDiv(int a, int b) { return a >= 0 ? a / b : -((-a + b - 1) / b); }

// Where the hit is: the first sample past a quarter of the peak.
int hitAt(const std::vector<double>& x) {
    double peak = 0.0;
    for (double v : x) peak = std::max(peak, std::abs(v));
    for (size_t i = 0; i < x.size(); ++i)
        if (std::abs(x[i]) > 0.25 * peak) return static_cast<int>(i);
    return 0;
}

double at(const std::vector<double>& x, int i) {
    return i >= 0 && i < static_cast<int>(x.size()) ? x[i] : 0.0;
}

struct Bands {
    int size = 0, hop = 0, count = 0;
    std::vector<int> lo, hi;  // bins per band
    std::vector<double> window;
};

Bands makeBands(int size, int hop, double lowHz, double highHz, int count) {
    Bands b;
    b.size = size;
    b.hop = hop;
    b.window.resize(size);
    for (int i = 0; i < size; ++i) b.window[i] = 0.5 - 0.5 * std::cos(2.0 * kPi * (i + 0.5) / size);
    const double binHz = kRate / size;
    int last = -1;
    for (int k = 0; k < count; ++k) {
        const double a = lowHz * std::pow(highHz / lowHz, double(k) / count);
        const double z = lowHz * std::pow(highHz / lowHz, double(k + 1) / count);
        const int l = std::max(last + 1, static_cast<int>(a / binHz));
        const int h = std::min(std::max(l + 1, static_cast<int>(z / binHz)), size / 2);
        if (l >= h) continue;
        b.lo.push_back(l);
        b.hi.push_back(h);
        last = h - 1;
    }
    b.count = static_cast<int>(b.lo.size());
    return b;
}

// Band energies (dB) of x in frames centred from `from` for `frames` hops.
std::vector<double> energyMap(const std::vector<double>& x, int from, int frames, const Bands& b) {
    std::vector<double> out(static_cast<size_t>(frames) * b.count), buf(b.size);
    Spectrum spec;
    for (int f = 0; f < frames; ++f) {
        const int start = from + f * b.hop - b.size / 2;
        for (int i = 0; i < b.size; ++i) buf[i] = at(x, start + i) * b.window[i];
        fft(buf, spec);
        for (int k = 0; k < b.count; ++k) {
            double e = 0.0;
            for (int j = b.lo[k]; j < b.hi[k]; ++j) e += std::norm(spec[j]);
            out[static_cast<size_t>(f) * b.count + k] = 10.0 * std::log10(e + 1e-20);
        }
    }
    return out;
}

// Level (dB) of x every 2 ms from `from`, each over 8 ms around it.
constexpr int kLevelHop = 96, kLevelWindow = 384;
// The level over time counts down to this far under the recording's loudest
// frame. Further down is the room dying away for a second after a drum: many
// frames, and with them in the count a search covers them with a ring that
// is twice too long, at the cost of the stroke's first third of a second.
constexpr double kLevelFloor = 50.0;
std::vector<double> levels(const std::vector<double>& x, int from, int frames) {
    std::vector<double> out(frames);
    for (int f = 0; f < frames; ++f) {
        double e = 0.0;
        for (int i = 0; i < kLevelWindow; ++i) {
            const double v = at(x, from + f * kLevelHop + i - kLevelWindow / 2);
            e += v * v;
        }
        out[f] = 10.0 * std::log10(e / kLevelWindow + 1e-20);
    }
    return out;
}

// The power spectra (150 Hz to 20 kHz, n points) of x's frames from `from`,
// a quarter frame apart, summed up to each: row c holds the first c frames'.
struct FineSum {
    int n = 0, bins = 0, frames = 0;
    std::vector<double> sum;  // (frames + 1) x bins
};

int fineLow(int n) { return static_cast<int>(150.0 * n / kRate); }
int fineHigh(int n) { return static_cast<int>(20000.0 * n / kRate); }
int fineCount(int from, int to, int n) { return std::max(1, floorDiv(to - from - n, n / 4) + 1); }

FineSum fineSums(const std::vector<double>& x, int from, int frames, int n) {
    FineSum f;
    f.n = n;
    f.bins = fineHigh(n) - fineLow(n);
    f.frames = frames;
    f.sum.assign(static_cast<size_t>(frames + 1) * f.bins, 0.0);
    std::vector<double> buf(n), window(n);
    for (int i = 0; i < n; ++i) window[i] = 0.5 - 0.5 * std::cos(2.0 * kPi * (i + 0.5) / n);
    Spectrum spec;
    const int lo = fineLow(n);
    for (int k = 0; k < frames; ++k) {
        const int start = from + k * (n / 4);
        for (int i = 0; i < n; ++i) buf[i] = at(x, start + i) * window[i];
        fft(buf, spec);
        const double* prev = &f.sum[static_cast<size_t>(k) * f.bins];
        double* next = &f.sum[static_cast<size_t>(k + 1) * f.bins];
        for (int j = 0; j < f.bins; ++j) next[j] = prev[j] + std::norm(spec[lo + j]);
    }
    return f;
}

// The fine spectrum (dB) over the first `count` of a sum's frames.
std::vector<double> fineOf(const FineSum& f, int count) {
    count = std::clamp(count, 1, f.frames);
    std::vector<double> out(f.bins);
    const double* row = &f.sum[static_cast<size_t>(count) * f.bins];
    for (int j = 0; j < f.bins; ++j) out[j] = 10.0 * std::log10(row[j] / count + 1e-20);
    return out;
}

std::vector<double> fineSpectrum(const std::vector<double>& x, int from, int to, int n) {
    const int count = fineCount(from, to, n);
    return fineOf(fineSums(x, from, count, n), count);
}

// How far each bin of a fine spectrum (dB) stands above the mean of its
// third of an octave (dB): a pure tone stands 15 to 30 dB out, broad noise
// and a real drum's partials, which noise and damping widen, far less.
std::vector<double> prominence(const std::vector<double>& fine, int points) {
    const int lo = fineLow(points), n = static_cast<int>(fine.size());
    std::vector<double> sum(n + 1, 0.0), out(n);
    for (int i = 0; i < n; ++i) sum[i + 1] = sum[i] + fine[i];
    for (int i = 0; i < n; ++i) {
        const int k = lo + i;
        const int a = std::max(0, static_cast<int>(k / 1.12) - lo);
        const int b = std::min(n, static_cast<int>(k * 1.12) - lo + 1);
        out[i] = fine[i] - (sum[b] - sum[a]) / std::max(1, b - a);
    }
    return out;
}

// The fine bins' third octaves from 150 Hz, none under eight bins: where a
// spectrum's texture is taken. The edges, the last one the bins' count.
std::vector<int> thirds(int points, int n) {
    const int lo = fineLow(points);
    const double step = std::cbrt(2.0);
    std::vector<int> edges{0};
    for (double hz = 150.0 * step;; hz *= step) {
        const int e = static_cast<int>(hz * points / kRate) - lo;
        if (e >= n) break;
        if (e > edges.back() + 7) edges.push_back(e);
    }
    edges.push_back(n);
    return edges;
}

// A spectrum's prominences sorted within each third octave, the most first:
// how far its peaks stand out and its gaps fall, wherever in the third they are.
std::vector<double> ranked(const std::vector<double>& prom, const std::vector<int>& edges) {
    std::vector<double> out = prom;
    for (size_t k = 0; k + 1 < edges.size(); ++k)
        std::sort(out.begin() + edges[k], out.begin() + edges[k + 1], std::greater<double>());
    return out;
}

// One of the ring's spans, as the recordings have it.
struct Span {
    int from = 0, length = 0, points = 0;  // from the hit
    double top = -300.0;
    std::vector<double> prom;            // the recordings' most, each bin
    std::vector<int> edges;              // its third octaves
    std::vector<double> rank;            // the recordings' most, each rank of each third
    bool textured = false;               // fine and late enough for the texture
    int textureFrom = 0, textureTo = 0;  // ... which these thirds count in
};

// The ring: the render's narrow peaks (within 50 dB of the recordings'
// loudest bin) standing out further than any of the recordings does at the
// same bin, by more than kRingSlack dB (what a fixed noise seed's own random
// peaks reach), as the RMS over the worst handful: one pure tone 25 dB out
// where the recordings have noise scores about 5 dB.
//
// By rank (`rankSlack` not negative) a peak is also allowed where it stands
// out no further than the recordings' peaks of the same rank in its third
// octave do, by more than the slack: a cymbal's hundreds of partials are a
// little elsewhere in every cymbal, and a plate's lie where its lines put
// them, so the rule by bins alone passes only noise (another real ride
// scores 20 against a ride's recordings by bins, 2 by rank; a whistle the
// recordings have nothing like fails both).
constexpr double kRingSlack = 10.0;
constexpr double kRingSpans[4][2] = {{0.005, 0.06}, {0.06, 0.25}, {0.25, 1.5}, {1.5, 6.0}};
struct Ring {
    double gate = 0.0;  // by the rule in use
    double bin = 0.0;   // by bins alone
};

Ring ringOf(const Span& span, const std::vector<double>& fine, const std::vector<double>& prom,
            double rankSlack) {
    Ring out;
    double sum = 0.0;
    for (size_t i = 0; i < fine.size(); ++i) {
        if (fine[i] < span.top - 50.0) continue;
        const double over = prom[i] - std::max(span.prom[i], 0.0) - kRingSlack;
        if (over > 0.0) sum += over * over;
    }
    out.bin = std::sqrt(sum / 8.0);
    out.gate = out.bin;
    if (rankSlack < 0.0) return out;
    sum = 0.0;
    std::vector<int> order;
    for (size_t k = 0; k + 1 < span.edges.size(); ++k) {
        const int a = span.edges[k], b = span.edges[k + 1];
        order.resize(b - a);
        for (int i = 0; i < b - a; ++i) order[i] = a + i;
        std::sort(order.begin(), order.end(), [&](int x, int y) { return prom[x] > prom[y]; });
        for (int r = 0; r < b - a; ++r) {
            const int i = order[r];
            if (fine[i] < span.top - 50.0) continue;
            const double byBin = std::max(span.prom[i], 0.0) + kRingSlack;
            const double byRank = std::max(span.rank[a + r], 0.0) + rankSlack;
            const double over = prom[i] - std::max(byBin, byRank);
            if (over > 0.0) sum += over * over;
        }
    }
    out.gate = std::sqrt(sum / 8.0);
    return out;
}

// The texture: how far the render's prominences, sorted within each third
// octave from 500 Hz to 12 kHz, lie from a recording's, rank by rank (dB,
// the RMS over the thirds of each one's mean difference). Noise through a
// band is 2 to 3 dB of spread and a ride's partials 9 to 13, wherever the
// partials are.
double textureOf(const Span& span, const std::vector<double>& a, const std::vector<double>& b) {
    double sum = 0.0;
    int count = 0;
    for (int k = span.textureFrom; k < span.textureTo; ++k) {
        double d = 0.0;
        for (int i = span.edges[k]; i < span.edges[k + 1]; ++i) d += std::abs(a[i] - b[i]);
        d /= std::max(1, span.edges[k + 1] - span.edges[k]);
        sum += d * d;
        ++count;
    }
    return count > 0 ? std::sqrt(sum / count) : 0.0;
}

// Crest factors (peak over RMS, dB) and levels (dB) of x in 5 ms windows.
constexpr int kCrestWindow = 240;
void crests(const std::vector<double>& x, int from, int count, std::vector<double>& crest,
            std::vector<double>& level) {
    crest.assign(count, 0.0);
    level.assign(count, -200.0);
    for (int w = 0; w < count; ++w) {
        double peak = 0.0, e = 0.0;
        for (int i = 0; i < kCrestWindow; ++i) {
            const double v = at(x, from + w * kCrestWindow + i);
            peak = std::max(peak, std::abs(v));
            e += v * v;
        }
        const double rms = std::sqrt(e / kCrestWindow);
        crest[w] = 20.0 * std::log10((peak + 1e-12) / (rms + 1e-12));
        level[w] = 20.0 * std::log10(rms + 1e-12);
    }
}

// The stereo image of x[from, to), its ends tapered over `ramp` samples: in
// each of three bands (40 Hz to 300 Hz to 3 kHz to 16 kHz) the level
// difference (dB, left over right) and six times the channels' correlation.
// `heard`, when given, takes how much each band counts: all of it when the
// band holds a hundredth of the window's energy or more, none of it at a ten
// thousandth (a splash's lowest band is the stand's rumble, not the splash).
void stereoWindow(const Sound& x, int from, int to, int ramp, double* out,
                  double* heard = nullptr) {
    to = std::min(to, x.size());
    const int n = to - from;
    if (n < 32) {
        for (int k = 0; k < 3; ++k) {
            out[k * 2] = 0.0;
            out[k * 2 + 1] = 6.0;
            if (heard) heard[k] = 1.0;
        }
        return;
    }
    int nfft = 4096;
    while (nfft < n) nfft *= 2;
    std::vector<double> l(nfft, 0.0), r(nfft, 0.0);
    const int rr = std::min(std::max(ramp, 1), n / 2);
    for (int i = 0; i < n; ++i) {
        double w = 1.0;
        if (i < rr) w = 0.5 - 0.5 * std::cos(kPi * (i + 0.5) / rr);
        if (i >= n - rr) w = 0.5 - 0.5 * std::cos(kPi * (n - 1 - i + 0.5) / rr);
        l[i] = x.l[from + i] * w;
        r[i] = x.r[from + i] * w;
    }
    Spectrum fl, fr;
    fft(l, fl);
    fft(r, fr);
    const double edges[4] = {40.0, 300.0, 3000.0, 16000.0};
    double power[3] = {};
    for (int k = 0; k < 3; ++k) {
        const int a = static_cast<int>(std::ceil(edges[k] * nfft / kRate));
        const int b = static_cast<int>(std::ceil(edges[k + 1] * nfft / kRate));
        double ll = 0.0, rrr = 0.0, lr = 0.0;
        for (int j = a; j < b; ++j) {
            ll += std::norm(fl[j]);
            rrr += std::norm(fr[j]);
            lr += (fl[j] * std::conj(fr[j])).real();
        }
        out[k * 2] =
            10.0 * std::log10(std::max(ll, 1e-30)) - 10.0 * std::log10(std::max(rrr, 1e-30));
        out[k * 2 + 1] = 6.0 * lr / (std::sqrt(ll * rrr) + 1e-30);
        power[k] = ll + rrr;
    }
    if (heard) {
        const double all = power[0] + power[1] + power[2] + 1e-30;
        for (int k = 0; k < 3; ++k)
            heard[k] = std::clamp(
                (10.0 * std::log10(std::max(power[k] / all, 1e-30)) + 40.0) / 20.0, 0.0, 1.0);
    }
}

// What the velocity curves follow, of a sound about its hit: the hit's and
// the body's tilt (dB above 2 kHz over below), the crest factor of its first
// 60 ms (dB), and six times the octaves of its first quarter second's centroid.
void toneOf(const std::vector<double>& x, int hit, double* out) {
    const auto tilt = [&](int from, int to, bool centroid) {
        const int n = to - from;
        int nfft = 1024;
        while (nfft < n) nfft *= 2;
        std::vector<double> buf(nfft, 0.0);
        for (int i = 0; i < n; ++i)
            buf[i] = at(x, from + i) * (0.5 - 0.5 * std::cos(2.0 * kPi * (i + 0.5) / n));
        Spectrum s;
        fft(buf, s);
        double lo = 1e-30, hi = 1e-30, num = 0.0, den = 1e-30;
        for (int j = 1; j < nfft / 2; ++j) {
            const double hz = j * kRate / nfft, p = std::norm(s[j]);
            if (hz < 50.0 || hz > 20000.0) continue;
            (hz < 2000.0 ? lo : hi) += p;
            num += hz * p;
            den += p;
        }
        return centroid ? 6.0 * std::log2(num / den) : 10.0 * std::log10(hi / lo);
    };
    out[0] = tilt(hit, hit + 480, false);
    out[1] = tilt(hit + 2880, hit + 12000, false);
    double peak = 0.0, e = 0.0;
    for (int i = 0; i < 2880; ++i) {
        const double v = at(x, hit + i);
        peak = std::max(peak, std::abs(v));
        e += v * v;
    }
    out[2] = 20.0 * std::log10((peak + 1e-12) / (std::sqrt(e / 2880) + 1e-12));
    out[3] = tilt(hit, hit + 12000, true);
}

struct Score {
    double total = 0.0, hit = 0.0, body = 0.0, level = 0.0, wave = 0.0, fine = 0.0, crest = 0.0;
    double stereo = 0.0, ring = 0.0;
    double ringBin = 0.0, texture = 0.0, tail = 0.0;
    double attack = 0.0, wash = 0.0, flutter = 0.0;
    void add(const Score& s, double w) {
        attack += w * s.attack;
        wash += w * s.wash;
        flutter += w * s.flutter;
        ringBin += w * s.ringBin;
        texture += w * s.texture;
        tail += w * s.tail;
        total += w * s.total;
        hit += w * s.hit;
        body += w * s.body;
        level += w * s.level;
        wave += w * s.wave;
        fine += w * s.fine;
        crest += w * s.crest;
        stereo += w * s.stereo;
        ring += w * s.ring;
    }
};

// A recording as the score sees it, measured once.
struct Reference {
    int at = 0, after = 0;
    int hitFrames = 0, bodyFrames = 0, levelFrames = 0, fineFrames = 0, crestCount = 0;
    std::vector<double> mono, hitMap, bodyMap, level, fine, crest, crestLevel;
    std::vector<double> bodyWeight, levelWeight;
    double hitTop = 0.0, bodyTop = 0.0, levelTop = 0.0, fineTop = 0.0;
    int sustain = 0;  // the stereo sustain window's length
    double stereo[12] = {};
    double heard[6] = {};  // how much each band of its two stereo windows counts
    std::vector<std::vector<double>> texture;  // its ranked prominences, each textured span
    int tailFrames = 0;                        // its tail's map, from 2 s after the hit
    std::vector<double> tailMap;
    double tailTop = 0.0;
    std::vector<double> attackMap;  // its first 15 ms: seven bands in four spans
    double attackTop = 0.0;
    int washFrames = 0;  // its wash's map, from 0.1 s to 2 s after the hit
    std::vector<double> washMap;
    double washTop = 0.0;
    std::vector<double> flutter;  // how far each third's level flutters about its decay, dB
};

// A layer's recordings together.
struct Set {
    std::vector<Reference> refs;
    Bands hitBands, bodyBands;
    int pre = 0;
    int length = 0;           // the render's, from its stroke
    std::vector<Span> spans;  // the ring's
    double rankSlack = -1.0;  // ... and its rule by rank, when not negative
    Bands tailBands;
    Bands attackBands, flutterBands;
    double tone[4] = {};  // the velocity curves' measures, the set's mean
};

// The tail: twelve bands' levels in frames 43 ms apart from 2 s after the
// hit, down to 40 dB under the tail's loudest: what the body's weights,
// which fall with time, leave nearly uncounted.
constexpr int kTailFrom = 96000, kTailSize = 4096, kTailHop = 2048;
constexpr double kTailFloor = 40.0;

// The attack: seven bands' levels (1.1 to 21 kHz) in four spans of the
// stroke's first 15 ms: to 1 ms after the hit, to 3.5 ms, to 8 ms and to
// 15 ms, each the mean of 2.7 ms frames half a millisecond apart. The hit's
// map has 6 ms frames over 60 ms: it cannot tell a stick's tick, over in two
// milliseconds, from the same energy spread over eight, nor does one band
// 12 dB out for 10 ms cost it much. Frame by frame the bands would be the
// noise's own chance, which no search can move; a span's mean is not.
constexpr int kAttackSize = 128, kAttackHop = 24, kAttackFrames = 33, kAttackPre = 48;
constexpr int kAttackSpans = 4;
constexpr int kAttackSpan[kAttackSpans + 1] = {1, 5, 10, 19, 33};  // each span's first frame
constexpr double kAttackFloor = 40.0;

std::vector<double> attackSpans(const std::vector<double>& map, int bands) {
    std::vector<double> out(static_cast<size_t>(kAttackSpans) * bands);
    for (int k = 0; k < kAttackSpans; ++k)
        for (int b = 0; b < bands; ++b) {
            double e = 0.0;
            for (int f = kAttackSpan[k]; f < kAttackSpan[k + 1]; ++f)
                e += std::pow(10.0, 0.1 * map[static_cast<size_t>(f) * bands + b]);
            out[static_cast<size_t>(k) * bands + b] =
                10.0 * std::log10(e / (kAttackSpan[k + 1] - kAttackSpan[k]) + 1e-20);
        }
    return out;
}

// The wash: the tail's twelve bands from 30 ms to 2 s, every frame counted
// alike. The body's weights fall with time (a sixth at 0.4 s), so a crash's
// 30-150 ms bloom rise or a top that dies 5 dB early between 0.15 and 1 s
// costs the body little.
constexpr int kWashFrom = 1440, kWashTo = 96000;
constexpr double kWashFloor = 50.0;

// The flutter: how far each third octave's level (1 to 8 kHz, 21 ms frames
// 5 ms apart, 0.3 to 3.5 s after the hit) strays from its own smooth decay
// (a parabola in dB), as a standard deviation in dB. A cymbal's dense
// partials beat, about 1 dB of it; noise through a band and a few steady
// partials both flutter less. The score is six times the difference.
constexpr int kFlutterFrom = 14400, kFlutterTo = 168000, kFlutterSize = 1024, kFlutterHop = 240;

std::vector<double> flutterOf(const std::vector<double>& x, int hit, int after, const Bands& b) {
    const int frames =
        (std::min(after, kFlutterTo) - kFlutterFrom - kFlutterSize / 2) / kFlutterHop;
    if (frames < 100) return {};
    const auto map = energyMap(x, hit + kFlutterFrom, frames, b);
    std::vector<double> out(b.count);
    for (int k = 0; k < b.count; ++k) {
        // Least squares of a parabola over t in [-1, 1].
        double s0 = 0, s1 = 0, s2 = 0, s3 = 0, s4 = 0, y0 = 0, y1 = 0, y2 = 0;
        for (int f = 0; f < frames; ++f) {
            const double t = 2.0 * f / (frames - 1) - 1.0,
                         y = map[static_cast<size_t>(f) * b.count + k];
            s0 += 1.0;
            s1 += t;
            s2 += t * t;
            s3 += t * t * t;
            s4 += t * t * t * t;
            y0 += y;
            y1 += y * t;
            y2 += y * t * t;
        }
        // The moments' matrix, solved by Cramer's rule.
        const double det =
            s0 * (s2 * s4 - s3 * s3) - s1 * (s1 * s4 - s3 * s2) + s2 * (s1 * s3 - s2 * s2);
        const double a =
            (y0 * (s2 * s4 - s3 * s3) - s1 * (y1 * s4 - s3 * y2) + s2 * (y1 * s3 - s2 * y2)) / det;
        const double bb =
            (s0 * (y1 * s4 - s3 * y2) - y0 * (s1 * s4 - s3 * s2) + s2 * (s1 * y2 - y1 * s2)) / det;
        const double cc =
            (s0 * (s2 * y2 - y1 * s3) - s1 * (s1 * y2 - y1 * s2) + y0 * (s1 * s3 - s2 * s2)) / det;
        double sum = 0.0;
        for (int f = 0; f < frames; ++f) {
            const double t = 2.0 * f / (frames - 1) - 1.0;
            const double d = map[static_cast<size_t>(f) * b.count + k] - (a + bb * t + cc * t * t);
            sum += d * d;
        }
        out[k] = std::sqrt(sum / frames);
    }
    return out;
}

std::vector<double> weigh(int frames, int hop, int pre) {
    std::vector<double> w(frames);
    for (int f = 0; f < frames; ++f) {
        const double sec = (f * hop - pre) / kRate;
        w[f] = sec < 0.0 ? 0.5 : 1.0 / (1.0 + sec / 0.08);
    }
    return w;
}

Set measure(const Spec& spec, const Target& t) {
    Set set;
    set.pre = static_cast<int>(spec.before * kRate);
    const int hs = static_cast<int>(std::lround(0.006 * kRate / 2.0)) * 2;
    const int hh = std::max(1, static_cast<int>(std::lround(0.00075 * kRate)));
    set.hitBands = makeBands(hs, hh, 150.0, 20000.0, 28);
    set.bodyBands = makeBands(2048, 256, 25.0, 20000.0, 44);
    set.tailBands = makeBands(kTailSize, kTailHop, 250.0, 16000.0, 12);
    set.attackBands = makeBands(kAttackSize, kAttackHop, 1147.0, 21000.0, 7);
    set.flutterBands = makeBands(kFlutterSize, kFlutterHop, 1000.0, 8000.0, 9);
    set.rankSlack = spec.rankSlack;
    int longest = 0;
    for (const Sound& x : t.hits) {
        Reference r;
        r.mono = monoOf(x);
        const int n = static_cast<int>(r.mono.size());
        r.at = hitAt(r.mono);
        r.after = std::min(n - r.at, static_cast<int>(spec.longest * kRate));
        r.hitFrames = (set.pre + static_cast<int>(0.06 * kRate)) / hh;
        r.bodyFrames = std::max(1, (set.pre + r.after) / 256);
        r.levelFrames = std::max(1, (set.pre + r.after) / kLevelHop);
        r.hitMap = energyMap(r.mono, r.at - set.pre, r.hitFrames, set.hitBands);
        r.bodyMap = energyMap(r.mono, r.at - set.pre, r.bodyFrames, set.bodyBands);
        r.level = levels(r.mono, r.at - set.pre, r.levelFrames);
        const int f0 = r.at + static_cast<int>(0.005 * kRate), f1 = r.at + r.after;
        r.fineFrames = fineCount(f0, f1, 2048);
        r.fine = fineSpectrum(r.mono, f0, f1, 2048);
        r.crestCount = std::min(r.after, static_cast<int>(0.06 * kRate)) / kCrestWindow;
        crests(r.mono, r.at, r.crestCount, r.crest, r.crestLevel);
        r.hitTop = *std::max_element(r.hitMap.begin(), r.hitMap.end());
        r.bodyTop = *std::max_element(r.bodyMap.begin(), r.bodyMap.end());
        r.levelTop = *std::max_element(r.level.begin(), r.level.end());
        r.fineTop = *std::max_element(r.fine.begin(), r.fine.end());
        r.bodyWeight = weigh(r.bodyFrames, 256, set.pre);
        r.levelWeight = weigh(r.levelFrames, kLevelHop, set.pre);
        r.tailFrames = std::max(0, (r.after - kTailFrom - kTailSize / 2) / kTailHop);
        if (r.tailFrames > 0) {
            r.tailMap = energyMap(r.mono, r.at + kTailFrom, r.tailFrames, set.tailBands);
            r.tailTop = *std::max_element(r.tailMap.begin(), r.tailMap.end());
        }
        r.attackMap =
            attackSpans(energyMap(r.mono, r.at - kAttackPre, kAttackFrames, set.attackBands),
                        set.attackBands.count);
        r.attackTop = *std::max_element(r.attackMap.begin(), r.attackMap.end());
        r.washFrames =
            std::max(0, (std::min(r.after, kWashTo) - kWashFrom - kTailSize / 2) / kTailHop);
        if (r.washFrames > 0) {
            r.washMap = energyMap(r.mono, r.at + kWashFrom, r.washFrames, set.tailBands);
            r.washTop = *std::max_element(r.washMap.begin(), r.washMap.end());
        }
        r.flutter = flutterOf(r.mono, r.at, r.after, set.flutterBands);
        stereoWindow(x, r.at, r.at + 1440, 96, r.stereo, r.heard);
        const int s0 = r.at + 2880, s1 = std::min(n, r.at + 72000);
        r.sustain = std::max(0, s1 - s0);
        stereoWindow(x, s0, s1, 480, r.stereo + 6, r.heard + 3);
        double tone[4];
        toneOf(r.mono, r.at, tone);
        for (int k = 0; k < 4; ++k) set.tone[k] += tone[k] / t.hits.size();
        longest = std::max(longest, n - r.at);
        set.refs.push_back(std::move(r));
    }
    // The ring's spans: each as fine as every recording allows, and the
    // recordings' own prominence there, the most of any at each bin, widened
    // a bin either side.
    for (int k = 0; k < 4; ++k) {
        Span span;
        span.from = static_cast<int>(kRingSpans[k][0] * kRate);
        int shortest = 1 << 30;
        for (const Reference& r : set.refs) {
            const int n = static_cast<int>(r.mono.size());
            shortest =
                std::min(shortest, std::min(n - r.at, static_cast<int>(kRingSpans[k][1] * kRate)) -
                                       span.from);
        }
        if (shortest < 512) continue;
        span.length = shortest;
        span.points = 1024;
        while (span.points < 8192 && span.points * 2 <= shortest) span.points *= 2;
        for (const Reference& r : set.refs) {
            const int n = static_cast<int>(r.mono.size());
            const int s0 = r.at + span.from;
            const int s1 = std::min(n, r.at + static_cast<int>(kRingSpans[k][1] * kRate));
            const auto fine = fineSpectrum(r.mono, s0, s1, span.points);
            const auto prom = prominence(fine, span.points);
            span.top = std::max(span.top, *std::max_element(fine.begin(), fine.end()));
            if (span.prom.empty()) {
                span.prom.assign(prom.size(), -300.0);
                span.rank.assign(prom.size(), -300.0);
                span.edges = thirds(span.points, static_cast<int>(prom.size()));
            }
            const auto rank = ranked(prom, span.edges);
            for (size_t i = 0; i < prom.size(); ++i) {
                span.prom[i] = std::max(span.prom[i], prom[i]);
                span.rank[i] = std::max(span.rank[i], rank[i]);
            }
        }
        // The texture's: the spans from 60 ms on at their finest (the first of
        // them is a bell's clang and a hard stroke's bloom), each recording's
        // over the same length as the render's.
        span.textured = span.points == 8192 && kRingSpans[k][0] >= 0.06;
        if (span.textured) {
            const int lo = fineLow(span.points);
            const double binHz = kRate / span.points;
            const int count = static_cast<int>(span.edges.size()) - 1;
            span.textureFrom = count;
            span.textureTo = 0;
            for (int e = 0; e < count; ++e) {
                if ((lo + span.edges[e]) * binHz < 300.0 ||
                    (lo + span.edges[e + 1]) * binHz > 12000.0)
                    continue;
                span.textureFrom = std::min(span.textureFrom, e);
                span.textureTo = std::max(span.textureTo, e + 1);
            }
            for (Reference& r : set.refs) {
                const int s0 = r.at + span.from;
                const auto fine = fineSpectrum(r.mono, s0, s0 + span.length, span.points);
                r.texture.push_back(ranked(prominence(fine, span.points), span.edges));
            }
        }
        std::vector<double> wide = span.prom;
        for (size_t i = 0; i < wide.size(); ++i) {
            if (i > 0) wide[i] = std::max(wide[i], span.prom[i - 1]);
            if (i + 1 < wide.size()) wide[i] = std::max(wide[i], span.prom[i + 1]);
        }
        span.prom = wide;
        set.spans.push_back(span);
    }
    set.length =
        std::min(longest, static_cast<int>(std::max(6.0, spec.longest) * kRate)) + 4096 + 1024;
    return set;
}

// Mean squared dB difference over the first n values, each side floored
// `floorDb` below the reference's top so that what neither can hear does not
// count; with weights, one for each frame of `bands` values.
double mapDistance(const std::vector<double>& a, const std::vector<double>& b, size_t n, int bands,
                   double top, double floorDb, const std::vector<double>* weight) {
    double sum = 0.0, norm = 0.0;
    const double floor = top - floorDb;
    for (size_t i = 0; i < n; ++i) {
        const double w = weight ? (*weight)[i / bands] : 1.0;
        const double d = std::max(a[i], floor) - std::max(b[i], floor);
        sum += w * d * d;
        norm += w;
    }
    return sum / std::max(norm, 1e-9);
}

// A render measured as the set's recordings are, each part as long as the
// longest recording needs.
struct Rendered {
    int at = 0;
    std::vector<double> mono, hitMap, bodyMap, level, crest, crestLevel;
    FineSum fine;
    double attack[6] = {};
    std::map<int, std::array<double, 6>> sustain;  // by the window's length
    double tone[4] = {};
    double ring = 0.0, ringBin = 0.0;
    std::vector<std::vector<double>> texture;  // its ranked prominences, each textured span
    std::vector<double> tailMap;
    std::vector<double> attackMap, washMap;
    std::map<int, std::vector<double>> flutter;  // by how much of the sound it is over
};

Rendered measureRender(const Set& set, const Sound& y) {
    Rendered m;
    m.mono = monoOf(y);
    m.at = hitAt(m.mono);
    int hitFrames = 0, bodyFrames = 0, levelFrames = 0, fineFrames = 0, crestCount = 0;
    int tailFrames = 0, washFrames = 0;
    for (const Reference& r : set.refs) {
        tailFrames = std::max(tailFrames, r.tailFrames);
        washFrames = std::max(washFrames, r.washFrames);
        if (!r.flutter.empty() && !m.flutter.count(r.after))
            m.flutter[r.after] = flutterOf(m.mono, m.at, r.after, set.flutterBands);
        hitFrames = std::max(hitFrames, r.hitFrames);
        bodyFrames = std::max(bodyFrames, r.bodyFrames);
        levelFrames = std::max(levelFrames, r.levelFrames);
        fineFrames = std::max(fineFrames, r.fineFrames);
        crestCount = std::max(crestCount, r.crestCount);
        if (!m.sustain.count(r.sustain)) {
            std::array<double, 6> v{};
            stereoWindow(y, m.at + 2880, m.at + 2880 + r.sustain, 480, v.data());
            m.sustain[r.sustain] = v;
        }
    }
    m.hitMap = energyMap(m.mono, m.at - set.pre, hitFrames, set.hitBands);
    m.bodyMap = energyMap(m.mono, m.at - set.pre, bodyFrames, set.bodyBands);
    m.level = levels(m.mono, m.at - set.pre, levelFrames);
    m.fine = fineSums(m.mono, m.at + static_cast<int>(0.005 * kRate), fineFrames, 2048);
    crests(m.mono, m.at, crestCount, m.crest, m.crestLevel);
    stereoWindow(y, m.at, m.at + 1440, 96, m.attack);
    toneOf(m.mono, m.at, m.tone);
    if (tailFrames > 0) m.tailMap = energyMap(m.mono, m.at + kTailFrom, tailFrames, set.tailBands);
    m.attackMap = attackSpans(energyMap(m.mono, m.at - kAttackPre, kAttackFrames, set.attackBands),
                              set.attackBands.count);
    if (washFrames > 0) m.washMap = energyMap(m.mono, m.at + kWashFrom, washFrames, set.tailBands);
    for (const auto& span : set.spans) {
        const int s0 = m.at + span.from;
        const auto fine = fineSpectrum(m.mono, s0, s0 + span.length, span.points);
        const auto prom = prominence(fine, span.points);
        const Ring ring = ringOf(span, fine, prom, set.rankSlack);
        m.ring = std::max(m.ring, ring.gate);
        m.ringBin = std::max(m.ringBin, ring.bin);
        if (span.textured) m.texture.push_back(ranked(prom, span.edges));
    }
    return m;
}

// The render against one recording, as analyze.py's score has it but for
// the ring, which is the set's.
Score scoreAgainst(const Set& set, const Reference& ref, const Rendered& m) {
    Score s;
    const int hb = set.hitBands.count, bb = set.bodyBands.count;
    s.hit = std::sqrt(
        mapDistance(ref.hitMap, m.hitMap, ref.hitMap.size(), 1, ref.hitTop, 60.0, nullptr));
    (void)hb;
    s.body = std::sqrt(mapDistance(ref.bodyMap, m.bodyMap, ref.bodyMap.size(), bb, ref.bodyTop,
                                   70.0, &ref.bodyWeight));
    s.level = std::sqrt(mapDistance(ref.level, m.level, ref.level.size(), 1, ref.levelTop,
                                    kLevelFloor, &ref.levelWeight));
    {
        const int n = static_cast<int>(0.020 * kRate), k0 = static_cast<int>(0.001 * kRate);
        const int a0 = std::max(0, ref.at - k0), b0 = std::max(0, m.at - k0);
        const int count = std::min(ref.at + n - a0, m.at + n - b0);
        double ab = 0.0, aa = 0.0, bb2 = 0.0;
        for (int i = 0; i < count; ++i) {
            const double a = at(ref.mono, a0 + i), b = at(m.mono, b0 + i);
            ab += a * b;
            aa += a * a;
            bb2 += b * b;
        }
        s.wave = 10.0 * (1.0 - ab / std::sqrt(aa * bb2 + 1e-30));
    }
    const auto fine = fineOf(m.fine, ref.fineFrames);
    s.fine = std::sqrt(mapDistance(ref.fine, fine, fine.size(), 1, ref.fineTop, 60.0, nullptr));
    if (ref.crestCount > 0) {
        const double top = *std::max_element(ref.crestLevel.begin(), ref.crestLevel.end());
        double sum = 0.0;
        int n = 0;
        for (int w = 0; w < ref.crestCount; ++w)
            if (ref.crestLevel[w] > top - 30.0) {
                const double d = ref.crest[w] - m.crest[w];
                sum += d * d;
                ++n;
            }
        s.crest = n > 0 ? std::sqrt(sum / n) : 0.0;
    }
    {
        const auto& sustain = m.sustain.at(ref.sustain);
        double sum = 0.0, count = 0.0;
        for (int k = 0; k < 6; ++k) {
            const double d0 = ref.stereo[k] - m.attack[k], d1 = ref.stereo[6 + k] - sustain[k];
            const double w0 = ref.heard[k / 2], w1 = ref.heard[3 + k / 2];
            sum += w0 * d0 * d0 + w1 * d1 * d1;
            count += w0 + w1;
        }
        s.stereo = std::sqrt(sum / std::max(count, 1e-9));
    }
    s.ring = m.ring;
    s.ringBin = m.ringBin;
    {
        double sum = 0.0;
        int count = 0, k = 0;
        for (const Span& span : set.spans) {
            if (!span.textured) continue;
            const double d = textureOf(span, ref.texture[k], m.texture[k]);
            sum += d * d;
            ++count;
            ++k;
        }
        s.texture = count > 0 ? std::sqrt(sum / count) : 0.0;
    }
    if (ref.tailFrames > 0)
        s.tail = std::sqrt(mapDistance(ref.tailMap, m.tailMap, ref.tailMap.size(), 1, ref.tailTop,
                                       kTailFloor, nullptr));
    s.attack = std::sqrt(mapDistance(ref.attackMap, m.attackMap, ref.attackMap.size(), 1,
                                     ref.attackTop, kAttackFloor, nullptr));
    if (ref.washFrames > 0)
        s.wash = std::sqrt(mapDistance(ref.washMap, m.washMap, ref.washMap.size(), 1, ref.washTop,
                                       kWashFloor, nullptr));
    if (!ref.flutter.empty()) {
        const auto& mine = m.flutter.at(ref.after);
        double sum = 0.0;
        for (size_t k = 0; k < ref.flutter.size(); ++k) {
            const double d = 6.0 * (mine[k] - ref.flutter[k]);
            sum += d * d;
        }
        s.flutter = std::sqrt(sum / ref.flutter.size());
    }
    s.total = (s.hit + s.body + s.level + s.fine + s.crest + s.stereo) / 6.0 + s.ring;
    return s;
}

// --- evaluation ---------------------------------------------------------------------------------

struct Problem {
    const Spec* spec = nullptr;
    std::vector<Set> sets;
};

struct Result {
    std::vector<Score> each;  // by target: its recordings' mean
    std::vector<std::array<double, 4>> tone;
    double velocity = 0.0;  // how far the layers' differences lie from the recordings'
    double ownTone = 0.0;   // how far each layer's own tone lies from its recordings'
    double cost = 0.0;      // what the search minimizes
    Score mean;
};

Result evaluate(const Problem& p, E::Kit& kit, Context& c) {
    const Spec& spec = *p.spec;
    Result out;
    double wsum = 0.0;
    for (size_t i = 0; i < spec.targets.size(); ++i) {
        const Target& t = spec.targets[i];
        const Set& set = p.sets[i];
        const Sound y = render(c, kit, t.recipe, t.layer, t.open, set.length);
        const Rendered m = measureRender(set, y);
        Score s;
        for (const Reference& ref : set.refs)
            s.add(scoreAgainst(set, ref, m), 1.0 / set.refs.size());
        out.each.push_back(s);
        out.tone.push_back({m.tone[0], m.tone[1], m.tone[2], m.tone[3]});
        out.mean.add(s, t.weight);
        const double parts = spec.wHit + spec.wBody + spec.wLevel + spec.wFine + spec.wCrest +
                             spec.wStereo + spec.wTexture + spec.wTail + spec.wAttack + spec.wWash +
                             spec.wFlutter;
        out.cost +=
            t.weight * ((spec.wHit * s.hit + spec.wBody * s.body + spec.wLevel * s.level +
                         spec.wFine * s.fine + spec.wCrest * s.crest + spec.wStereo * s.stereo +
                         spec.wTexture * s.texture + spec.wTail * s.tail + spec.wAttack * s.attack +
                         spec.wWash * s.wash + spec.wFlutter * s.flutter) /
                            std::max(parts, 1e-9) +
                        spec.wRing * s.ring + spec.wWave * s.wave);
        wsum += t.weight;
    }
    // The velocity curves: each layer's tone against its articulation's
    // hardest layer's, the render's differences beside the recordings'.
    double sum = 0.0;
    int n = 0;
    for (size_t i = 0; i < spec.targets.size(); ++i) {
        size_t top = i;
        for (size_t j = 0; j < spec.targets.size(); ++j)
            if (spec.targets[j].recipe == spec.targets[i].recipe &&
                spec.targets[j].layer > spec.targets[top].layer)
                top = j;
        if (top == i) continue;
        for (int k = 0; k < 4; ++k) {
            const double d =
                (out.tone[i][k] - out.tone[top][k]) - (p.sets[i].tone[k] - p.sets[top].tone[k]);
            sum += d * d;
            ++n;
        }
    }
    out.velocity = n > 0 ? std::sqrt(sum / n) : 0.0;
    // The same measures, each layer's own against its recordings': what a
    // fit of one layer alone still holds to.
    double own = 0.0;
    for (size_t i = 0; i < spec.targets.size(); ++i)
        for (int k = 0; k < 4; ++k) {
            const double d = out.tone[i][k] - p.sets[i].tone[k];
            own += d * d;
        }
    out.ownTone = spec.targets.empty() ? 0.0 : std::sqrt(own / (4.0 * spec.targets.size()));
    Score mean;
    mean.add(out.mean, 1.0 / std::max(wsum, 1e-9));
    out.mean = mean;
    out.cost =
        out.cost / std::max(wsum, 1e-9) + spec.wVelocity * out.velocity + spec.wTone * out.ownTone;
    if (!std::isfinite(out.cost)) out.cost = 1e9;
    return out;
}

void report(const Problem& p, E::Kit& kit, Context& c) {
    const Result r = evaluate(p, kit, c);
    std::printf(
        "cost %.4f  total %.3f  (hit %.2f, body %.2f, level %.2f, wave %.2f, fine %.2f, "
        "crest %.2f, stereo %.2f, ring %.2f; velocity %.2f, tone %.2f; texture %.2f, tail %.2f, "
        "ring by bins %.2f; attack %.2f, wash %.2f, flutter %.2f)\n",
        r.cost, r.mean.total, r.mean.hit, r.mean.body, r.mean.level, r.mean.wave, r.mean.fine,
        r.mean.crest, r.mean.stereo, r.mean.ring, r.velocity, r.ownTone, r.mean.texture,
        r.mean.tail, r.mean.ringBin, r.mean.attack, r.mean.wash, r.mean.flutter);
    for (size_t i = 0; i < r.each.size(); ++i) {
        const Target& t = p.spec->targets[i];
        const Score& s = r.each[i];
        std::printf(
            "ROW r%d l%d hits %zu total %.3f hit %.2f body %.2f level %.2f wave %.2f fine "
            "%.2f crest %.2f stereo %.2f ring %.2f texture %.2f tail %.2f ringbin %.2f attack "
            "%.2f wash %.2f flutter %.2f\n",
            t.recipe, t.layer, t.hits.size(), s.total, s.hit, s.body, s.level, s.wave, s.fine,
            s.crest, s.stereo, s.ring, s.texture, s.tail, s.ringBin, s.attack, s.wash, s.flutter);
    }
    // A partial the contact's pulse hardly reaches. The pulse is a raised
    // cosine; past its main lobe (2 / its length) it has nulls, and a partial
    // fitted through one carries an amount tens of dB too large, which any
    // other pulse length (the stick, another rate) lets loose.
    for (size_t i = 0; i < r.each.size(); ++i) {
        const Target& t = p.spec->targets[i];
        const E::Model& m = kit.model[kit.recipe[t.recipe].object];
        const E::Layer& l = kit.recipe[t.recipe].layer[t.layer];
        const int length = std::max(1, static_cast<int>(std::lround(l.contact * 0.001 * kRate)));
        for (int j = 0; j < m.modes; ++j) {
            if (l.mode[j] <= -119.0) continue;
            std::complex<double> sum = 0.0;
            for (int n = 0; n < length; ++n)
                sum += (1.0 - std::cos(2.0 * kPi * (n + 0.5) / length)) / length *
                       std::polar(1.0, -2.0 * kPi * m.hz[j] * n / kRate);
            const double db = 20.0 * std::log10(std::abs(sum) + 1e-12);
            if (db < -12.0)
                std::printf(
                    "NULL r%d l%d mode %d (%.0f Hz, %.1f dB): the %.3f ms contact leaves it "
                    "%.0f dB down; no longer than %.3f ms\n",
                    t.recipe, t.layer, j, m.hz[j], l.mode[j], l.contact, -db, 1000.0 / m.hz[j]);
        }
    }
    // What the velocity term compares: the hit's and the body's tilt, the
    // crest and the centroid (six times its octaves), render beside recordings.
    for (size_t i = 0; i < r.each.size(); ++i) {
        const Target& t = p.spec->targets[i];
        std::printf("TONE r%d l%d render %.2f %.2f %.2f %.2f recordings %.2f %.2f %.2f %.2f\n",
                    t.recipe, t.layer, r.tone[i][0], r.tone[i][1], r.tone[i][2], r.tone[i][3],
                    p.sets[i].tone[0], p.sets[i].tone[1], p.sets[i].tone[2], p.sets[i].tone[3]);
    }
}

// --- seeding
// ---------------------------------------------------------------------------------------
//
// Before the search, the bands' amounts and decays and the modes' amounts are
// set from the recordings directly. Each band's level over time, in the mean
// of a layer's recordings, is matched by the band's own two decaying parts
// through its swell: a small search of its own, with the engine's envelope
// worked out in closed form and its level calibrated against a real render,
// which also holds everything that is not being seeded (the background).

constexpr int kSeedSize = 1024, kSeedHop = 96, kSeedPre = 1920, kSeedTick = 16;

// Nelder and Mead's simplex search from x, its first steps `step`.
std::vector<double> nelderMead(const std::function<double(const std::vector<double>&)>& f,
                               std::vector<double> x, double step, int iterations) {
    const int n = static_cast<int>(x.size());
    std::vector<std::vector<double>> p(n + 1, x);
    std::vector<double> v(n + 1);
    for (int i = 0; i < n; ++i) p[i + 1][i] += step;
    for (int i = 0; i <= n; ++i) v[i] = f(p[i]);
    for (int it = 0; it < iterations; ++it) {
        int lo = 0, hi = 0, next = 0;
        for (int i = 0; i <= n; ++i) {
            if (v[i] < v[lo]) lo = i;
            if (v[i] > v[hi]) hi = i;
        }
        next = lo;
        for (int i = 0; i <= n; ++i)
            if (i != hi && v[i] > v[next]) next = i;
        if (std::abs(v[hi] - v[lo]) < 1e-9 * (std::abs(v[lo]) + 1e-9)) break;
        std::vector<double> mid(n, 0.0);
        for (int i = 0; i <= n; ++i)
            if (i != hi)
                for (int k = 0; k < n; ++k) mid[k] += p[i][k] / n;
        const auto along = [&](double t) {
            std::vector<double> q(n);
            for (int k = 0; k < n; ++k) q[k] = mid[k] + t * (p[hi][k] - mid[k]);
            return q;
        };
        auto q = along(-1.0);
        double fq = f(q);
        if (fq < v[lo]) {
            auto q2 = along(-2.0);
            const double f2 = f(q2);
            if (f2 < fq) {
                q = q2;
                fq = f2;
            }
        } else if (fq >= v[next]) {
            auto q2 = along(fq < v[hi] ? -0.5 : 0.5);
            const double f2 = f(q2);
            if (f2 < std::min(fq, v[hi])) {
                q = q2;
                fq = f2;
            } else {
                for (int i = 0; i <= n; ++i) {
                    if (i == lo) continue;
                    for (int k = 0; k < n; ++k) p[i][k] = p[lo][k] + 0.5 * (p[i][k] - p[lo][k]);
                    v[i] = f(p[i]);
                }
                continue;
            }
        }
        p[hi] = q;
        v[hi] = fq;
    }
    int lo = 0;
    for (int i = 0; i <= n; ++i)
        if (v[i] < v[lo]) lo = i;
    return p[lo];
}

// The power of mono x in each of the grid's slots, frame by frame from
// kSeedPre before `hit`: frames x slots.
std::vector<double> gridPower(const std::vector<double>& x, int hit, int frames,
                              const std::vector<int>& lo, const std::vector<int>& hi,
                              int size = kSeedSize, int hop = kSeedHop) {
    const int slots = static_cast<int>(lo.size());
    std::vector<double> out(static_cast<size_t>(frames) * slots), buf(size);
    Spectrum spec;
    for (int f = 0; f < frames; ++f) {
        const int start = hit - kSeedPre + f * hop - size / 2;
        for (int i = 0; i < size; ++i)
            buf[i] = at(x, start + i) * (0.5 - 0.5 * std::cos(2.0 * kPi * (i + 0.5) / size));
        fft(buf, spec);
        for (int s = 0; s < slots; ++s) {
            double e = 0.0;
            for (int j = lo[s]; j < hi[s]; ++j) e += std::norm(spec[j]);
            out[static_cast<size_t>(f) * slots + s] = e;
        }
    }
    return out;
}

// The mean of a set's recordings' grid powers: the frames at least half of
// them reach.
std::vector<double> meanPower(const Set& set, const std::vector<int>& lo,
                              const std::vector<int>& hi, int& frames, int size = kSeedSize,
                              int hop = kSeedHop, double longest = 6.0) {
    const int slots = static_cast<int>(lo.size());
    std::vector<int> each;
    for (const Reference& r : set.refs)
        each.push_back(std::min((static_cast<int>(r.mono.size()) - r.at + kSeedPre) / hop,
                                static_cast<int>(longest * kRate) / hop));
    std::vector<int> sorted = each;
    std::sort(sorted.begin(), sorted.end());
    frames = sorted[sorted.size() / 2];
    std::vector<double> sum(static_cast<size_t>(frames) * slots, 0.0);
    std::vector<int> count(frames, 0);
    for (size_t h = 0; h < set.refs.size(); ++h) {
        const int n = std::min(frames, each[h]);
        const auto p = gridPower(set.refs[h].mono, set.refs[h].at, n, lo, hi, size, hop);
        for (int f = 0; f < n; ++f) {
            ++count[f];
            for (int s = 0; s < slots; ++s)
                sum[static_cast<size_t>(f) * slots + s] += p[static_cast<size_t>(f) * slots + s];
        }
    }
    for (int f = 0; f < frames; ++f)
        for (int s = 0; s < slots; ++s)
            sum[static_cast<size_t>(f) * slots + s] /= std::max(1, count[f]);
    return sum;
}

// A band's part as the engine plays one unit of it: its level at each
// tick's end, for its decay (ms) and its swell (ticks).
std::vector<double> unitPart(double ms, int swell, int ticks) {
    std::vector<double> u(ticks);
    const double keep = std::exp(-(kSeedTick / kRate) * 1000.0 / std::max(ms, 0.05));
    double state = 0.0;
    for (int n = 0; n < ticks; ++n) {
        state = (state + E::swellAt(n + 1, swell) - E::swellAt(n, swell)) * keep;
        u[n] = state;
    }
    return u;
}

// One layer's band in the seeding.
struct SeedBand {
    std::vector<double> ref, background;  // power, by frame
    std::vector<double> weight;           // by frame; 0 where the recording says nothing
    std::vector<char> quiet;              // the recording is under its noise there
    double floor = 0.0, gain = 1.0;
    double least = 0.0;  // 60 dB under the whole sound's loudest frame
    int swellFast = 0, swellSlow = 0;
    double fastMost = 40.0, slowMost = 40.0;  // dB: the most each part may be
    std::vector<double> a, b, c;  // the two parts' squares and product through the frames' windows
};

// a, b and c for a band's decays: the sums over each frame's window of the
// fast part squared, the two parts' product, and the slow part squared.
void throughWindows(SeedBand& s, double fastMs, double slowMs, int frames, int renderHit) {
    const int ticks = (frames * kSeedHop + kSeedSize) / kSeedTick + 4;
    const auto uf = unitPart(fastMs, s.swellFast, ticks), us = unitPart(slowMs, s.swellSlow, ticks);
    std::vector<double> ff(ticks), fs(ticks), ss(ticks);
    for (int n = 0; n < ticks; ++n) {
        const double f0 = n > 0 ? uf[n - 1] : 0.0, f1 = uf[n], s0 = n > 0 ? us[n - 1] : 0.0,
                     s1 = us[n];
        ff[n] = (f0 * f0 + f0 * f1 + f1 * f1) / 3.0;
        ss[n] = (s0 * s0 + s0 * s1 + s1 * s1) / 3.0;
        fs[n] = (f0 * s0 + f1 * s1) / 3.0 + (f0 * s1 + f1 * s0) / 6.0;
    }
    static const std::vector<double> window = [] {
        std::vector<double> w(kSeedSize / kSeedTick);
        for (size_t i = 0; i < w.size(); ++i) {
            const double h = 0.5 - 0.5 * std::cos(2.0 * kPi * (i * kSeedTick + 8.5) / kSeedSize);
            w[i] = h * h;
        }
        return w;
    }();
    s.a.assign(frames, 0.0);
    s.b.assign(frames, 0.0);
    s.c.assign(frames, 0.0);
    for (int k = 0; k < frames; ++k) {
        if (s.weight[k] <= 0.0 && !s.quiet[k]) continue;
        const int first = floorDiv(renderHit - kSeedPre + k * kSeedHop - kSeedSize / 2, kSeedTick);
        for (int i = 0; i < static_cast<int>(window.size()); ++i) {
            const int n = first + i;
            if (n < 0 || n >= ticks) continue;
            s.a[k] += window[i] * ff[n];
            s.b[k] += window[i] * fs[n];
            s.c[k] += window[i] * ss[n];
        }
    }
}

// How far the band lies from the recordings with amounts f and s (gains).
double seedCost(const SeedBand& sb, double f, double s) {
    double sum = 0.0;
    for (size_t k = 0; k < sb.ref.size(); ++k) {
        if (sb.weight[k] <= 0.0 && !sb.quiet[k]) continue;
        const double sim = sb.gain * (f * f * sb.a[k] + 2.0 * f * s * sb.b[k] + s * s * sb.c[k]) +
                           sb.background[k];
        if (sb.quiet[k]) {
            // Under the recording's noise: only ringing on past it counts.
            const double d =
                10.0 * std::log10((sim + 1e-30) / (std::max(4.0 * sb.floor, sb.least) + 1e-30));
            if (d > 0.0) sum += 0.3 * d * d / (1.0 + k * kSeedHop / kRate / 0.3);
            continue;
        }
        // As the score has it: what lies 60 dB under the sound's loudest does not count.
        const double d = 10.0 * std::log10((std::max(sim, sb.least) + 1e-30) /
                                           (std::max(sb.ref[k], sb.least) + 1e-30));
        sum += sb.weight[k] * d * d;
    }
    return sum;
}

// The best amounts (dB) for the band as it stands, from (f, s), and their cost.
double seedAmounts(const SeedBand& sb, double& fdb, double& sdb) {
    const auto cost = [&](const std::vector<double>& x) {
        const double f = std::clamp(x[0], -110.0, std::max(sb.fastMost, -109.0));
        const double s = std::clamp(x[1], -110.0, std::max(sb.slowMost, -109.0));
        return seedCost(sb, std::pow(10.0, f / 20.0), std::pow(10.0, s / 20.0));
    };
    double best = 1e300;
    std::vector<double> bestX{fdb, sdb};
    for (const double start : {0.0, 12.0, -12.0}) {
        const auto x = nelderMead(cost,
                                  {std::clamp(fdb + start, -100.0, sb.fastMost - 1.0),
                                   std::clamp(sdb - start, -100.0, sb.slowMost - 1.0)},
                                  4.0, 80);
        const double v = cost(x);
        if (v < best) {
            best = v;
            bestX = x;
        }
    }
    fdb = std::clamp(bestX[0], -110.0, std::max(sb.fastMost, -109.0));
    sdb = std::clamp(bestX[1], -110.0, std::max(sb.slowMost, -109.0));
    return best;
}

struct SeedOptions {
    int rounds = 4, modeRounds = 3, threads = 8;
    double step = 0.6;
    bool taus = true, modes = true, blooms = true, verbose = false;
    std::string parts = "012";
};

void parallel(int count, int threads, const std::function<void(int, int)>& work) {
    std::atomic<int> next{0};
    std::vector<std::thread> pool;
    for (int t = 0; t < threads; ++t)
        pool.emplace_back([&, t] {
            for (int k; (k = next++) < count;) work(k, t);
        });
    for (auto& th : pool) th.join();
}

void seed(Spec& spec, const Problem& p, const SeedOptions& opt) {
    E::Kit& kit = spec.kit;
    const int o = kit.recipe[spec.targets[0].recipe].object;
    for (const Target& t : spec.targets)
        if (kit.recipe[t.recipe].object != o) {
            std::fprintf(stderr, "seed: the targets must all be one piece's\n");
            std::exit(1);
        }
    E::Model& m = kit.model[o];
    const int targets = static_cast<int>(spec.targets.size());
    // The bands seeded: those of the parts asked for that sound in a target,
    // in order of frequency, each with the bins up to half way to the next.
    std::vector<int> slotBand;
    for (int b = 0; b < m.bands; ++b) {
        if (opt.parts.find(static_cast<char>('0' + m.part[b])) == std::string::npos) continue;
        bool used = false;
        for (const Target& t : spec.targets) {
            const E::Layer& l = kit.recipe[t.recipe].layer[t.layer];
            if (l.fast[b] >= kSilent || l.slow[b] >= kSilent) used = true;
        }
        if (used) slotBand.push_back(b);
    }
    std::sort(slotBand.begin(), slotBand.end(),
              [&](int a, int b) { return m.bandHz[a] < m.bandHz[b]; });
    const int slots = static_cast<int>(slotBand.size());
    std::vector<int> lo(slots), hi(slots);
    std::vector<char> mute(E::kBands, 0);
    const double binHz = kRate / kSeedSize;
    for (int s = 0; s < slots; ++s) {
        const double hz = m.bandHz[slotBand[s]];
        const double below = s > 0
                                 ? std::sqrt(hz * m.bandHz[slotBand[s - 1]])
                                 : hz / std::sqrt(s + 1 < slots ? m.bandHz[slotBand[1]] / hz : 1.3);
        const double above = s + 1 < slots
                                 ? std::sqrt(hz * m.bandHz[slotBand[s + 1]])
                                 : hz * std::sqrt(s > 0 ? hz / m.bandHz[slotBand[s - 1]] : 1.3);
        lo[s] = std::max(1, static_cast<int>(std::lround(below / binHz)));
        hi[s] = std::min(kSeedSize / 2,
                         std::max(lo[s] + 1, static_cast<int>(std::lround(above / binHz))));
        if (s > 0 && lo[s] < hi[s - 1]) lo[s] = hi[s - 1];
        if (hi[s] <= lo[s]) hi[s] = lo[s] + 1;
        mute[slotBand[s]] = 1;
    }
    // The recordings: each target's mean power in the grid, and in the modes.
    std::vector<int> frames(targets);
    std::vector<std::vector<double>> refPower(targets);
    std::vector<std::vector<SeedBand>> band(targets, std::vector<SeedBand>(slots));
    for (int t = 0; t < targets; ++t) {
        refPower[t] = meanPower(p.sets[t], lo, hi, frames[t]);
        int wholeFrames = 0;
        const auto whole = meanPower(p.sets[t], {1}, {kSeedSize / 2}, wholeFrames);
        const double least = 1e-6 * *std::max_element(whole.begin(), whole.end());
        for (int s = 0; s < slots; ++s) {
            SeedBand& sb = band[t][s];
            sb.ref.resize(frames[t]);
            for (int k = 0; k < frames[t]; ++k)
                sb.ref[k] = refPower[t][static_cast<size_t>(k) * slots + s];
            // The recording's noise: its quietest stretch of ten frames.
            double peak = 0.0, quietest = 1e300;
            for (int k = 0; k < frames[t]; ++k) peak = std::max(peak, sb.ref[k]);
            for (int k = 0; k + 10 <= frames[t]; k += 5) {
                double mean = 0.0;
                for (int i = 0; i < 10; ++i) mean += sb.ref[k + i] / 10.0;
                quietest = std::min(quietest, mean);
            }
            sb.floor = std::max(quietest, peak * 1e-7);
            sb.least = least;
            sb.weight.assign(frames[t], 0.0);
            sb.quiet.assign(frames[t], 0);
            const int first = (kSeedPre - 288) / kSeedHop;
            for (int k = first; k < frames[t]; ++k) {
                const double sec = (k * kSeedHop - kSeedPre) / kRate;
                if (sb.ref[k] > 4.0 * sb.floor && sb.ref[k] > peak * 1e-6)
                    sb.weight[k] = 1.0 / (1.0 + std::max(sec, 0.0) / 0.3);
                else
                    sb.quiet[k] = 1;
            }
        }
    }
    // The modes' own narrow slots: 11.7 Hz bins, 10 ms apart.
    const int modeSize = 8192, modeHop = 480;
    std::vector<int> mlo(m.modes), mhi(m.modes);
    {
        const double bin = kRate / modeSize;
        double bendTop = 0.0;
        for (const Target& t : spec.targets)
            bendTop = std::max(bendTop, kit.recipe[t.recipe].layer[t.layer].bend);
        for (int j = 0; j < m.modes; ++j) {
            const double up = m.hz[j] * std::pow(2.0, 0.6 * bendTop * m.glide[j] / 12.0);
            mlo[j] = std::max(1, static_cast<int>(std::floor(m.hz[j] / bin - 1.2)));
            mhi[j] = static_cast<int>(std::ceil(up / bin + 1.2)) + 1;
        }
        for (int j = 0; j < m.modes; ++j)
            for (int i = 0; i < m.modes; ++i) {
                if (i == j || m.hz[i] <= m.hz[j]) continue;
                const int midBin = static_cast<int>(0.5 * (m.hz[i] + m.hz[j]) / bin);
                if (mhi[j] > midBin + 1 && mlo[i] <= mhi[j])
                    mhi[j] = std::max(mlo[j] + 1, midBin + 1);
            }
    }
    std::vector<double> firstMs(E::kModes);
    for (int j = 0; j < E::kModes; ++j) firstMs[j] = m.ms[j];
    std::vector<int> modeFrames(targets);
    std::vector<std::vector<double>> refModes(targets);
    if (opt.modes && m.modes > 0)
        for (int t = 0; t < targets; ++t)
            refModes[t] = meanPower(p.sets[t], mlo, mhi, modeFrames[t], modeSize, modeHop, 3.0);

    std::vector<Context> contexts(std::max(opt.threads, 1));
    std::vector<int> renderHit(targets, 0);
    const auto decayOf = [&](const Target& t, int b, bool slow) -> double& {
        if (o != E::kHat) return slow ? m.slowMs[b] : m.fastMs[b];
        const int step =
            std::clamp(static_cast<int>(std::lround(t.open * (E::kSteps - 1))), 0, E::kSteps - 1);
        return slow ? kit.hatSlow[step * E::kBands + b] : kit.hatFast[step * E::kBands + b];
    };
    const double tickMs = 1000.0 * kSeedTick / kRate;
    for (int round = 0; round < opt.modeRounds + opt.rounds; ++round) {
        // The modes first, by themselves: a drum's low end is theirs, and
        // a band set to stand in for them would leak into every other.
        const bool bandsNow = round >= opt.modeRounds && slots > 0;
        // The kit as it stands, rendered whole and without the seeded bands.
        // The kit as it stands, rendered whole; then, for each seeded band,
        // without it (its background: the modes, the other bands and what
        // they leak into its slot) and it alone (the level a unit plays at).
        std::vector<std::vector<double>> fullModes(targets);
        parallel(targets, opt.threads, [&](int t, int thread) {
            const Target& tg = spec.targets[t];
            E::Kit copy = kit;
            const int length = frames[t] * kSeedHop + kSeedSize + 4096;
            const auto mono =
                monoOf(render(contexts[thread], copy, tg.recipe, tg.layer, tg.open, length));
            renderHit[t] = hitAt(mono);
            if (opt.modes && m.modes > 0)
                fullModes[t] =
                    gridPower(mono, renderHit[t], modeFrames[t], mlo, mhi, modeSize, modeHop);
        });
        double worst = 0.0, total = 0.0;
        if (bandsNow) {
            parallel(targets * slots, opt.threads, [&](int job, int thread) {
                const int t = job / slots, sl = job % slots, b = slotBand[sl];
                const Target& tg = spec.targets[t];
                E::Kit copy = kit;
                const E::Layer& l = kit.recipe[tg.recipe].layer[tg.layer];
                const int length = frames[t] * kSeedHop + kSeedSize + 4096;
                std::vector<char> one(E::kBands, 0);
                one[b] = 1;
                const std::vector<int> slo{lo[sl]}, shi{hi[sl]};
                SeedBand& sb = band[t][sl];
                sb.background = gridPower(monoOf(render(contexts[thread], copy, tg.recipe, tg.layer,
                                                        tg.open, length, &one)),
                                          renderHit[t], frames[t], slo, shi);
                const auto own = gridPower(monoOf(render(contexts[thread], copy, tg.recipe,
                                                         tg.layer, tg.open, length, &one, true)),
                                           renderHit[t], frames[t], slo, shi);
                sb.swellFast = static_cast<int>(std::lround(l.bloomFast[m.part[b]] / tickMs));
                sb.swellSlow = static_cast<int>(std::lround(l.bloomSlow[m.part[b]] / tickMs));
                throughWindows(sb, decayOf(tg, b, false), decayOf(tg, b, true), frames[t],
                               renderHit[t]);
                const double f = std::pow(10.0, l.fast[b] / 20.0),
                             sw = std::pow(10.0, l.slow[b] / 20.0);
                double num = 0.0, den = 0.0;
                for (int k = 0; k < frames[t]; ++k) {
                    if (sb.weight[k] <= 0.0) continue;
                    num += sb.weight[k] * own[k];
                    den += sb.weight[k] *
                           (f * f * sb.a[k] + 2.0 * f * sw * sb.b[k] + sw * sw * sb.c[k]);
                }
                if (den > 1e-30 && num > 0.0) sb.gain = num / den;
                // No part may play louder by itself than four times the recordings' loudest.
                double peak = 0.0, topA = 1e-30, topC = 1e-30;
                for (int k = 0; k < frames[t]; ++k) {
                    peak = std::max(peak, sb.ref[k]);
                    topA = std::max(topA, sb.a[k]);
                    topC = std::max(topC, sb.c[k]);
                }
                sb.fastMost = 10.0 * std::log10(4.0 * peak / (sb.gain * topA) + 1e-30);
                sb.slowMost = 10.0 * std::log10(4.0 * peak / (sb.gain * topC) + 1e-30);
            });
            // The swells: each layer's and part's from a grid, the part's
            // bands' amounts refitted for each.
            if (opt.blooms && round < opt.modeRounds + 2) {
                const double grid[] = {0.0,  1.0,  2.0,   4.0,   8.0,  15.0,
                                       30.0, 60.0, 120.0, 220.0, 400.0};
                struct Job {
                    int t, part;
                };
                std::vector<Job> jobs;
                for (int t = 0; t < targets; ++t)
                    for (int g = 0; g < E::kParts; ++g) jobs.push_back({t, g});
                parallel(static_cast<int>(jobs.size()), opt.threads, [&](int job, int) {
                    const int t = jobs[job].t, g = jobs[job].part;
                    E::Layer& l = kit.recipe[spec.targets[t].recipe].layer[spec.targets[t].layer];
                    std::vector<int> mine;
                    for (int s = 0; s < slots; ++s)
                        if (m.part[slotBand[s]] == g) mine.push_back(s);
                    if (mine.empty()) return;
                    double best = 1e300, bestFast = l.bloomFast[g], bestSlow = l.bloomSlow[g];
                    for (const double fast : grid)
                        for (const double slow : grid) {
                            if (slow < fast) continue;
                            double sum = 0.0;
                            for (int s : mine) {
                                SeedBand sb = band[t][s];
                                const int b = slotBand[s];
                                sb.swellFast = static_cast<int>(std::lround(fast / tickMs));
                                sb.swellSlow = static_cast<int>(std::lround(slow / tickMs));
                                throughWindows(sb, decayOf(spec.targets[t], b, false),
                                               decayOf(spec.targets[t], b, true), frames[t],
                                               renderHit[t]);
                                double fdb = l.fast[b], sdb = l.slow[b];
                                sum += seedAmounts(sb, fdb, sdb);
                            }
                            if (sum < best * 0.98) {
                                best = sum;
                                bestFast = fast;
                                bestSlow = slow;
                            }
                        }
                    l.bloomFast[g] = bestFast;
                    l.bloomSlow[g] = bestSlow;
                    for (int s : mine) {
                        band[t][s].swellFast = static_cast<int>(std::lround(bestFast / tickMs));
                        band[t][s].swellSlow = static_cast<int>(std::lround(bestSlow / tickMs));
                    }
                });
            }
            // Each band: its decays (for all the layers that share them) and
            // each layer's amounts.
            std::vector<double> costs(slots, 0.0);
            parallel(slots, opt.threads, [&](int s, int) {
                const int b = slotBand[s];
                // The targets by the decays they share: the hi-hat's steps each have their own.
                std::map<int, std::vector<int>> groups;
                for (int t = 0; t < targets; ++t)
                    groups[o == E::kHat ? static_cast<int>(
                                              std::lround(spec.targets[t].open * (E::kSteps - 1)))
                                        : 0]
                        .push_back(t);
                for (auto& [step, members] : groups) {
                    (void)step;
                    double& fastMs = decayOf(spec.targets[members[0]], b, false);
                    double& slowMs = decayOf(spec.targets[members[0]], b, true);
                    const auto fitAll = [&](double fms, double sms, bool keep) {
                        double sum = 0.0;
                        for (int t : members) {
                            SeedBand sb = band[t][s];
                            throughWindows(sb, fms, sms, frames[t], renderHit[t]);
                            E::Layer& l =
                                kit.recipe[spec.targets[t].recipe].layer[spec.targets[t].layer];
                            if (l.fast[b] < kSilent && l.slow[b] < kSilent) continue;
                            double fdb = l.fast[b], sdb = l.slow[b];
                            sum += spec.targets[t].weight * seedAmounts(sb, fdb, sdb);
                            if (keep) {
                                // Part of the way: the bands leak into each other, and
                                // all move at once.
                                l.fast[b] += opt.step * (fdb - l.fast[b]);
                                l.slow[b] += opt.step * (sdb - l.slow[b]);
                            }
                        }
                        return sum;
                    };
                    if (opt.taus) {
                        const auto cost = [&](const std::vector<double>& x) {
                            const double sms = std::clamp(std::exp(x[1]), 3.0, 9000.0);
                            const double fms = std::clamp(std::exp(x[0]), 0.4, 0.7 * sms);
                            return fitAll(fms, sms, false);
                        };
                        const auto x =
                            nelderMead(cost, {std::log(fastMs), std::log(slowMs)}, 0.5, 60);
                        const double sms = std::clamp(std::exp(x[1]), 3.0, 9000.0);
                        const double fms = std::clamp(std::exp(x[0]), 0.4, 0.7 * sms);
                        slowMs *= std::pow(sms / slowMs, opt.step);
                        fastMs *= std::pow(fms / fastMs, opt.step);
                    }
                    costs[s] += fitAll(fastMs, slowMs, true);
                }
            });
            for (int s = 0; s < slots; ++s) {
                total += costs[s];
                worst = std::max(worst, costs[s]);
            }
        }
        // The modes: each one's amount from its level through its ring, and
        // its ring from its level's slope there.
        if (opt.modes && m.modes > 0) {
            for (int j = 0; j < m.modes; ++j) {
                double slopeSum = 0.0, slopeWeight = 0.0;
                for (int t = 0; t < targets; ++t) {
                    E::Layer& l = kit.recipe[spec.targets[t].recipe].layer[spec.targets[t].layer];
                    if (l.mode[j] < kSilent) continue;
                    const int first = (kSeedPre + 960) / modeHop;
                    const int last = std::min(
                        modeFrames[t], first + std::max(6, static_cast<int>(3.0 * m.ms[j] * 0.001 *
                                                                            kRate / modeHop)));
                    double peak = 0.0;
                    for (int k = first; k < last; ++k)
                        peak = std::max(peak, refModes[t][static_cast<size_t>(k) * m.modes + j]);
                    double diff = 0.0, norm = 0.0, sx = 0.0, sy = 0.0, sz = 0.0, sxx = 0.0,
                           sxy = 0.0, sxz = 0.0;
                    int n = 0;
                    for (int k = first; k < last; ++k) {
                        const double a = refModes[t][static_cast<size_t>(k) * m.modes + j];
                        const double b = fullModes[t][static_cast<size_t>(k) * m.modes + j];
                        if (a < peak * 3e-4) break;
                        const double da = 10.0 * std::log10(a + 1e-30),
                                     db = 10.0 * std::log10(b + 1e-30);
                        diff += da - db;
                        norm += 1.0;
                        const double x = k * modeHop / kRate;
                        sx += x;
                        sy += da;
                        sz += db;
                        sxx += x * x;
                        sxy += x * da;
                        sxz += x * db;
                        ++n;
                    }
                    if (n < 3) continue;
                    l.mode[j] = std::clamp(l.mode[j] + 0.8 * diff / norm, -110.0, 40.0);
                    const double den = n * sxx - sx * sx;
                    const double slopeRef = (n * sxy - sx * sy) / den,
                                 slopeRen = (n * sxz - sx * sz) / den;
                    if (n >= 6 && slopeRef < -1.0 && slopeRen < -1.0) {
                        slopeSum += spec.targets[t].weight *
                                    std::log(std::clamp(slopeRen / slopeRef, 0.5, 2.0));
                        slopeWeight += spec.targets[t].weight;
                    }
                }
                // A ring stays within an octave of where it started: a mode
                // shortened to follow a slot's noise would be a click.
                if (opt.taus && slopeWeight > 0.0)
                    m.ms[j] = std::clamp(m.ms[j] * std::exp(0.7 * slopeSum / slopeWeight),
                                         std::max(0.5 * firstMs[j], 20.0), 2.0 * firstMs[j]);
            }
        }
        std::fprintf(stderr, "seed round %d: %d bands, cost %.2f (worst band %.2f)\n", round + 1,
                     slots, total, worst);
        if (opt.verbose && round + 1 == opt.modeRounds + opt.rounds) {
            for (int t = 0; t < targets; ++t) {
                const E::Layer& l = kit.recipe[spec.targets[t].recipe].layer[spec.targets[t].layer];
                std::fprintf(stderr, "target %d: hit %d  blooms", t, renderHit[t]);
                for (int g = 0; g < E::kParts; ++g)
                    std::fprintf(stderr, " %.0f/%.0f", l.bloomFast[g], l.bloomSlow[g]);
                std::fprintf(stderr, "\n");
                for (int s = 0; s < slots; ++s) {
                    const int b = slotBand[s];
                    std::fprintf(stderr,
                                 "  band %2d %7.0f Hz bins %d-%d fast %6.1f dB %7.1f ms  slow "
                                 "%6.1f dB %7.1f ms  gain %.3g floor %.3g\n",
                                 b, m.bandHz[b], lo[s], hi[s], l.fast[b],
                                 decayOf(spec.targets[t], b, false), l.slow[b],
                                 decayOf(spec.targets[t], b, true), band[t][s].gain,
                                 band[t][s].floor);
                }
                for (int j = 0; j < m.modes; ++j)
                    std::fprintf(stderr, "  mode %2d %7.1f Hz bins %d-%d  %6.1f dB %7.1f ms\n", j,
                                 m.hz[j], mlo[j], mhi[j], l.mode[j], m.ms[j]);
            }
        }
    }
}

// --- the plate's seeding ------------------------------------------------------------------------
//
// Before the search, what each band gives a plate's piece from 0.3 s after
// the stroke is shared between its drive into the plate and its slow noise
// by how the recordings sound there: a third of an octave whose partials
// stand apart (its prominences spread 8 dB or more) is the plate's, one
// that is smooth (3 dB or less) is noise. Then both are moved, a few rounds,
// until the render's level in the band is the recordings' mean. A band's
// fast noise that lasts (100 ms or more) is slow noise here. A band the
// recordings hold 45 dB under their loudest is their floor, and left as it
// is; no amount moves more than 45 dB.

// The mean power of mono x from `from` to `to` in each of the bins' ranges.
std::vector<double> rangePower(const std::vector<double>& x, int from, int to,
                               const std::vector<int>& lo, const std::vector<int>& hi) {
    const int n = 4096;
    std::vector<double> out(lo.size(), 0.0), buf(n);
    Spectrum spec;
    int frames = 0;
    for (int start = from; start + n <= to; start += n / 4) {
        for (int i = 0; i < n; ++i)
            buf[i] = at(x, start + i) * (0.5 - 0.5 * std::cos(2.0 * kPi * (i + 0.5) / n));
        fft(buf, spec);
        for (size_t s = 0; s < lo.size(); ++s)
            for (int j = lo[s]; j < hi[s]; ++j) out[s] += std::norm(spec[j]);
        ++frames;
    }
    for (double& v : out) v /= std::max(1, frames);
    return out;
}

void seedPlate(Spec& spec, const Problem& p, Context& c, int rounds) {
    E::Kit& kit = spec.kit;
    const int from = static_cast<int>(0.3 * kRate), to = static_cast<int>(3.0 * kRate);
    for (size_t i = 0; i < spec.targets.size(); ++i) {
        const Target& t = spec.targets[i];
        const Set& set = p.sets[i];
        const int o = kit.recipe[t.recipe].object;
        const E::Model& m = kit.model[o];
        E::Layer& l = kit.recipe[t.recipe].layer[t.layer];
        if (E::plateOf(o) < 0 || m.plateMs <= 0.0) {
            std::fprintf(stderr, "plate: r%d's piece has no plate (set its plateMs)\n", t.recipe);
            std::exit(1);
        }
        // Each band's third of an octave, in the level's bins and the texture's.
        std::vector<int> lo(m.bands), hi(m.bands);
        for (int b = 0; b < m.bands; ++b) {
            lo[b] = std::max(1, static_cast<int>(m.bandHz[b] / 1.1225 * 4096 / kRate));
            hi[b] = std::min(
                2048, std::max(lo[b] + 1, static_cast<int>(m.bandHz[b] * 1.1225 * 4096 / kRate)));
        }
        std::vector<double> want(m.bands, 0.0), spread(m.bands, 0.0);
        const Span* span = nullptr;
        for (const Span& sp : set.spans)
            if (sp.textured && !span) span = &sp;
        for (const Reference& r : set.refs) {
            const int end = std::min(static_cast<int>(r.mono.size()), r.at + to);
            const auto power = rangePower(r.mono, r.at + from, end, lo, hi);
            for (int b = 0; b < m.bands; ++b) want[b] += power[b] / set.refs.size();
            if (!span) continue;
            const int s0 = r.at + span->from;
            const auto prom =
                prominence(fineSpectrum(r.mono, s0, s0 + span->length, span->points), span->points);
            const int low = fineLow(span->points), n = static_cast<int>(prom.size());
            for (int b = 0; b < m.bands; ++b) {
                const double binHz = kRate / span->points;
                const int a =
                    std::clamp(static_cast<int>(m.bandHz[b] / 1.1225 / binHz) - low, 0, n);
                const int z =
                    std::clamp(static_cast<int>(m.bandHz[b] * 1.1225 / binHz) - low, a, n);
                double sum = 0.0, sq = 0.0;
                for (int k = a; k < z; ++k) {
                    sum += prom[k];
                    sq += prom[k] * prom[k];
                }
                const int count = std::max(1, z - a);
                spread[b] += std::sqrt(std::max(sq / count - (sum / count) * (sum / count), 0.0)) /
                             set.refs.size();
            }
        }
        std::vector<char> lasts(m.bands, 0);
        const double heard = *std::max_element(want.begin(), want.end()) * 3.2e-5;
        std::vector<double> moved(m.bands, 0.0);
        for (int b = 0; b < m.bands; ++b) {
            if (want[b] < heard) continue;
            // What the band has to share: its noise that lasts as it stands,
            // or its drive if that is all it has.
            lasts[b] = m.fastMs[b] >= 100.0 && l.fast[b] >= kSilent;
            double base = std::max(l.slow[b], lasts[b] ? l.fast[b] : -120.0);
            if (base < kSilent) base = l.ring[b] - 20.0;
            if (base < kSilent) continue;
            const double share = span ? std::clamp((spread[b] - 3.0) / 5.0, 0.0, 1.0) : 1.0;
            const double less = share < 0.95 ? 10.0 * std::log10(1.0 - share) : -240.0;
            l.ring[b] = share > 0.05 ? base + 20.0 + 10.0 * std::log10(share) : -120.0;
            if (l.slow[b] >= kSilent) l.slow[b] = std::max(l.slow[b] + less, -120.0);
            if (lasts[b]) l.fast[b] = std::max(l.fast[b] + less, -120.0);
            if (l.slow[b] < kSilent) l.slow[b] = -120.0;
            if (l.fast[b] < kSilent) l.fast[b] = -120.0;
        }
        for (int round = 0; round < rounds; ++round) {
            const Sound y = render(c, kit, t.recipe, t.layer, t.open, set.length);
            const auto mono = monoOf(y);
            const int hit = hitAt(mono);
            const auto have = rangePower(mono, hit + from,
                                         std::min(static_cast<int>(mono.size()), hit + to), lo, hi);
            double worst = 0.0;
            for (int b = 0; b < m.bands; ++b) {
                const bool fast = lasts[b] && l.fast[b] >= kSilent;
                if (want[b] < heard) continue;
                if (l.ring[b] < kSilent && l.slow[b] < kSilent && !fast) continue;
                double off = std::clamp(10.0 * std::log10((want[b] + 1e-30) / (have[b] + 1e-30)),
                                        -15.0, 15.0);
                worst = std::max(worst, std::abs(off));
                off = std::clamp(moved[b] + 0.8 * off, -45.0, 45.0) - moved[b];
                moved[b] += off;
                off /= 0.8;
                if (l.ring[b] >= kSilent)
                    l.ring[b] = std::clamp(l.ring[b] + 0.8 * off, -110.0, 60.0);
                if (l.slow[b] >= kSilent)
                    l.slow[b] = std::clamp(l.slow[b] + 0.8 * off, -110.0, 60.0);
                if (fast) l.fast[b] = std::clamp(l.fast[b] + 0.8 * off, -110.0, 60.0);
            }
            std::fprintf(stderr, "plate: r%d l%d round %d, the worst band %.1f dB off\n", t.recipe,
                         t.layer, round, worst);
            if (round + 1 == rounds)
                for (int b = 0; b < m.bands; ++b)
                    std::fprintf(stderr,
                                 "plate:   band %d %.0f Hz spread %.1f dB, level %.1f dB off, "
                                 "ring %.1f slow %.1f fast %.1f\n",
                                 b, m.bandHz[b], spread[b],
                                 10.0 * std::log10((want[b] + 1e-30) / (have[b] + 1e-30)),
                                 l.ring[b], l.slow[b], l.fast[b]);
        }
    }
}

// --- CMA-ES --------------------------------------------------------------------------------------

// Eigen decomposition of a symmetric matrix (Jacobi rotations): a = v diag(d) v'.
void eigen(std::vector<double> a, int n, std::vector<double>& d, std::vector<double>& v) {
    v.assign(static_cast<size_t>(n) * n, 0.0);
    for (int i = 0; i < n; ++i) v[i * n + i] = 1.0;
    for (int sweep = 0; sweep < 100; ++sweep) {
        double off = 0.0;
        for (int i = 0; i < n; ++i)
            for (int j = i + 1; j < n; ++j) off += a[i * n + j] * a[i * n + j];
        if (off < 1e-22) break;
        for (int p = 0; p < n; ++p)
            for (int q = p + 1; q < n; ++q) {
                const double apq = a[p * n + q];
                if (std::abs(apq) < 1e-30) continue;
                const double theta = (a[q * n + q] - a[p * n + p]) / (2.0 * apq);
                const double t =
                    (theta >= 0 ? 1.0 : -1.0) / (std::abs(theta) + std::sqrt(theta * theta + 1.0));
                const double cs = 1.0 / std::sqrt(t * t + 1.0), sn = t * cs;
                for (int k = 0; k < n; ++k) {
                    const double akp = a[k * n + p], akq = a[k * n + q];
                    a[k * n + p] = cs * akp - sn * akq;
                    a[k * n + q] = sn * akp + cs * akq;
                }
                for (int k = 0; k < n; ++k) {
                    const double apk = a[p * n + k], aqk = a[q * n + k];
                    a[p * n + k] = cs * apk - sn * aqk;
                    a[q * n + k] = sn * apk + cs * aqk;
                }
                for (int k = 0; k < n; ++k) {
                    const double vkp = v[k * n + p], vkq = v[k * n + q];
                    v[k * n + p] = cs * vkp - sn * vkq;
                    v[k * n + q] = sn * vkp + cs * vkq;
                }
            }
    }
    d.resize(n);
    for (int i = 0; i < n; ++i) d[i] = a[i * n + i];
}

double reflect(double u) {
    u = std::fmod(std::abs(u), 2.0);
    return u > 1.0 ? 2.0 - u : u;
}

struct Fitted {
    std::vector<double> u;
    double score = 1e300;
};

Fitted cmaes(const Problem& p, std::vector<double> mean, double sigma, int evals, unsigned seedOf,
             int threads) {
    const int n = static_cast<int>(mean.size());
    const int lambda = std::max(16, 4 + static_cast<int>(3.0 * std::log(n))) * 2;
    const int mu = lambda / 2;
    std::vector<double> w(mu);
    double wsum = 0.0, w2 = 0.0;
    for (int i = 0; i < mu; ++i) {
        w[i] = std::log(mu + 0.5) - std::log(i + 1.0);
        wsum += w[i];
    }
    for (double& x : w) {
        x /= wsum;
        w2 += x * x;
    }
    const double mueff = 1.0 / w2;
    const double cc = (4.0 + mueff / n) / (n + 4.0 + 2.0 * mueff / n);
    const double cs = (mueff + 2.0) / (n + mueff + 5.0);
    const double c1 = 2.0 / ((n + 1.3) * (n + 1.3) + mueff);
    const double cmu =
        std::min(1.0 - c1, 2.0 * (mueff - 2.0 + 1.0 / mueff) / ((n + 2.0) * (n + 2.0) + mueff));
    const double damps = 1.0 + 2.0 * std::max(0.0, std::sqrt((mueff - 1.0) / (n + 1.0)) - 1.0) + cs;
    const double chiN = std::sqrt(n) * (1.0 - 1.0 / (4.0 * n) + 1.0 / (21.0 * n * n));
    std::vector<double> pc(n, 0.0), ps(n, 0.0), C(static_cast<size_t>(n) * n, 0.0), B, Dg(n, 1.0);
    for (int i = 0; i < n; ++i) C[i * n + i] = 1.0;
    eigen(C, n, Dg, B);
    for (double& x : Dg) x = std::sqrt(std::max(x, 1e-30));
    std::mt19937_64 rng(seedOf);
    std::normal_distribution<double> gauss;
    std::vector<Context> contexts(threads);
    Fitted best;
    int done = 0, generation = 0, eigenAt = 0;
    std::vector<std::vector<double>> z(lambda, std::vector<double>(n)),
        y(lambda, std::vector<double>(n)), x(lambda, std::vector<double>(n));
    std::vector<double> f(lambda);
    while (done < evals) {
        for (int k = 0; k < lambda; ++k) {
            for (int i = 0; i < n; ++i) z[k][i] = gauss(rng);
            for (int i = 0; i < n; ++i) {
                double s = 0.0;
                for (int j = 0; j < n; ++j) s += B[i * n + j] * Dg[j] * z[k][j];
                y[k][i] = s;
                x[k][i] = reflect(mean[i] + sigma * s);
            }
        }
        parallel(lambda, threads, [&](int k, int t) {
            E::Kit kit = kitAt(*p.spec, x[k]);
            f[k] = evaluate(p, kit, contexts[t]).cost;
        });
        done += lambda;
        ++generation;
        std::vector<int> order(lambda);
        for (int k = 0; k < lambda; ++k) order[k] = k;
        std::sort(order.begin(), order.end(), [&](int a, int b) { return f[a] < f[b]; });
        if (f[order[0]] < best.score) {
            best.score = f[order[0]];
            best.u = x[order[0]];
        }
        // The new mean from the best half, through the reflected points.
        std::vector<double> old = mean, yw(n, 0.0);
        for (int i = 0; i < n; ++i) {
            double mm = 0.0;
            for (int k = 0; k < mu; ++k) mm += w[k] * x[order[k]][i];
            mean[i] = mm;
            yw[i] = (mean[i] - old[i]) / sigma;
        }
        std::vector<double> tmp(n), cinv(n);
        for (int j = 0; j < n; ++j) {
            double s = 0.0;
            for (int i = 0; i < n; ++i) s += B[i * n + j] * yw[i];
            tmp[j] = s / Dg[j];
        }
        for (int i = 0; i < n; ++i) {
            double s = 0.0;
            for (int j = 0; j < n; ++j) s += B[i * n + j] * tmp[j];
            cinv[i] = s;
        }
        double psn = 0.0;
        for (int i = 0; i < n; ++i) {
            ps[i] = (1.0 - cs) * ps[i] + std::sqrt(cs * (2.0 - cs) * mueff) * cinv[i];
            psn += ps[i] * ps[i];
        }
        psn = std::sqrt(psn);
        const bool hsig = psn / std::sqrt(1.0 - std::pow(1.0 - cs, 2.0 * generation)) / chiN <
                          1.4 + 2.0 / (n + 1.0);
        for (int i = 0; i < n; ++i)
            pc[i] = (1.0 - cc) * pc[i] + (hsig ? std::sqrt(cc * (2.0 - cc) * mueff) * yw[i] : 0.0);
        for (int i = 0; i < n; ++i)
            for (int j = 0; j <= i; ++j) {
                double rmu = 0.0;
                for (int k = 0; k < mu; ++k) {
                    const double yi = (x[order[k]][i] - old[i]) / sigma,
                                 yj = (x[order[k]][j] - old[j]) / sigma;
                    rmu += w[k] * yi * yj;
                }
                const double v =
                    (1.0 - c1 - cmu) * C[i * n + j] +
                    c1 * (pc[i] * pc[j] + (hsig ? 0.0 : cc * (2.0 - cc) * C[i * n + j])) +
                    cmu * rmu;
                C[i * n + j] = v;
                C[j * n + i] = v;
            }
        sigma *= std::exp((cs / damps) * (psn / chiN - 1.0));
        sigma = std::min(sigma, 0.5);
        if (done - eigenAt > lambda / (c1 + cmu) / n / 10.0) {
            eigenAt = done;
            eigen(C, n, Dg, B);
            for (double& v : Dg) v = std::sqrt(std::max(v, 1e-20));
        }
        if (generation % 20 == 0 || done >= evals)
            std::fprintf(stderr, "  %6d evals  best %.4f  gen best %.4f  sigma %.4f\n", done,
                         best.score, f[order[0]], sigma);
        if (sigma < 1e-5) break;
    }
    return best;
}

// --- output ----------------------------------------------------------------------------------

std::string num(double v) {
    char buf[64];
    std::snprintf(buf, sizeof buf, "%.5g", v);
    std::string s = buf;
    if (s.find_first_of(".e") == std::string::npos) s += ".0";
    if (s.find('e') != std::string::npos && s.find('.') == std::string::npos)
        s.insert(s.find('e'), ".0");
    return s;
}

void list(const char* head, const double* v, int n, int used, const char* indent) {
    std::string line = std::string(indent) + head + " = {";
    for (int i = 0; i < n; ++i) {
        const std::string word = num(i < used ? v[i] : -120.0) + (i + 1 < n ? ", " : "};");
        if (line.size() + word.size() > 98) {
            std::printf("%s\n", line.c_str());
            line = std::string(indent) + "    ";
        }
        line += word;
    }
    std::printf("%s\n", line.c_str());
}

// The kit as the script's code, for the block between its markers.
void emit(const E::Kit& k) {
    std::printf(
        "// --- fitted models begin "
        "-------------------------------------------------------------------\n");
    std::printf(
        "//\n// The kit as measured, written by drumlin-fit (plugins/drumlin/fit): every\n"
        "// number is a fitted constant or a smoothed curve's anchor.\n\n");
    for (int o = 0; o < E::kObjects; ++o) {
        const E::Model& m = k.model[o];
        if (m.modes == 0 && m.bands == 0) continue;
        std::printf("void fittedPiece%d(Kit& k) {\n    Model& m = k.model[%d];\n", o, o);
        std::printf("    setPiece(m, %d, %d, %s, %s, %s, %s, %s, %s, %s, %s);\n", m.modes, m.bands,
                    num(m.hp).c_str(), num(m.pan).c_str(), num(m.offsetMs).c_str(),
                    num(m.offsetSpread).c_str(), num(m.shimmer).c_str(), num(m.shimmerHz).c_str(),
                    num(m.chokeMs).c_str(), num(m.grab).c_str());
        if (m.lidHz > 0.0)
            std::printf("    setLid(m, %s, %s);\n", num(m.lidHz).c_str(), num(m.lidMs).c_str());
        for (int g = 0; g < E::kParts; ++g)
            std::printf("    setPart(m, %d, %s, %s, %s, %s);\n", g, num(m.ildFast[g]).c_str(),
                        num(m.ildSlow[g]).c_str(), num(m.common[g]).c_str(),
                        num(m.choke[g]).c_str());
        if (m.plateMs > 0.0) {
            std::printf("    setPlate(m, %s, %s, %s, %s, %s, %s, %s, %s);\n",
                        num(m.plateMs).c_str(), num(m.plateStiff).c_str(),
                        num(m.plateLowMs).c_str(), num(m.plateMidMs).c_str(),
                        num(m.plateHighMs).c_str(), num(m.plateAirMs).c_str(),
                        num(m.plateUneven).c_str(), num(m.plateDriveMs).c_str());
            std::printf("    setPlateStage(m, %s, %s, %s, %s, %s);\n", num(m.plateIldLow).c_str(),
                        num(m.plateIldHigh).c_str(), num(m.plateCommon).c_str(),
                        num(m.plateWander).c_str(), num(m.plateWanderHz).c_str());
            std::printf("    setPlateHeat(m, %s, %s, %s);\n", num(m.plateHeatMs).c_str(),
                        num(m.plateHeatHz).c_str(), num(m.plateSimmerTilt).c_str());
        }
        if (m.tipHz > 0.0)
            std::printf("    setTip(m, %s, %s, %s);\n", num(m.tipHz).c_str(), num(m.tipQ).c_str(),
                        num(m.tipMs).c_str());
        if (m.modeLiveDb > -119.0 || m.modeVaryDb > 0.0)
            std::printf("    setModeLive(m, %s, %s);\n", num(m.modeLiveDb).c_str(),
                        num(m.modeVaryDb).c_str());
        if (m.cloudShare > 0.0)
            std::printf(
                "    setCloud(m, %s, %s, %s, %s, %s, %s, %s, %s, %s);\n", num(m.cloudShare).c_str(),
                num(m.cloudMinHz).c_str(), num(m.cloudMaxHz).c_str(), num(m.cloudDensLow).c_str(),
                num(m.cloudDensHigh).c_str(), num(m.cloudBwHz).c_str(), num(m.cloudGainDb).c_str(),
                num(m.cloudPanDb).c_str(), num(m.cloudCoh).c_str());
        for (int j = 0; j < m.modes; ++j)
            std::printf("    setMode(m, %d, %s, %s, %s, %s, %s, %s, %s);\n", j,
                        num(m.hz[j]).c_str(), num(m.ms[j]).c_str(), num(m.phase[j]).c_str(),
                        num(m.wire[j]).c_str(), num(m.side[j]).c_str(), num(m.glide[j]).c_str(),
                        num(m.early[j]).c_str());
        for (int j = 0; j < m.modes; ++j)
            if (m.turn[j] != 0.0)
                std::printf("    setTurn(m, %d, %s);\n", j, num(m.turn[j]).c_str());
        for (int j = 0; j < m.modes; ++j)
            if (m.beat[j] != 0.0)
                std::printf("    setBeat(m, %d, %s);\n", j, num(m.beat[j]).c_str());
        for (int b = 0; b < m.bands; ++b)
            std::printf("    setBand(m, %d, %d, %s, %s, %s, %s);\n", b, m.part[b],
                        num(m.bandHz[b]).c_str(), num(m.bandQ[b]).c_str(), num(m.fastMs[b]).c_str(),
                        num(m.slowMs[b]).c_str());
        if (o == E::kHat) {
            list("k.hatFast", &k.hatFast[0], E::kSteps * E::kBands, E::kSteps * E::kBands, "    ");
            list("k.hatSlow", &k.hatSlow[0], E::kSteps * E::kBands, E::kSteps * E::kBands, "    ");
            list("k.hatModeMs", &k.hatModeMs[0], E::kSteps, E::kSteps, "    ");
            if (m.plateMs > 0.0)
                list("k.hatPlateMs", &k.hatPlateMs[0], E::kSteps, E::kSteps, "    ");
        }
        std::printf("}\n\n");
        for (int i = 0; i < E::kRecipes; ++i) {
            const E::Recipe& r = k.recipe[i];
            if (r.object != o || r.layers == 0) continue;
            std::printf("void fittedStroke%d(Kit& k) {\n    Recipe& r = k.recipe[%d];\n", i, i);
            std::printf("    setRecipe(r, %d, %d, %d, %s);\n", r.object, r.layers, r.wires,
                        num(r.track).c_str());
            for (int n = 0; n < r.layers; ++n) {
                const E::Layer& l = r.layer[n];
                std::printf("    {\n        Layer& l = r.layer[%d];\n", n);
                std::printf("        setLayer(l, %s, %s, %s, %s, %s, %s, %s, %s);\n",
                            num(l.vel).c_str(), num(l.level).c_str(), num(l.volume).c_str(),
                            num(l.contact).c_str(), num(l.bend).c_str(), num(l.bendMs).c_str(),
                            num(l.damp).c_str(), num(l.dampMs).c_str());
                if (l.thump > -119.0)
                    std::printf("        setThump(l, %s, %s);\n", num(l.thump).c_str(),
                                num(l.thumpMs).c_str());
                for (int g = 0; g < E::kParts; ++g)
                    std::printf("        setBloom(l, %d, %s, %s);\n", g,
                                num(l.bloomFast[g]).c_str(), num(l.bloomSlow[g]).c_str());
                if (m.plateMs > 0.0)
                    std::printf("        setStrike(l, %s, %s, %s, %s, %s);\n",
                                num(l.strike).c_str(), num(l.place).c_str(),
                                num(l.bloomRing[0]).c_str(), num(l.bloomRing[1]).c_str(),
                                num(l.bloomRing[2]).c_str());
                if (l.heat > -119.0 || l.simmer > -119.0 || l.tip > -119.0)
                    std::printf("        setHard(l, %s, %s, %s, %s);\n", num(l.heat).c_str(),
                                num(l.simmer).c_str(), num(l.simmerMs).c_str(), num(l.tip).c_str());
                // A list is as long as the piece's modes, and no shorter than
                // the fourteen every piece's had before the plate.
                list("l.mode", &l.mode[0], std::max(m.modes, 14), m.modes, "        ");
                list("l.fast", &l.fast[0], E::kBands, m.bands, "        ");
                list("l.slow", &l.slow[0], E::kBands, m.bands, "        ");
                if (m.plateMs > 0.0) list("l.ring", &l.ring[0], E::kBands, m.bands, "        ");
                std::printf("    }\n");
            }
            std::printf("}\n\n");
        }
    }
    std::printf("void fittedKit(Kit& k) {\n    blankKit(k);\n");
    for (int o = 0; o < E::kObjects; ++o)
        if (k.model[o].modes > 0 || k.model[o].bands > 0) std::printf("    fittedPiece%d(k);\n", o);
    for (int i = 0; i < E::kRecipes; ++i)
        if (k.recipe[i].layers > 0 &&
            (k.model[k.recipe[i].object].modes > 0 || k.model[k.recipe[i].object].bands > 0))
            std::printf("    fittedStroke%d(k);\n", i);
    list("k.symDb", &k.symDb[0], E::kDrums * E::kDrums, E::kDrums * E::kDrums, "    ");
    list("k.wireSymDb", &k.wireSymDb[0], E::kDrums * 2, E::kDrums * 2, "    ");
    list("k.tapMs", &k.tapMs[0], E::kTaps, E::kTaps, "    ");
    list("k.tapDb", &k.tapDb[0], E::kTaps, E::kTaps, "    ");
    list("k.humanLevel", &k.humanLevel[0], E::kFamilies, E::kFamilies, "    ");
    list("k.humanHit", &k.humanHit[0], E::kFamilies, E::kFamilies, "    ");
    list("k.humanBody", &k.humanBody[0], E::kFamilies, E::kFamilies, "    ");
    list("k.humanBands", &k.humanBands[0], E::kFamilies, E::kFamilies, "    ");
    list("k.humanDecay", &k.humanDecay[0], E::kFamilies, E::kFamilies, "    ");
    list("k.humanPitch", &k.humanPitch[0], E::kFamilies, E::kFamilies, "    ");
    list("k.humanPlace", &k.humanPlace[0], E::kFamilies, E::kFamilies, "    ");
    std::printf(
        "    k.roomLow = %s;\n    k.roomHigh = %s;\n    k.roomWet = %s;\n    k.roomCut = "
        "%s;\n    k.roomFloor = %s;\n}\n\n",
        num(k.roomLow).c_str(), num(k.roomHigh).c_str(), num(k.roomWet).c_str(),
        num(k.roomCut).c_str(), num(k.roomFloor).c_str());
    std::printf(
        "// --- fitted models end "
        "---------------------------------------------------------------------\n");
}

// What a plate holds: the squares of everything in its lines, in its nested
// allpasses' rings (times 1 - g^2) and in its first-order allpasses' states
// ((in - a out)^2 / (1 - a^2)), which is what each of them keeps of what
// went in and has not come out. The losses' own states are left out: a
// fraction of a frame's worth.
double plateEnergy(const E::Plate& pl) {
    double sum = 0.0;
    for (int j = 0; j < E::kWays; ++j) {
        const E::Way& w = pl.way.items_[j];
        for (int i = 0; i < w.length; ++i) {
            const double v = pl.ring.begin()[j * pl.stride + ((pl.at - i) & pl.mask)];
            sum += v * v;
        }
        double nest = 0.0;
        for (int i = 0; i < w.inner; ++i) {
            const double v = pl.ring.begin()[(E::kWays + j) * pl.stride + ((pl.at - i) & pl.mask)];
            nest += v * v;
        }
        sum += (1.0 - E::kNest * E::kNest) * nest;
        const double a = w.partIn - w.part * w.partOut, b = w.stiffIn - w.stiff * w.stiffOut;
        sum += a * a / (1.0 - w.part * w.part) + b * b / (1.0 - w.stiff * w.stiff);
    }
    return sum;
}

// The most any of a plate's lines passes of anything: its losses' gain, the
// largest over the lines and over 4096 frequencies up to half the rate.
double plateGain(const E::Plate& pl) {
    double most = 0.0;
    for (const E::Way& w : pl.way)
        for (int i = 0; i <= 4096; ++i) {
            const std::complex<double> z = std::polar(1.0, -3.14159265358979323846 * i / 4096.0);
            const std::complex<double> tilt = w.tilt / (1.0 - (1.0 - w.tilt) * z);
            const std::complex<double> air =
                w.air * (1.0 + z) * (1.0 + z) / (1.0 + w.airA1 * z + w.airA2 * z * z);
            const std::complex<double> low = pl.shelfStep / (1.0 - (1.0 - pl.shelfStep) * z);
            most = std::max(most, std::abs(w.keep * (low + w.shelf * (1.0 - low)) * tilt * air));
        }
    return most;
}

// The plate's passivity, checked: the spec's piece struck sixteen times at
// full velocity 25 ms apart with its heat pinned at the most there can be
// and its wander at its widest, at five rates, three ways. With no losses
// at all (every line's loss filters made to pass everything), what the
// plate holds once nothing drives it must stay what it was to rounding,
// tick after tick for `seconds`: the matrix, the wander's turns, the heat's
// turns and the allpasses neither lose nor gain. With its losses as fitted,
// no line may pass more than it was given at any frequency (the gain of
// its losses, worked out from what the engine set), what it holds may never
// be more than when the driving stopped, and it must come to rest (from
// tick to tick the sum can rise a little: it leaves out what the loss
// filters' own states hold back). And with the strokes 60 dB up, the same
// again: the turns go by the lines' sound over its own power, so no level
// changes them. The output must be finite throughout.
int passive(const Spec& spec, double seconds) {
    const int o = spec.objects.empty() ? -1 : spec.objects[0];
    if (o < 0 || E::plateOf(o) < 0 || spec.kit.model[o].plateMs <= 0.0) {
        std::fprintf(stderr, "passive: the spec's first object has no plate\n");
        return 2;
    }
    std::vector<int> recipes;
    for (int i = 0; i < E::kRecipes; ++i)
        if (spec.kit.recipe[i].layers > 0 && spec.kit.recipe[i].object == o) recipes.push_back(i);
    static const char* const kNames[3] = {"no losses    ", "fitted losses", "60 dB up     "};
    bool ok = true;
    for (const double rate : {44100.0, 48000.0, 88200.0, 96000.0, 192000.0}) {
        for (int way = 0; way < 3; ++way) {
            auto kit = std::make_unique<E::Kit>(spec.kit);
            E::Model& m = kit->model[o];
            m.plateWander = 0.5;
            m.plateHeatMs = 1e12;
            for (int i : recipes)
                for (int n = 0; n < kit->recipe[i].layers; ++n) {
                    E::Layer& l = kit->recipe[i].layer[n];
                    l.heat = 40.0;      // far past the most
                    l.simmer = -120.0;  // nothing goes on driving it
                    if (way == 2) l.level += 60.0;
                }
            D::Instance instance;
            instance.sampleRate = rate;
            instance.maxBlockSize = 4096;
            D::CurrentScope scope(&instance);
            auto engine = std::make_unique<E::Engine>();
            E::Engine& e = *engine;
            E::Controls ctl;
            E::sizePlates(e, *kit, rate, false);
            E::prepareEngine(e, *kit, ctl, rate);
            E::Plate& pl = e.plate[E::plateOf(o)];
            const int ticks = static_cast<int>(seconds * rate / e.tick);
            const int gap = std::max(1, static_cast<int>(0.025 * rate / e.tick));
            double first = 0.0, last = 0.0, rise = 0.0, fall = 0.0, peak = 0.0, top = 0.0;
            double most = 0.0, gain = 0.0;
            int counted = 0, struck = 0;
            bool finite = true, rested = false;
            for (int t = 0; counted < ticks; ++t) {
                if (struck < 16 && t % gap == 0) {
                    E::stroke(e, *kit, ctl, struck % E::kHits, recipes[struck % recipes.size()],
                              -1.0, 127.0, 127.0, 0.0, true);
                    ++struck;
                }
                E::tickEngine(e, *kit, ctl);
                if (way == 0)
                    for (E::Way& w : pl.way) {  // a line that passes everything
                        w.keep = w.shelf = w.tilt = w.air = 1.0;
                        w.airA1 = 2.0;
                        w.airA2 = 1.0;
                    }
                if (e.obj[o].ringing) E::renderObject(e, *kit, o, 0, e.tick);
                for (int i = 0; i < e.tick; ++i) {
                    const E::Frame& f = e.out.items_[i];
                    if (!std::isfinite(f.l) || !std::isfinite(f.r)) finite = false;
                    peak = std::max(peak, std::max(std::abs(f.l), std::abs(f.r)));
                }
                top = std::max(top, pl.heat);
                bool busy = pl.driving || pl.pulsed || struck < 16;
                for (int v = 0; v < E::kHits; ++v) busy = busy || e.hit[v].active;
                if (!busy && !pl.live) {
                    rested = true;
                    break;
                }
                if (busy) continue;
                const double held = plateEnergy(pl);
                if (counted == 0) {
                    first = held;
                    gain = way == 0 ? 1.0 : plateGain(pl);
                }
                most = std::max(most, held);
                if (counted > 0 && last > 0.0) {
                    rise = std::max(rise, held / last - 1.0);
                    fall = std::max(fall, 1.0 - held / last);
                }
                last = held;
                ++counted;
            }
            const double drift = std::abs(last / (first + 1e-300) - 1.0);
            const bool pass = finite && top > 0.99 * E::kHeatMost && counted > 0 &&
                              (way == 0 ? !rested && rise < 1e-9 && fall < 1e-9 && drift < 1e-7
                                        : rested && gain <= 1.0 && most <= first && rise < 1e-2);
            ok = ok && pass;
            std::printf(
                "PASSIVE %6.0f Hz %s: heat %.2f, a line's most gain %.6f, peak %6.1f dBFS, held "
                "%6.1f dB, %+9.4f dB after %4.1f s%s, a tick's largest rise %.2g, fall %.2g: %s\n",
                rate, kNames[way], top, gain, 20.0 * std::log10(peak + 1e-300),
                10.0 * std::log10(first + 1e-300),
                10.0 * std::log10((last + 1e-300) / (first + 1e-300)), counted * e.tick / rate,
                rested ? " (at rest)" : "", rise, fall, pass ? "ok" : "FAILED");
        }
    }
    return ok ? 0 : 1;
}

// A tick cut in two plays the same: the spec's pieces struck through their
// strokes and layers (and one of them eight times at full velocity, 50 ms
// apart, for the heat), rendered a whole tick at a time and again with
// every tick cut at a frame that changes from tick to tick, at three rates.
// The two must be the same sample for sample: it is what lets the plugin
// play the same in any host block.
int cuts(const Spec& spec, double seconds) {
    bool ok = true;
    for (const double rate : {44100.0, 48000.0, 96000.0}) {
        std::vector<double> whole, cut;
        int strokes = 0;
        for (int pass = 0; pass < 2; ++pass) {
            auto kit = std::make_unique<E::Kit>(spec.kit);
            D::Instance instance;
            instance.sampleRate = rate;
            instance.maxBlockSize = 4096;
            D::CurrentScope scope(&instance);
            auto engine = std::make_unique<E::Engine>();
            E::Engine& e = *engine;
            E::Controls ctl;
            E::sizePlates(e, *kit, rate, false);
            E::prepareEngine(e, *kit, ctl, rate);
            std::vector<double>& out = pass == 0 ? whole : cut;
            const int ticks = static_cast<int>(seconds * rate / e.tick);
            const int gap = std::max(1, static_cast<int>(0.05 * rate / e.tick));
            int next = 0;
            strokes = 0;
            for (int t = 0; t < ticks; ++t) {
                if (t % gap == 0 && t < ticks / 2) {
                    // Every stroke at three velocities in turn, then the last one hard.
                    const int count = static_cast<int>(spec.recipes.size());
                    const bool hard = next >= 3 * count;
                    const int recipe = spec.recipes[hard ? count - 1 : next % count];
                    const double velocity =
                        hard ? 127.0
                             : (next / count == 0 ? 30.0 : (next / count == 1 ? 75.0 : 120.0));
                    E::stroke(e, *kit, ctl, next % E::kHits, recipe, -1.0, velocity, velocity, 0.0,
                              true);
                    ++next;
                    ++strokes;
                }
                E::tickEngine(e, *kit, ctl);
                const int at = pass == 0 ? e.tick : 1 + (t * 7) % (e.tick - 1);
                for (int o : spec.objects) {
                    if (!e.obj[o].ringing) continue;
                    for (int part = 0; part < (at < e.tick ? 2 : 1); ++part) {
                        const int from = part == 0 ? 0 : at, n = part == 0 ? at : e.tick - at;
                        E::renderObject(e, *kit, o, from, n);
                        for (int i = 0; i < n; ++i) {
                            out.push_back(e.out.items_[i].l);
                            out.push_back(e.out.items_[i].r);
                        }
                    }
                }
            }
        }
        double peak = 0.0;
        bool finite = true;
        for (double v : whole) {
            peak = std::max(peak, std::abs(v));
            finite = finite && std::isfinite(v);
        }
        const bool same = whole.size() == cut.size() && whole == cut;
        ok = ok && same && finite && peak > 0.0;
        std::printf("CUTS %6.0f Hz: %d strokes, %zu frames, peak %.1f dBFS: %s\n", rate, strokes,
                    whole.size() / 2, 20.0 * std::log10(peak + 1e-300),
                    same && finite ? "the same sample for sample" : "DIFFERENT");
    }
    return ok ? 0 : 1;
}

// What the engine costs: the whole kit played at `rate` in blocks of `block`
// frames, as the plugin's process() plays it (every ringing piece, then the
// room), each block timed. Four scenes: a busy bar of every piece, every
// piece struck at once and left to ring, six pieces struck together twice a
// second, and the rides led: both rides' bow, bell and edge with the kick,
// the snare and the hat, twice a second (two plates ringing).
void bench(E::Kit& kit, double rate, int block, double seconds) {
    D::Instance instance;
    instance.sampleRate = rate;
    instance.maxBlockSize = 4096;
    D::CurrentScope scope(&instance);
    auto engine = std::make_unique<E::Engine>();
    E::Room room;
    E::sizeRoom(room, rate);
    E::Controls ctl;
    E::deriveToms(kit);  // as the plugin's prepare() does
    E::sizePlates(*engine, kit, rate, false);
    // Every piece's key: the General MIDI ones, then the third crash, the
    // second china and the accent bell.
    static const int kKeys[] = {36, 42, 38, 42, 36, 46, 38, 42, 49, 51, 45, 43, 41, 57, 52,
                                55, 53, 56, 59, 48, 47, 40, 35, 44, 50, 54, 32, 33, 34};
    const int keys = static_cast<int>(sizeof(kKeys) / sizeof(kKeys[0]));
    static const int kSix[] = {36, 38, 46, 49, 51, 41};
    static const int kRides[] = {51, 53, 59, 30, 31, 36, 38, 42};
    for (int scene = 0; scene < 4; ++scene) {
        E::Engine& e = *engine;
        E::prepareEngine(e, kit, ctl, rate);
        E::clearRoom(room);
        E::setRoom(room, kit, 0, 1.0, rate);
        const int blocks = static_cast<int>(seconds * rate / block);
        const int every =
            std::max(1, static_cast<int>(0.06 * rate / block));  // a stroke each 60 ms
        double worst = 0.0, sum = 0.0, sink = 0.0;
        int slot = 0, next = 0, ringing = 0;
        for (int b = 0; b < blocks; ++b) {
            const auto t0 = std::chrono::steady_clock::now();
            // A stroke each 60 ms; every key at once; six pieces together, twice a second.
            const bool now = scene == 0   ? b % every == 0
                             : scene == 1 ? b == 0
                                          : b % (8 * every) == 0;
            if (now) {
                const int count = scene == 0 ? 1 : (scene == 1 ? keys : (scene == 2 ? 6 : 8));
                for (int k = 0; k < count; ++k) {
                    E::strike(e, kit, ctl, slot,
                              scene == 3   ? kRides[k]
                              : scene == 2 ? kSix[k]
                                           : kKeys[next % keys],
                              0.9);
                    slot = (slot + 1) % E::kHits;
                    ++next;
                }
            }
            int at = 0;
            while (at < block) {
                if (e.phase == 0) E::tickEngine(e, kit, ctl);
                const int n = std::min(block - at, e.tick - e.phase);
                double accL[E::kMaxTick] = {}, accR[E::kMaxTick] = {};
                int count = 0;
                for (int o = 0; o < E::kObjects; ++o) {
                    if (!e.obj[o].ringing) continue;
                    ++count;
                    E::renderObject(e, kit, o, e.phase, n);
                    const E::Frame* out = e.out.begin();
                    for (int i = 0; i < n; ++i) {
                        accL[i] += out[i].l;
                        accR[i] += out[i].r;
                    }
                }
                ringing = std::max(ringing, count);
                S::Array<E::Frame, E::kMaxTick> wet;
                for (int i = 0; i < n; ++i) wet.items_[i] = {accL[i], accR[i]};
                E::runRoom(room, wet, n);
                for (int i = 0; i < n; ++i)
                    sink += accL[i] + wet.items_[i].l + accR[i] + wet.items_[i].r;
                e.phase += n;
                if (e.phase >= e.tick) e.phase = 0;
                at += n;
            }
            const double ms =
                std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0)
                    .count();
            worst = std::max(worst, ms);
            sum += ms;
        }
        std::printf(
            "BENCH %s rate %.0f block %d: worst block %.3f ms, mean %.3f ms (%.1f%% of a "
            "core), most pieces ringing %d (sum %.17g)\n",
            scene == 0   ? "busy bar"
            : scene == 1 ? "all struck"
            : scene == 2 ? "six struck"
                         : "rides led",
            rate, block, worst, sum / blocks, 100.0 * (sum / blocks) / (1000.0 * block / rate),
            ringing, sink);
    }
}

}  // namespace

int main(int argc, char** argv) {
    if (argc < 3) {
        std::fprintf(
            stderr,
            "usage: drumlin-fit "
            "seed|plate|fit|score|render|listen|floor|judge|passive|cuts|emit|bench "
            "<spec> [...]\n"
            "  seed <spec> [--rounds N] [--parts 012] [--taus 0|1] [--modes 0|1] "
            "[--blooms 0|1] [--threads T]\n"
            "  plate <spec> [--rounds N]\n"
            "  fit <spec> [--evals N] [--seed S] [--sigma X] [--threads T]\n"
            "  score <spec>\n  render <spec> <dir>\n  listen <spec> <dir>\n  floor <spec>\n"
            "  judge <spec> <dir>\n  passive <spec> [--seconds S]\n  cuts <spec> [--seconds S]\n"
            "  emit <spec>\n  bench <spec> [--rate Hz] [--block frames] [--seconds S]\n");
        return 2;
    }
    const std::string verb = argv[1];
    Spec spec = readSpec(argv[2], verb != "emit" && verb != "bench");
    if (verb == "emit") {
        emit(spec.kit);
        return 0;
    }
    std::map<std::string, std::string> options;
    for (int i = 3; i + 1 < argc; ++i)
        if (std::strncmp(argv[i], "--", 2) == 0) options[argv[i] + 2] = argv[i + 1];
    const auto option = [&](const char* name, double fallback) {
        const auto it = options.find(name);
        return it == options.end() ? fallback : std::atof(it->second.c_str());
    };
    gSympathetic = option("sympathetic", 0.0);
    if (verb == "bench") {
        bench(spec.kit, option("rate", 96000.0), static_cast<int>(option("block", 128.0)),
              option("seconds", 6.0));
        return 0;
    }
    Problem p;
    p.spec = &spec;
    for (const auto& t : spec.targets) p.sets.push_back(measure(spec, t));
    const int threads =
        static_cast<int>(option("threads", std::max(1u, std::thread::hardware_concurrency())));
    Context c;
    std::vector<double> init(spec.free.size());
    for (size_t i = 0; i < spec.free.size(); ++i)
        init[i] = spec.free[i].unit(getField(spec.kit, spec.free[i].name));
    if (verb == "score") {
        report(p, spec.kit, c);
        return 0;
    }
    if (verb == "render" || verb == "listen") {
        const std::string dir = argc > 3 ? argv[3] : ".";
        for (size_t i = 0; i < spec.targets.size(); ++i) {
            const Target& t = spec.targets[i];
            Sound y = render(c, spec.kit, t.recipe, t.layer, t.open, p.sets[i].length);
            const std::string name =
                dir + "/r" + std::to_string(t.recipe) + "_l" + std::to_string(t.layer);
            if (verb == "render") {
                writeWav(name + ".wav", y);
                continue;
            }
            // A recording, the render, another recording, the render: each
            // from 20 ms before its hit, 3 s at most, a gap between.
            Sound out;
            const auto append = [&](const Sound& x, int hit) {
                const int from = std::max(0, hit - 960);
                const int n = std::min(x.size() - from, 144000);
                for (int k = 0; k < n; ++k) {
                    out.l.push_back(x.l[from + k]);
                    out.r.push_back(x.r[from + k]);
                }
                out.l.insert(out.l.end(), 14400, 0.0);
                out.r.insert(out.r.end(), 14400, 0.0);
            };
            const int hit = hitAt(monoOf(y));
            append(t.hits[0], p.sets[i].refs[0].at);
            append(y, hit);
            append(t.hits.back(), p.sets[i].refs.back().at);
            append(y, hit);
            writeWav(name + "_listen.wav", out);
        }
        if (verb == "render") report(p, spec.kit, c);
        return 0;
    }
    if (verb == "passive") return passive(spec, option("--seconds", 20.0));
    if (verb == "cuts") return cuts(spec, option("--seconds", 6.0));
    if (verb == "floor") {
        // Each recording scored as if it were a render of the next one: how
        // far two real takes lie apart, the least a fit can expect.
        for (size_t i = 0; i < spec.targets.size(); ++i) {
            const Target& t = spec.targets[i];
            Score mean;
            const size_t n = t.hits.size();
            for (size_t h = 0; h < n && n > 1; ++h) {
                const Rendered m = measureRender(p.sets[i], t.hits[h]);
                mean.add(scoreAgainst(p.sets[i], p.sets[i].refs[(h + 1) % n], m), 1.0 / n);
            }
            std::printf(
                "FLOOR r%d l%d hits %zu total %.3f hit %.2f body %.2f level %.2f wave %.2f "
                "fine %.2f crest %.2f stereo %.2f texture %.2f tail %.2f attack %.2f wash %.2f "
                "flutter %.2f\n",
                t.recipe, t.layer, n, mean.total - mean.ring, mean.hit, mean.body, mean.level,
                mean.wave, mean.fine, mean.crest, mean.stereo, mean.texture, mean.tail, mean.attack,
                mean.wash, mean.flutter);
        }
        return 0;
    }
    if (verb == "judge") {
        // Renders made elsewhere (an earlier engine's, `render`'s files) scored
        // as this one's would be.
        const std::string dir = argc > 3 ? argv[3] : ".";
        for (size_t i = 0; i < spec.targets.size(); ++i) {
            const Target& t = spec.targets[i];
            const Sound y = readWav(dir + "/r" + std::to_string(t.recipe) + "_l" +
                                    std::to_string(t.layer) + ".wav");
            const Rendered m = measureRender(p.sets[i], y);
            Score s;
            for (const Reference& ref : p.sets[i].refs)
                s.add(scoreAgainst(p.sets[i], ref, m), 1.0 / p.sets[i].refs.size());
            std::printf(
                "ROW r%d l%d hits %zu total %.3f hit %.2f body %.2f level %.2f wave %.2f fine "
                "%.2f crest %.2f stereo %.2f ring %.2f texture %.2f tail %.2f ringbin %.2f attack "
                "%.2f wash %.2f flutter %.2f\n",
                t.recipe, t.layer, t.hits.size(), s.total, s.hit, s.body, s.level, s.wave, s.fine,
                s.crest, s.stereo, s.ring, s.texture, s.tail, s.ringBin, s.attack, s.wash,
                s.flutter);
        }
        return 0;
    }
    if (verb == "seed") {
        SeedOptions opt;
        opt.rounds = static_cast<int>(option("rounds", 4));
        opt.modeRounds = static_cast<int>(option("moderounds", 3));
        opt.threads = threads;
        opt.taus = option("taus", 1) != 0.0;
        opt.modes = option("modes", 1) != 0.0;
        opt.blooms = option("blooms", 1) != 0.0;
        opt.verbose = option("verbose", 0) != 0.0;
        opt.step = option("step", 0.6);
        if (options.count("parts")) opt.parts = options["parts"];
        report(p, spec.kit, c);
        seed(spec, p, opt);
        writeBest(spec.path + ".best", spec, spec.kit);
        report(p, spec.kit, c);
        return 0;
    }
    if (verb == "plate") {
        report(p, spec.kit, c);
        seedPlate(spec, p, c, static_cast<int>(option("rounds", 6)));
        writeBest(spec.path + ".best", spec, spec.kit);
        report(p, spec.kit, c);
        return 0;
    }
    if (verb == "fit") {
        const int evals = static_cast<int>(option("evals", 4000));
        const unsigned seedOf = static_cast<unsigned>(option("seed", 1));
        const double sigma = option("sigma", 0.15);
        if (spec.free.empty()) {
            std::fprintf(stderr, "nothing is free\n");
            return 2;
        }
        std::fprintf(stderr, "fitting %zu parameters to %zu targets, %d threads\n",
                     spec.free.size(), spec.targets.size(), threads);
        report(p, spec.kit, c);
        const double before = evaluate(p, spec.kit, c).cost;
        const Fitted f = cmaes(p, init, sigma, evals, seedOf, threads);
        E::Kit best = f.score < before ? kitAt(spec, f.u) : spec.kit;
        writeBest(spec.path + ".best", spec, best);
        report(p, best, c);
        return 0;
    }
    std::fprintf(stderr, "unknown verb %s\n", verb.c_str());
    return 2;
}
