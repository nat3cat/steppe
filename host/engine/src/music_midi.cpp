// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "music_midi.h"
#include <supple/base/sha256.h>
#include <supple/json/write.h>
#include <supple/model/schemas.h>
#include <cmath>

namespace supple::engine::music_code {

std::string midiHash(const midi::Sequence& sequence) {
    const model::MidiSource plain{sequence, false};
    return "sha256:" + sha256Hex(json::writeCompact(model::toJson(plain)));
}
std::string midiHash(const model::MidiSource& source) { return midiHash(source.sequence); }

const midi::Sequence* originalMidi(const model::MidiSource& source,
                                   const model::MusicRecipe& recipe,
                                   const std::string& currentHash) {
    if (source.sequence.ppq != 960) return nullptr;
    const bool unchanged = recipe.outputHash == currentHash;
    const auto* original = unchanged          ? &source.sequence
                           : source.musicBase ? &*source.musicBase
                                              : nullptr;
    if (!original || original->ppq != 960 ||
        original->length != std::llround(recipe.length * 960) || original->notes.empty() ||
        original->notes.size() > 16384 || original->controls.size() > 4096 ||
        !original->sysex.empty())
        return nullptr;
    if (!unchanged && midiHash(*original) != recipe.outputHash) return nullptr;
    return original;
}

void preserveMidi(const model::Session& s, const model::Take& owner,
                  const model::MidiSource& before, model::MidiSource& after) {
    if (before.musicBase) {
        if (after.sequence == *before.musicBase)
            after.musicBase.reset();
        else if (!after.musicBase)
            after.musicBase = before.musicBase;
        return;
    }
    if (before.sequence == after.sequence) return;
    const model::MusicRecipe* recipe = owner.music ? &*owner.music : nullptr;
    if (!recipe && before.pooled)
        for (const auto& e : s.takes)
            if (e.value->source == owner.source && e.value->music) {
                recipe = &*e.value->music;
                break;
            }
    if (recipe && originalMidi(before, *recipe, midiHash(before)))
        after.musicBase = before.sequence;
}

}  // namespace supple::engine::music_code
