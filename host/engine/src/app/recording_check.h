// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#pragma once
#include <cstdint>
#include <filesystem>
#include <optional>
#include <set>
#include <string>
#include "recording/recording_files.h"
#include "supple/audio/wav_stream.h"
#include "supple/engine/realtime.h"
#include "supple/model/session.h"

namespace supple::engine {
// Whether a recording's positions lie on the timeline of `s`. `fileRate`: the file's own rate, or
// 0 when it is not known.
Status recordingBounds(const model::Session& s, const detail::RecordingInfo& side,
                       std::uint64_t frames, double fileRate = 0);

// What recover() can put back from one WAV in `rec` (ADR-0014): a regular
// file directly in that real folder (recovery rewrites headers, so nothing
// reached through a link), a sidecar that reads, frames, and a placement
// inside the timeline of `s`. With `root` (an unsaved project's session
// folder), the file must resolve inside it too: nothing reached through a
// link out of the session is read or repaired. The listing, the recovery
// itself and a session's preflight all ask this, so none accepts what
// another refuses.
// A MIDI journal (ADR-0080) is checked the same way: it reads (inside its
// folder), it holds at least one event, and the take it places is inside
// the timeline; `midi` is then that take, as stop would have committed it
// up to the crash.
struct RecordingCheck {
    std::optional<detail::RecordingInfo> side;
    std::optional<audio::WavStreamInfo> wav;  // set when it can be put back
    std::optional<RecordedTake> midi;         // or this, for a MIDI journal
    std::optional<Error> problem;             // why not, when it is worth saying
    bool usable() const { return wav.has_value() || midi.has_value(); }
};

RecordingCheck checkRecording(const model::Session& s, const std::filesystem::path& rec,
                              const std::filesystem::path& f, const std::filesystem::path& root);

// Recordings in `rec` that could be put back into `s`.
std::int64_t usableRecordings(const model::Session& s, const std::filesystem::path& rec,
                              const std::filesystem::path& root);
// Recordings with a sidecar in <folder>/<mediaDir>/rec that no path in
// `used` (relative to the media folder) names.
std::int64_t leftoverRecordings(const std::filesystem::path& folder,
                                const std::filesystem::path& rec,
                                const std::set<std::string>& used);
}  // namespace supple::engine
