// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#pragma once
#include <cstdint>
#include <filesystem>
#include <memory>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <vector>
#include "supple/engine/app_env.h"
#include "supple/engine/automation_writer.h"
#include "supple/engine/launch_captures.h"
#include "supple/engine/realtime.h"
#include "supple/model/session.h"

namespace supple::engine {

struct RecordingWarning {
    std::string code, message, path, hint, track, file;
    // The cause, where the code names its causes (modulation.not_copied),
    // written as its word.
    std::optional<model::RouteWarningReason> reason = std::nullopt;
};

struct RecordedInfo {
    std::string track, item, take, file;  // take: the active one
    double seconds = 0;
    std::int64_t lostFrames = 0;     // input lost (the disk fell behind, playback dropped out)
    std::vector<std::string> takes;  // every take (one per loop pass)
    bool stacked = false;            // the takes went into an existing item
    std::vector<RecordingWarning> warnings;
};

// A transport range (loop or punch), in seconds (ADR-0014).
struct TransportRange {
    bool enabled = false;
    double start = 0, end = 0;
};

// The metronome (transport state like the loop: not versioned, not saved).
struct MetronomeSettings {
    bool enabled = false;
    double volumeDb = -6.0;
    int countInBars = 0;           // clicks before a recording starts (0 = none)
    bool countInPlayback = false;  // and before plain playback
};

// The machine the transport follows (sync.set). None: following is off, or the
// input it is to be heard on is not there.
enum class FollowedMaster { None, Standing, Running };

struct TransportInfo {
    bool playing = false, recording = false;
    bool countingIn = false;
    bool waitingForSync = false;   // the recording begins as the followed machine starts
    bool waitingForAudio = false;  // ... once the song plays in its new tempo
    double seconds = 0, beat = 0;
    std::int64_t sample = 0;
    TransportRange loop, punch;
    std::optional<std::vector<RecordedInfo>> recorded;  // takes a stop/pause just committed
};

struct PlayrateState {
    double requestedRate = 1, effectiveRate = 1;
    bool preservePitch = false;
    std::optional<model::Id> envelope;
    // Latest model curve at the consumed timeline position, not the renderer's
    // lookahead position. Absent when no active nonempty envelope exists.
    std::optional<double> envelopeValue;
};

// The transport: playing, stopping and recording the engine's timeline, its loop and punch ranges
// and the metronome. None of it is versioned or saved. Model thread.
class TransportControl {
  public:
    class Client {
      public:
        virtual ~Client() = default;
        virtual const model::Session& head() const = 0;
        virtual model::Session view() const = 0;
        // Where new recordings go.
        virtual std::filesystem::path recordDir() const = 0;
        // Puts recorded takes on their tracks, whatever the head calls these, as one version.
        virtual Result<std::vector<RecordedInfo>> commitRecording(
            std::vector<RecordedTake> takes) = 0;
        // The versions the project has been in (EditHistory).
        virtual const EditHistory& editHistory() const = 0;
        // What plays has changed though the head has not: give the engine a plan of it.
        virtual void reloadPlan() = 0;
        virtual FollowedMaster followedMaster() const = 0;
        // Whether the head waits for its media before it plays, and why it can't.
        virtual bool preparingAudio() const = 0;
        virtual const std::string& preparationError() const = 0;
        // Whether a pass over an item becomes a take of it (record.set).
        virtual bool stacksTakes() const = 0;
        // The song is about to stop or jump: what hands that hold a plug-in's knob have moved so
        // far goes into the automation that is written.
        virtual void writeHeldKnobs() = 0;
    };

    TransportControl(const AppEnv& env, AutomationWriter& automation, Client& client);

    // With a device, each waits (at most a second) until the audio thread has acted on it, so the
    // answer is the new state. Without an engine the song stands still: its position can be asked
    // for and moved, and the next engine takes it over. The others answer "engine.stopped".
    // After the metronome's count-in, if one is set for playback. A recording that waits for the
    // followed machine begins at once.
    Result<TransportInfo> play();
    Result<TransportInfo> pause();  // ends a recording
    Result<TransportInfo> stop();   // ends a recording and returns to where playing started
    Result<TransportInfo> seek(double seconds);
    // Plays and records every armed track's input or master's output. Nothing is created when the
    // recording is refused. While the followed machine stands still the recording waits for it,
    // with what is armed then; stop() and pause() give it up. While the song plays it goes on, and
    // the recording begins at once. A new tempo that waits for its audio is not played yet, and a
    // take of the old one would lie at the wrong beats: the recording waits for it as well.
    Result<TransportInfo> record();
    // Ends a recording, or one that waits, while the song plays on. During the count-in that the
    // recording began with, that is a stop.
    Result<TransportInfo> punchOut();
    Result<TransportInfo> state();
    // Whether there is a recording, or one that waits.
    bool records() const { return asked_ || (engine_ && engine_->recording()); }
    // Where the song is, in the project's seconds. The engine is not serviced, so that a frame of
    // the GUI may ask while it is painted.
    double position() const;
    // Where the project has a place of the engine's: elsewhere while a new tempo is not played yet,
    // in a transaction or for want of its media.
    double shown(double engineSeconds) const;
    // Whether the position goes on at its beat when the tempo changes. Else at its second.
    bool keepsBeat() const { return engine_ && positionKeepsBeat(client_.view()); }

    // The loop reaches the engine now and on every start. The punch range trims what is recorded;
    // changing it is refused where a recording under way cannot follow.
    const TransportRange& loop() const { return loop_; }
    // Both stay on their beats when the tempo changes, unless the project counts in seconds.
    void setLoop(const TransportRange& loop);
    const TransportRange& punch() const { return punch_; }
    Status setPunch(const TransportRange& punch);
    const MetronomeSettings& metronome() const { return metronome_; }
    void setMetronome(const MetronomeSettings& metronome);
    // Allocation-free, for the GUI's frames. The effective rate is what is heard now.
    PlayrateState playrate() const;

    // The files a recording under way writes, which project.recover leaves alone.
    std::span<const std::filesystem::path> recordingFiles() const { return recordingFiles_; }
    // Emits record.error, once for each file.
    void reportFailure(const RecordingError& failure);

    // --- called by the app ------------------------------------------------------------
    // Refuses ranges that `atRate`, the head at the engine's rate, cannot count.
    Status engineStarted(Engine& engine, const model::Session& atRate);
    void engineLoaded();  // it has its first plan, and stands at the song's start
    // Its clock still reads. Ended by us, playing stops as stop() does it; where the device went
    // away, the song stands where it was heard last.
    void engineStopping(CaptureEnd why);
    // `takes`: what the engine that is gone was recording.
    void engineStopped(Result<std::vector<RecordedTake>> takes);
    void projectReplaced();
    void headChanged();
    // Gives the engine `session` (the head, or heardSession()) to play. A tempo that changed takes
    // the position, the loop and the punch range along with the beats.
    Status load(const model::Session& session, const std::filesystem::path& folder);
    void service();  // reports recordings that fail while they run, and has their passes heard
    // Before the engine gets a plan of the head. Tells it what a recording under way silences, and
    // returns what it plays instead of the head, if anything: while a recording repeats the song,
    // its midi_overdub tracks play what they took so far, placed as the recording will leave it.
    // The project itself changes when the recording ends.
    std::optional<model::Session> heardSession();
    // When service() will have the engine play more of it, on AppEnv::serviceMs.
    std::optional<std::uint64_t> nextPasses() const;

    // --- called by SyncFollower -------------------------------------------------------
    // The followed machine runs: the song starts where it stands, never after a count-in (one that
    // runs ends), and with it a recording that waits.
    Status startWithMaster();
    // As pause(). Nobody gave a command that could answer with why a recording it ends isn't laid,
    // so that is a record.error.
    void pauseWithMaster();
    bool waitingForSync() const { return waiting_; }

  private:
    Status requireEngine() const;
    Result<TransportInfo> settled();  // state(), once the device has acted
    Result<TransportInfo> halt(bool rewind);
    Result<TransportInfo> beginRecording();
    void beginAsked();
    void countAnew();  // if the tempo is another than the one a recording is counted in with
    Status openRecording();
    Result<std::vector<RecordedInfo>> endRecording();
    void renewWait();
    // The items the recording under way will be heard instead of, as far as it has got.
    ReplacedItems replacedItems(const model::Session& session);
    void replaceAnew();  // has the engine silence them if they are others than before
    // Its own items, where a master records: in the punch range, else everywhere.
    void silenceMasters();
    // What a recording silenced and named, once it is over: whether the plan has to be made anew
    // for it.
    bool playAllAgain();
    // Follows the tracks of the recording under way to what the head calls them.
    void nameRecorded();
    std::optional<model::Id> trackNow(model::Id recorded) const;
    void report(std::vector<RecordingError> failures);
    Status start(int countInBars);
    void beginPass();  // of automation, at playStart_
    void startPlaying(int countInBars);
    // It counts in the seconds it began with, once it has.
    bool recordingTake() const;
    bool playsTempo() const;  // the head's: else that waits for its media
    bool positionKeepsBeat(const model::Session& session) const;
    double played(double seconds) const;  // the reverse of shown()
    void returnTo(double seconds);        // sets playStart_
    void keepPlaces();                    // where the head's tempo puts them
    void giveLoop();                      // to the engine, if keepPlaces() moved it

    const AppEnv& env_;
    AutomationWriter& automation_;
    Client& client_;
    Engine* engine_ = nullptr;
    TransportRange loop_, punch_;
    MetronomeSettings metronome_;
    // stop() returns here. Without an engine it is where the song stands.
    double playStart_ = 0;
    // The beats of these places, and the tempo under which they are at their seconds.
    struct Beats {
        double start = 0, end = 0;
    } loopBeats_, punchBeats_;
    double playStartBeat_ = 0;
    std::shared_ptr<const time::TimeMap> rangesUnder_, playStartUnder_;
    bool loopMoved_ = false;      // the engine does not have it yet
    bool playsToRecord_ = false;  // it was record() that started the transport
    std::vector<std::filesystem::path> recordingFiles_;
    std::set<std::filesystem::path> failuresReported_;
    // Armed ones, which record their output (ADR-0056), by the ids the recording began with.
    std::vector<model::Id> recordingMasters_;
    // The recording under way: takes of its tracks that may go over items, the items the engine
    // silences for them, and from how many of its runs and which setting that followed.
    std::vector<RecordedTake> laying_;
    // The version of the project that has the recording's tracks under the ids it knows them by,
    // kept as long as it runs, and what the head calls them.
    ProjectVersion recordedIn_;
    std::shared_ptr<const model::Session> recordedInKept_;
    std::vector<RecordedTrack> recordedTracks_;
    bool planNamed_ = false;  // a plan may have been made under these names
    ReplacedItems replaced_;
    std::size_t replacedRuns_ = 0;
    bool replacedStacks_ = false;
    bool waiting_ = false;  // a recording is open and the followed machine starts it
    bool asked_ = false;    // one is to begin once playsTempo()
    std::shared_ptr<const time::TimeMap> countsIn_;  // what the last one was counted in with
    // heardSession(): how much of the recording it was last made from, when, and whether it was
    // more than the head.
    RecordedMidiProgress heard_;
    std::uint64_t heardAt_ = 0;
    bool heardMore_ = false;
    // The head's master playrate envelope, expanded.
    struct PlayrateCurve {
        model::Id envelope;
        model::Timebase timebase = model::Timebase::Beats;
        std::vector<model::EnvPoint> points;
    };
    std::optional<PlayrateCurve> playrateCurve_;
};
}  // namespace supple::engine
