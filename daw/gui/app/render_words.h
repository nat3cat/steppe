// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// What the render dialog says for the engine's refusals and for a capture that
// does not render as it was heard (docs/specs/gui.md §4.8, engine.md §3.1).
#pragma once

#include <cstdint>
#include <optional>
#include <string>

#include "supple/base/result.h"
#include "supple/engine/app.h"

namespace supple::gui {

// What the refused call was for: the same code (a file that cannot be read or
// written) means a different file and folder for each.
enum class RenderAction : std::uint8_t {
    Render,        // the preview, Render, the queue, a job: the renders folder
    Preset,        // a preset saved, loaded or deleted: your presets
    AddToProject,  // a rendered file added as an item: the project's media
};

struct RenderWording {
    RenderAction action = RenderAction::Render;
    bool performance = false;  // the launcher or its last capture plays
    bool captured = false;     // the last capture
    bool regions = false;
};

// An engine refusal in the dialog's words, from its code and path alone: never
// its message, hint, path or a command's name. Nothing for one it has no words
// for.
std::optional<std::string> refusalWords(const Error& refusal, const RenderWording& about = {});

// A reason a performance render is not as heard; "" for `given` and
// `from_launcher`, which only say that the source is not a capture. An unknown
// one reads as its code in words.
std::string notHeardWords(const std::string& reason, engine::EngineApp::CaptureEnd endedBy);

}  // namespace supple::gui
