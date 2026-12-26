// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// Auditions (audition.*, ADR-0094): one file, read from the disk while it plays, or audio made in
// memory, played on outputs 1/2 outside the project. Transient, never saved.
#pragma once
#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include "supple/audio/audio_file.h"
#include "supple/base/result.h"
#include "supple/engine/app_env.h"
#include "supple/engine/known_hashes.h"

namespace supple::engine {
class Engine;
class MediaCache;
struct AuditionVoice;
namespace detail {
class DiskReader;
class DiskStream;
}  // namespace detail

struct AuditionInfo {
    std::string path;  // the file as resolved, or a prepared audition's label
    double seconds = 0, sampleRate = 0;
    int channels = 0;
    bool truncated = false;  // prepared audio longer than the cap: its start plays
    // Optional display clock, consulted only on the model thread. The device
    // sees an immutable AuditionVoice with no project or code references.
    std::function<double(double)> scoreBeatAt;
};
struct AuditionStatus {
    bool playing = false;              // from audition.play until it ends or stops
    bool decoding = false;             // its start is being read, before the first sound
    std::string path;                  // as AuditionInfo::path
    double seconds = 0, position = 0;  // of one cycle when it loops
    std::optional<double> scoreBeat;   // beat in the score during a music preview
    std::uint64_t play = 0;            // counts what was started: the same while its file moves
};
// Audio made in memory, ready for AuditionPlayer::play. The voice is immutable
// and shared, so a copy is cheap and it can play again.
struct PreparedAudition {
    std::shared_ptr<const AuditionVoice> voice;
    double deviceRate = 0;  // what the voice was resampled to
    AuditionInfo info;      // the audio's; path is empty until it plays
};
// Any thread but the audio thread, no engine needed: the first two channels of
// `audio`, capped at `maxFrames` (counted at the higher of its rate and the
// device's, so that it bounds both) and resampled to `deviceRate` (Engine::config().sampleRate,
// read on the model thread). Resampling is not interruptible: a job checks its
// cancellation before and after. Error: "audition.audio" for a rate that is
// not positive and finite, no channels, or channels of unequal length. With
// `loop` the voice repeats from its first frame until it is stopped or
// replaced; its end would then be the cap's, not the audio's, so audio that is
// or would be truncated is refused: "audition.loop".
Result<PreparedAudition> prepareAudition(audio::AudioData audio, double deviceRate,
                                         std::int64_t maxFrames = kAuditionMaxFrames,
                                         bool loop = false);

// What plays now, if anything. A new audition, stop() and the engine stopping end it. Model thread.
class AuditionPlayer {
  public:
    // Files are read by what reads `media`'s.
    AuditionPlayer(const AppEnv& env, const MediaCache& media);
    ~AuditionPlayer();
    AuditionPlayer(const AuditionPlayer&) = delete;
    AuditionPlayer& operator=(const AuditionPlayer&) = delete;

    void engineStarted(Engine& engine);
    void engineStopping();

    // The file from `start` (seconds) to its end, once, read and resampled to the
    // device's rate off the model and audio threads. Errors: "engine.stopped",
    // "audition.file", "audition.start".
    Result<AuditionInfo> play(const std::filesystem::path& file, double start = 0);
    // Audio with nothing left to decode: it replaces what plays at the next
    // cycle. `label` names it as `path` in the info and in status(), so its
    // owner can tell it from another audition. Errors, which leave what plays
    // alone: "engine.stopped", and "audition.rate" when the device's rate is
    // no longer the one it was prepared for.
    Result<AuditionInfo> play(const PreparedAudition& prepared, std::string label);
    void stop();
    AuditionStatus status() const;  // cheap enough for every frame

    // A pending render may replace what plays only while it is the most
    // recent request: starting a file, stop() and a later reserve() supersede
    // its ticket.
    std::uint64_t reserve() { return ++serial_; }
    bool current(std::uint64_t ticket) const { return ticket == serial_; }

    // Stops an audition whose file is still being opened and returns once it is
    // closed, for a save that is about to remove it. One that plays goes on: the
    // disk reader lets go of the file and finds it where it went.
    void releaseFile();
    // The files under `from` are now under `to`.
    void moved(const std::filesystem::path& from, const std::filesystem::path& to);
    // Hands an opened file to the engine, and lets go of one that has ended. A file
    // that cannot be read emits audition.error.
    void service();

  private:
    class Loader;
    struct Heard {
        std::filesystem::path path;
        FileStamp stamp;
        audio::FileInfo info;
    };
    void silence();
    void unreadable(const Error& error);
    std::optional<double> at() const;  // where the voice is, in seconds; none: it has ended

    const AppEnv& env_;
    const MediaCache& media_;
    Engine* engine_ = nullptr;
    // From the first file on.
    std::shared_ptr<detail::DiskReader> disk_;
    std::unique_ptr<Loader> loader_;
    std::optional<Heard> heard_;                  // the last file that was to play
    std::shared_ptr<detail::DiskStream> stream_;  // of it, while it plays
    std::uint64_t request_ = 0;                   // the loader's generation for the file being read
    std::uint64_t voice_ = 0;  // the engine's serial for the voice published (0: none)
    std::uint64_t serial_ = 0;
    std::uint64_t plays_ = 0;
    bool decoding_ = false;
    double rate_ = 0, start_ = 0;
    AuditionInfo info_;
};
}  // namespace supple::engine
