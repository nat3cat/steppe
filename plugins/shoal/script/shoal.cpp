// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio

#include <supple/script.h>

#include "../../common/script/blend.h"
#include "../../common/script/entry.h"
#include "../../common/script/gain_cache.h"
#include "../../common/script/hash.h"
#include "../../common/script/lettering.h"
#include "../../common/script/note_name.h"
#include "../../common/script/sample_analysis.h"
#include "../../common/script/sample_region.h"
#include "../../common/script/voice_filter.h"

constexpr int kZones = 16, kBuses = 9, kPlayers = 32, kHeads = 40;
#include "zone.h"

#include "desk.h"
#include "head.h"

struct Shoal : Instrument {
    static constexpr Info info = {
        .name = "Shoal",
        .id = "com.suppleaudio.shoal",
        .vendor = "Supple Audio",
        .version = "1.0.0",
        .description =
            "Drum pads and multisample instrument with key and velocity zones, alternate takes, "
            "choke groups and eight stereo outputs.",
        .features = {"sampler", "drum-machine", "stereo"},
        .channels = {2},
        .outputs = {"Pair 1", "Pair 2", "Pair 3", "Pair 4", "Pair 5", "Pair 6", "Pair 7", "Pair 8"},
        .voices = kPlayers};

#include "mix.h"
#include "play.h"
#include "sources.h"

#include "controls.h"

#include "layout.h"
#include "map.h"
#include "pad.h"
#include "paint.h"
#include "shortcuts.h"
#include "touch.h"
#include "trim.h"
    void draw(Canvas& g) {
        desk.place();
        if (!fitted) {
            fitMap(true);
            fitted = true;
        }
        g.linearGradient(0, 60, 0, 513, 0x312e2c, 0x282827);
        g.fillRect(0, 0, 1152, 720);
        header(g);
        pads(g);
        window(g);
        controls(g);
        if (guide)
            help(g);
        else
            mapping(g);
        footer(g);
        if (menu >= 0) labels(g);
    }
#include "patches.h"
};
