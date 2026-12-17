// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#pragma once
#include <cstdint>
#include <functional>
#include <string>

namespace supple::gui {
class FloatingPanel;

// The file dialogs and the sharing prompt for one instrument voice. A
// native chooser can answer after the panel, sheet or draft changed: only
// the latest request is delivered, at most once. Reading and writing the
// file stay with the editor.
class MusicVoiceFiles {
  public:
    explicit MusicVoiceFiles(FloatingPanel& panel) : panel_(panel) {}
    MusicVoiceFiles(const MusicVoiceFiles&) = delete;
    MusicVoiceFiles& operator=(const MusicVoiceFiles&) = delete;

    using Chosen = std::function<void(std::string path)>;
    using Chooser = std::function<void(std::string name, Chosen)>;
    // An empty name opens a file; a name suggests where to save it.
    void choose(const Chooser& chooser, std::string name, Chosen chosen);
    // Drop any chooser still open.
    void invalidate() { ++dialog_; }
    // Ask before an export includes the selected recording. agreed runs
    // after the prompt closes.
    void askShare(double seconds, std::function<void()> agreed);

  private:
    FloatingPanel& panel_;
    std::uint64_t dialog_ = 0;
};
}  // namespace supple::gui
