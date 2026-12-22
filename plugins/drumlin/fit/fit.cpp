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
//   drumlin-fit sheet-check [<spec>]   the cymbals' sheets checked: one partial's null
//                                      against its sine, every cymbal's passivity and rest
//   drumlin-fit cuts [<spec>] [--seconds S]
//                                      a tick cut in two plays the same, checked
//   drumlin-fit emit <spec>            the kit as the script's code
//   drumlin-fit bench <spec> [--rate Hz] [--block frames] [--seconds S]
//                                      what the engine costs, a block at a time
//   drumlin-fit fit-cymbals <oh dir> [--renders DIR] [--verbose 1]
//                                      every cymbal's sheet, noise and modes fitted to
//                                      the overhead recordings; prints the fitted block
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
            if (f == "sheetModes") return {nullptr, &m.sheetModes};
            if (f == "sheetQSpread") return {&m.sheetQSpread, nullptr};
            if (f == "sheetSeed") return {nullptr, &m.sheetSeed};
            if ((b = indexed(f, "drawModes")) >= 0 && b < E::kDraws)
                return {nullptr, &m.drawModes[b]};
            if ((b = indexed(f, "drawSigma")) >= 0 && b < E::kDraws)
                return {&m.drawSigma[b], nullptr};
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
        if (g == "body") return {nullptr, &l.body};
        if (g == "draw") return {nullptr, &l.draw};
        if (g == "sheetMix") return {&l.sheetMix, nullptr};
        if (g == "click") return {&l.click, nullptr};
        if ((c = indexed(g, "common")) >= 0 && c < E::kParts) return {&l.common[c], nullptr};
        if ((c = indexed(g, "fastMs")) >= 0 && c < E::kBands) return {&l.fastMs[c], nullptr};
        if ((c = indexed(g, "slowMs")) >= 0 && c < E::kBands) return {&l.slowMs[c], nullptr};
        if ((c = indexed(g, "turbMs")) >= 0 && c < E::kBands) return {&l.turbMs[c], nullptr};
        if ((c = indexed(g, "ild")) >= 0 && c < E::kBands) return {&l.ild[c], nullptr};
        if ((c = indexed(g, "turb")) >= 0 && c < E::kBands) return {&l.turb[c], nullptr};
        if ((c = indexed(g, "bloomMs")) >= 0 && c < E::kBands) return {&l.bloomMs[c], nullptr};
        if ((c = indexed(g, "beta")) >= 0 && c < E::kBands) return {&l.beta[c], nullptr};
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
        if ((a = indexed(p[1], "turb")) >= 0 && a < E::kSteps)
            return {&k.hatTurb[a * E::kBands + b], nullptr};
        return {};
    }
    if (p[0] == "hat" && p.size() == 2 && (a = indexed(p[1], "modeMs")) >= 0 && a < E::kSteps)
        return {&k.hatModeMs[a], nullptr};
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
    const bool sheet = E::sheetOf(o) >= 0;
    if (sheet)
        for (const char* f : {"sheetModes", "sheetQSpread", "sheetSeed", "drawModes0", "drawModes1",
                              "drawModes2", "drawSigma0", "drawSigma1", "drawSigma2"})
            out.push_back(pre + f);
    for (int j = 0; j < m.modes; ++j)
        for (const char* f : {"hz", "ms", "phase", "wire", "side", "glide", "early"})
            out.push_back(pre + numbered("mode", j, ".") + f);
    for (int b = 0; b < m.bands; ++b)
        for (const char* f : {"part", "hz", "q", "fastMs", "slowMs"})
            out.push_back(pre + numbered("band", b, ".") + f);
    if (o == E::kHat) {
        for (int s = 0; s < E::kSteps; ++s) {
            out.push_back(numbered("hat.modeMs", s));
            for (int b = 0; b < m.bands; ++b) {
                out.push_back(numbered("hat.fast", s, ".") + std::to_string(b));
                out.push_back(numbered("hat.slow", s, ".") + std::to_string(b));
                out.push_back(numbered("hat.turb", s, ".") + std::to_string(b));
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
        if (E::sheetOf(r.object) >= 0) {
            out.push_back(lp + "tip");
            out.push_back(lp + "body");
            out.push_back(lp + "draw");
            for (int b = 0; b < m.bands; ++b)
                for (const char* f :
                     {"turb", "bloomMs", "beta", "fastMs", "slowMs", "turbMs", "ild"})
                    out.push_back(lp + numbered(f, b));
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
        // Every sheet at its largest, as a fit moves its partials' count.
        E::sizeSheets(*engine, *std::make_unique<E::Kit>(), kRate, true);
    }
};

// The room as a new one, but for its sizes.
void clearRoom(E::Room& r) {
    for (int i = 0; i < r.early.size(); ++i) r.early[i] = 0.0;
    for (int i = 0; i < r.lines.size(); ++i) r.lines[i] = 0.0;
    for (E::Line& ln : r.line) {
        ln.state = 0.0;
        ln.out = 0.0;
    }
    r.inL = 0.0;
    r.inR = 0.0;
    r.lowL = 0.0;
    r.lowR = 0.0;
    r.earlyAt = 0;
    r.lineAt = 0;
    r.quiet = 1 << 20;
}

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
            if (((*mute)[b] != 0) != only) l.fast[b] = l.slow[b] = l.turb[b] = -120.0;
        if (only) l.mode.fill(-120.0);
    }
    E::Controls ctl;
    ctl.humanize = 0.0;
    ctl.sympathetic = gSympathetic;
    ctl.dynamics = 0.0;
    E::Engine& e = *c.engine;
    E::prepareEngine(e, kit, ctl, kRate);
    clearRoom(c.room);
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
        for (int s = 0; s < E::kSheetBuses; ++s) E::renderSheetBus(e, s, dry, 0, n);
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
        for (int j = 0; j < m.modes; ++j)
            std::printf("    setMode(m, %d, %s, %s, %s, %s, %s, %s, %s);\n", j,
                        num(m.hz[j]).c_str(), num(m.ms[j]).c_str(), num(m.phase[j]).c_str(),
                        num(m.wire[j]).c_str(), num(m.side[j]).c_str(), num(m.glide[j]).c_str(),
                        num(m.early[j]).c_str());
        for (int b = 0; b < m.bands; ++b)
            std::printf("    setBand(m, %d, %d, %s, %s, %s, %s);\n", b, m.part[b],
                        num(m.bandHz[b]).c_str(), num(m.bandQ[b]).c_str(), num(m.fastMs[b]).c_str(),
                        num(m.slowMs[b]).c_str());
        const bool sheet = m.sheetModes > 0;
        if (sheet) {
            std::printf("    setSheet(m, %d, %s, %d);\n", m.sheetModes, num(m.sheetQSpread).c_str(),
                        m.sheetSeed);
            for (int d = 0; d < E::kDraws; ++d)
                if (m.drawModes[d] > 0)
                    std::printf("    setDraw(m, %d, %d, %s);\n", d, m.drawModes[d],
                                num(m.drawSigma[d]).c_str());
        }
        if (o == E::kHat) {
            list("k.hatFast", &k.hatFast[0], E::kSteps * E::kBands, E::kSteps * E::kBands, "    ");
            list("k.hatSlow", &k.hatSlow[0], E::kSteps * E::kBands, E::kSteps * E::kBands, "    ");
            if (sheet)
                list("k.hatTurb", &k.hatTurb[0], E::kSteps * E::kBands, E::kSteps * E::kBands,
                     "    ");
            list("k.hatModeMs", &k.hatModeMs[0], E::kSteps, E::kSteps, "    ");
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
                if (sheet) std::printf("        setStrike(l, %d, %d);\n", l.body, l.draw);
                // Only a stroke that is not all sheet says so.
                if (sheet && l.sheetMix < 1.0)
                    std::printf("        setGrain(l, %s, %s, %s, %s, %s);\n",
                                num(l.sheetMix).c_str(), num(l.click).c_str(),
                                num(l.common[0]).c_str(), num(l.common[1]).c_str(),
                                num(l.common[2]).c_str());
                // A list is as long as the piece's modes, and no shorter than
                // the fourteen every piece's had before the plate.
                list("l.mode", &l.mode[0], std::max(m.modes, 14), m.modes, "        ");
                list("l.fast", &l.fast[0], E::kBands, m.bands, "        ");
                list("l.slow", &l.slow[0], E::kBands, m.bands, "        ");
                if (sheet) {
                    list("l.turb", &l.turb[0], E::kBands, m.bands, "        ");
                    list("l.bloomMs", &l.bloomMs[0], E::kBands, E::kBands, "        ");
                    list("l.beta", &l.beta[0], E::kBands, E::kBands, "        ");
                    list("l.fastMs", &l.fastMs[0], E::kBands, E::kBands, "        ");
                    list("l.slowMs", &l.slowMs[0], E::kBands, E::kBands, "        ");
                    list("l.turbMs", &l.turbMs[0], E::kBands, E::kBands, "        ");
                    list("l.ild", &l.ild[0], E::kBands, E::kBands, "        ");
                }
                std::printf("    }\n");
            }
            std::printf("}\n\n");
        }
    }
    // The cymbals' bodies, each as one recorded stroke has it.
    for (int i = 0; i < E::kBodies; ++i) {
        const E::Body& body = k.body[i];
        if (body.modes <= 0) continue;
        std::printf("void fittedBody%d(Kit& k) {\n    Body& b = k.body[%d];\n    b.modes = %d;\n",
                    i, i, body.modes);
        list("b.hz", &body.hz[0], body.modes, body.modes, "    ");
        list("b.ms", &body.ms[0], body.modes, body.modes, "    ");
        list("b.riseMs", &body.riseMs[0], body.modes, body.modes, "    ");
        list("b.level", &body.level[0], body.modes, body.modes, "    ");
        list("b.side", &body.side[0], body.modes, body.modes, "    ");
        list("b.turn", &body.turn[0], body.modes, body.modes, "    ");
        std::printf("}\n\n");
    }
    std::printf("void fittedKit(Kit& k) {\n    blankKit(k);\n");
    for (int o = 0; o < E::kObjects; ++o)
        if (k.model[o].modes > 0 || k.model[o].bands > 0) std::printf("    fittedPiece%d(k);\n", o);
    for (int i = 0; i < E::kRecipes; ++i)
        if (k.recipe[i].layers > 0 &&
            (k.model[k.recipe[i].object].modes > 0 || k.model[k.recipe[i].object].bands > 0))
            std::printf("    fittedStroke%d(k);\n", i);
    for (int i = 0; i < E::kBodies; ++i)
        if (k.body[i].modes > 0) std::printf("    fittedBody%d(k);\n", i);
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

// The sheet, checked. First its pipeline alone: one partial that does not
// decay, through its kernel, the inverse FFT, the window and the overlap,
// against the sine it should be (least squares fits its amplitude and phase;
// what is left over must be 70 dB under it). Then every cymbal's hardest
// stroke at five rates: nothing in it grows once its blooms are over, and
// it comes to rest.
int sheetCheck(const E::Kit& fitted) {
    bool ok = true;
    for (const double rate : {44100.0, 48000.0, 96000.0}) {
        auto kit = std::make_unique<E::Kit>(fitted);
        kit->model[E::kRide1].sheetModes = 1;
        D::Instance instance;
        instance.sampleRate = rate;
        instance.maxBlockSize = 4096;
        D::CurrentScope scope(&instance);
        auto engine = std::make_unique<E::Engine>();
        E::Engine& e = *engine;
        E::Controls ctl;
        E::sizeSheets(e, *kit, rate, false);
        E::prepareEngine(e, *kit, ctl, rate);
        E::Sheet& sh = e.sheet[E::sheetOf(E::kRide1)];
        E::SheetBus& bus = e.bus[0];
        double worst = -1e9;
        for (const double hz : {997.3, 4321.7, 11025.5}) {
            sh.count = 1;
            sh.hz[0] = static_cast<float>(hz);
            sh.band[0] = 0;
            sh.cls[0] = 0;
            // The left channel as it is, the right at half and turned by 0.3.
            sh.gl[0] = 1.0f;
            sh.rr[0] = static_cast<float>(0.5 * std::cos(0.3));
            sh.ri[0] = static_cast<float>(0.5 * std::sin(0.3));
            sh.phi[0] = 0.125;
            E::placeSheet(e, sh, 1.0);
            sh.kS.fill(1.0);
            sh.kTr.fill(0.0);
            sh.kY.fill(1.0);
            sh.sRe[0] = 0.6;
            sh.sIm[0] = 0.8;
            sh.yRe[0] = sh.yIm[0] = 0.0;
            sh.ready = 0;
            sh.heard = true;
            sh.bandL.fill(0.5);
            sh.bandR.fill(0.5);
            bus.re.fill(0.0f);
            bus.im.fill(0.0f);
            bus.olaL.fill(0.0f);
            bus.olaR.fill(0.0f);
            e.writeAt = e.hop;
            std::vector<double> left, right;
            const int hops = 24;
            for (int h = 0; h < hops; ++h) {
                // The frame made in hop h plays from hop h + 1, as in the engine.
                E::runSheetModes(e, sh, bus, 0, 1);
                E::sheetOrder(e, bus, 0, e.size);
                for (int p = 0; p < E::sheetPasses(e); ++p) E::sheetPass(e, bus, p);
                E::sheetOverlap(e, bus, 0, e.size);
                const int from = (h * e.hop) & e.mask;
                for (int i = 0; i < e.hop; ++i) {
                    const int at = (from + i) & e.mask;
                    left.push_back(bus.olaL[at]);
                    right.push_back(bus.olaR[at]);
                    bus.olaL[at] = 0.0f;
                    bus.olaR[at] = 0.0f;
                }
                e.writeAt = (e.writeAt + e.hop) & e.mask;
            }
            // From hop 6 on every sample has all four of its frames.
            for (int ch = 0; ch < 2; ++ch) {
                const std::vector<double>& x = ch == 0 ? left : right;
                const int a = 6 * e.hop, b = static_cast<int>(x.size());
                double scc = 0, sss = 0, scs = 0, sxc = 0, sxs = 0, sxx = 0;
                for (int n = a; n < b; ++n) {
                    const double w = 2.0 * kPi * hz * n / rate;
                    const double cn = std::cos(w), sn = std::sin(w);
                    scc += cn * cn;
                    sss += sn * sn;
                    scs += cn * sn;
                    sxc += x[n] * cn;
                    sxs += x[n] * sn;
                    sxx += x[n] * x[n];
                }
                const double det = scc * sss - scs * scs;
                const double ca = (sxc * sss - sxs * scs) / det;
                const double sa = (sxs * scc - sxc * scs) / det;
                double res = 0.0;
                for (int n = a; n < b; ++n) {
                    const double w = 2.0 * kPi * hz * n / rate;
                    const double d = x[n] - ca * std::cos(w) - sa * std::sin(w);
                    res += d * d;
                }
                const double amp = std::hypot(ca, sa);
                const double want = ch == 0 ? 1.0 * 0.5 * 2.0 : 0.5 * 0.5 * 2.0;  // |s| g gain 2
                const double null = 10.0 * std::log10(res / std::max(sxx, 1e-300) + 1e-300);
                worst = std::max(worst, null);
                std::printf(
                    "SHEET %6.0f Hz partial %8.1f Hz %s: amplitude %.4f (want %.4f), "
                    "null %.1f dB\n",
                    rate, hz, ch == 0 ? "L" : "R", amp, want, null);
                ok = ok && null < -70.0 && std::abs(20.0 * std::log10(amp / want)) < 0.05;
            }
        }
        std::printf("SHEET %6.0f Hz: worst null %.1f dB: %s\n", rate, worst,
                    worst < -70.0 ? "ok" : "FAILED");
    }
    for (const double rate : {44100.0, 48000.0, 88200.0, 96000.0, 192000.0}) {
        for (int o = E::kHat; o <= E::kBell; ++o) {
            std::vector<int> recipes;
            for (int i = 0; i < E::kRecipes; ++i)
                if (fitted.recipe[i].layers > 0 && fitted.recipe[i].object == o)
                    recipes.push_back(i);
            if (recipes.empty() || fitted.model[o].sheetModes <= 0) continue;
            auto kit = std::make_unique<E::Kit>(fitted);
            D::Instance instance;
            instance.sampleRate = rate;
            instance.maxBlockSize = 4096;
            D::CurrentScope scope(&instance);
            auto engine = std::make_unique<E::Engine>();
            E::Engine& e = *engine;
            E::Controls ctl;
            E::sizeSheets(e, *kit, rate, false);
            E::prepareEngine(e, *kit, ctl, rate);
            if (o == E::kHat) {
                e.obj[o].open = e.obj[o].openTo = 1.0;
            }
            E::Sheet& sh = e.sheet[E::sheetOf(o)];
            // The longest it may ring: every stroke's bands' slowest class,
            // its continuum, its body's modes and its blooms, to 110 dB under
            // a full-scale stroke, and a second.
            double longest = 0.0;
            double bloom = 0.0;
            for (int i : recipes)
                for (int n = 0; n < kit->recipe[i].layers; ++n) {
                    const E::Layer& l = kit->recipe[i].layer[n];
                    for (int b = 0; b < E::kBands; ++b) {
                        longest = std::max(longest,
                                           std::min(5.0, 0.001 * l.slowMs[b] *
                                                             std::exp(kit->model[o].sheetQSpread)));
                        longest = std::max(longest, 0.001 * l.turbMs[b]);
                        bloom = std::max(bloom, 0.001 * l.bloomMs[b]);
                    }
                    if (l.body < 0) continue;
                    const E::Body& body = kit->body[l.body];
                    for (int j = 0; j < body.modes; ++j)
                        longest = std::max(longest, 0.001 * body.ms[j]);
                }
            // A bloom slower than the ring is the tail's second slope.
            longest = std::max(longest, std::min(bloom, 5.0));
            const double limit = 110.0 / 8.686 * longest + 1.0;
            const int ticks = static_cast<int>((limit + 1.0) * rate / e.tick);
            // The strokes: each articulation's hardest, 30 ms apart.
            int struck = 0;
            const int gap = std::max(1, static_cast<int>(0.03 * rate / e.tick));
            double peak = 0.0, was = -1.0, grew = 0.0;
            bool finite = true, rested = false;
            double restAt = 0.0;
            const double settled = 0.05 + 0.03 * recipes.size() + 6.0 * bloom + 0.1;
            for (int t = 0; t < ticks; ++t) {
                if (struck < static_cast<int>(recipes.size()) && t % gap == 0) {
                    E::stroke(e, *kit, ctl, struck % E::kHits, recipes[struck], -1.0, 127.0, 127.0,
                              0.0, true);
                    ++struck;
                }
                E::tickEngine(e, *kit, ctl);
                S::Array<E::Frame, E::kMaxTick> dry;
                if (e.obj[o].ringing) {
                    E::renderObject(e, *kit, o, 0, e.tick);
                    for (int i = 0; i < e.tick; ++i) dry.items_[i] = e.out.items_[i];
                }
                for (int s = 0; s < E::kSheetBuses; ++s) E::renderSheetBus(e, s, dry, 0, e.tick);
                for (int i = 0; i < e.tick; ++i) {
                    const E::Frame& f = dry.items_[i];
                    if (!std::isfinite(f.l) || !std::isfinite(f.r)) finite = false;
                    peak = std::max(peak, std::max(std::abs(f.l), std::abs(f.r)));
                }
                // What the sheet holds, once a hop, from when its blooms are over.
                const double now = static_cast<double>(t) * e.tick / rate;
                if (e.slot == 0 && now > settled) {
                    double held = 0.0;
                    for (int i = 0; i < sh.count; ++i)
                        held += sh.sRe[i] * sh.sRe[i] + sh.sIm[i] * sh.sIm[i] +
                                sh.yRe[i] * sh.yRe[i] + sh.yIm[i] * sh.yIm[i];
                    for (int b = 0; b < E::kBands; ++b)
                        held += sh.sTurb[b] * sh.sTurb[b] + sh.yTurb[b] * sh.yTurb[b];
                    if (was > 0.0 && held > was * (1.0 + 1e-9))
                        grew = std::max(grew, 10.0 * std::log10(held / was));
                    was = held;
                }
                bool busy = struck < static_cast<int>(recipes.size());
                for (int v = 0; v < E::kHits; ++v) busy = busy || e.hit[v].active;
                bool live = e.obj[o].ringing || sh.live || sh.kicks > 0;
                for (const E::SheetBus& b : e.bus) live = live || b.live;
                if (!busy && !live) {
                    rested = true;
                    restAt = now;
                    break;
                }
            }
            const bool good = finite && rested && grew == 0.0 && peak > 0.0;
            ok = ok && good;
            std::printf(
                "PASSIVE %6.0f Hz piece %2d: %zu strokes, peak %.1f dBFS, grew %.2g dB, "
                "rest at %.2f s (limit %.2f s): %s\n",
                rate, o, recipes.size(), 20.0 * std::log10(peak + 1e-300), grew, restAt, limit,
                good ? "ok" : "FAILED");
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
            E::sizeSheets(e, *kit, rate, false);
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
                // The sheets' rings, read the same two ways.
                for (int s = 0; s < E::kSheetBuses; ++s) {
                    if (!e.bus[s].live) continue;
                    for (int part = 0; part < (at < e.tick ? 2 : 1); ++part) {
                        const int from = part == 0 ? 0 : at, n = part == 0 ? at : e.tick - at;
                        S::Array<E::Frame, E::kMaxTick> ring;
                        E::renderSheetBus(e, s, ring, from, n);
                        for (int i = 0; i < n; ++i) {
                            out.push_back(ring.items_[i].l);
                            out.push_back(ring.items_[i].r);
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
    E::sizeSheets(*engine, kit, rate, false);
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
        clearRoom(room);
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
                S::Array<E::Frame, E::kMaxTick> sheets;
                for (int s = 0; s < E::kSheetBuses; ++s)
                    E::renderSheetBus(e, s, sheets, e.phase, n);
                for (int i = 0; i < n; ++i) {
                    accL[i] += sheets.items_[i].l;
                    accR[i] += sheets.items_[i].r;
                }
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

// --- the cymbals' fit --------------------------------------------------------------------------
//
// fit-cymbals fits every cymbal stroke to its own overhead recording: the
// first round-robin take of each dynamic layer, by itself, with no room.
// Nothing is shared between a piece's strokes and nothing is corrected
// against a render afterwards: a stroke's numbers are what its recording
// measures, and the engine plays them as they are.
//
// A recording is cut from 48 frames before its onset (the first frame past
// a twentieth of its peak). Its body's clean modes are the lines that stand
// 12 dB out of the spectrum from 80 ms to 1.4 s (a short hi-hat's: 13 dB,
// from 8 to 280 ms), each with its ring, its rise and its place between the
// channels; they are played back and taken out of the band powers, no band
// giving them more than 0.72 of what it holds. Each band of 28 (140 Hz to
// 20 kHz) is measured in ten windows from the stroke (eight for a short
// sound). What is left is shared between the sheet's partials and its
// turbulent continuum by how peaky the early spectrum is (its 95th
// percentile over its median), and the two are fitted jointly over a grid
// of rings, with a bloom where a band rises. What the first window holds
// beyond them is the fast attack. Two laws measure: `b` (Hann windows
// throughout) for the crashes, the rides' bows and edges, the splash and
// the open hi-hat; `c` (the first window flat from the stroke, so a stick's
// impact is whole, and a continuum that may ring nearly as long as the
// partials) for the chinas, the bells and the hi-hat's other strokes.
//
// How much of a stroke its sheet rings is then read off its decay time (the
// decay-time rule, below), and a stroke that is not all sheet is measured
// once more in time: its bands under windows as short as they allow, its
// groups' swells, how alike its channels are, and its stick's click.

struct CymTarget {
    int recipe;
    int layer;
    double vel;
    const char* prefix;
    char law;        // 'b' or 'c'
    bool brief;      // a short sound: its windows end at 650 ms
    int partials;    // its draw of the sheet: how many ...
    double sigma;    // ... and how widely their levels spread, dB
    int modes;       // the most modes its body has
    double modesTo;  // ... and the highest they may be, Hz
};

// Each articulation's layers: the recordings' names and velocities, and how
// each is measured.
const CymTarget kCymTargets[] = {
    {E::rHat + 0, 0, 33, "hihatClosed_OH_P", 'c', true, 1200, 3.8, 16, 2800.0},
    {E::rHat + 0, 1, 96, "hihatClosed_OH_F", 'c', true, 1200, 3.8, 16, 2800.0},
    {E::rHat + 1, 0, 32, "hihatSemiOpen1_OH_P", 'c', false, 1400, 3.8, 24, 2400.0},
    {E::rHat + 1, 1, 96, "hihatSemiOpen1_OH_F", 'c', false, 1400, 3.8, 24, 2400.0},
    {E::rHat + 2, 0, 32, "hihatSemiOpen2_OH_P", 'c', false, 1400, 3.8, 24, 2400.0},
    {E::rHat + 2, 1, 96, "hihatSemiOpen2_OH_F", 'c', false, 1400, 3.8, 24, 2400.0},
    {E::rHat + 3, 0, 32, "hihatSemiOpen3_OH_P", 'c', false, 1400, 3.8, 24, 2400.0},
    {E::rHat + 3, 1, 96, "hihatSemiOpen3_OH_F", 'c', false, 1400, 3.8, 24, 2400.0},
    {E::rHat + 4, 0, 32, "hihatSemiOpen4_OH_P", 'c', false, 1400, 3.8, 24, 2400.0},
    {E::rHat + 4, 1, 96, "hihatSemiOpen4_OH_F", 'c', false, 1400, 3.8, 24, 2400.0},
    {E::rHat + 5, 0, 32, "hihatSemiOpen5_OH_P", 'c', false, 1400, 3.8, 24, 2400.0},
    {E::rHat + 5, 1, 96, "hihatSemiOpen5_OH_F", 'c', false, 1400, 3.8, 24, 2400.0},
    {E::rHat + 6, 0, 32, "hihatSemiOpen6_OH_P", 'c', false, 1400, 3.8, 24, 2400.0},
    {E::rHat + 6, 1, 96, "hihatSemiOpen6_OH_F", 'c', false, 1400, 3.8, 24, 2400.0},
    {E::rHat + 7, 0, 32, "hihatSemiOpen7_OH_P", 'c', false, 1400, 3.8, 24, 2400.0},
    {E::rHat + 7, 1, 96, "hihatSemiOpen7_OH_F", 'c', false, 1400, 3.8, 24, 2400.0},
    {E::rHat + 8, 0, 26, "hihatOpen_OH_P", 'b', false, 1400, 3.8, 24, 1800.0},
    {E::rHat + 8, 1, 70, "hihatOpen_OH_F", 'b', false, 1400, 3.8, 24, 1800.0},
    {E::rHat + 8, 2, 108, "hihatOpen_OH_FF", 'b', false, 1400, 3.8, 24, 1800.0},
    {E::rHatChick, 0, 70, "hihatFoot_OH_MP", 'c', true, 1200, 3.8, 16, 2800.0},
    {E::rHatSplash, 0, 80, "hihatFootStomp_OH_MP", 'c', false, 1400, 3.8, 24, 2000.0},
    {E::rRide1, 0, 46, "ride1_OH_MP", 'b', false, 1024, 5.5, 48, 3800.0},
    {E::rRide1, 1, 109, "ride1_OH_FF", 'b', false, 1152, 5.2, 48, 3800.0},
    {E::rRide1Bell, 0, 96, "ride1Bell_OH_F", 'c', false, 1024, 5.8, 48, 4500.0},
    {E::rRide2, 0, 16, "ride2_OH_PP", 'b', false, 1024, 5.2, 48, 3800.0},
    {E::rRide2, 1, 56, "ride2_OH_MP", 'b', false, 1024, 5.2, 48, 3800.0},
    {E::rRide2, 2, 104, "ride2_OH_FF", 'b', false, 1024, 5.2, 48, 3800.0},
    {E::rRide2Bell, 0, 96, "ride2Bell_OH_F", 'c', false, 1024, 5.8, 48, 4500.0},
    {E::rRide2Edge, 0, 30, "ride2Crash_OH_MP", 'b', false, 1400, 3.8, 32, 2400.0},
    {E::rRide2Edge, 1, 94, "ride2Crash_OH_FF", 'b', false, 1400, 3.8, 32, 2400.0},
    {E::rCrash1, 0, 30, "crash1_OH_P", 'b', false, 1400, 3.8, 24, 1600.0},
    {E::rCrash1, 1, 94, "crash1_OH_FF", 'b', false, 1400, 3.6, 24, 1600.0},
    {E::rCrash2, 0, 30, "crash2_OH_P", 'b', false, 1400, 3.8, 24, 1600.0},
    {E::rCrash2, 1, 94, "crash2_OH_FF", 'b', false, 1400, 3.6, 24, 1600.0},
    {E::rCrash3, 0, 94, "crash3_OH_FF", 'b', false, 1400, 3.6, 24, 1600.0},
    {E::rChina1, 0, 94, "china1_OH_FF", 'c', false, 1400, 3.5, 20, 1600.0},
    {E::rChina2, 0, 94, "china2_OH_FF", 'c', false, 1400, 3.5, 20, 1600.0},
    {E::rSplash, 0, 30, "splash1_OH_P", 'b', false, 1200, 3.6, 24, 1600.0},
    {E::rSplash, 1, 94, "splash1_OH_F", 'b', false, 1200, 3.6, 24, 1600.0},
    {E::rBell, 0, 94, "bellchime_F", 'c', false, 512, 5.8, 48, 10000.0},
};
constexpr int kCymCount = static_cast<int>(sizeof(kCymTargets) / sizeof(kCymTargets[0]));
static_assert(kCymCount <= E::kBodies, "a body for every recorded cymbal stroke");

constexpr int kCymPre = 48;        // frames before the onset
constexpr double kCymMost = 2.8;   // s of a recording that are measured
constexpr double kCymTail = 0.06;  // ... and what of its end is left out

using Window = std::array<double, 2>;

// The windows a stroke's bands are measured in.
std::vector<Window> cymWindows(const CymTarget& t) {
    static const double kB[] = {0.000, 0.012, 0.032, 0.070, 0.140, 0.260,
                                0.460, 0.780, 1.250, 1.900, 2.600};
    static const double kC[] = {0.000, 0.010, 0.028, 0.065, 0.135, 0.260,
                                0.460, 0.780, 1.250, 1.900, 2.600};
    static const double kBrief[] = {0.000, 0.008, 0.022, 0.045, 0.085, 0.150, 0.260, 0.420, 0.650};
    const double* e = t.brief ? kBrief : (t.law == 'c' ? kC : kB);
    const int n = t.brief ? 8 : 10;
    std::vector<Window> w;
    for (int i = 0; i < n; ++i) w.push_back({e[i], e[i + 1]});
    return w;
}

double cymEdge(int b) { return 140.0 * std::pow(20000.0 / 140.0, b / 28.0); }
double cymCentre(int b) { return std::sqrt(cymEdge(b) * cymEdge(b + 1)); }

// The band a frequency is in, an edge belonging to the band under it.
int cymBandOf(double hz) {
    int b = 0;
    while (b + 1 < E::kBands && hz > cymEdge(b + 1)) ++b;
    return b;
}

// A symmetric Hann of n points, its ends zero.
std::vector<double> hann(int n) {
    std::vector<double> w(std::max(n, 0), 1.0);
    for (int i = 0; i < n && n > 1; ++i) w[i] = 0.5 - 0.5 * std::cos(2.0 * kPi * i / (n - 1));
    return w;
}

int ceilPow2(int n) {
    int p = 1;
    while (p < n) p *= 2;
    return p;
}

double medianOf(std::vector<double> v) {
    if (v.empty()) return 0.0;
    std::sort(v.begin(), v.end());
    const size_t n = v.size();
    return n % 2 == 1 ? v[n / 2] : 0.5 * (v[n / 2 - 1] + v[n / 2]);
}

// A sorted list's value at a share q of the way along it, between its points.
double shareOf(const std::vector<double>& sorted, double q) {
    const double at = q * (sorted.size() - 1);
    const size_t i = static_cast<size_t>(at);
    if (i + 1 >= sorted.size()) return sorted.back();
    return sorted[i] + (at - i) * (sorted[i + 1] - sorted[i]);
}

// A recording from 48 frames before its onset, as long as is measured.
Sound alignedOf(const Sound& x) {
    double peak = 0.0;
    for (int i = 0; i < x.size(); ++i)
        peak = std::max(peak, std::max(std::abs(x.l[i]), std::abs(x.r[i])));
    int onset = 0;
    while (onset < x.size() &&
           !(std::max(std::abs(x.l[onset]), std::abs(x.r[onset])) > 0.05 * peak))
        ++onset;
    if (onset >= x.size()) onset = 0;
    const int from = std::max(0, onset - kCymPre);
    const double seconds = std::min(kCymMost, x.size() / kRate - kCymTail);
    const int n = std::max(0, static_cast<int>(seconds * kRate));
    Sound y;
    y.l.assign(n, 0.0);
    y.r.assign(n, 0.0);
    for (int i = 0; i < n && from + i < x.size(); ++i) {
        y.l[i] = x.l[from + i];
        y.r[i] = x.r[from + i];
    }
    return y;
}

// Band powers in each window, each channel: [window][band]. A window is
// under a Hann; `whole` leaves the first one flat for its first third and
// closes it with a half Hann, so the onset is not windowed away.
using Powers = std::vector<std::array<double, E::kBands>>;
struct BandPowers {
    Powers l, r;
};

BandPowers bandPowers(const Sound& x, const std::vector<Window>& wins, bool whole) {
    BandPowers p;
    p.l.assign(wins.size(), std::array<double, E::kBands>{});
    p.r.assign(wins.size(), std::array<double, E::kBands>{});
    for (size_t wi = 0; wi < wins.size(); ++wi) {
        const int ia = static_cast<int>(wins[wi][0] * kRate);
        const int ib = std::min(x.size(), static_cast<int>(wins[wi][1] * kRate));
        const int nw = ib - ia;
        if (nw < 16) continue;
        std::vector<double> w;
        if (whole && wi == 0 && wins[wi][0] == 0.0) {
            const int flat = std::max(8, nw / 3);
            const int taper = nw - flat;
            w.assign(nw, 1.0);
            for (int i = 0; i < taper; ++i)
                w[flat + i] = 0.5 * (1.0 + std::cos(kPi * i / std::max(1, taper)));
        } else {
            w = hann(nw);
        }
        const int nfft = std::max(4096, ceilPow2(nw));
        std::vector<double> bl(nfft, 0.0), br(nfft, 0.0);
        double sum = 0.0;
        for (int i = 0; i < nw; ++i) {
            bl[i] = x.l[ia + i] * w[i];
            br[i] = x.r[ia + i] * w[i];
            sum += w[i] * w[i];
        }
        Spectrum fl, fr;
        fft(bl, fl);
        fft(br, fr);
        const double scale = 2.0 / (nfft * sum);
        int b = 0;
        for (size_t kb = 0; kb < fl.size(); ++kb) {
            const double f = kb * kRate / nfft;
            if (f < cymEdge(0)) continue;
            while (b < E::kBands && f >= cymEdge(b + 1)) ++b;
            if (b >= E::kBands) break;
            p.l[wi][b] += std::norm(fl[kb]) * scale;
            p.r[wi][b] += std::norm(fr[kb]) * scale;
        }
        for (int q = 0; q < E::kBands; ++q) {
            p.l[wi][q] += 1e-24;
            p.r[wi][q] += 1e-24;
        }
    }
    return p;
}

// A body mode: its frequency, ring, rise, each channel's amplitude and the
// right channel's lead (radians).
struct CymMode {
    double hz = 0.0, tau = 0.0, rise = 0.0, aL = 0.0, aR = 0.0, lead = 0.0;
};

// The body's clean modes: the lines of the spectrum (from 80 ms to 1.4 s; a
// short sound's from 8 to 280 ms) that stand out of the median about them,
// the strongest first, none too near one already taken; each then measured
// in a few windows for its ring, whether it rises, and its two channels.
std::vector<CymMode> bodyModes(const Sound& ref, int most, double highest, bool brief) {
    std::vector<CymMode> modes;
    if (most <= 0) return modes;
    const int s0 = static_cast<int>((brief ? 0.008 : 0.08) * kRate);
    const int s1 = std::min(ref.size(), static_cast<int>((brief ? 0.28 : 1.4) * kRate));
    const int nw = s1 - s0;
    if (nw < 256) return modes;
    std::vector<double> bl(nw), br(nw);
    {
        const std::vector<double> w = hann(nw);
        for (int i = 0; i < nw; ++i) {
            bl[i] = ref.l[s0 + i] * w[i];
            br[i] = ref.r[s0 + i] * w[i];
        }
    }
    Spectrum xl, xr;
    fft(bl, xl);
    fft(br, xr);
    const int bins = static_cast<int>(xl.size());
    std::vector<double> p(bins), db(bins);
    for (int k = 0; k < bins; ++k) {
        p[k] = 0.5 * (std::norm(xl[k]) + std::norm(xr[k])) + 1e-30;
        db[k] = 10.0 * std::log10(p[k]);
    }
    const double df = kRate / nw;
    const int half = brief ? std::max(8, static_cast<int>(std::lround(80.0 / df)))
                           : std::max(10, static_cast<int>(std::lround(60.0 / df)));
    const double lowest = brief ? 250.0 : 140.0;
    const double stands = brief ? 13.0 : 12.0;
    std::vector<std::pair<double, int>> scored;
    for (int k = 1; k + 1 < bins; ++k) {
        const double f = k * df;
        if (!(p[k] > p[k - 1] && p[k] > p[k + 1]) || f < lowest || f > highest) continue;
        const int lo = std::max(1, k - half), hi = std::min(bins, k + half + 1);
        const double med = medianOf(std::vector<double>(db.begin() + lo, db.begin() + hi));
        if (db[k] - med >= stands) scored.push_back({p[k], k});
    }
    std::sort(scored.begin(), scored.end(),
              [](const auto& a, const auto& b) { return a.first > b.first; });
    std::vector<double> chosen;
    for (const auto& s : scored) {
        const int k = s.second;
        double fm = k * df;
        if (!brief) {
            const double a = std::log(p[k - 1] + 1e-30), b = std::log(p[k] + 1e-30),
                         c = std::log(p[k + 1] + 1e-30);
            const double d = std::clamp(0.5 * (a - c) / (a - 2.0 * b + c + 1e-30), -0.5, 0.5);
            fm = (k + d) * df;
        }
        const double apart = brief ? std::max(25.0, 0.02 * fm) : std::max(18.0, 0.015 * fm);
        bool near = false;
        for (double f0 : chosen) near = near || std::abs(fm - f0) < apart;
        if (near) continue;
        chosen.push_back(fm);
        if (static_cast<int>(chosen.size()) >= most) break;
    }
    std::sort(chosen.begin(), chosen.end());
    if (chosen.empty()) return modes;

    static const Window kLong[] = {
        {0.02, 0.10}, {0.10, 0.28}, {0.28, 0.65}, {0.65, 1.30}, {1.30, 2.20}};
    static const Window kShort[] = {{0.004, 0.025}, {0.025, 0.065}, {0.065, 0.140}, {0.140, 0.280}};
    const Window* wins = brief ? kShort : kLong;
    const int count = brief ? 4 : 5;
    struct Cut {
        bool on = false;
        int nfft = 0;
        double scale = 0.0, length = 0.0;
        Spectrum l, r;
    };
    std::vector<Cut> cut(count);
    std::vector<double> tc(count);
    for (int wi = 0; wi < count; ++wi) {
        tc[wi] = 0.5 * (wins[wi][0] + wins[wi][1]);
        const int ia = static_cast<int>(wins[wi][0] * kRate);
        const int ib = std::min(ref.size(), static_cast<int>(wins[wi][1] * kRate));
        const int nn = ib - ia;
        if (nn < 64) continue;
        Cut& c = cut[wi];
        c.on = true;
        c.nfft = std::max(8192, ceilPow2(nn * 2));
        c.length = wins[wi][1] - wins[wi][0];
        const std::vector<double> w = hann(nn);
        std::vector<double> al(c.nfft, 0.0), ar(c.nfft, 0.0);
        double sum = 0.0;
        for (int i = 0; i < nn; ++i) {
            al[i] = ref.l[ia + i] * w[i];
            ar[i] = ref.r[ia + i] * w[i];
            sum += w[i] * w[i];
        }
        fft(al, c.l);
        fft(ar, c.r);
        c.scale = 2.0 / (c.nfft * sum);
    }
    for (double fm : chosen) {
        std::vector<double> pl(count, 0.0), pr(count, 0.0), lead(count, 0.0);
        for (int wi = 0; wi < count; ++wi) {
            const Cut& c = cut[wi];
            if (!c.on) continue;
            const double dff = kRate / c.nfft;
            const double bw = brief ? std::max(8.0, 1.5 / c.length) : std::max(4.5, 1.2 / c.length);
            const double in = brief ? 18.0 : 12.0, out = brief ? 60.0 : 40.0;
            const int top = static_cast<int>(c.l.size()) - 1;
            const auto first = [&](double hz) {
                return std::clamp(static_cast<int>(std::ceil(hz / dff - 1e-9)), 0, top + 1);
            };
            const auto last = [&](double hz) {
                return std::clamp(static_cast<int>(std::floor(hz / dff + 1e-9)), -1, top);
            };
            std::vector<double> gl, gr;
            for (int side = 0; side < 2; ++side) {
                const int a = first(side == 0 ? fm - out : fm + in);
                const int b = last(side == 0 ? fm - in : fm + out);
                for (int k = a; k <= b; ++k) {
                    gl.push_back(std::norm(c.l[k]));
                    gr.push_back(std::norm(c.r[k]));
                }
            }
            const double bgL = gl.empty() ? 0.0 : medianOf(gl) * c.scale;
            const double bgR = gr.empty() ? 0.0 : medianOf(gr) * c.scale;
            for (int k = first(fm - bw); k <= last(fm + bw); ++k) {
                pl[wi] += std::max(0.0, std::norm(c.l[k]) * c.scale - bgL);
                pr[wi] += std::max(0.0, std::norm(c.r[k]) * c.scale - bgR);
            }
            const int kc = std::clamp(static_cast<int>(std::lround(fm / dff)), 0, top);
            lead[wi] = std::arg(c.r[kc] * std::conj(c.l[kc]));
        }
        std::vector<double> rms(count);
        for (int wi = 0; wi < count; ++wi) rms[wi] = std::sqrt(0.5 * (pl[wi] + pr[wi]) + 1e-24);
        int pk = 0;
        if (!brief)
            for (int wi = 1; wi < 3; ++wi)
                if (rms[wi] > rms[pk]) pk = wi;
        if (rms[pk] < 1e-5) continue;
        // The ring: a line through the windows' levels (in the logarithm)
        // from the loudest on.
        std::vector<int> valid;
        for (int wi = pk; wi < count; ++wi)
            if (rms[wi] > rms[pk] * (brief ? 0.04 : 0.03)) valid.push_back(wi);
        CymMode m;
        m.hz = fm;
        if (valid.size() >= 2) {
            double sx = 0, sy = 0, sxx = 0, sxy = 0;
            for (int wi : valid) {
                const double x = tc[wi] - tc[pk], y = std::log(rms[wi]);
                sx += x;
                sy += y;
                sxx += x * x;
                sxy += x * y;
            }
            const double n = static_cast<double>(valid.size());
            const double slope = (n * sxy - sx * sy) / (n * sxx - sx * sx);
            m.tau = brief ? std::clamp(-1.0 / std::min(slope, -1.5), 0.012, 0.35)
                          : std::clamp(-1.0 / std::min(slope, -0.15), 0.04, 5.0);
        } else {
            m.tau = brief ? 0.045 : 0.25;
        }
        double gain = std::exp(-tc[pk] / m.tau);
        m.rise = brief ? 0.0015 : 0.002;
        if (!brief && pk >= 1 && rms[pk] > rms[0] * 1.25) {
            m.rise = std::clamp(tc[pk] * 0.45, 0.010, 0.12);
            gain = (1.0 - std::exp(-tc[pk] / m.rise)) * std::exp(-tc[pk] / m.tau);
        }
        m.aL = std::sqrt(2.0 * pl[pk]) / std::max(gain, 0.15);
        m.aR = std::sqrt(2.0 * pr[pk]) / std::max(gain, 0.15);
        if (!brief && m.aL > 1e-9 && m.aR > 1e-9) {
            const double ratio = std::clamp(m.aR / m.aL, 0.5, 2.0);
            const double mean = std::sqrt(0.5 * (m.aL * m.aL + m.aR * m.aR));
            m.aL = mean * std::sqrt(2.0 / (1.0 + ratio * ratio));
            m.aR = m.aL * ratio;
        }
        m.lead = lead[pk];
        modes.push_back(m);
    }
    return modes;
}

// The modes played back for n frames, each at a phase of its own.
Sound playModes(const std::vector<CymMode>& modes, int n, unsigned& seed) {
    Sound y;
    y.l.assign(n, 0.0);
    y.r.assign(n, 0.0);
    for (const CymMode& m : modes) {
        seed = seed * 1664525u + 1013904223u;
        const double p0 = 2.0 * kPi * ((seed >> 8) & 0xFFFFFF) / 16777216.0;
        const double w = 2.0 * kPi * m.hz / kRate;
        for (int i = 0; i < n; ++i) {
            const double t = i / kRate;
            const double env = (1.0 - std::exp(-t / m.rise)) * std::exp(-t / m.tau);
            y.l[i] += env * m.aL * std::cos(w * i + p0);
            y.r[i] += env * m.aR * std::cos(w * i + p0 + m.lead);
        }
    }
    return y;
}

// A band's part as it rings from the stroke: what does not bloom falls from
// one; what blooms leaves a reservoir that empties into it over the bloom.
double envShape(double t, double ts, double tb, double beta) {
    if (beta > 0.0 && std::abs(ts - tb) > 1e-4)
        return (1.0 - beta) * std::exp(-t / ts) +
               beta * (ts / (ts - tb)) * (std::exp(-t / ts) - std::exp(-t / tb));
    if (beta > 0.0) return (1.0 - beta) * std::exp(-t / ts) + beta * (t / ts) * std::exp(-t / ts);
    return std::exp(-t / ts);
}

// A stroke as its recording measures.
struct CymFit {
    Sound ref;
    double peak = 0.0;  // dB
    std::vector<CymMode> modes;
    std::array<double, E::kBands> fast{}, fastTau{}, modal{}, modalTau{}, turb{}, turbTau{},
        bloom{}, beta{}, ild{}, share{}, ratio{};
    // What its decay time makes of it (the rule below): the share of its
    // body its sheet rings, and for a stroke that is not all sheet, what its
    // noise in time needs: each group's swells and how alike its channels
    // are, and how far the fit lies from the recording's fine envelope.
    double decayMs = 0.0, mix = 1.0, fineDb = 0.0, click = 0.0, clickDb = 0.0;
    // Its rings as its windows gave them, whatever was made of them since:
    // what the hi-hat's pedal law is made of.
    std::array<double, E::kBands> lawFast{}, lawSlow{}, lawTurb{};
    std::array<double, E::kParts> swellFast{}, swellSlow{}, common{};
    // Its body's modes as the long windows found them come first (`own` of
    // them); the lines of a stroke that is not all sheet follow. And how
    // long each group of its bands takes to come up, ms.
    int own = 0;
    std::vector<double> ownAmp;  // ... each as loud as it was measured by itself
    std::array<double, E::kParts> onsetMs{};
};

// --- the decay-time rule -------------------------------------------------------------------------
//
// How a stroke sounds is decided by how long it rings, measured from its own
// recording. A sheet's frame is 43 ms long and its partials ring 15 ms at
// the least: a closed hi-hat, whose bands are gone in 35 ms, is over before
// the sheet has said anything, and is noise in time from its first sample
// to its last. An open one is a second of partials and is the sheet's. One
// in between is both, in the measure that it rings.
//
// The measure is the stroke's decay time: from its onset, the time after
// which what is left of its energy (both channels, every frequency) is
// 40 dB under the whole (Schroeder's backward integral, the recording's own
// floor taken off first and the integral stopped where the sound reaches
// it). At or under `kDecayNoiseMs` the stroke is all noise in time
// (`sheetMix` 0), at or over `kDecaySheetMs` all sheet (1), and between
// them the sheet's share rises evenly with the time.
constexpr double kDecayNoiseMs = 240.0;
constexpr double kDecaySheetMs = 1250.0;

double sheetMixOf(double decayMs) {
    return std::clamp((decayMs - kDecayNoiseMs) / (kDecaySheetMs - kDecayNoiseMs), 0.0, 1.0);
}

// A whole recording's decay time, ms.
double decayTimeMs(const Sound& x) {
    const int n = x.size();
    if (n < 2) return 0.0;
    double peak = 0.0;
    for (int i = 0; i < n; ++i) peak = std::max(peak, std::max(std::abs(x.l[i]), std::abs(x.r[i])));
    int onset = 0;
    while (onset < n && !(std::max(std::abs(x.l[onset]), std::abs(x.r[onset])) > 0.05 * peak))
        ++onset;
    if (onset >= n) return 0.0;
    std::vector<double> sum(n + 1, 0.0);
    for (int i = 0; i < n; ++i) sum[i + 1] = sum[i] + x.l[i] * x.l[i] + x.r[i] * x.r[i];
    // The floor: the quietest 20 ms after the onset. The sound has reached
    // it at the first 20 ms after its loudest that are within 6 dB of it.
    const int w = static_cast<int>(0.02 * kRate);
    int end = n;
    double floor = 0.0;
    if (n - onset > 2 * w) {
        floor = 1e300;
        double most = -1.0;
        int loudest = onset;
        for (int i = onset; i + w <= n; ++i) {
            const double m = (sum[i + w] - sum[i]) / w;
            floor = std::min(floor, m);
            if (m > most) {
                most = m;
                loudest = i;
            }
        }
        for (int i = loudest; i + w <= n; ++i)
            if ((sum[i + w] - sum[i]) / w < 4.0 * floor) {
                end = i;
                break;
            }
    }
    const int from = std::max(0, onset - kCymPre);
    const double whole = sum[end] - sum[from] - floor * (end - from);
    if (!(whole > 0.0)) return 0.0;
    for (int i = from; i < end; ++i) {
        const double left = sum[end] - sum[i] - floor * (end - i);
        if (left < 1e-4 * whole) return 1000.0 * (i - from) / kRate;
    }
    return 1000.0 * (end - from) / kRate;
}

// --- a short stroke's lines and its onset --------------------------------------------------------
//
// What the sheet rings of a stroke has its partials from the sheet. What it
// does not ring (the grain) is noise, and has none: yet a closed hi-hat is
// some forty partials that ring 20 to 100 ms from 200 Hz to 16 kHz, and
// without them it is paper. They are too short for the windows the long
// strokes' bodies are measured in, and they are not only low. So a stroke
// that is not all sheet is searched once more for them, where they are: the
// spectrum of its first half decay time (60 ms at the least, 500 at the
// most; from a millisecond after the stroke, past the stick's click), every
// line from `kLineLowest` to `kLineHighest` that stands `kLineStands` dB over
// the median about it, the strongest first, none nearer one already taken
// than two and a half bins of that spectrum or half a percent (the pool's
// bins are a quarter of a percent wide). A line's level is its own in that
// spectrum, each channel's, over the median; its ring is a line through its
// levels in four windows that are as long as the stroke is (2 to 20, 20 to
// 50, 50 to 110 and 110 to 220 ms for a decay time of 210 ms, and in that
// measure longer), from the louder of the first two on; and it rises as its
// group of bands does (`onsetTimes`), so a pedalled chick's lines come up
// with its plates and a stick's are there at once. The grain's share of the
// stroke is all these lines stand for: their power is times (1 − `sheetMix`),
// and a stroke that is all sheet has none.
constexpr double kLineStands = 9.0;       // dB over the median about it
constexpr double kLineLowest = 150.0;     // Hz
constexpr double kLineHighest = 16000.0;  // Hz
constexpr double kLineOnsetMs = 6.0;      // a group slower than this to come up has none

// How long each group of bands takes to come up: from the onset to where
// its power (under a Hann window of 2.7 ms for the high bands, 5.3 for the
// middle, 21 for the low; 8 frames apart) is first within 6 dB of its
// loudest in the stroke's first 80 ms, ms. A stick's stroke is there at
// once in every group (0); a pedal's plates take some 10 ms to meet.
std::array<double, E::kParts> onsetTimes(const Sound& ref, const std::array<int, E::kBands>& part) {
    static const int kSizes[E::kParts] = {1024, 256, 128};
    std::array<double, E::kParts> out{};
    for (int g = 0; g < E::kParts; ++g) {
        const int size = kSizes[g];
        constexpr int hop = 8;
        const int frames = static_cast<int>(0.08 * kRate) / hop;
        const std::vector<double> w = hann(size);
        std::vector<double> bl(size), br(size), power(frames, 0.0);
        Spectrum fl, fr;
        double most = 0.0;
        for (int j = 0; j < frames; ++j) {
            const int from = j * hop - size / 2;
            for (int i = 0; i < size; ++i) {
                const int at = from + i;
                const bool in = at >= 0 && at < ref.size();
                bl[i] = in ? ref.l[at] * w[i] : 0.0;
                br[i] = in ? ref.r[at] * w[i] : 0.0;
            }
            fft(bl, fl);
            fft(br, fr);
            for (size_t kb = 1; kb < fl.size(); ++kb) {
                const double hz = kb * kRate / size;
                if (hz < cymEdge(0) || hz >= cymEdge(E::kBands)) continue;
                if (std::clamp(part[cymBandOf(hz)], 0, E::kParts - 1) != g) continue;
                power[j] += std::norm(fl[kb]) + std::norm(fr[kb]);
            }
            most = std::max(most, power[j]);
        }
        int first = 0;
        while (first + 1 < frames && power[first] < 0.25 * most) ++first;
        // A step under the window is a quarter up a tenth of the window
        // before the window's middle reaches it.
        out[g] = std::max(0.0, 1000.0 * (first * hop + 0.1 * size - kCymPre) / kRate);
    }
    return out;
}

// The lines of a stroke that is not all sheet (above), `most` at the most,
// past the modes its body has already.
std::vector<CymMode> grainModes(const Sound& ref, const std::vector<CymMode>& taken, double decayMs,
                                double mix, int most, const std::array<double, E::kParts>& onsetMs,
                                const std::array<int, E::kBands>& part) {
    std::vector<CymMode> modes;
    if (most <= 0 || !(mix < 1.0)) return modes;
    const int s0 = kCymPre + static_cast<int>(0.001 * kRate);
    const int s1 = std::min(
        ref.size(), kCymPre + static_cast<int>(std::clamp(0.0005 * decayMs, 0.06, 0.5) * kRate));
    const int nw = s1 - s0;
    if (nw < 1024) return modes;
    const std::vector<double> w = hann(nw);
    std::vector<double> bl(nw), br(nw);
    double wSum = 0.0;
    for (int i = 0; i < nw; ++i) {
        bl[i] = ref.l[s0 + i] * w[i];
        br[i] = ref.r[s0 + i] * w[i];
        wSum += w[i] * w[i];
    }
    Spectrum xl, xr;
    fft(bl, xl);
    fft(br, xr);
    const int bins = static_cast<int>(xl.size());
    const double df = kRate / nw;
    const double scale = 2.0 / (nw * wSum);
    std::vector<double> p(bins);
    for (int k = 0; k < bins; ++k) {
        p[k] = 0.5 * (std::norm(xl[k]) + std::norm(xr[k])) * scale + 1e-30;
    }
    const auto about = [&](const std::vector<double>& v, int k) {
        const int half =
            std::max(8, static_cast<int>(std::lround(std::max(80.0, 0.05 * k * df) / df)));
        const int lo = std::max(1, k - half), hi = std::min(bins, k + half + 1);
        return medianOf(std::vector<double>(v.begin() + lo, v.begin() + hi));
    };
    struct Line {
        double power;
        int k;
    };
    std::vector<Line> lines;
    for (int k = 3; k + 3 < bins; ++k) {
        const double f = k * df;
        if (f < kLineLowest || f > kLineHighest || !(p[k] > p[k - 1] && p[k] >= p[k + 1])) continue;
        if (10.0 * std::log10(p[k] / (about(p, k) + 1e-30)) >= kLineStands)
            lines.push_back({p[k], k});
    }
    std::sort(lines.begin(), lines.end(),
              [](const Line& a, const Line& b) { return a.power > b.power; });
    struct Chosen {
        double hz;
        int k;
    };
    std::vector<Chosen> chosen;
    std::vector<double> places;
    for (const CymMode& m : taken) places.push_back(m.hz);
    for (const Line& line : lines) {
        const int k = line.k;
        // The engine strikes a body's modes at the stroke: a group that
        // takes its time (a pedal's plates meeting) keeps its noise, which
        // arrives through its swell.
        if (onsetMs[std::clamp(part[cymBandOf(k * df)], 0, E::kParts - 1)] > kLineOnsetMs) continue;
        const double a = std::log(p[k - 1]), b = std::log(p[k]), c = std::log(p[k + 1]);
        const double d = std::clamp(0.5 * (a - c) / (a - 2.0 * b + c - 1e-30), -0.5, 0.5);
        const double fm = (k + d) * df;
        const double apart = std::max(2.5 * df, 0.005 * fm);
        bool near = false;
        for (double f0 : places) near = near || std::abs(fm - f0) < apart;
        if (near) continue;
        places.push_back(fm);
        chosen.push_back({fm, k});
        if (static_cast<int>(chosen.size()) >= most) break;
    }
    if (chosen.empty()) return modes;
    std::sort(chosen.begin(), chosen.end(),
              [](const Chosen& a, const Chosen& b) { return a.hz < b.hz; });

    // The same spectrum a quarter, a half, one, two and four spans later:
    // there the lines stand as far apart as in the first, and a line's fall
    // from one to the next is its ring. In each, a line is the five bins
    // about it (those nearer another line are that line's) over the ground
    // about them (the median of the ten bins either side past them). The
    // last (`kStruck`) is the span once more under a window that falls
    // from one at the stroke to nothing at its end: a line's level is read
    // there, where most of it is.
    constexpr int kLater = 7, kStruck = 6;
    static const double kAfter[kLater] = {0.0, 0.25, 0.5, 1.0, 2.0, 4.0, 0.0};
    std::vector<double> falling(nw);
    double fallSum = 0.0;
    for (int i = 0; i < nw; ++i) {
        falling[i] = 0.5 * (1.0 + std::cos(kPi * i / nw));
        fallSum += falling[i] * falling[i];
    }
    const double fallScale = 2.0 / (nw * fallSum);
    const int found = static_cast<int>(chosen.size());
    const double longer = std::max(1.0, decayMs / 210.0);
    std::array<bool, kLater> on{};
    std::array<double, kLater> after{};
    std::vector<double> lineL(kLater * found, 0.0), lineR(kLater * found, 0.0),
        all(kLater * found, 0.0), ground(kLater * found, 0.0);
    for (int j = 0; j < kLater; ++j) {
        const int from = s0 + static_cast<int>(kAfter[j] * nw);
        if (from + nw > ref.size()) continue;
        on[j] = true;
        after[j] = (from - s0) / kRate;
        const std::vector<double>& wj = j == kStruck ? falling : w;
        const double scaleJ = j == kStruck ? fallScale : scale;
        Spectrum yl = xl, yr = xr;
        if (j > 0) {
            for (int i = 0; i < nw; ++i) {
                bl[i] = ref.l[from + i] * wj[i];
                br[i] = ref.r[from + i] * wj[i];
            }
            fft(bl, yl);
            fft(br, yr);
        }
        for (int i = 0; i < found; ++i) {
            const int k0 = chosen[i].k;
            std::vector<double> nearL, nearR;
            for (int k = k0 - 14; k <= k0 + 14; ++k)
                if (k >= 1 && k < bins && std::abs(k - k0) >= 4) {
                    nearL.push_back(std::norm(yl[k]) * scaleJ);
                    nearR.push_back(std::norm(yr[k]) * scaleJ);
                }
            const double gL = medianOf(nearL), gR = medianOf(nearR);
            for (int k = k0 - 2; k <= k0 + 2; ++k) {
                bool mine = k >= 1 && k < bins;
                for (int q = 0; q < found && mine; ++q)
                    mine = q == i || std::abs(k - chosen[q].k) > std::abs(k - k0) ||
                           (std::abs(k - chosen[q].k) == std::abs(k - k0) && q > i);
                if (!mine) continue;
                const double vL = std::norm(yl[k]) * scaleJ, vR = std::norm(yr[k]) * scaleJ;
                lineL[j * found + i] += std::max(0.0, vL - gL);
                lineR[j * found + i] += std::max(0.0, vR - gR);
                all[j * found + i] += 0.5 * (vL + vR);
                ground[j * found + i] += 0.5 * (gL + gR);
            }
        }
    }
    // What a line of one at `hz` that rises in `rise` and rings `tau`
    // leaves in the same bins (those of line i) of the search's spectrum
    // and of the falling window's: measured as the recording's is.
    const auto unit = [&](int i, double hz, double rise, double tau, double& searched,
                          double& struck) {
        const int k0 = chosen[i].k;
        searched = 1e-30;
        struck = 1e-30;
        const double keepRing = std::exp(-1.0 / (tau * kRate));
        const double keepRise = std::exp(-1.0 / (rise * kRate));
        const double t0 = (s0 - kCymPre) / kRate;
        for (int k = k0 - 2; k <= k0 + 2; ++k) {
            bool mine = k >= 1 && k < bins;
            for (int q = 0; q < found && mine; ++q)
                mine = q == i || std::abs(k - chosen[q].k) > std::abs(k - k0) ||
                       (std::abs(k - chosen[q].k) == std::abs(k - k0) && q > i);
            if (!mine) continue;
            // (The line's other half, at −hz, is nowhere near.)
            const double turn = 2.0 * kPi * (hz / kRate - static_cast<double>(k) / nw);
            const std::complex<double> step(std::cos(turn), std::sin(turn));
            std::complex<double> at(0.5, 0.0), accW = 0.0, accF = 0.0;
            double ring = std::exp(-t0 / tau), risen = std::exp(-t0 / rise);
            for (int n = 0; n < nw; ++n) {
                const std::complex<double> v = at * ((1.0 - risen) * ring);
                accW += v * w[n];
                accF += v * falling[n];
                at *= step;
                ring *= keepRing;
                risen *= keepRise;
            }
            searched += std::norm(accW) * scale;
            struck += std::norm(accF) * fallScale;
        }
    };
    // A stroke's own ring, were it one: what a line seen once only rings
    // for at the most.
    const double plain = 0.001 * decayMs / 4.6;
    const double share = std::sqrt(1.0 - mix);
    for (int i = 0; i < found; ++i) {
        const auto power = [&](int j) {
            return 0.5 * (lineL[j * found + i] + lineR[j * found + i]) + 1e-30;
        };
        // The spectra that hold it: from the first on, while it stands over
        // its ground and within 30 dB of where it began.
        std::vector<int> seen(1, 0);
        for (int j = 1;
             j < kStruck && on[j] && power(j) > ground[j * found + i] && power(j) > 1e-3 * power(0);
             ++j)
            seen.push_back(j);
        CymMode m;
        m.hz = chosen[i].hz;
        m.tau = plain;
        if (seen.size() >= 2) {
            double sx = 0, sy = 0, sxx = 0, sxy = 0;
            for (int j : seen) {
                const double x = after[j], y = 0.5 * std::log(power(j));
                sx += x;
                sy += y;
                sxx += x * x;
                sxy += x * y;
            }
            const double n = static_cast<double>(seen.size());
            const double slope = (n * sxy - sx * sy) / (n * sxx - sx * sx);
            m.tau = -1.0 / std::min(slope, -1e-3);
        }
        // No ring is longer than the recording allows: in no later spectrum
        // may the line be louder than all its place holds there (which is
        // what keeps a line the noise took over from whistling on).
        for (int j = 1; j < kStruck; ++j)
            if (on[j] && all[j * found + i] < power(0))
                m.tau = std::min(m.tau, 2.0 * after[j] / std::log(power(0) / all[j * found + i]));
        m.tau = std::clamp(m.tau, 0.015, 0.35 * longer);
        // Its rise: as fast as its group of bands comes up, or as much
        // slower (to 30 ms, times how long the stroke is) as brings what
        // the falling window holds of it, against what the search's does,
        // nearest the recording's. (A closed hi-hat's lines are not there
        // at the stick: they come up over its first 10 to 20 ms, while the
        // plates rattle. Run back to the stroke as if they fell from it,
        // they would be 10 dB over the recording in its first milliseconds.)
        const int g = std::clamp(part[cymBandOf(m.hz)], 0, E::kParts - 1);
        const double quick = std::max(0.0015, 0.00145 * onsetMs[g]);
        const double slow = std::max(quick, 0.03 * longer);
        const double early = 0.5 * (lineL[kStruck * found + i] + lineR[kStruck * found + i]);
        const double want = std::log(power(0) / (early + 1e-30));
        constexpr int nRises = 8;
        double held = 1.0, least = 1e300;
        for (int q = 0; q < nRises; ++q) {
            const double rise = quick * std::pow(slow / quick, q / static_cast<double>(nRises - 1));
            double searched = 0.0, struck = 0.0;
            unit(i, m.hz, rise, m.tau, searched, struck);
            const double off = std::abs(std::log(searched / struck) - want);
            if (off < least) {
                least = off;
                m.rise = rise;
                held = searched;
            }
        }
        // Its level: what the search's spectrum holds of it, each channel,
        // against what a line of one that rises and rings so leaves there.
        m.aL = share * std::sqrt(lineL[i] / held);
        m.aR = share * std::sqrt(lineR[i] / held);
        m.lead = std::arg(xr[chosen[i].k] * std::conj(xl[chosen[i].k]));
        if (std::hypot(m.aL, m.aR) < 1e-7) continue;
        modes.push_back(m);
    }
    return modes;
}

// --- a stroke's noise in time --------------------------------------------------------------------
//
// A stroke that is not all sheet (`sheetMix` under 1) is heard, in that
// measure, as each band's noise under an envelope the engine makes a control
// tick at a time, and the windows the sheet is measured in (8 ms and more)
// are too long to say what that envelope does in its first milliseconds:
// run back to the stroke from its first window, a closed hi-hat's attack
// comes out 5 dB over the recording's, and a pedalled chick, whose plates
// take 10 ms to meet, starts at once. So such a stroke's bands are measured
// again in time: each band's power under windows as short as its width
// allows (2.7 ms above 6 kHz, 43 ms below 700 Hz), an eighth of a window
// apart, against the engine's own envelope for the band, tick by tick as the
// engine makes it, under the same windows. What is fitted, by the difference
// in dB over the stroke (the earlier the more, down to 40 dB under the
// band's loudest): each band's fast attack (amount and decay) and its
// body's level and ring (the partials' and the continuum's together, as the
// windows shared them), and for each group of bands the two swells (the
// attack's and the body's: raised cosines the stroke's energy arrives
// through, 0 to 40 ms), a swell being kept only where it is worth its
// length.

constexpr int kFineTick = 16;  // the engine's control tick at the recordings' rate
// An attack's swell is as long as three times its group's onset at the most
// (a raised cosine's power is a quarter given 0.35 of the way along it).
constexpr double kSwellPerOnset = 3.0;
constexpr int kFineSizes[] = {128, 256, 512, 1024, 2048};

// The window a band is measured under: three bins of it in the band, or more.
int fineSize(int b) {
    const double width = cymEdge(b + 1) - cymEdge(b);
    return std::clamp(ceilPow2(static_cast<int>(std::ceil(3.0 * kRate / width))), 128, 2048);
}

// Each band's power (the channels' mean) in its frames: frame j under a Hann
// window centred j eighths of a window from the start, to `span` frames.
using Fine = std::array<std::vector<double>, E::kBands>;
Fine fineBands(const Sound& x, int span) {
    Fine out;
    for (int size : kFineSizes) {
        std::vector<int> mine;
        for (int b = 0; b < E::kBands; ++b)
            if (fineSize(b) == size) mine.push_back(b);
        if (mine.empty()) continue;
        const int hop = size / 8;
        const int frames = span / hop + 1;
        for (int b : mine) out[b].assign(frames, 0.0);
        std::vector<double> w(size);
        double sum = 0.0;
        for (int i = 0; i < size; ++i) {
            w[i] = 0.5 - 0.5 * std::cos(2.0 * kPi * (i + 0.5) / size);
            sum += w[i] * w[i];
        }
        const double scale = 2.0 / (size * sum);
        std::vector<double> bl(size), br(size);
        Spectrum fl, fr;
        for (int j = 0; j < frames; ++j) {
            const int from = j * hop - size / 2;
            for (int i = 0; i < size; ++i) {
                const int at = from + i;
                const bool in = at >= 0 && at < x.size();
                bl[i] = in ? x.l[at] * w[i] : 0.0;
                br[i] = in ? x.r[at] * w[i] : 0.0;
            }
            fft(bl, fl);
            fft(br, fr);
            for (size_t kb = 1; kb < fl.size(); ++kb) {
                const double hz = kb * kRate / size;
                if (hz < cymEdge(0) || hz >= cymEdge(E::kBands)) continue;
                int b = 0;
                while (b + 1 < E::kBands && hz >= cymEdge(b + 1)) ++b;
                if (fineSize(b) != size) continue;
                out[b][j] += 0.5 * (std::norm(fl[kb]) + std::norm(fr[kb])) * scale;
            }
        }
    }
    return out;
}

// The share of a swell of `length` ticks given after t of them (the
// engine's swellAt).
double fineSwell(int t, int length) {
    if (t <= 0) return 0.0;
    if (t >= length) return 1.0;
    const double x = static_cast<double>(t) / length;
    return x - std::sin(2.0 * kPi * x) / (2.0 * kPi);
}

// One part of a band as the engine's ticks make it, for an amount of one:
// its power at each tick's middle. It arrives through a swell of `swell`
// ticks (in power, as the engine delivers it), rings with `tau`, and the
// share `beta` of it goes first into a reservoir that empties over `bloom`.
std::vector<double> finePart(int ticks, int swell, double tau, double bloom, double beta) {
    const double dt = kFineTick / kRate;
    const double inv = 1.0 / tau, invB = 1.0 / std::max(bloom, 1e-4);
    const double kS = std::exp(-dt * inv), kY = std::exp(-dt * invB);
    const double diff = invB - inv;
    const double kTr = std::abs(diff) > 1e-4 ? invB * (kS - kY) / diff : invB * dt * kS;
    std::vector<double> p(ticks);
    double s = 0.0, y = 0.0, given = 0.0, last = 0.0;
    for (int m = 0; m < ticks; ++m) {
        const double total = fineSwell(m + 1, swell);
        const double fresh = total * total - given;
        given = total * total;
        s = std::sqrt(s * s + (1.0 - beta) * (1.0 - beta) * fresh);
        y = std::sqrt(y * y + beta * beta * fresh);
        const double start = m == 0 ? s * s : last;
        s = kS * s + kTr * y;
        y *= kY;
        last = s * s;
        p[m] = 0.5 * (start + last);
    }
    return p;
}

// ... and under a band's windows: what its frames would measure of it.
std::vector<double> fineFrames(const std::vector<double>& ticks, int size, int frames) {
    const int hop = size / 8;
    const int per = size / kFineTick;
    std::vector<double> w(per, 0.0);
    double sum = 0.0;
    for (int i = 0; i < size; ++i) {
        const double v = 0.5 - 0.5 * std::cos(2.0 * kPi * (i + 0.5) / size);
        w[i / kFineTick] += v * v;
        sum += v * v;
    }
    std::vector<double> out(frames, 0.0);
    for (int j = 0; j < frames; ++j) {
        // The stroke starts where the recording's does.
        const int first = j * hop - size / 2 - kCymPre;
        const int from = first >= 0 ? first / kFineTick : -((-first + kFineTick - 1) / kFineTick);
        double acc = 0.0;
        for (int q = 0; q < per; ++q) {
            const int at = from + q;
            if (at >= 0 && at < static_cast<int>(ticks.size())) acc += w[q] * ticks[at];
        }
        out[j] = acc / sum;
    }
    return out;
}

// How far a band's envelope (its noise and its body's modes, `lines`) lies
// from the recording's, dB squared: each frame by its weight, both over the
// band's floor.
double fineCost(const std::vector<double>& want, const std::vector<double>& lines,
                const std::vector<double>& fast, const std::vector<double>& body, double f2,
                double g2, const std::vector<double>& weight, double floor) {
    double sum = 0.0, total = 0.0;
    for (size_t j = 0; j < want.size(); ++j) {
        if (weight[j] <= 0.0) continue;
        const double d =
            10.0 * std::log10((f2 * fast[j] + g2 * body[j] + lines[j] + floor) / (want[j] + floor));
        sum += weight[j] * d * d;
        total += weight[j];
    }
    return sum / std::max(total, 1e-12);
}

// The two amounts (squared) that bring a band's fast and body shapes, beside
// its body's modes (`lines`), nearest the recording: least squares by each frame's share first,
// then (asked to `search`) steps of each amount up and down while the cost in dB falls.
double fineAmounts(const std::vector<double>& want, const std::vector<double>& lines,
                   const std::vector<double>& fast, const std::vector<double>& body,
                   const std::vector<double>& weight, double floor, bool search, double& f2,
                   double& g2) {
    double aff = 0, afg = 0, agg = 0, bf = 0, bg = 0;
    for (size_t j = 0; j < want.size(); ++j) {
        if (weight[j] <= 0.0) continue;
        const double u = weight[j] / ((want[j] + floor) * (want[j] + floor));
        const double rest = std::max(want[j] - lines[j], 0.0);
        aff += u * fast[j] * fast[j];
        afg += u * fast[j] * body[j];
        agg += u * body[j] * body[j];
        bf += u * fast[j] * rest;
        bg += u * body[j] * rest;
    }
    const double det = aff * agg - afg * afg;
    f2 = det > 1e-30 * aff * agg ? (bf * agg - bg * afg) / det : 0.0;
    g2 = det > 1e-30 * aff * agg ? (bg * aff - bf * afg) / det : 0.0;
    if (!(f2 > 0.0) || !(g2 > 0.0)) {
        const double onlyG = agg > 0.0 ? std::max(bg / agg, 0.0) : 0.0;
        const double onlyF = aff > 0.0 ? std::max(bf / aff, 0.0) : 0.0;
        if (fineCost(want, lines, fast, body, 0.0, onlyG, weight, floor) <=
            fineCost(want, lines, fast, body, onlyF, 0.0, weight, floor)) {
            f2 = 0.0;
            g2 = onlyG;
        } else {
            f2 = onlyF;
            g2 = 0.0;
        }
    }
    double best = fineCost(want, lines, fast, body, f2, g2, weight, floor);
    if (!search) return best;
    for (double step : {1.6, 1.25, 1.1, 1.04}) {
        for (int round = 0; round < 6; ++round) {
            bool moved = false;
            for (int which = 0; which < 2; ++which)
                for (double by : {step, 1.0 / step}) {
                    double tf = f2, tg = g2;
                    (which == 0 ? tf : tg) *= by;
                    const double c = fineCost(want, lines, fast, body, tf, tg, weight, floor);
                    if (c < best) {
                        best = c;
                        f2 = tf;
                        g2 = tg;
                        moved = true;
                    }
                }
            if (!moved) break;
        }
    }
    return best;
}

// A stroke's bands fitted again in time (above): its fast attacks, its
// bodies' levels and rings, and each group's swells.
void refineInTime(const CymTarget& t, CymFit& f, const std::array<int, E::kBands>& part) {
    static const double kSwells[] = {0.0, 3.0, 5.0, 8.0, 12.0, 16.0, 22.0, 30.0, 40.0};
    static const double kFastTaus[] = {0.0015, 0.0025, 0.004, 0.006, 0.009, 0.013, 0.019, 0.028};
    static const double kRings[] = {0.5, 0.6, 0.7, 0.8, 0.9, 1.0, 1.12, 1.25,
                                    1.4, 1.6, 1.8, 2.0, 2.5, 3.2, 4.0};
    static const double kApart[] = {1.0, 0.75, 0.55, 0.4, 0.3};
    constexpr int nSwells = 9, nTaus = 8, nRings = 12, nRingsFree = 15, nApart = 5;
    const Sound& ref = f.ref;
    const double seconds = std::clamp(0.0022 * f.decayMs, 0.30, 1.6);
    const int span = std::min(ref.size(), static_cast<int>(seconds * kRate));
    if (span < 4096) return;
    const double dt = kFineTick / kRate;
    const double loose = 1.0 - f.mix;
    const auto ticksOf = [&](double ms) { return static_cast<int>(std::lround(ms * 0.001 / dt)); };
    // What the recording holds, and what of it its body's modes are: the
    // noise is fitted beside them, the two together against the recording.
    const Fine want = fineBands(ref, span);
    Fine lines;
    for (int b = 0; b < E::kBands; ++b) lines[b].assign(want[b].size(), 0.0);
    if (!f.modes.empty()) {
        unsigned seed = 20261u + 7919u * static_cast<unsigned>(t.recipe * 4 + t.layer);
        lines = fineBands(playModes(f.modes, span, seed), span);
    }
    double top = 0.0;
    std::array<double, E::kBands> most{};
    for (int b = 0; b < E::kBands; ++b)
        for (double v : want[b]) {
            most[b] = std::max(most[b], v);
            top = std::max(top, v);
        }
    // A band's frames that count: every one of the stroke's first 30 ms,
    // and later ones ever fewer (one in a twelfth of the time since the
    // stroke): the earlier the more. Its floor is 50 dB under its loudest.
    std::array<std::vector<double>, E::kBands> weight;
    std::array<double, E::kBands> floors{};
    for (int b = 0; b < E::kBands; ++b) {
        const int hop = fineSize(b) / 8;
        const int frames = static_cast<int>(want[b].size());
        floors[b] = std::max(most[b] * 1e-5, top * 1e-7) + 1e-24;
        weight[b].assign(frames, 0.0);
        for (int j = 0; j < frames;) {
            weight[b][j] = 1.0;
            j += std::max(1, static_cast<int>((j * hop - 0.03 * kRate) / (12.0 * hop)) + 1);
        }
    }
    // A band's shapes under its windows: its fast attack's, and one of its
    // body's two rings' (what the sheet rings of the body never swells).
    const auto ticksIn = [&](int b) { return span / kFineTick + fineSize(b) / kFineTick + 2; };
    const auto fastShape = [&](int b, double swell, double tau) {
        return fineFrames(finePart(ticksIn(b), ticksOf(swell), tau, 1e-4, 0.0), fineSize(b),
                          static_cast<int>(want[b].size()));
    };
    const auto ringShape = [&](int b, double swell, double ring) {
        const int frames = static_cast<int>(want[b].size());
        std::vector<double> grain = fineFrames(
            finePart(ticksIn(b), ticksOf(swell), ring, f.bloom[b], f.beta[b]), fineSize(b), frames);
        if (f.mix > 0.0 && swell > 0.0) {
            const std::vector<double> sheet = fineFrames(
                finePart(ticksIn(b), 0, ring, f.bloom[b], f.beta[b]), fineSize(b), frames);
            for (int j = 0; j < frames; ++j) grain[j] = f.mix * sheet[j] + loose * grain[j];
        }
        return grain;
    };
    const auto mixed = [](const std::vector<double>& one, double much,
                          const std::vector<double>& other, double little) {
        std::vector<double> out(one.size());
        const double norm = std::max(much + little, 1e-30);
        for (size_t j = 0; j < one.size(); ++j) out[j] = (much * one[j] + little * other[j]) / norm;
        return out;
    };

    // 1. Each group's swells. For every pair of them, each band at its best
    // (its attack's decay, and its body's rings both longer or shorter by
    // up to twice): the pair the group's bands lie nearest the recording
    // with, the louder bands counting more, and a swell only where it buys
    // more than its length costs (a quarter of the difference for 40 ms).
    std::vector<std::array<double, nSwells * nSwells>> cost(E::kBands);
    for (int b = 0; b < E::kBands; ++b) {
        const double am = f.modal[b] * f.modal[b], at = f.turb[b] * f.turb[b];
        std::vector<std::vector<double>> fast(nSwells * nTaus), body(nSwells * nRings);
        for (int sw = 0; sw < nSwells; ++sw) {
            for (int q = 0; q < nTaus; ++q)
                fast[sw * nTaus + q] = fastShape(b, kSwells[sw], kFastTaus[q]);
            for (int r = 0; r < nRings; ++r)
                body[sw * nRings + r] = mixed(
                    ringShape(b, kSwells[sw], std::clamp(f.modalTau[b] * kRings[r], 0.015, 5.0)),
                    am, ringShape(b, kSwells[sw], std::max(0.012, f.turbTau[b] * kRings[r])), at);
        }
        for (int sf = 0; sf < nSwells; ++sf)
            for (int ss = 0; ss < nSwells; ++ss) {
                double least = 1e30, f2 = 0.0, g2 = 0.0;
                int tau = 0, ring = 0;
                for (int q = 0; q < nTaus; ++q)
                    for (int r = 0; r < nRings; ++r) {
                        const double c =
                            fineAmounts(want[b], lines[b], fast[sf * nTaus + q],
                                        body[ss * nRings + r], weight[b], floors[b], false, f2, g2);
                        if (c < least) {
                            least = c;
                            tau = q;
                            ring = r;
                        }
                    }
                cost[b][sf * nSwells + ss] =
                    fineAmounts(want[b], lines[b], fast[sf * nTaus + tau], body[ss * nRings + ring],
                                weight[b], floors[b], true, f2, g2);
            }
    }
    std::array<double, E::kBands> counts{};
    for (int g = 0; g < E::kParts; ++g) {
        double loudest = 0.0;
        for (int b = 0; b < E::kBands; ++b)
            if (part[b] == g) loudest = std::max(loudest, most[b]);
        for (int b = 0; b < E::kBands; ++b)
            if (part[b] == g)
                counts[b] = std::clamp(
                    1.0 + 10.0 * std::log10((most[b] + 1e-30) / (loudest + 1e-30)) / 30.0, 0.1,
                    1.0);
        int pick = 0;
        double least = 1e30;
        for (int sf = 0; sf < nSwells; ++sf)
            for (int ss = 0; ss < nSwells; ++ss) {
                // An attack swells no longer than its group takes to come
                // up in the recording: not at all under a stick.
                if (kSwells[sf] > kSwellPerOnset * f.onsetMs[g] + 1e-9) continue;
                double sum = 0.0, total = 0.0;
                for (int b = 0; b < E::kBands; ++b) {
                    if (part[b] != g) continue;
                    sum += counts[b] * cost[b][sf * nSwells + ss];
                    total += counts[b];
                }
                if (total <= 0.0) continue;
                const double c =
                    sum / total * (1.0 + (kSwells[sf] + kSwells[ss]) / 150.0) + 1e-9 * (sf + ss);
                if (c < least) {
                    least = c;
                    pick = sf * nSwells + ss;
                }
            }
        f.swellFast[g] = kSwells[pick / nSwells];
        f.swellSlow[g] = kSwells[pick % nSwells];
    }

    // 2. Each band under its group's swells: its attack and its body again.
    // The noise a stroke is heard as has nothing to tell its partials'
    // share from its continuum's but their rings, so in the measure the
    // stroke is noise the fit is loose with them: the partials' share may
    // move against the continuum's (24 dB either way for a stroke that is
    // all noise), the continuum's ring may shorten against the partials'
    // (to 0.3 of what it was), and both may lengthen further (to four times),
    // each only where it buys more than it moves. What the sheet rings keeps
    // the balance its spectrum showed.
    const std::array<double, E::kBands> modal0 = f.modal, turb0 = f.turb, modalTau0 = f.modalTau,
                                        turbTau0 = f.turbTau;
    {
        double errSum = 0.0, errCount = 0.0;
        for (int b = 0; b < E::kBands; ++b) {
            const int g = std::clamp(part[b], 0, E::kParts - 1);
            // A band the recording holds nothing of keeps what it has.
            if (most[b] < top * 1e-7) continue;
            const double am = modal0[b] * modal0[b], at = turb0[b] * turb0[b];
            std::vector<std::vector<double>> fast(nTaus);
            for (int q = 0; q < nTaus; ++q) fast[q] = fastShape(b, f.swellFast[g], kFastTaus[q]);
            const int shifts = at > 0.0 && am > 0.0 ? static_cast<int>(24.0 * loose / 3.0) : 0;
            double least = 1e30, pickF2 = 0.0, pickG2 = 0.0, pickM = am, pickT = at;
            double pickRingM = modalTau0[b], pickRingT = turbTau0[b];
            int pickTau = 0;
            std::vector<double> pickBody;
            for (int r = 0; r < nRingsFree; ++r) {
                if (kRings[r] > 2.0 * std::pow(2.0, loose) + 1e-9) continue;
                const double ringM = std::clamp(modalTau0[b] * kRings[r], 0.015, 5.0);
                const std::vector<double> m = ringShape(b, f.swellSlow[g], ringM);
                for (int a = 0; a < nApart; ++a) {
                    if (kApart[a] < 1.0 - 0.7 * loose - 1e-9) continue;
                    const double ringT = std::max(0.012, turbTau0[b] * kRings[r] * kApart[a]);
                    const std::vector<double> tb = ringShape(b, f.swellSlow[g], ringT);
                    for (int d = -shifts; d <= shifts; ++d) {
                        const double more = am * std::pow(10.0, 0.3 * d);
                        const std::vector<double> body = mixed(m, more, tb, at);
                        const double moved =
                            1.0 + std::abs(3.0 * d) / 240.0 + (1.0 - kApart[a]) / 20.0;
                        for (int q = 0; q < nTaus; ++q) {
                            double f2 = 0.0, g2 = 0.0;
                            const double c =
                                moved * fineAmounts(want[b], lines[b], fast[q], body, weight[b],
                                                    floors[b], false, f2, g2);
                            if (c < least) {
                                least = c;
                                pickTau = q;
                                pickM = more;
                                pickT = at;
                                pickRingM = ringM;
                                pickRingT = ringT;
                                pickBody = body;
                            }
                        }
                    }
                }
            }
            if (pickBody.empty()) continue;
            const double c = fineAmounts(want[b], lines[b], fast[pickTau], pickBody, weight[b],
                                         floors[b], true, pickF2, pickG2);
            const double norm = std::max(pickM + pickT, 1e-30);
            f.fast[b] = std::sqrt(pickF2);
            f.fastTau[b] = kFastTaus[pickTau];
            f.modal[b] = std::sqrt(pickG2 * pickM / norm);
            f.turb[b] = std::sqrt(pickG2 * pickT / norm);
            f.modalTau[b] = pickRingM;
            f.turbTau[b] = pickRingT;
            errSum += counts[b] * c;
            errCount += counts[b];
        }
        f.fineDb = std::sqrt(errSum / std::max(errCount, 1e-12));
    }

    // 3. The click. A band's windows are 2.7 ms and longer, and a stick's
    // own click is a quarter of a millisecond, nearly all of it above
    // 12 kHz: what the recording holds there (the bands from `kClickFrom`
    // up) in the loudest third of a millisecond of its first two (32 frames
    // under a Hann window, 4 frames apart), against the loudest of the
    // first three ticks the fit makes in those bands. Noise alone gives the
    // one 3 dB over the other often enough; past 4 dB it is a click, and
    // what is over 2 dB is its power. The bands' windows held that too, as
    // attack: so those bands' attack gives up the click's energy (each the
    // same share of its own, 0.6 at the most), and the click is as many
    // times the attack that is left as carries its power (a ramp from there
    // down to nothing over the tick holds a third of its square).
    double heard = 0.0;
    {
        constexpr int size = 2 * kFineTick;
        std::vector<double> w(size), bl(size), br(size);
        double sum = 0.0;
        for (int i = 0; i < size; ++i) {
            w[i] = 0.5 - 0.5 * std::cos(2.0 * kPi * (i + 0.5) / size);
            sum += w[i] * w[i];
        }
        Spectrum fl, fr;
        for (int from = 0; from + size <= std::min(ref.size(), kCymPre + 96); from += 4) {
            for (int i = 0; i < size; ++i) {
                bl[i] = ref.l[from + i] * w[i];
                br[i] = ref.r[from + i] * w[i];
            }
            fft(bl, fl);
            fft(br, fr);
            double in = 0.0;
            for (size_t kb = 1; kb < fl.size(); ++kb) {
                const double hz = kb * kRate / size;
                if (hz >= cymEdge(E::kClickFrom) && hz < cymEdge(E::kBands))
                    in += 0.5 * (std::norm(fl[kb]) + std::norm(fr[kb]));
            }
            heard = std::max(heard, in * 2.0 / (size * sum));
        }
    }
    std::array<double, 3> made{};
    double attack = 0.0, energy = 0.0;
    for (int b = E::kClickFrom; b < E::kBands; ++b) {
        const int g = std::clamp(part[b], 0, E::kParts - 1);
        const int swell = ticksOf(f.swellSlow[g]);
        const std::vector<double> pf =
            finePart(3, ticksOf(f.swellFast[g]), f.fastTau[b], 1e-4, 0.0);
        const std::vector<double> pm = finePart(3, swell, f.modalTau[b], f.bloom[b], f.beta[b]);
        const std::vector<double> pt = finePart(3, swell, f.turbTau[b], f.bloom[b], f.beta[b]);
        const std::vector<double> sm = finePart(3, 0, f.modalTau[b], f.bloom[b], f.beta[b]);
        const std::vector<double> st = finePart(3, 0, f.turbTau[b], f.bloom[b], f.beta[b]);
        for (int m = 0; m < 3; ++m)
            made[m] += f.fast[b] * f.fast[b] * pf[m] +
                       f.modal[b] * f.modal[b] * (f.mix * sm[m] + loose * pm[m]) +
                       f.turb[b] * f.turb[b] * (f.mix * st[m] + loose * pt[m]);
        attack += f.fast[b] * f.fast[b];
        energy += f.fast[b] * f.fast[b] * 0.5 * f.fastTau[b];
    }
    const double loudest = std::max({made[0], made[1], made[2]});
    f.clickDb = 10.0 * std::log10((heard + 1e-30) / (loudest + 1e-30));
    f.click = 0.0;
    if (heard > 2.5 * loudest && attack > 0.0) {
        const double power = heard - 1.6 * loudest;
        const double keep = std::sqrt(1.0 - std::min(power * dt / energy, 0.6));
        for (int b = E::kClickFrom; b < E::kBands; ++b) f.fast[b] *= keep;
        f.click = std::min(std::sqrt(3.0 * power / attack) / keep, 8.0);
    }
}

// How alike a stroke's two channels are in each group of bands: their
// spectra's correlation over the stroke (its decay time, 100 ms at the
// least and 600 at the most), at no lag.
void measureCommon(CymFit& f, const std::array<int, E::kBands>& part) {
    const Sound& ref = f.ref;
    const int n =
        std::min(ref.size(), static_cast<int>(std::clamp(0.001 * f.decayMs, 0.1, 0.6) * kRate));
    if (n < 256) return;
    std::vector<double> bl(n), br(n);
    for (int i = 0; i < n; ++i) {
        // Whole at the stroke, closed over its last third.
        const double u = static_cast<double>(i) / n;
        const double w = u < 2.0 / 3.0 ? 1.0 : 0.5 * (1.0 + std::cos(kPi * (u - 2.0 / 3.0) * 3.0));
        bl[i] = ref.l[i] * w;
        br[i] = ref.r[i] * w;
    }
    Spectrum fl, fr;
    fft(bl, fl);
    fft(br, fr);
    std::array<double, E::kParts> both{}, left{}, right{};
    for (size_t kb = 1; kb < fl.size(); ++kb) {
        const double hz = kb * kRate / n;
        if (hz < cymEdge(0) || hz >= cymEdge(E::kBands)) continue;
        const int g = std::clamp(part[cymBandOf(hz)], 0, E::kParts - 1);
        both[g] += (fl[kb] * std::conj(fr[kb])).real();
        left[g] += std::norm(fl[kb]);
        right[g] += std::norm(fr[kb]);
    }
    for (int g = 0; g < E::kParts; ++g)
        f.common[g] = std::clamp(both[g] / std::sqrt(left[g] * right[g] + 1e-30), 0.0, 0.95);
}

CymFit fitStroke(const CymTarget& t, const Sound& take, const std::array<int, E::kBands>& part) {
    CymFit f;
    f.ref = alignedOf(take);
    const Sound& ref = f.ref;
    const int n = ref.size();
    double peak = 0.0;
    for (int i = 0; i < n; ++i)
        peak = std::max(peak, std::max(std::abs(ref.l[i]), std::abs(ref.r[i])));
    f.peak = 20.0 * std::log10(peak + 1e-12);
    const bool c = t.law == 'c';
    const bool brief = t.brief;
    const std::vector<Window> wins = cymWindows(t);
    const int nw = static_cast<int>(wins.size());
    std::vector<double> tc(nw);
    for (int w = 0; w < nw; ++w) tc[w] = 0.5 * (wins[w][0] + wins[w][1]);

    // What its decay time makes of it: the share of it its sheet rings.
    f.decayMs = decayTimeMs(take);
    f.mix = sheetMixOf(f.decayMs);

    // 1. The body's modes, no band giving them more than 0.72 of what it
    // holds in any of four spans of windows. (Steps 1 to 3 are `measure`:
    // a stroke that is not all sheet is measured twice, below.)
    f.modes = bodyModes(ref, t.modes, t.modesTo, brief);
    f.own = static_cast<int>(f.modes.size());
    const std::vector<CymMode> own = f.modes;
    const BandPowers pRef = bandPowers(ref, wins, c);
    const auto measure = [&]() {
        BandPowers pBody;
        pBody.l.assign(nw, std::array<double, E::kBands>{});
        pBody.r.assign(nw, std::array<double, E::kBands>{});
        unsigned seed = 20261u + 7919u * static_cast<unsigned>(t.recipe * 4 + t.layer);
        if (!f.modes.empty()) {
            const BandPowers first = bandPowers(playModes(f.modes, n, seed), wins, c);
            std::array<double, E::kBands> scale;
            scale.fill(1.0);
            // (A stroke with lines also in its first window and its first two:
            // a line's level there is run back from where it was measured.)
            const int early = f.modes.size() > static_cast<size_t>(f.own) ? 2 : 0;
            const int spans[6][2] = {{1, 4},
                                     {3, 6},
                                     {4, std::min(8, nw)},
                                     {1, std::min(7, nw)},
                                     {0, early > 0 ? 1 : 0},
                                     {0, early}};
            for (int b = 0; b < E::kBands; ++b) {
                double top = 0.0;
                for (int w = 0; w < nw; ++w)
                    top = std::max(top, 0.5 * (pRef.l[w][b] + pRef.r[w][b]));
                for (const auto& s : spans) {
                    if (s[1] <= s[0]) continue;
                    double has = 0.0, body = 0.0;
                    for (int w = s[0]; w < std::min(s[1], nw); ++w) {
                        has += 0.5 * (pRef.l[w][b] + pRef.r[w][b]);
                        body += 0.5 * (first.l[w][b] + first.r[w][b]);
                    }
                    if (has > 1e-4 * top && body > 0.72 * has && body > 1e-20)
                        scale[b] = std::min(scale[b], std::sqrt(0.72 * has / body));
                }
            }
            for (CymMode& m : f.modes) {
                const double s = scale[cymBandOf(m.hz)];
                m.aL *= s;
                m.aR *= s;
            }
            pBody = bandPowers(playModes(f.modes, n, seed), wins, c);
        }
        Powers pl(nw), pr(nw), tot(nw);
        double peakGlobal = 0.0;
        for (int w = 0; w < nw; ++w)
            for (int b = 0; b < E::kBands; ++b) {
                pl[w][b] = std::max(pRef.l[w][b] - 0.90 * pBody.l[w][b], 0.05 * pRef.l[w][b]);
                pr[w][b] = std::max(pRef.r[w][b] - 0.90 * pBody.r[w][b], 0.05 * pRef.r[w][b]);
                tot[w][b] = 0.5 * (pl[w][b] + pr[w][b]);
                peakGlobal = std::max(peakGlobal, 0.5 * (pRef.l[w][b] + pRef.r[w][b]));
            }

        // 2. How peaky the spectrum is, early and later: what share of a band
        // is the continuum's, and how long the continuum rings against the
        // partials.
        const auto spectrumDb = [&](double from, double to, double& step) {
            const int ia = static_cast<int>(from * kRate);
            const int ib = std::min(n, static_cast<int>(to * kRate));
            std::vector<double> out;
            step = 0.0;
            if (ib - ia < 2) return out;
            const std::vector<double> w = hann(ib - ia);
            std::vector<double> mono(ib - ia);
            for (int i = 0; i < ib - ia; ++i)
                mono[i] = 0.5 * (ref.l[ia + i] + ref.r[ia + i]) * w[i];
            Spectrum s;
            fft(mono, s);
            out.resize(s.size());
            for (size_t k = 0; k < s.size(); ++k)
                out[k] = 10.0 * std::log10(std::norm(s[k]) + 1e-30);
            step = kRate / (ib - ia);
            return out;
        };
        double stepE = 0.0, stepM = 0.0;
        const std::vector<double> early =
            brief ? spectrumDb(0.015, 0.14, stepE) : spectrumDb(0.06, 0.42, stepE);
        const std::vector<double> later =
            brief ? spectrumDb(0.08, 0.30, stepM) : spectrumDb(0.42, 1.30, stepM);
        const auto contrast = [](const std::vector<double>& db, double step, double lo, double hi,
                                 double fallback) {
            std::vector<double> v;
            for (size_t k = 0; k < db.size(); ++k)
                if (k * step >= lo && k * step < hi) v.push_back(db[k]);
            if (v.size() <= 20) return fallback;
            std::sort(v.begin(), v.end());
            return shareOf(v, 0.95) - shareOf(v, 0.50);
        };
        for (int b = 0; b < E::kBands; ++b) {
            const double lo = cymEdge(b), hi = cymEdge(b + 1), mid = cymCentre(b);
            const double wlo = std::max(140.0, std::min(lo, mid - 250.0));
            const double whi = std::min(20000.0, std::max(hi, mid + 250.0));
            const double ce = contrast(early, stepE, wlo, whi, 18.0);
            const double cm = contrast(later, stepM, wlo, whi, 22.0);
            double share = std::clamp((23.0 - ce) / (c ? 21.0 : 21.5), 0.03, c ? 0.78 : 0.72);
            if (mid > 5000.0 && ce < 21.0) share = std::clamp(share + 0.05, 0.03, c ? 0.82 : 0.76);
            f.share[b] = share;
            const double apart = 0.03 * std::max(0.0, cm - ce);
            if (c)
                f.ratio[b] = cm < 15.5 && ce < 14.0 ? std::clamp(0.88 - apart, 0.65, 0.92)
                                                    : std::clamp(0.56 - apart, 0.30, 0.70);
            else
                f.ratio[b] = std::clamp(0.55 - apart, 0.30, 0.65);
        }

        // 3. Each band: its partials and its continuum together, then its fast
        // attack and its two channels.
        const double tauLeast = c ? 0.010 : 0.012;
        for (int b = 0; b < E::kBands; ++b) {
            std::vector<double> raw(nw), sig(nw), a(nw);
            double rawMost = 0.0;
            for (int w = 0; w < nw; ++w) {
                raw[w] = tot[w][b];
                rawMost = std::max(rawMost, raw[w]);
            }
            // The recording's own floor, where a top band's tail has flattened out.
            double floor = 0.0;
            if (cymCentre(b) > 10000.0 && nw >= 3 && raw[nw - 1] > raw[nw - 2] * 0.55 &&
                raw[nw - 1] < rawMost * 0.05)
                floor = std::min(raw[nw - 1], raw[nw - 2]);
            double sigMost = 0.0;
            for (int w = 0; w < nw; ++w) {
                sig[w] = std::max(0.0, raw[w] - 0.85 * floor);
                a[w] = std::sqrt(sig[w] + 1e-24);
                sigMost = std::max(sigMost, sig[w]);
            }
            const double least = std::max({sigMost * 1.5e-4, peakGlobal * 2.5e-7, floor * 0.40});
            int pk = 1;
            for (int w = 2; w < std::min(6, nw); ++w)
                if (a[w] > a[pk]) pk = w;
            std::vector<int> valid;
            for (int w = pk; w < nw && sig[w] > least; ++w) valid.push_back(w);

            double ts = 0.0;
            if (valid.size() >= 2) {
                double sw = 0, sx = 0, sy = 0;
                for (int w : valid) {
                    const double wt = std::exp(-0.35 * (tc[w] - tc[pk]));
                    sw += wt;
                    sx += wt * (tc[w] - tc[pk]);
                    sy += wt * std::log(a[w]);
                }
                const double xm = sx / sw, ym = sy / sw;
                double num = 0, den = 0;
                for (int w : valid) {
                    const double wt = std::exp(-0.35 * (tc[w] - tc[pk]));
                    const double x = tc[w] - tc[pk] - xm;
                    num += wt * x * (std::log(a[w]) - ym);
                    den += wt * x * x;
                }
                const double slope = num / (den + 1e-12);
                ts = std::clamp(-1.0 / std::min(slope, -0.18), c && brief ? 0.012 : 0.025, 4.0);
            } else if (a[0] > a[1] * 1.15) {
                const double slope =
                    std::log(std::max(a[1], 1e-12) / std::max(a[0], 1e-12)) / (tc[1] - tc[0]);
                ts = std::clamp(-1.0 / std::min(slope, -1.0), c ? 0.010 : 0.015, 0.30);
            } else {
                ts = c && brief ? 0.04 : 0.08;
            }
            // The air takes the very top: no ring above 15 kHz longer than this.
            double cap = 4.0;
            if (cymCentre(b) > 15000.0)
                cap = std::min(cap, 0.28 * std::pow(15000.0 / cymCentre(b), 1.6));
            ts = std::min(ts, cap);

            double tb = c ? 0.003 : 0.004, beta = 0.0;
            if (!(c && brief) && pk >= 2 && a[pk] > a[0] * 1.12) {
                tb = std::clamp(tc[pk] * 0.42, 0.008, 0.16);
                beta = 0.90;
            }
            const double share = f.share[b], ratio = f.ratio[b];
            const double kBase =
                share > 1e-4 ? std::sqrt(share / std::max(1.0 - share, 1e-4)) : 0.0;
            std::vector<int> fit = valid;
            if (fit.size() < 2) fit.assign(1, pk);
            std::vector<double> wFit, lp;
            double wSum = 0.0;
            for (int w : fit) {
                wFit.push_back(std::exp(-0.25 * (tc[w] - tc[fit[0]])));
                lp.push_back(std::log(sig[w] + 1e-24));
                wSum += wFit.back();
            }
            const double g0 = std::max(c ? 0.010 : 0.015, ts * (c ? 0.50 : 0.55));
            const double g1 = std::min(cap, std::max(c ? 0.04 : 0.05, ts * 2.5));
            double bestErr = 1e30;
            double saM = a[pk], tauM = ts, saT = 0.0, tauT = std::max(tauLeast, ts * ratio);
            for (int g = 0; g < 28; ++g) {
                const double tm = g == 27 ? g1 : g0 * std::pow(g1 / g0, g / 27.0);
                const double tt = std::max(tauLeast, tm * ratio);
                // Where the continuum's share is counted: early, but never
                // before the band's peak nor after its last window.
                double te =
                    std::min(std::max(std::min(c ? 0.11 : 0.14, (c ? 0.55 : 0.65) * tt), tc[pk]),
                             c ? 0.14 : 0.18);
                if (valid.size() >= 2) te = std::min(te, tc[valid.back()]);
                const double gmE = envShape(te, tm, tb, beta), gtE = envShape(te, tt, tb, beta);
                const double k = kBase > 0.0 && gtE > 1e-5 ? std::clamp(kBase * (gmE / gtE), 0.0,
                                                                        kBase * (c ? 1.30 : 1.45))
                                                           : 0.0;
                std::vector<double> lh(fit.size());
                double mean = 0.0;
                for (size_t i = 0; i < fit.size(); ++i) {
                    const double gm = envShape(tc[fit[i]], tm, tb, beta);
                    const double gt = envShape(tc[fit[i]], tt, tb, beta);
                    lh[i] = std::log(gm * gm + (k * gt) * (k * gt) + 1e-30);
                    mean += wFit[i] * (lp[i] - lh[i]);
                }
                mean /= wSum;
                double err = 0.0;
                for (size_t i = 0; i < fit.size(); ++i) {
                    const double d = mean + lh[i] - lp[i];
                    err += wFit[i] * d * d;
                }
                if (err < bestErr) {
                    bestErr = err;
                    saM = std::exp(0.5 * mean);
                    saT = saM * k;
                    tauM = tm;
                    tauT = tt;
                }
            }
            const auto total = [&](double at) {
                const double gm = saM * envShape(at, tauM, tb, beta);
                const double gt = saT * envShape(at, tauT, tb, beta);
                return gm * gm + gt * gt;
            };
            // A band with one window above its floor has nothing to tell the
            // rings apart by, and its level run back to the stroke from that
            // one window can come out as anything: such a band keeps its
            // first estimate of the ring and stays under what was measured.
            if (valid.size() < 2) {
                const double k = saM > 0.0 ? saT / saM : 0.0;
                tauM = ts;
                tauT = std::max(tauLeast, ts * ratio);
                const double gm = envShape(tc[pk], tauM, tb, beta);
                const double gt = envShape(tc[pk], tauT, tb, beta);
                saM = a[pk] / std::sqrt(gm * gm + k * k * gt * gt + 1e-30);
                saT = saM * k;
                double over = 1.0;
                for (int w = 0; w < nw; ++w)
                    over = std::max(over, total(tc[w]) / std::max(sig[w], least + 1e-24));
                saM /= std::sqrt(over);
                saT /= std::sqrt(over);
            }
            const double rem0 = std::max(0.0, sig[0] - total(tc[0]));
            const double rem1 = std::max(0.0, sig[1] - total(tc[1]));
            double fa = 0.0, tf = c ? 0.010 : 0.012;
            if (rem0 > 1e-18) {
                if (rem1 > 1e-18 && rem1 < rem0 * 0.85)
                    tf = std::clamp(-(tc[1] - tc[0]) / (0.5 * std::log(rem1 / rem0)),
                                    c ? 0.003 : 0.004, 0.045);
                else
                    tf = c ? (brief ? 0.010 : 0.012) : 0.014;
                const double len = wins[0][1] - wins[0][0];
                const double avg = (tf / (2.0 * len)) * (1.0 - std::exp(-2.0 * len / tf));
                fa = std::sqrt(rem0 / std::max(avg, c ? 0.04 : 0.05));
            }
            f.fast[b] = fa;
            f.fastTau[b] = tf;
            f.modal[b] = saM;
            f.modalTau[b] = tauM;
            f.turb[b] = saT;
            f.turbTau[b] = tauT;
            f.bloom[b] = tb;
            f.beta[b] = beta;
            double sl = 0.0, sr = 0.0;
            for (int w = 1; w < std::min(7, nw); ++w) {
                sl += pl[w][b];
                sr += pr[w][b];
            }
            f.ild[b] = std::clamp(std::sqrt(sr / (sl + 1e-24)), std::pow(10.0, -3.5 / 20.0),
                                  std::pow(10.0, 3.5 / 20.0));
        }
    };
    measure();
    for (const CymMode& m : f.modes) f.ownAmp.push_back(std::hypot(m.aL, m.aR));
    f.lawFast = f.fastTau;
    f.lawSlow = f.modalTau;
    f.lawTurb = f.turbTau;

    // 4. A stroke that is not all sheet: its lines beside its body's modes
    // and its bands measured again with them (the rings above, which the
    // hi-hat's pedal law is made of, are the measure without them, so the
    // law is what it was), then its bands again in time.
    if (f.mix < 1.0) {
        f.onsetMs = onsetTimes(ref, part);
        const std::vector<CymMode> lines =
            grainModes(ref, own, f.decayMs, f.mix, E::kBody - f.own, f.onsetMs, part);
        if (!lines.empty()) {
            f.modes = own;
            f.modes.insert(f.modes.end(), lines.begin(), lines.end());
            measure();
        }
        refineInTime(t, f, part);
        measureCommon(f, part);
    }
    return f;
}

// A list made to rise: the nearest one that never falls (pooling whatever
// falls into its mean).
void rising(std::vector<double>& v) {
    std::vector<double> value, weight;
    for (double x : v) {
        value.push_back(x);
        weight.push_back(1.0);
        while (value.size() > 1 && value[value.size() - 2] > value.back()) {
            const double w = weight[weight.size() - 2] + weight.back();
            const double m = (value[value.size() - 2] * weight[weight.size() - 2] +
                              value.back() * weight.back()) /
                             w;
            value.pop_back();
            weight.pop_back();
            value.back() = m;
            weight.back() = w;
        }
    }
    size_t at = 0;
    for (size_t i = 0; i < value.size(); ++i)
        for (int q = 0; q < static_cast<int>(weight[i] + 0.5); ++q) v[at++] = value[i];
}

// An articulation's layer by itself and dry, `frames` long from the stroke,
// at its recording's level.
Sound renderDry(Context& c, E::Kit& kit, int recipe, int layer, double open, int frames) {
    D::CurrentScope scope(&c.instance);
    const E::Recipe& r = kit.recipe[recipe];
    const int o = r.object;
    const E::Layer& l = r.layer[layer];
    E::Controls ctl;
    ctl.humanize = 0.0;
    ctl.sympathetic = 0.0;
    ctl.dynamics = 0.0;
    E::Engine& e = *c.engine;
    E::prepareEngine(e, kit, ctl, kRate);
    e.obj[o].open = open;
    e.obj[o].openTo = open;
    E::stroke(e, kit, ctl, 0, recipe, -1.0, l.vel, l.vel, 0.0, false);
    Sound y;
    y.l.assign(frames, 0.0);
    y.r.assign(frames, 0.0);
    for (int at = 0; at < frames; at += e.tick) {
        E::tickEngine(e, kit, ctl);
        const int n = std::min(e.tick, frames - at);
        S::Array<E::Frame, E::kMaxTick> dry;
        if (e.obj[o].ringing) {
            E::renderObject(e, kit, o, 0, n);
            for (int i = 0; i < n; ++i) dry[i] = e.out[i];
        }
        for (int s = 0; s < E::kSheetBuses; ++s) E::renderSheetBus(e, s, dry, 0, n);
        for (int i = 0; i < n; ++i) {
            y.l[at + i] = dry[i].l;
            y.r[at + i] = dry[i].r;
        }
    }
    return y;
}

// Where the hi-hat's pedal is for an articulation: its step's, the chick's
// closed, the foot splash's open.
double openOf(int recipe) {
    if (recipe >= E::rHat && recipe < E::rHat + E::kSteps)
        return (recipe - E::rHat) / static_cast<double>(E::kSteps - 1);
    return recipe == E::rHatSplash ? 1.0 : 0.0;
}

int fitCymbals(const std::string& dir, const std::string& renders, bool verbose) {
    auto kit = std::make_unique<E::Kit>();
    E::fittedKit(*kit);
    E::Kit& k = *kit;
    std::vector<CymFit> fits(kCymCount);
    std::vector<char> found(kCymCount, 0);
    parallel(kCymCount, static_cast<int>(std::max(1u, std::thread::hardware_concurrency())),
             [&](int i, int) {
                 const std::string path = dir + "/" + kCymTargets[i].prefix + "_1.wav";
                 if (!std::filesystem::exists(path)) return;
                 const E::Model& m = k.model[k.recipe[kCymTargets[i].recipe].object];
                 std::array<int, E::kBands> part{};
                 for (int b = 0; b < E::kBands; ++b) part[b] = m.part[b];
                 fits[i] = fitStroke(kCymTargets[i], readWav(path), part);
                 found[i] = 1;
             });
    for (int i = 0; i < kCymCount; ++i)
        if (found[i] == 0) {
            std::fprintf(stderr, "fit-cymbals: no %s_1.wav in %s\n", kCymTargets[i].prefix,
                         dir.c_str());
            return 1;
        }
    const E::Controls resting;
    for (int o = E::kHat; o <= E::kBell; ++o) {
        std::vector<int> own;
        for (int i = 0; i < kCymCount; ++i)
            if (k.recipe[kCymTargets[i].recipe].object == o) own.push_back(i);
        if (own.empty()) continue;
        E::Model& m = k.model[o];
        // The piece as the engine needs it: no modes or noise of its own
        // (its strokes bring them), its bands' groups, where it stands and
        // how a hand chokes it as they were.
        m.modes = 0;
        m.bands = E::kBands;
        m.hp = 0.0;
        m.lidHz = 0.0;
        m.offsetMs = 0.0;
        m.offsetSpread = 0.0;
        m.shimmer = 0.0;
        for (int g = 0; g < E::kParts; ++g) m.ildFast[g] = m.ildSlow[g] = m.common[g] = 0.0;
        for (int b = 0; b < E::kBands; ++b) {
            m.bandHz[b] = E::sheetBandHz(b);
            m.bandQ[b] = 4.0;
        }
        // Its draws: each way its strokes' partials are counted and spread.
        m.drawModes.fill(0);
        m.drawSigma.fill(3.8);
        m.sheetModes = 0;
        m.sheetQSpread = 0.26;
        int draws = 0;
        std::vector<int> drawOf(kCymCount, 0);
        for (int i : own) {
            const CymTarget& t = kCymTargets[i];
            int d = 0;
            while (d < draws && !(m.drawModes[d] == t.partials && m.drawSigma[d] == t.sigma)) ++d;
            if (d == draws) {
                if (draws >= E::kDraws) {
                    std::fprintf(stderr, "fit-cymbals: piece %d has more than %d draws\n", o,
                                 E::kDraws);
                    return 1;
                }
                m.drawModes[d] = t.partials;
                m.drawSigma[d] = t.sigma;
                ++draws;
            }
            drawOf[i] = d;
            m.sheetModes = std::max(m.sheetModes, t.partials);
        }
        // A mode that several of the piece's strokes ring is one mode: the
        // strokes' measures of it, a hertz or so apart, take the loudest's.
        // The bodies' own modes first, among themselves; then the short
        // strokes' lines, which take an own mode's frequency where one is as
        // near and otherwise the loudest line's (so no line moves a mode
        // of a stroke that has none).
        struct Seen {
            double hz, amp;
            int stroke, mode;
        };
        const auto apart = [](double hz) { return std::max(1.0, 0.0015 * hz); };
        const auto pool = [&](std::vector<Seen>& seen) {
            std::sort(seen.begin(), seen.end(),
                      [](const Seen& a, const Seen& b) { return a.hz < b.hz; });
            for (size_t a = 0; a < seen.size();) {
                size_t z = a + 1;
                while (z < seen.size() && seen[z].hz - seen[a].hz <= apart(seen[a].hz)) ++z;
                size_t loud = a;
                for (size_t q = a; q < z; ++q)
                    if (seen[q].amp > seen[loud].amp) loud = q;
                for (size_t q = a; q < z; ++q) {
                    seen[q].hz = seen[loud].hz;
                    fits[seen[q].stroke].modes[seen[q].mode].hz = seen[loud].hz;
                }
                a = z;
            }
        };
        std::vector<Seen> seen, lines;
        for (int i : own)
            for (size_t j = 0; j < fits[i].modes.size(); ++j) {
                const CymMode& cm = fits[i].modes[j];
                if (static_cast<int>(j) < fits[i].own)
                    seen.push_back({cm.hz, fits[i].ownAmp[j], i, static_cast<int>(j)});
                else
                    lines.push_back({cm.hz, std::hypot(cm.aL, cm.aR), i, static_cast<int>(j)});
            }
        pool(seen);
        std::vector<Seen> loose;
        for (const Seen& line : lines) {
            const Seen* near = nullptr;
            for (const Seen& mode : seen)
                if (std::abs(mode.hz - line.hz) <= apart(mode.hz) &&
                    (near == nullptr || std::abs(mode.hz - line.hz) < std::abs(near->hz - line.hz)))
                    near = &mode;
            if (near != nullptr)
                fits[line.stroke].modes[line.mode].hz = near->hz;
            else
                loose.push_back(line);
        }
        pool(loose);
        const double place = E::placeOf(k, resting, o);
        const double panL = E::panLeft(place), panR = E::panRight(place);
        for (int i : own) {
            const CymTarget& t = kCymTargets[i];
            const CymFit& f = fits[i];
            E::Layer& l = k.recipe[t.recipe].layer[t.layer];
            l.vel = t.vel;
            l.level = -f.peak;
            l.bend = 0.0;
            l.damp = 0.0;
            l.thump = -120.0;
            l.sheetMix = f.mix;
            l.click = f.mix < 1.0 ? f.click : 0.0;
            for (int g = 0; g < E::kParts; ++g) {
                l.bloomFast[g] = f.swellFast[g];
                l.bloomSlow[g] = f.swellSlow[g];
                l.common[g] = f.mix < 1.0 ? f.common[g] : 0.0;
            }
            l.mode.fill(-120.0);
            const auto db = [&](double amp) {
                return amp > 1e-9 ? std::clamp(20.0 * std::log10(amp) - l.level, -120.0, 60.0)
                                  : -120.0;
            };
            for (int b = 0; b < E::kBands; ++b) {
                l.fast[b] = db(f.fast[b]);
                l.slow[b] = db(f.modal[b]);
                l.turb[b] = db(f.turb[b]);
                l.fastMs[b] = 1000.0 * f.fastTau[b];
                l.slowMs[b] = 1000.0 * f.modalTau[b];
                l.turbMs[b] = 1000.0 * f.turbTau[b];
                l.bloomMs[b] = 1000.0 * f.bloom[b];
                l.beta[b] = f.beta[b];
                // The band's two channels, past where the piece stands.
                l.ild[b] = 20.0 * std::log10(f.ild[b] * panL / panR);
            }
            E::Body& body = k.body[i];
            body.modes = static_cast<int>(std::min<size_t>(f.modes.size(), E::kBody));
            for (int j = 0; j < body.modes; ++j) {
                const CymMode& cm = f.modes[j];
                body.hz[j] = cm.hz;
                body.ms[j] = 1000.0 * cm.tau;
                body.riseMs[j] = 1000.0 * cm.rise;
                // Its two channels past where the piece stands: how much
                // there is of it, and where between them.
                const double al = cm.aL / panL, ar = cm.aR / panR;
                body.level[j] = db(std::hypot(al, ar));
                body.side[j] = std::atan2(ar, al);
                body.turn[j] = cm.lead;
            }
            l.body = i;
            l.draw = drawOf[i];
        }
    }
    // The hi-hat's pedal: each step's hard stroke's rings, made to grow from
    // closed to open. They are a law only (a stroke rings as its own
    // recording does): what a band's ring is times when the pedal moves
    // from one place to another under it. The rings are the windows' own:
    // a short stroke fitted again in time gives its low, late tail a ring
    // of its own, which is no measure of how fast the plates close.
    for (int b = 0; b < E::kBands; ++b)
        for (int which = 0; which < 3; ++which) {
            std::vector<double> v(E::kSteps);
            for (int s = 0; s < E::kSteps; ++s) {
                const E::Recipe& r = k.recipe[E::rHat + s];
                const int layer = std::min(1, r.layers - 1);
                const E::Layer& l = r.layer[layer];
                double ms = which == 0 ? l.fastMs[b] : which == 1 ? l.slowMs[b] : l.turbMs[b];
                for (int i = 0; i < kCymCount; ++i)
                    if (kCymTargets[i].recipe == E::rHat + s && kCymTargets[i].layer == layer)
                        ms = 1000.0 * (which == 0   ? fits[i].lawFast[b]
                                       : which == 1 ? fits[i].lawSlow[b]
                                                    : fits[i].lawTurb[b]);
                v[s] = std::log(std::max(ms, 1.0));
            }
            rising(v);
            for (int s = 0; s < E::kSteps; ++s)
                (which == 0 ? k.hatFast : (which == 1 ? k.hatSlow : k.hatTurb))[s * E::kBands + b] =
                    std::exp(v[s]);
        }
    {
        std::vector<double> v(E::kSteps);
        for (int s = 0; s < E::kSteps; ++s) {
            const E::Recipe& r = k.recipe[E::rHat + s];
            const E::Layer& l = r.layer[std::min(1, r.layers - 1)];
            // (Its body's own modes: a short stroke's lines ring as the
            // stroke does, and are no measure of the plates.)
            std::vector<double> rings;
            if (l.body >= 0)
                for (int j = 0; j < std::min(k.body[l.body].modes, fits[l.body].own); ++j)
                    rings.push_back(k.body[l.body].ms[j]);
            if (rings.empty())
                for (int b = 0; b < 8; ++b) rings.push_back(l.slowMs[b]);
            v[s] = std::log(std::max(medianOf(rings), 1.0));
        }
        rising(v);
        for (int s = 0; s < E::kSteps; ++s) k.hatModeMs[s] = std::exp(v[s]);
    }
    for (int b = 0; b < E::kBands; ++b) {
        k.model[E::kHat].fastMs[b] = k.hatFast[(E::kSteps - 1) * E::kBands + b];
        k.model[E::kHat].slowMs[b] = k.hatSlow[(E::kSteps - 1) * E::kBands + b];
    }

    // Each stroke as the engine plays it, dry, against its recording: the
    // bands' levels in the fit's own windows (those within 45 dB of the
    // recording's loudest), and their mean difference in three ranges.
    Context c;
    for (int i = 0; i < kCymCount; ++i) {
        const CymTarget& t = kCymTargets[i];
        const CymFit& f = fits[i];
        Sound y = renderDry(c, k, t.recipe, t.layer, openOf(t.recipe), f.ref.size());
        // Its level: the stroke as played is as loud as its recording over
        // their first second and a half. (The fit matches each band's
        // power window by window, and what it leaves over, most of all in
        // the first milliseconds of a short hard stroke, would otherwise
        // set one stroke louder against the rest than it was recorded.)
        {
            const int span = std::min(f.ref.size(), static_cast<int>(1.5 * kRate));
            double want = 0.0, got = 0.0;
            for (int q = 0; q < span; ++q) {
                want += f.ref.l[q] * f.ref.l[q] + f.ref.r[q] * f.ref.r[q];
                got += y.l[q] * y.l[q] + y.r[q] * y.r[q];
            }
            const double trim = want > 0.0 && got > 0.0 ? 10.0 * std::log10(want / got) : 0.0;
            k.recipe[t.recipe].layer[t.layer].level += trim;
            const double g = std::pow(10.0, trim / 20.0);
            for (int q = 0; q < y.size(); ++q) {
                y.l[q] *= g;
                y.r[q] *= g;
            }
        }
        if (!renders.empty()) {
            writeWav(renders + "/" + t.prefix + "_fit.wav", y);
            writeWav(renders + "/" + t.prefix + "_ref.wav", f.ref);
        }
        const std::vector<Window> wins = cymWindows(t);
        const BandPowers want = bandPowers(f.ref, wins, true), got = bandPowers(y, wins, true);
        double top = 0.0;
        for (size_t w = 0; w < wins.size(); ++w)
            for (int b = 0; b < E::kBands; ++b)
                top = std::max(top, 0.5 * (want.l[w][b] + want.r[w][b]));
        double sum = 0.0, count = 0.0;
        double range[3] = {0, 0, 0}, in[3] = {0, 0, 0};
        for (size_t w = 0; w < wins.size(); ++w)
            for (int b = 0; b < E::kBands; ++b) {
                const double a = 0.5 * (want.l[w][b] + want.r[w][b]);
                if (a < top * 3.2e-5) continue;
                const double d = 10.0 * std::log10(0.5 * (got.l[w][b] + got.r[w][b]) / a + 1e-30);
                sum += d * d;
                count += 1.0;
                const int g = b < 9 ? 0 : (b < 19 ? 1 : 2);
                range[g] += d;
                in[g] += 1.0;
            }
        std::fprintf(stderr,
                     "fit-cymbals: %-22s %2d modes, %2zu lines, bands rms %.2f dB (low %+.1f mid "
                     "%+.1f high %+.1f)\n",
                     t.prefix, f.own, f.modes.size() - f.own, std::sqrt(sum / std::max(count, 1.0)),
                     range[0] / std::max(in[0], 1.0), range[1] / std::max(in[1], 1.0),
                     range[2] / std::max(in[2], 1.0));
        std::fprintf(stderr, "fit-cymbals: %-22s decay %.0f ms, sheetMix %.2f", t.prefix, f.decayMs,
                     f.mix);
        if (f.mix < 1.0)
            std::fprintf(stderr,
                         ", in time rms %.2f dB, first tick %+.1f dB, click %.2f, swells "
                         "%.0f/%.0f %.0f/%.0f %.0f/%.0f ms, onsets %.1f %.1f %.1f ms, common %.2f "
                         "%.2f %.2f",
                         f.fineDb, f.clickDb, f.click, f.swellFast[0], f.swellSlow[0],
                         f.swellFast[1], f.swellSlow[1], f.swellFast[2], f.swellSlow[2],
                         f.onsetMs[0], f.onsetMs[1], f.onsetMs[2], f.common[0], f.common[1],
                         f.common[2]);
        std::fprintf(stderr, "\n");
        if (verbose) {
            for (int b = 0; b < E::kBands; ++b)
                std::fprintf(stderr, "BAND %s %d %.6g %.6g %.6g %.6g %.6g %.6g %.6g %.6g %.6g\n",
                             t.prefix, b, f.fast[b], f.fastTau[b], f.modal[b], f.modalTau[b],
                             f.turb[b], f.turbTau[b], f.bloom[b], f.beta[b], f.ild[b]);
            for (const CymMode& cm : f.modes)
                std::fprintf(stderr, "MODE %s %.4f %.6g %.6g %.6g %.6g %.6g\n", t.prefix, cm.hz,
                             cm.tau, cm.rise, cm.aL, cm.aR, cm.lead);
        }
    }
    emit(k);
    return 0;
}

}  // namespace

int main(int argc, char** argv) {
    // The verbs that need no spec: the compiled-in kit, every articulation.
    const std::string first = argc > 1 ? argv[1] : "";
    const bool bare = argc < 3 || std::strncmp(argv[2], "--", 2) == 0;
    if (first == "fit-cymbals") {
        if (argc < 3) {
            std::fprintf(stderr,
                         "usage: drumlin-fit fit-cymbals <oh dir> [--renders DIR] [--verbose 1]\n");
            return 2;
        }
        std::string renders;
        bool verbose = false;
        for (int i = 3; i + 1 < argc; ++i) {
            if (std::strcmp(argv[i], "--renders") == 0) renders = argv[i + 1];
            if (std::strcmp(argv[i], "--verbose") == 0) verbose = std::atoi(argv[i + 1]) != 0;
        }
        return fitCymbals(argv[2], renders, verbose);
    }
    if ((first == "sheet-check" || first == "cuts") && bare) {
        Spec spec;
        E::fittedKit(spec.kit);
        E::deriveToms(spec.kit);
        for (int o = 0; o < E::kObjects; ++o) spec.objects.push_back(o);
        for (int i = 0; i < E::kRecipes; ++i)
            if (spec.kit.recipe[i].layers > 0) spec.recipes.push_back(i);
        double seconds = 6.0;
        for (int i = 2; i + 1 < argc; ++i)
            if (std::strcmp(argv[i], "--seconds") == 0) seconds = std::atof(argv[i + 1]);
        return first == "cuts" ? cuts(spec, seconds) : sheetCheck(spec.kit);
    }
    if (argc < 3) {
        std::fprintf(
            stderr,
            "usage: drumlin-fit "
            "seed|fit|score|render|listen|floor|judge|sheet-check|cuts|emit|bench|fit-cymbals "
            "<spec> [...]\n"
            "  seed <spec> [--rounds N] [--parts 012] [--taus 0|1] [--modes 0|1] "
            "[--blooms 0|1] [--threads T]\n"
            "  fit <spec> [--evals N] [--seed S] [--sigma X] [--threads T]\n"
            "  score <spec>\n  render <spec> <dir>\n  listen <spec> <dir>\n  floor <spec>\n"
            "  judge <spec> <dir>\n  sheet-check [<spec>]\n  cuts [<spec>] [--seconds S]\n"
            "  emit <spec>\n  bench <spec> [--rate Hz] [--block frames] [--seconds S]\n"
            "  fit-cymbals <oh dir> [--renders DIR] [--verbose 1]\n");
        return 2;
    }
    const std::string verb = argv[1];
    Spec spec = readSpec(
        argv[2], verb != "emit" && verb != "bench" && verb != "sheet-check" && verb != "cuts");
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
    if (verb == "sheet-check") return sheetCheck(spec.kit);
    if (verb == "cuts") return cuts(spec, option("seconds", 6.0));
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
