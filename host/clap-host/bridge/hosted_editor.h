// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// The editor of a plug-in in the bridge. On X11 and Windows it is put into the host's window. On
// macOS no process can draw in another's view, so the bridge gives it a window of its own, which
// floats above the host's, and tells the host where the user moves it.
#pragma once

#include <memory>
#include <optional>

#include "../src/bridge_messages.h"
#include "../src/editor_platform.h"
#include "supple/host/instance.h"

namespace supple::host::bridge {

class HostedEditor {
  public:
    explicit HostedEditor(Instance& instance) : instance_(instance) {}

    Result<Instance::EditorSize> open(const msg::EditorOpen& how);
    Result<Instance::EditorSize> resize(std::uint32_t width, std::uint32_t height);
    Result<Instance::EditorSize> rescale(double scale);
    // Where the bridge's own window was.
    std::optional<EditorFrame> close();
    // What the plug-in, or the user of the bridge's own window, asked for since the last call.
    Instance::EditorRequests takeRequests();

  private:
    Instance& instance_;
#if defined(__APPLE__)
    // The window takes the size the plug-in accepted.
    Result<Instance::EditorSize> fitted(Result<Instance::EditorSize> size);
    std::unique_ptr<FloatingEditorWindow> window_;
    Instance::EditorSize size_;
    std::optional<EditorFrame> reported_;  // the last frame the host was told
#endif
};

}  // namespace supple::host::bridge
