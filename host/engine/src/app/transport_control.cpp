// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "supple/engine/transport_control.h"
#include <algorithm>
#include <cmath>
#include <utility>
#include "app/record_targets.h"
#include "app/song_place.h"
#include "app/take_placement.h"
#include "recording/recording_files.h"
#include "supple/model/env_curve.h"
#include "supple/model/numeric.h"

namespace supple::engine {
namespace {

Result<RecordedPunch> punchFrames(const TransportRange& punch, double rate) {
    const long double start =
        static_cast<long double>(punch.start) * static_cast<long double>(rate);
    const long double end = static_cast<long double>(punch.end) * static_cast<long double>(rate);
    if (!std::isfinite(start) || !std::isfinite(end) || start < 0 || end < 0 ||
        start >= static_cast<long double>(detail::kRecordingClockLimit) + .5L ||
        end >= static_cast<long double>(detail::kRecordingClockLimit) + .5L)
        return Error("record.punch", "the punch is outside the recording clock range", "/punch",
                     "clear the punch or use a nonnegative range within 2^48 recording frames");
    // As an item that ends or begins there has it.
    RecordedPunch frames{punch.enabled, time::samplesAt(punch.start, rate),
                         time::samplesAt(punch.end, rate)};
    SUPPLE_TRY(detail::validateRecordingPunch(frames));
    return frames;
}

// Each edit of the plan costs what an edit of the project does, so notes that end soon after one
// another go into it together.
constexpr std::uint64_t kPassesEveryMs = 250;

bool overdubs(const model::Session& s, model::Id track) {
    const model::Track* tr = s.tracks.find(track);
    return tr && tr->record.mode == model::RecordMode::MidiOverdub;
}

json::Value errorEvent(const Error& error) {
    return json::Value::object({{"code", error.code},
                                {"message", error.message},
                                {"path", error.path},
                                {"hint", error.hint}});
}

// Why nothing is recorded: the engine still plays the old tempo, at whose seconds it would lie.
Error tempoNotPlayed(const std::string& why) {
    return Error("record.tempo",
                 "the new tempo can't be played" + (why.empty() ? std::string() : ": " + why), {},
                 "engine.status says what is missing; put that right or undo the change of tempo, "
                 "then record again");
}

json::Value failureEvent(const RecordingError& failure) {
    const Error& error = failure.error;
    return json::Value::object(
        {{"track", failure.track.str()},
         {"file", failure.file.string()},
         {"error", error.toString()},
         {"code", error.code},
         {"message", error.message},
         {"path", error.path.empty() ? "/recording/" + failure.track.str() : error.path},
         {"hint",
          error.hint.empty()
              ? "save the retained audio; check free space and storage before recording again"
              : error.hint}});
}
}  // namespace

TransportControl::TransportControl(const AppEnv& env, AutomationWriter& automation, Client& client)
    : env_(env), automation_(automation), client_(client) {}

// --- following the app ---------------------------------------------------------------------

Status TransportControl::engineStarted(Engine& engine, const model::Session& atRate) {
    for (const auto& range : {loop_, punch_})
        if (range.end > range.start)
            SUPPLE_TRY(model::checkedSeconds(atRate, range.end, "/end_seconds"));
    engine_ = &engine;
    if (loop_.enabled || loop_.end > loop_.start)
        engine.setLoop(loop_.start, loop_.end, loop_.enabled);
    loopMoved_ = false;
    engine.setMetronome(metronome_.enabled, metronome_.volumeDb);
    return okStatus();
}

void TransportControl::engineLoaded() {
    if (playStart_ > 0) engine_->seek(played(playStart_));
}

void TransportControl::engineStopping(CaptureEnd why) {
    if (!engine_ || !engine_->latestSession()) return;  // a start that failed moved nothing
    if (why == CaptureEnd::Device || !engine_->transport().playing) returnTo(position());
}

void TransportControl::engineStopped(Result<std::vector<RecordedTake>> takes) {
    engine_ = nullptr;
    recordingFiles_.clear();
    laying_.clear();
    replaced_ = {};
    recordingMasters_.clear();
    recordedTracks_.clear();
    const auto kept = std::move(recordedInKept_);
    heardMore_ = waiting_ = asked_ = planNamed_ = false;
    keepPlaces();
    if (!takes || takes->empty()) return;
    if (auto committed = client_.commitRecording(std::move(*takes)); !committed)
        env_.emit("record.error", errorEvent(committed.error()));
}

void TransportControl::projectReplaced() {
    loop_ = punch_ = {};
    loopBeats_ = punchBeats_ = {};
    playStart_ = playStartBeat_ = 0;
    failuresReported_.clear();
}

void TransportControl::headChanged() {
    nameRecorded();
    keepPlaces();
    automation_.retime();
    const model::Session& head = client_.head();
    const auto envelope = model::activePlayrateEnvelope(head);
    if (!envelope) {
        playrateCurve_.reset();
        return;
    }
    playrateCurve_ = PlayrateCurve{*envelope, head.envelopes.find(*envelope)->timebase,
                                   model::playedPoints(head, *envelope)};
}

// --- the places, when the tempo changes -----------------------------------------------------

bool TransportControl::recordingTake() const {
    return engine_ && engine_->recording() && !waiting_ && !engine_->transport().countingIn;
}

bool TransportControl::playsTempo() const {
    const auto& heard = engine_->latestSession();
    return !heard || heard->timeMap == client_.head().timeMap;
}

bool TransportControl::positionKeepsBeat(const model::Session& session) const {
    if (!detail::keepsBeats(session) || recordingTake()) return false;
    // Timecode names seconds.
    const SyncSource source = engine_->syncConfig().source;
    return client_.followedMaster() != FollowedMaster::Running ||
           (source != SyncSource::Mtc && source != SyncSource::Ltc);
}

double TransportControl::position() const {
    return engine_ ? shown(engine_->transport().seconds) : playStart_;
}

double TransportControl::shown(double engineSeconds) const {
    const auto& heard = engine_->latestSession();
    const model::Session session = client_.view();
    if (!heard || !positionKeepsBeat(session)) return engineSeconds;
    return detail::keptPlace(engineSeconds, *heard->timeMap, session);
}

double TransportControl::played(double seconds) const {
    const auto& heard = engine_->latestSession();
    const model::Session session = client_.view();
    if (!heard || !positionKeepsBeat(session)) return seconds;
    return detail::keptPlace(seconds, *session.timeMap, *heard);
}

void TransportControl::returnTo(double seconds) {
    playStart_ = seconds;
    playStartUnder_ = client_.view().timeMap;
    playStartBeat_ = playStartUnder_->beatAt(seconds);
}

// The beats are taken where a place is set, so that a tempo that goes back and forth moves nothing.
void TransportControl::keepPlaces() {
    const model::Session& head = client_.head();
    const bool beats = detail::keepsBeats(head);
    const time::TimeMap& map = *head.timeMap;
    const auto keep = [&](double& seconds, double& beat) {
        (beats ? seconds : beat) = beats ? map.secondsAt(beat) : map.beatAt(seconds);
    };
    if (std::exchange(playStartUnder_, head.timeMap) != head.timeMap)
        keep(playStart_, playStartBeat_);
    if (rangesUnder_ == head.timeMap || recordingTake()) return;
    rangesUnder_ = head.timeMap;
    keep(loop_.start, loopBeats_.start);
    keep(loop_.end, loopBeats_.end);
    keep(punch_.start, punchBeats_.start);
    keep(punch_.end, punchBeats_.end);
    loopMoved_ = beats && loop_.end > loop_.start;
    if (!engine_ || !engine_->recording()) return;
    if (const auto punch = punchFrames(punch_, engine_->config().sampleRate))
        (void)engine_->setRecordingPunch(*punch);
}

void TransportControl::giveLoop() {
    if (engine_ && !recordingTake() && std::exchange(loopMoved_, false))
        engine_->setLoop(played(loop_.start), played(loop_.end), loop_.enabled);
}

Status TransportControl::load(const model::Session& session, const std::filesystem::path& folder) {
    const auto heard = engine_->latestSession();
    if (!heard || heard->timeMap == session.timeMap || !positionKeepsBeat(session)) {
        SUPPLE_TRY(engine_->load(session, folder));
        giveLoop();
        return okStatus();
    }
    SUPPLE_TRY(engine_->loadOnBeats(session, folder, loop_.start, loop_.end, loop_.enabled));
    loopMoved_ = false;
    return okStatus();
}

void TransportControl::service() {
    if (!engine_) return;
    if (rangesUnder_ != client_.head().timeMap && !recordingTake()) {  // one has ended
        keepPlaces();
        giveLoop();
    }
    report(engine_->takeRecordingErrors());
    countAnew();
    if (asked_) beginAsked();
    if (waiting_) renewWait();
    if (!laying_.empty()) {
        // One at the start, and then for each pass and seek.
        const std::size_t runs =
            replacedRuns_ == 0 ? engine_->recordedRuns().size() : 1 + engine_->recordedMidi().runs;
        if (runs != replacedRuns_ || client_.stacksTakes() != replacedStacks_) replaceAnew();
    }
    if (const auto due = nextPasses(); due && *due <= env_.serviceMs()) {
        // Heard, whatever comes of it: a plan that waits for media is made once they are there.
        heard_ = engine_->recordedMidi();
        heardAt_ = env_.serviceMs();
        client_.reloadPlan();
    }
}

std::optional<std::uint64_t> TransportControl::nextPasses() const {
    if (!engine_ || !engine_->recording()) return {};
    const RecordedMidiProgress now = engine_->recordedMidi();
    if (now == heard_ || !now.any() || !(loop_.enabled || now.runs > 0)) return {};
    const auto& tracks = client_.head().tracks;
    if (std::none_of(tracks.begin(), tracks.end(), [](const auto& e) {
            return e.value->record.armed && e.value->record.mode == model::RecordMode::MidiOverdub;
        }))
        return {};
    // A new pass plays what the last one has left at once.
    return now.runs != heard_.runs ? 0 : heardAt_ + kPassesEveryMs;
}

ReplacedItems TransportControl::replacedItems(const model::Session& s) {
    ReplacedItems out;
    if (punch_.enabled) out = {{}, false, punch_.start, punch_.end};
    const double rate = engine_->config().sampleRate;
    const auto frames = [rate](double seconds) { return time::samplesAt(seconds, rate); };
    auto runs = engine_->recordedRuns();
    replacedRuns_ = runs.size();
    replacedStacks_ = client_.stacksTakes();
    if (!replacedStacks_) return out;
    if (runs.empty()) runs.push_back({0, frames(engine_->transport().seconds)});
    for (RecordedSegment& run : runs) run.loop = run.loop.value_or(RecordedLoop{});
    // It may stop at any time, or go on to the end of the loop and round it.
    const RecordedLoop loop =
        loop_.enabled ? RecordedLoop{frames(loop_.start), frames(loop_.end)} : RecordedLoop{};
    const bool wraps = loop.active() && runs.back().timeline < loop.end;
    constexpr double kLong = 24. * 3600;  // past whatever is there
    std::int64_t length =
        runs.back().fileFrame + (wraps ? loop.end - runs.back().timeline : frames(kLong));
    for (const bool round : {false, true}) {
        if (round && !wraps) break;
        if (round) {
            runs.push_back({length, loop.start, loop});
            length += loop.end - loop.start;
        }
        for (RecordedTake take : laying_) {
            const auto track = trackNow(take.track);
            if (!track) continue;
            take.track = *track;
            take.startSample = runs.front().timeline;
            take.segments = runs;
            take.loop = loop;
            take.frames = length;
            const auto over = itemsReplacedBy(s, take, punch_);
            out.items.insert(out.items.end(), over.begin(), over.end());
        }
    }
    std::sort(out.items.begin(), out.items.end());
    out.items.erase(std::unique(out.items.begin(), out.items.end()), out.items.end());
    return out;
}

void TransportControl::silenceMasters() {
    if (recordingMasters_.empty()) return;
    std::vector<RecordingMaster> masters;
    for (const model::Id recorded : recordingMasters_)
        if (const auto track = trackNow(recorded))
            masters.push_back({*track, !punch_.enabled, punch_.start, punch_.end});
    engine_->setRecordingMasters(std::move(masters));
}

void TransportControl::replaceAnew() {
    if (!engine_ || laying_.empty()) return;
    const ReplacedItems now = replacedItems(client_.head());
    if (now != replaced_ && !(now.items.empty() && replaced_.items.empty())) client_.reloadPlan();
}

std::optional<model::Session> TransportControl::heardSession() {
    heardMore_ = false;
    if (engine_) silenceMasters();
    if (engine_ && !laying_.empty()) {
        replaced_ = replacedItems(client_.head());
        engine_->setReplacedItems(replaced_);
    }
    if (!engine_ || !engine_->recording()) return {};
    heard_ = engine_->recordedMidi();
    heardAt_ = env_.serviceMs();
    if (!heard_.any() || !(loop_.enabled || heard_.runs > 0)) return {};
    const model::Session& head = client_.head();
    auto takes = engine_->midiSoFar();
    std::erase_if(takes, [&](RecordedTake& take) {
        const auto track = trackNow(take.track);
        if (!track) return true;
        take.track = *track;
        return !overdubs(head, take.track) || !passBounds(head, take);
    });
    if (takes.empty()) return {};
    Placement how;
    how.playedOnly = true;
    if (const auto& punch = takes.front().punch; punch && punch->enabled) {
        const double rate = takes.front().sampleRate;
        how.punch = {true, static_cast<double>(punch->start) / rate,
                     static_cast<double>(punch->end) / rate};
    }
    model::EditTxn txn(head, head.version);
    if (!placeTakes(txn, head, takes, how) || txn.changes().empty()) return {};
    auto session = txn.commit();
    if (!session) return {};
    heardMore_ = true;
    return std::move(*session);
}

void TransportControl::nameRecorded() {
    if (!engine_ || recordedTracks_.empty()) return;
    const EditHistory& history = client_.editHistory();
    // Until its transaction has committed there is none to keep.
    if (!recordedInKept_) recordedInKept_ = history.versions().pin(recordedIn_.version);
    const auto ids = history.idsOf(recordedIn_);
    for (RecordedTrack& track : recordedTracks_) track.now = ids.match(track.then);
    engine_->setRecordedTracks(recordedTracks_);
    planNamed_ = true;
    silenceMasters();
}

std::optional<model::Id> TransportControl::trackNow(model::Id recorded) const {
    const auto it = std::ranges::find(recordedTracks_, recorded, &RecordedTrack::then);
    return it == recordedTracks_.end() ? recorded : it->now;
}

void TransportControl::report(std::vector<RecordingError> failures) {
    for (RecordingError& failure : failures) {
        failure.track = trackNow(failure.track).value_or(failure.track);
        reportFailure(failure);
    }
}

void TransportControl::reportFailure(const RecordingError& failure) {
    if (failuresReported_.insert(failure.file).second)
        env_.emit("record.error", failureEvent(failure));
}

// --- the transport -------------------------------------------------------------------------

Status TransportControl::requireEngine() const {
    if (engine_) return okStatus();
    return Error("engine.stopped", "the real-time engine is not running", {}, "engine.start first");
}

Result<TransportInfo> TransportControl::play() {
    SUPPLE_TRY(start(metronome_.countInPlayback && !waiting_ ? metronome_.countInBars : 0));
    return settled();
}

Status TransportControl::startWithMaster() {
    SUPPLE_TRY(start(0));
    if (engine_->transport().countingIn) engine_->playCountIn(0, 0, 0);  // one begun by hand
    return engine_->awaitTransport();
}

void TransportControl::pauseWithMaster() {
    const bool recording = engine_ && engine_->recording();
    const auto paused = pause();
    if (!paused && recording) env_.emit("record.error", errorEvent(paused.error()));
}

Status TransportControl::start(int countInBars) {
    SUPPLE_TRY(requireEngine());
    // Already playing: the write pass and the point stop() returns to stay.
    if (engine_->playRequested()) return okStatus();
    if (waiting_ && !playsTempo()) {  // it joins the song once that plays in the new one
        SUPPLE_TRY(endRecording());
        asked_ = true;
    }
    if (waiting_) renewWait();  // a batch may have changed it since the last service
    SUPPLE_TRY(engine_->preparePlay());
    returnTo(position());
    playsToRecord_ = false;
    waiting_ = false;
    beginPass();
    startPlaying(countInBars);
    return okStatus();
}

Result<TransportInfo> TransportControl::pause() { return halt(false); }
Result<TransportInfo> TransportControl::stop() { return halt(true); }

Result<TransportInfo> TransportControl::halt(bool rewind) {
    SUPPLE_TRY(requireEngine());
    client_.writeHeldKnobs();
    const TransportState before = engine_->transport();
    const double end = shown(before.seconds);
    engine_->pause();
    // What cannot be laid, written or restored is reported once the take and the automation pass
    // are safe and the transport stands.
    const Status moved = rewind ? engine_->prepareSeek(played(playStart_)) : okStatus();
    std::optional<std::vector<RecordedInfo>> recorded;
    if (std::exchange(asked_, false)) recorded.emplace();
    Status laid;
    if (engine_->recording()) {
        auto ended = endRecording();
        if (ended)
            recorded = std::move(*ended);
        else
            laid = std::move(ended).error();
    }
    Status written;
    if (before.playing && !before.countingIn)
        written = automation_.finishPass(end);
    else
        automation_.dropPass();
    if (automation_.updateHolds()) client_.reloadPlan();  // the pass is over: its curves play
    keepPlaces();
    giveLoop();
    if (!laid) return laid.error();
    if (!written) return written.error();
    if (!moved) return moved.error();
    auto info = settled();
    if (info) info->recorded = std::move(recorded);
    return info;
}

Result<TransportInfo> TransportControl::seek(double seconds) {
    if (!engine_) {
        returnTo(seconds);
        return state();
    }
    client_.writeHeldKnobs();
    const TransportState before = engine_->transport();
    const double to = played(seconds);
    SUPPLE_TRY(engine_->prepareSeek(to));
    if (before.playing) SUPPLE_TRY(automation_.relocated(shown(before.seconds), seconds));
    if (!before.playing || before.countingIn) returnTo(seconds);  // it hasn't begun
    return settled();
}

Result<TransportInfo> TransportControl::settled() {
    SUPPLE_TRY(engine_->awaitTransport());
    return state();
}

Result<TransportInfo> TransportControl::state() {
    const model::Session session = client_.view();
    TransportInfo info;
    info.loop = loop_;
    info.punch = punch_;
    if (engine_) {
        engine_->service();
        const TransportState now = engine_->transport();
        info.playing = now.playing;
        info.recording = records();
        info.countingIn = now.countingIn;
        info.waitingForSync = waiting_;
        info.waitingForAudio = asked_;
        info.seconds = shown(now.seconds);
        info.sample = info.seconds == now.seconds
                          ? now.sample
                          : time::samplesAt(info.seconds, engine_->config().sampleRate);
    } else {
        info.seconds = playStart_;
        info.sample = time::samplesAt(playStart_, session.project->sampleRate);
    }
    info.beat = session.timeMap->beatAt(info.seconds);
    return info;
}

void TransportControl::beginPass() {
    automation_.beginPass(playStart_);
    (void)automation_.updateHolds();  // before the first block plays
}

void TransportControl::startPlaying(int countInBars) {
    if (countInBars <= 0) {
        engine_->play();
        return;
    }
    // Whole bars of the meter at the start position, at its tempo.
    const model::Session session = client_.view();
    const time::TimeMap& tm = *session.timeMap;
    const double beat = tm.beatAt(playStart_);
    const time::MeterChange meter = tm.meterAt(tm.barBeat(beat).bar);
    const PlayrateState rate = playrate();
    const double beatSeconds = 4.0 / static_cast<double>(meter.denominator) * 60.0 /
                               (tm.bpmAt(beat) * rate.envelopeValue.value_or(rate.requestedRate));
    const auto beatFrames =
        static_cast<std::int64_t>(std::llround(beatSeconds * engine_->config().sampleRate));
    engine_->playCountIn(beatFrames * meter.numerator * countInBars, beatFrames, meter.numerator);
}

// --- recording -----------------------------------------------------------------------------

Result<TransportInfo> TransportControl::record() {
    SUPPLE_TRY(requireEngine());
    // Here already: what follows changes the masters of the recording that runs.
    if (waiting_)
        return Error("record.running", "a recording waits for the machine that is followed", {},
                     "start that machine, begin at once with transport.play, or give it up with "
                     "transport.stop");
    if (asked_)
        return Error("record.running", "a recording waits for the audio of the new tempo", {},
                     "it begins as soon as that is prepared; give it up with "
                     "transport.record.stop, or with transport.stop to stop the song too");
    if (engine_->recording()) return detail::alreadyRecording();
    if (playsTempo()) return beginRecording();
    if (!client_.preparingAudio()) return tempoNotPlayed(client_.preparationError());
    if (armedTargets(client_.view(), engine_->midiPorts()).empty()) return detail::nothingArmed();
    asked_ = true;
    return settled();
}

void TransportControl::countAnew() {
    if (!playsToRecord_ || !engine_->recording() || !engine_->transport().countingIn ||
        countsIn_ == client_.head().timeMap)
        return;
    const auto stopped = halt(false);
    asked_ = stopped.ok();
    if (!stopped) env_.emit("record.error", errorEvent(stopped.error()));
}

void TransportControl::beginAsked() {
    const bool plays = playsTempo();
    if (!plays && client_.preparingAudio()) return;
    asked_ = false;
    // The song has just gone to its beat in the new tempo: nothing of the old one is recorded.
    Status begun = plays ? engine_->awaitTransport() : tempoNotPlayed(client_.preparationError());
    if (begun)
        if (auto started = beginRecording(); !started) begun = std::move(started).error();
    if (!begun) env_.emit("record.error", errorEvent(begun.error()));
}

Result<TransportInfo> TransportControl::beginRecording() {
    SUPPLE_TRY(openRecording());
    if (engine_->playRequested()) return settled();  // punched in: the song goes on as it does
    returnTo(position());
    const FollowedMaster master = client_.followedMaster();
    waiting_ = master == FollowedMaster::Standing;
    playsToRecord_ = !waiting_;
    if (waiting_) return settled();
    beginPass();
    countsIn_ = client_.head().timeMap;
    startPlaying(master == FollowedMaster::None ? metronome_.countInBars : 0);
    return settled();
}

Result<TransportInfo> TransportControl::punchOut() {
    SUPPLE_TRY(requireEngine());
    if (std::exchange(asked_, false)) {
        auto info = settled();
        if (info) info->recorded.emplace();
        return info;
    }
    if (!engine_->recording()) return detail::notRecording();
    // The song was to play for the recording alone, and hasn't begun.
    if (playsToRecord_ && engine_->transport().countingIn) return halt(true);
    // The take ends with what has come in. What was played as the command was given is an input
    // latency away, which no hand notices, and waiting for it would hold up the callers.
    auto recorded = endRecording();
    if (!recorded) return std::move(recorded).error();
    auto info = settled();
    if (info) info->recorded = std::move(*recorded);
    return info;
}

Status TransportControl::openRecording() {
    const model::Session session = client_.view();
    auto targets = recordTargets(session, client_.recordDir(), engine_->midiPorts());
    const auto punch = punchFrames(punch_, engine_->config().sampleRate);
    if (!punch) return punch.error();
    recordedIn_ = client_.editHistory().viewed();
    recordedInKept_ = client_.editHistory().versions().pin(recordedIn_.version);
    recordedTracks_.clear();
    for (RecordTarget& target : targets) {
        target.in = recordedIn_;
        recordedTracks_.push_back({target.track, target.track});
    }
    std::vector<std::filesystem::path> files;
    // The plan changes before the recording starts.
    recordingMasters_.clear();
    for (const RecordTarget& target : targets) {
        files.push_back(target.file);
        if (target.output) recordingMasters_.push_back(target.track);
    }
    // So is what a take will be heard instead of. midi_overdub adds to it.
    laying_.clear();
    for (const RecordTarget& target : targets) {
        if (target.output || (target.midi && overdubs(session, target.track))) continue;
        RecordedTake take;
        take.track = target.track;
        take.isMidi = target.midi.has_value();
        take.sampleRate = engine_->config().sampleRate;
        laying_.push_back(std::move(take));
    }
    replaced_ = laying_.empty() ? ReplacedItems{} : replacedItems(session);
    if (!recordingMasters_.empty() || !replaced_.items.empty()) client_.reloadPlan();
    if (Status started = engine_->startRecording(std::move(targets), *punch); !started) {
        if (playAllAgain()) client_.reloadPlan();
        return started.error();
    }
    recordingFiles_ = std::move(files);
    failuresReported_.clear();
    heard_ = {};
    return okStatus();
}

// The files of a recording that waits are open, so that nothing holds it up when the song starts,
// which may be much later: what has changed until then (a track armed, an effect's latency, the
// loop, the branch) opens it anew. Another branch may have armed another track by the same id.
void TransportControl::renewWait() {
    const auto punch = punchFrames(punch_, engine_->config().sampleRate);
    const bool sameTracks = std::ranges::all_of(
        recordedTracks_, [](const RecordedTrack& track) { return track.now == track.then; });
    if (sameTracks && punch &&
        engine_->recordsAs(armedTargets(client_.view(), engine_->midiPorts()), *punch))
        return;
    if (!endRecording()) return;  // the callback still holds it: at the next service
    const Status renewed = openRecording();
    waiting_ = renewed.ok();
    if (!renewed) env_.emit("record.error", errorEvent(renewed.error()));
}

bool TransportControl::playAllAgain() {
    const bool masters = !std::exchange(recordingMasters_, {}).empty();
    if (masters) engine_->setRecordingMasters({});
    laying_.clear();
    recordedTracks_.clear();
    recordedInKept_.reset();
    engine_->setRecordedTracks({});
    const bool named = std::exchange(planNamed_, false);
    if (std::exchange(replaced_, {}).items.empty()) return masters || named;
    engine_->setReplacedItems({});
    return true;
}

Result<std::vector<RecordedInfo>> TransportControl::endRecording() {
    report(engine_->takeRecordingErrors());
    auto takes = engine_->stopRecording();
    if (!takes) return std::move(takes).error();  // record.busy: still recording
    const auto kept = recordedInKept_;            // until they are laid
    recordingFiles_.clear();
    waiting_ = false;
    const bool silenced = playAllAgain();
    const bool other = std::exchange(heardMore_, false) || silenced;
    const auto before = client_.head().version;
    // Stopped before the song moved, there is nothing to commit.
    auto committed = takes->empty() ? Result<std::vector<RecordedInfo>>(std::vector<RecordedInfo>())
                                    : client_.commitRecording(std::move(*takes));
    // What plays is the project again: what was silent while it recorded, no pass that was not
    // kept, and every track under its own id for the next recording. A commit has reloaded the
    // plan already.
    if (other && client_.head().version == before) client_.reloadPlan();
    return committed;
}

// --- ranges, metronome, playrate -----------------------------------------------------------

void TransportControl::setLoop(const TransportRange& loop) {
    loop_ = loop;
    const auto map = client_.view().timeMap;
    loopBeats_ = {map->beatAt(loop.start), map->beatAt(loop.end)};
    loopMoved_ = false;
    if (engine_) engine_->setLoop(played(loop.start), played(loop.end), loop.enabled);
    replaceAnew();
}

Status TransportControl::setPunch(const TransportRange& punch) {
    if (engine_ && engine_->recording()) {
        const auto frames = punchFrames(punch, engine_->config().sampleRate);
        if (!frames) return frames.error();
        SUPPLE_TRY(engine_->setRecordingPunch(*frames));
    }
    punch_ = punch;
    const auto map = client_.view().timeMap;
    punchBeats_ = {map->beatAt(punch.start), map->beatAt(punch.end)};
    if (recordingMasters_.empty())
        replaceAnew();
    else
        client_.reloadPlan();
    return okStatus();
}

void TransportControl::setMetronome(const MetronomeSettings& metronome) {
    metronome_ = metronome;
    if (engine_) engine_->setMetronome(metronome.enabled, metronome.volumeDb);
}

PlayrateState TransportControl::playrate() const {
    const model::Session& head = client_.head();
    PlayrateState state;
    state.requestedRate = head.project->playrate.rate;
    state.preservePitch = head.project->playrate.preservePitch;
    state.effectiveRate = engine_ ? engine_->effectivePlayrate() : 1.;
    if (!playrateCurve_) return state;
    state.envelope = playrateCurve_->envelope;
    const double seconds = position();
    const double pos =
        playrateCurve_->timebase == model::Timebase::Time ? seconds : head.timeMap->beatAt(seconds);
    state.envelopeValue =
        model::EnvCurve(playrateCurve_->points, *head.timeMap, playrateCurve_->timebase)
            .at(pos, state.requestedRate);
    return state;
}
}  // namespace supple::engine
