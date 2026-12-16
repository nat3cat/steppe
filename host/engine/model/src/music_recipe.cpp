// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "music_recipe.h"

#include <algorithm>
#include <cmath>
#include <set>
#include <string_view>

#include "supple/json/utf8.h"
#include "supple/time/timeline.h"

namespace supple::model::detail {
namespace {

bool validHash(std::string_view hash) {
    constexpr std::string_view kPrefix = "sha256:";
    if (hash.size() != kPrefix.size() + 64 || hash.substr(0, kPrefix.size()) != kPrefix)
        return false;
    hash.remove_prefix(kPrefix.size());
    return std::all_of(hash.begin(), hash.end(),
                       [](char c) { return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'); });
}

void checkText(std::string_view text, std::size_t most, const std::string& path,
               const std::string& what, const MusicFault& fault) {
    if (text.empty() || text.size() > most)
        fault(path, what + " must be 1 to " + std::to_string(most) + " bytes",
              "it is " + std::to_string(text.size()) + " bytes");
    // The JSON writer replaces invalid bytes, so such text would not reopen as it was.
    else if (json::firstInvalidUtf8(text) != std::string_view::npos)
        fault(path, what + " is not valid UTF-8", "encode the text as UTF-8");
}

void checkNoNul(std::string_view text, const std::string& path, const std::string& what,
                const MusicFault& fault) {
    if (text.find('\0') != std::string_view::npos)
        fault(path, what + " contains a NUL character", "remove the NUL character");
}

}  // namespace

void checkMusicRecipe(const MusicRecipe& recipe, const MusicFault& fault) {
    checkText(recipe.language, kMaxMusicLanguage, "/language", "the language", fault);
    checkText(recipe.source, kMaxMusicSource, "/source", "the source", fault);
    checkNoNul(recipe.source, "/source", "the source", fault);
    if (recipe.seed < 0)
        fault("/seed", "the seed must be 0 or more", "use a seed from 0 to 2147483647");
    if (!(recipe.length > 0 && recipe.length <= kMaxMusicLength))
        fault("/length", "the length must be above 0 and at most 4096 quarter beats",
              "use the rendered length, its tail included");
    if (!(recipe.origin >= 0 && recipe.origin <= 1e9))
        fault("/origin", "invalid music source origin", "use a beat in 0..1000000000");
    if (recipe.tempo.size() > kMaxMusicTempoPoints)
        fault("/tempo", "too many tempo points", "use at most 4096 points");
    else
        for (size_t i = 0; i < recipe.tempo.size(); ++i) {
            const auto& point = recipe.tempo[i];
            const auto path = "/tempo/" + std::to_string(i);
            if (!(point.bpm >= 1 && point.bpm <= 1000))
                fault(path + "/bpm", "invalid tempo", "use 1..1000 BPM");
            if (!std::isfinite(point.beat) ||
                (i == 0 ? point.beat != 0
                        : point.beat - recipe.tempo[i - 1].beat < time::TimeMap::kMinTempoSpacing))
                fault(path + "/beat", "invalid tempo map",
                      "start at zero and use increasing beats");
        }
    if (const auto& in = recipe.input) {
        if (!validHash(in->hash))
            fault("/input/hash", "invalid media hash", "use sha256: and 64 lower-case hex digits");
        if (in->firstFrame < 0 || in->firstFrame > kMaxMusicFirstFrame)
            fault("/input/first_frame", "invalid source frame",
                  "use a nonnegative frame within the recording");
        if (in->frames <= 0 || in->frames > kMaxMusicInputFrames)
            fault("/input/frames", "invalid input length", "use a range of 1 to 12000000 frames");
    }
    if (!validHash(recipe.outputHash))
        fault("/output_hash", "the output hash must be sha256: and 64 lower-case hex digits",
              "write the rendered output's SHA-256 as sha256:<hex>");
    if (recipe.controls.size() > kMaxMusicControls) {
        fault("/controls", "a recipe holds at most 64 controls", "remove some controls");
        return;
    }
    std::set<std::string_view> names;
    for (std::size_t i = 0; i < recipe.controls.size(); ++i) {
        const MusicControl& c = recipe.controls[i];
        const std::string path = "/controls/" + std::to_string(i);
        checkText(c.name, kMaxMusicControlName, path + "/name", "a control's name", fault);
        checkNoNul(c.name, path + "/name", "a control's name", fault);
        if (!names.insert(c.name).second)
            fault(path + "/name", "another control has this name",
                  "give each control its own name");
        if (!std::isfinite(c.minimum) || !std::isfinite(c.maximum) || !(c.minimum < c.maximum)) {
            fault(path, "a control's minimum must be below its maximum, both finite",
                  "set minimum below maximum");
            continue;
        }
        const auto inRange = [&](double v) { return v >= c.minimum && v <= c.maximum; };
        if (!inRange(c.initial))
            fault(path + "/initial", "a control's initial value lies outside its range",
                  "use a value from minimum to maximum");
        if (!inRange(c.value))
            fault(path + "/value", "a control's value lies outside its range",
                  "use a value from minimum to maximum");
    }
}

}  // namespace supple::model::detail
