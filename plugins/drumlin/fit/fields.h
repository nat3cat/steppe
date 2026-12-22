// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
// The kit's fields by name, as a spec writes them.
#pragma once

#include "files.h"

namespace {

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

}  // namespace
