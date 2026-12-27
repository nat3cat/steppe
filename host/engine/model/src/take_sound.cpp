// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "take_sound.h"

#include <algorithm>
#include <string_view>

#include <supple/product.h>

#include "supple/model/follow.h"

namespace supple::model {
namespace {
// The program's own plug-ins up to 2.32, by the end of their ids. What came later is unknown here.
constexpr std::string_view kEffects[] = {
    "basalt", "bracken",  "cavern",   "cirrus", "eddy",    "estuary", "gain",     "ghyll",
    "gorse",  "hickory",  "hornbeam", "ibis",   "kestrel", "lichen",  "meridian", "pollia",
    "rill",   "scree",    "sedge",    "silt",   "sorrel",  "sundew",  "teasel",   "treeline",
    "umber",  "undertow", "whorl",    "withy",  "wren",    "yarrow"};
constexpr std::string_view kInstruments[] = {
    "aurora", "bayou", "cairn",  "canopy", "coppice", "dew",     "drumlin", "firefly",
    "flint",  "grove", "larch",  "linden", "marram",  "moraine", "pollard", "rime",
    "rowan",  "shoal", "spruce", "strata", "sundog",  "zephyr"};

static_assert(std::ranges::is_sorted(kEffects) && std::ranges::is_sorted(kInstruments));

// Whether a plug-in plays the notes of the take it is on.
Sounds playsNotes(const FxInstance& fx) {
    if (fx.offline) return Sounds::No;  // not loaded, it plays nothing
    std::string_view name = fx.plugin.id;
    constexpr std::string_view vendor = product::kVendorId;
    if (fx.plugin.format != "clap" || !name.starts_with(vendor)) return Sounds::Unknown;
    name.remove_prefix(vendor.size());
    if (!name.starts_with('.')) return Sounds::Unknown;
    name.remove_prefix(1);
    // An instrument written in Music Code.
    if (name.starts_with("music.") || std::ranges::binary_search(kInstruments, name))
        return Sounds::Yes;
    return std::ranges::binary_search(kEffects, name) ? Sounds::No : Sounds::Unknown;
}
}  // namespace

TakeSound takeSound(const Session& s, const Take& take) {
    if (!takeIsMidi(take)) return {take.source ? Sounds::Yes : Sounds::No, {}};
    TakeSound out;
    for (const Id id : take.chain) {
        const FxInstance* fx = s.fx.find(id);
        const Sounds plays = fx ? playsNotes(*fx) : Sounds::No;
        if (plays == Sounds::Yes) return {plays, {}};
        if (plays == Sounds::Unknown && out.plugin.empty())
            out = {plays, fx->plugin.name.empty() ? fx->plugin.id : fx->plugin.name};
    }
    return out;
}
}  // namespace supple::model
