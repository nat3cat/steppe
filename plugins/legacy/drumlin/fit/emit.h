// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
// The kit as the script's code.
#pragma once

#include "search.h"

namespace {

std::string num(double v) {
    char buf[64];
    std::snprintf(buf, sizeof buf, "%.5g", v);
    std::string s = buf;
    if (s.find_first_of(".e") == std::string::npos) s += ".0";
    if (s.find('e') != std::string::npos && s.find('.') == std::string::npos)
        s.insert(s.find('e'), ".0");
    return s;
}

void list(const char* head, const double* v, int n, const char* indent) {
    if (n == 0) return;
    std::string line = std::string(indent) + head + " = {";
    for (int i = 0; i < n; ++i) {
        const std::string word = num(v[i]) + (i + 1 < n ? ", " : "};");
        if (line.size() + word.size() > 98) {
            std::printf("%s\n", line.c_str());
            line = std::string(indent) + "    ";
        }
        line += word;
    }
    std::printf("%s\n", line.c_str());
}

// The kit as the script's code: plugins/legacy/drumlin/script/kit_data.h, before clang-format.
void emit(const E::Kit& k) {
    std::printf(
        "// SPDX-License-"  // in two: this is the text it writes, not this file's licence
        "Identifier: MIT\n// Copyright (c) 2026 Supple Audio\n"
        "// The kit as measured, written by drumlin-fit (plugins/legacy/drumlin/fit): every\n"
        "// number is a fitted constant or a smoothed curve's anchor. Included after\n"
        "// kit.h.\n\n");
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
            list("k.hatFast", &k.hatFast[0], E::kSteps * E::kBands, "    ");
            list("k.hatSlow", &k.hatSlow[0], E::kSteps * E::kBands, "    ");
            if (sheet) list("k.hatTurb", &k.hatTurb[0], E::kSteps * E::kBands, "    ");
            list("k.hatModeMs", &k.hatModeMs[0], E::kSteps, "    ");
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
                list("l.mode", &l.mode[0], m.modes, "        ");
                list("l.fast", &l.fast[0], m.bands, "        ");
                list("l.slow", &l.slow[0], m.bands, "        ");
                if (sheet) {
                    list("l.turb", &l.turb[0], m.bands, "        ");
                    list("l.bloomMs", &l.bloomMs[0], E::kBands, "        ");
                    list("l.beta", &l.beta[0], E::kBands, "        ");
                    list("l.fastMs", &l.fastMs[0], E::kBands, "        ");
                    list("l.slowMs", &l.slowMs[0], E::kBands, "        ");
                    list("l.turbMs", &l.turbMs[0], E::kBands, "        ");
                    list("l.ild", &l.ild[0], E::kBands, "        ");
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
        list("b.hz", &body.hz[0], body.modes, "    ");
        list("b.ms", &body.ms[0], body.modes, "    ");
        list("b.riseMs", &body.riseMs[0], body.modes, "    ");
        list("b.level", &body.level[0], body.modes, "    ");
        list("b.side", &body.side[0], body.modes, "    ");
        list("b.turn", &body.turn[0], body.modes, "    ");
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
    list("k.symDb", &k.symDb[0], E::kDrums * E::kDrums, "    ");
    list("k.wireSymDb", &k.wireSymDb[0], E::kDrums * 2, "    ");
    list("k.tapMs", &k.tapMs[0], E::kTaps, "    ");
    list("k.tapDb", &k.tapDb[0], E::kTaps, "    ");
    list("k.humanLevel", &k.humanLevel[0], E::kFamilies, "    ");
    list("k.humanHit", &k.humanHit[0], E::kFamilies, "    ");
    list("k.humanBody", &k.humanBody[0], E::kFamilies, "    ");
    list("k.humanBands", &k.humanBands[0], E::kFamilies, "    ");
    list("k.humanDecay", &k.humanDecay[0], E::kFamilies, "    ");
    list("k.humanPitch", &k.humanPitch[0], E::kFamilies, "    ");
    list("k.humanPlace", &k.humanPlace[0], E::kFamilies, "    ");
    std::printf(
        "    k.roomLow = %s;\n    k.roomHigh = %s;\n    k.roomWet = %s;\n    k.roomCut = "
        "%s;\n    k.roomFloor = %s;\n}\n",
        num(k.roomLow).c_str(), num(k.roomHigh).c_str(), num(k.roomWet).c_str(),
        num(k.roomCut).c_str(), num(k.roomFloor).c_str());
}

}  // namespace
