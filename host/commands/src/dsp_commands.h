// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// The dsp.* commands, one file each; dsp.cpp registers them all.
#pragma once

#include <string>
#include <string_view>

#include "supple/cmd/bus.h"
#include "supple/commands/dsp.h"
#include "supple/json/json.h"

namespace supple::dsp_commands {

void registerScripts(cmd::Registry& registry, Access app, cmd::Exposure exposure);
void registerDspTest(cmd::Registry& registry, Access app, const std::string& exampleEffect,
                     cmd::Exposure exposure);
void registerDspPreview(cmd::Registry& registry, Access app, cmd::Exposure exposure);
void registerDspExport(cmd::Registry& registry, Access app, cmd::Exposure exposure);

namespace detail {
inline json::Value j(std::string_view text) { return json::parse(text).value(); }
}  // namespace detail

}  // namespace supple::dsp_commands
