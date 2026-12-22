// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
// The spec: which fields are set, which are free, and what they are heard against.
#pragma once

#include "fields.h"

namespace {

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

}  // namespace
