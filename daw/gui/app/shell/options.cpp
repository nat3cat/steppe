// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "shell/options.h"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <string_view>

#include "supple/product.h"

namespace supple::gui {

std::string usageText() {
    return "usage: " + std::string(product::kSlug) +
           " [PROJECT] [--offscreen] [--size WxH] [--frames N] [--snapshot PNG]\n"
           "       [--bench] [--no-socket] [--instance NAME] [--socket PATH]\n"
           "       [--workdir DIR] [--plugin-path P]... [--generate N] [--script]\n"
           "       [--idle SECONDS] [--view START_SECONDS,PIXELS_PER_SECOND]\n"
           "       [--audio jack|portaudio|dummy|none] [--dummy-midi]\n"
           "       [--theme slate|linen|ion|ochre] [--action ID]...\n";
}

std::optional<Options> parseOptions(int argc, const char* const* argv) {
    Options o;
    for (int i = 1; i < argc; ++i) {
        const std::string_view a = argv[i];
        if (!a.starts_with('-') && !a.empty() && o.project.empty()) {
            o.project = std::filesystem::absolute(a);
            continue;
        }
        if (a == "--offscreen") {
            o.offscreen = true;
            continue;
        }
        if (a == "--bench") {
            o.bench = true;
            continue;
        }
        if (a == "--no-socket") {
            o.serve = false;
            continue;
        }
        if (a == "--script") {
            o.script = true;
            continue;
        }
        if (a == "--dummy-midi") {
            o.dummyMidi = true;
            continue;
        }
        if (i + 1 >= argc) return std::nullopt;  // the rest take a value
        const char* const v = argv[++i];
        const std::string_view text = v;
        if (a == "--audio") {
            if (text != "jack" && text != "portaudio" && text != "dummy" && text != "none")
                return std::nullopt;
            o.audio = v;
        } else if (a == "--action") {
            o.actions.emplace_back(v);
        } else if (a == "--theme") {
            if (!(o.design = ui::designFrom(text))) return std::nullopt;
        } else if (a == "--view") {
            if (std::sscanf(v, "%lf,%lf", &o.viewStart, &o.viewPps) != 2) return std::nullopt;
        } else if (a == "--generate") {
            o.generate = std::clamp(std::atoi(v), 1, 1024);
        } else if (a == "--idle") {
            o.idleSeconds = std::max(0.0, std::atof(v));
        } else if (a == "--size") {
            if (std::sscanf(v, "%dx%d", &o.width, &o.height) != 2) return std::nullopt;
        } else if (a == "--frames") {
            o.frames = std::max(1, std::atoi(v));
        } else if (a == "--snapshot") {
            o.snapshot = v;
        } else if (a == "--instance") {
            o.instance = v;
        } else if (a == "--socket") {
            o.socket = v;
        } else if (a == "--workdir") {
            o.workdir = v;
        } else if (a == "--plugin-path") {
            o.pluginPath.emplace_back(v);
        } else {
            return std::nullopt;
        }
    }
    if (o.width <= 0 || o.height <= 0) return std::nullopt;
    o.saveSettings = !o.offscreen;
    return o;
}

}  // namespace supple::gui
