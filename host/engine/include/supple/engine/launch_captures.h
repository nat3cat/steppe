// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#pragma once
#include <cstdint>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include "supple/engine/edit_history.h"
#include "supple/engine/realtime.h"

namespace supple::engine {
// What ended a capture that was running.
enum class CaptureEnd : std::uint8_t { None, EngineStop, Device };
// A capture's commit as the history stands: never written; written, the head descending from that
// version; or written and taken back (an undo, or an undo and an edit), which the user declined.
enum class CaptureCommit : std::uint8_t { None, Committed, Undone };
// Everything the warnings say, as fields, so a client words its own line (the GUI's pane) instead
// of reading their text.
struct CaptureView {
    LaunchCapture capture;                  // its span: startSample and frames; launches
    double sampleRate = 0;                  // the engine's as it ran
    bool kept = false;                      // the kept one, not the running engine's
    CaptureEnd endedBy = CaptureEnd::None;  // running when that ended it
    CaptureCommit commit = CaptureCommit::None;
    // Its span in beats (as the warnings say it), and how long it lasts in the project's tempo.
    double startBeat = 0, endBeat = 0, seconds = 0;
    // Kept while the engine has a newer capture armed: that one replaces it once it hears a frame
    // (launch.capture's warning).
    bool replacedOnBegin = false;
    // What it lays down (heldLaunches): the launches the warnings count, never what a crossfade at
    // its start faded from.
    std::size_t held = 0;
    // It began, heard a frame and holds a performance (a clip or a stop among those,
    // holdsLaunches): what uncommitted() and launch.commit share, so a client never counts
    // launches itself.
    bool holdsPerformance = false;
};

// The clip launcher's capture that launch.commit writes (ADR-0097). The engine holds the one it
// runs. The last one is kept across an engine stop, a device restart or failure, and while a newer
// capture has heard no frame, so it is lost only when a newer one runs, the project is replaced or
// the app quits. Model thread.
class LaunchCaptures final : public EditHistory::Companion {
  public:
    explicit LaunchCaptures(EditHistory& history);

    void engineStarted(Engine& engine) { engine_ = &engine; }
    // Ends a running capture at the heard position and keeps it.
    void engineStopping(CaptureEnd why);
    void clear();  // another project
    // Keeps the versions whose ids the launches have, so that an edit, a merge or another branch
    // leaves them known.
    void headMoved();

    // The engine's once it has begun (or when none is kept), else the kept one. Its launches name
    // the head's tracks, clips and scenes.
    std::optional<CaptureView> current();
    // The same with those of another version, for a render of it.
    std::optional<CaptureView> currentOn(std::uint64_t version);
    // current() holds a performance that launch.commit has not written, or whose commit an undo
    // took back.
    bool uncommitted();
    // One is kept beside the engine's.
    bool kept();
    CaptureCommit commitOf(const LaunchCapture& capture) const;
    // launch.commit wrote current() in the open transaction, `version`: marked once that commits,
    // with the version pinned so that no history squash or collection loses it.
    void markCommitted(std::uint64_t version);
    // Keeps the engine's capture (one that has begun) before launch.capture {on: true} replaces it
    // in the engine.
    void keepRunning() { keepRunning(CaptureEnd::None); }
    void dropKept();

    // The warnings engine.stop, the device events and launch.capture give: an uncommitted kept
    // capture, said by what ended it; and what launch.capture {on: true} would replace.
    std::optional<std::string> keptWarning();
    std::optional<std::string> replaceWarning();
    // Names `view` for a warning: its span, launches and version, then `then`.
    static std::string line(const CaptureView& view, std::string_view then);

    // EditHistory::Companion
    std::function<void()> saved() override;
    void committed(std::uint64_t version) override;

  private:
    // Where a capture committed by the open transaction is marked.
    struct Mark {
        std::uint64_t version = 0;
        bool kept = false;  // on kept_, else on the engine's
    };
    void keepRunning(CaptureEnd endedBy);
    // As that version calls its tracks, clips and scenes.
    void nameLaunches(LaunchCapture& capture, std::uint64_t version) const;
    CaptureView described(CaptureView view, std::uint64_t version) const;
    void prunePins(const std::optional<LaunchCapture>& running);

    EditHistory& history_;
    Engine* engine_ = nullptr;
    std::optional<CaptureView> kept_;
    std::optional<Mark> pending_;
    // The versions captures were committed in, and those that have their launches' ids, leased.
    std::map<std::uint64_t, std::shared_ptr<const model::Session>> pins_;
};
}  // namespace supple::engine
