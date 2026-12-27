// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "supple/engine/realtime.h"

#include <algorithm>
#include <cmath>
#include <utility>

#include "playback/engine_impl.h"

namespace supple::engine {

Engine::Engine(InstancePool& plugins, MediaCache& media, EngineOptions options)
    : impl_(std::make_unique<Impl>(plugins, media, options)) {}
Engine::~Engine() = default;

void Engine::setMainThreadWake(MainThreadWake& wake) { impl_->setMainThreadWake(wake); }
void Engine::armOutputWake(std::uint64_t epoch, std::int64_t stream) {
    impl_->armOutputWake(epoch, stream);
}
Status Engine::start(Backend& backend, const BackendConfig& config) {
    return impl_->start(backend, config);
}
void Engine::stop() { impl_->stop(); }
bool Engine::running() const { return impl_->running(); }
Status Engine::loadOnBeats(const model::Session& session, const std::filesystem::path& projectDir,
                           double loopStart, double loopEnd, bool loopOn) {
    return impl_->loadOnBeats(session, projectDir, impl_->loopRange(loopStart, loopEnd, loopOn));
}
Status Engine::load(const model::Session& session, const std::filesystem::path& projectDir) {
    return impl_->load(session, projectDir);
}
std::optional<Error> Engine::takeUnplayedEdit() { return impl_->takeUnplayedEdit(); }
std::optional<Error> Engine::takeDiskError() { return impl_->takeDiskError(); }
const std::shared_ptr<const model::Session>& Engine::latestSession() const {
    return impl_->latestSession();
}
bool Engine::setWriteHolds(std::vector<model::EnvTarget> holds, bool apply) {
    return impl_->setWriteHolds(std::move(holds), apply);
}
const std::vector<model::EnvTarget>& Engine::writeHolds() const { return impl_->writeHolds(); }
std::uint64_t Engine::mixEdits() const { return impl_->mixEdits(); }
std::uint64_t Engine::buffersReused() const { return impl_->buffersReused(); }
std::uint64_t Engine::buffersMade() const { return impl_->buffersMade(); }
std::uint64_t Engine::patchEdits() const { return impl_->patchEdits(); }
Status Engine::preparePlay() { return impl_->preparePlay(); }
void Engine::play() { impl_->play(); }
void Engine::pause() { impl_->pause(); }
void Engine::seek(double seconds) { impl_->seek(seconds); }
Status Engine::prepareSeek(double seconds) { return impl_->prepareSeek(seconds); }
void Engine::setLoop(double startSeconds, double endSeconds, bool on) {
    impl_->setLoop(impl_->loopRange(startSeconds, endSeconds, on));
}
LoopRange Engine::loop() const { return impl_->loop(); }
void Engine::setMetronome(bool on, double gainDb) { impl_->metronome().set(on, gainDb); }
void Engine::playCountIn(std::int64_t frames, std::int64_t beatFrames, int beatsPerBar) {
    impl_->playCountIn(frames, beatFrames, beatsPerBar);
}
std::uint64_t Engine::audition(std::shared_ptr<const AuditionVoice> voice) {
    return impl_->audition().play(std::move(voice));
}
AuditionState Engine::auditionState() const { return impl_->audition().state(); }
void Engine::takeControlMidi(std::vector<ControlMidiEvent>& out) { impl_->takeControlMidi(out); }
std::uint64_t Engine::controlMidiDrops() const { return impl_->controlMidiDrops(); }
std::vector<std::string> Engine::midiPorts() const { return impl_->midiPorts(); }
TransportState Engine::transport() const { return impl_->transport(); }
bool Engine::playRequested() const { return impl_->playRequested(); }
double Engine::effectivePlayrate() const { return impl_->effectivePlayrate(); }
Status Engine::setSync(const SyncConfig& config) { return impl_->setSync(config); }
const SyncConfig& Engine::syncConfig() const { return impl_->syncConfig(); }
SyncStatus Engine::syncStatus() const { return impl_->syncStatus(); }
void Engine::setSyncRate(double scale) { impl_->setSyncRate(scale); }
double Engine::syncRate() const { return impl_->syncRate(); }
std::uint64_t Engine::syncOutputSent(std::size_t port) const { return impl_->syncOutputSent(port); }
std::uint64_t Engine::syncOutputDropped(std::size_t port) const {
    return impl_->syncOutputDropped(port);
}
std::vector<std::string> Engine::midiOutputPorts() const { return impl_->midiOutputPorts(); }
std::vector<std::int64_t> Engine::midiOutputLatency() const { return impl_->midiOutputLatency(); }
Status Engine::awaitTransport() { return impl_->awaitTransport(); }
Status Engine::awaitTransport(double timeoutSeconds) {
    return impl_->awaitTransport(timeoutSeconds);
}
bool Engine::awaitRendered(std::int64_t frames) { return impl_->awaitRendered(frames); }
bool Engine::awaitRendered(std::int64_t frames, double timeoutSeconds) {
    return impl_->awaitRendered(frames, timeoutSeconds);
}
std::int64_t Engine::renderedAhead() const { return impl_->renderedAhead(); }
bool Engine::awaitPlan() { return impl_->awaitPlan(); }
bool Engine::awaitPlan(double timeoutSeconds) { return impl_->awaitPlan(timeoutSeconds); }
std::uint64_t Engine::anticipationMisses() const { return impl_->anticipationMisses(); }
std::uint64_t Engine::diskMisses() const { return impl_->diskMisses(); }
std::uint64_t Engine::bridgeLateCycles() const { return impl_->bridgeLateCycles(); }
Engine::BridgeOverruns Engine::bridgeOverruns() const { return impl_->bridgeOverruns(); }
DeadlineReport Engine::deadlines() const { return impl_->deadlines(); }
void Engine::setRecordingMasters(std::vector<RecordingMaster> masters) {
    impl_->setRecordingMasters(std::move(masters));
}
void Engine::setReplacedItems(ReplacedItems items) { impl_->setReplacedItems(std::move(items)); }
void Engine::setRecordedTracks(std::optional<std::vector<RecordedTrack>> tracks) {
    impl_->setRecordedTracks(std::move(tracks));
}
Status Engine::startRecording(std::vector<RecordTarget> targets, RecordedPunch punch) {
    return impl_->startRecording(std::move(targets), punch);
}
Status Engine::setRecordingPunch(RecordedPunch punch) { return impl_->setRecordingPunch(punch); }
bool Engine::recordsAs(std::vector<RecordTarget> targets, RecordedPunch punch) {
    return impl_->recordsAs(std::move(targets), punch);
}
Result<std::vector<RecordedTake>> Engine::stopRecording() { return impl_->stopRecording(); }
std::vector<RecordingError> Engine::takeRecordingErrors() { return impl_->takeRecordingErrors(); }
RecordedMidiProgress Engine::recordedMidi() const { return impl_->recordedMidi(); }
std::vector<RecordedTake> Engine::midiSoFar() { return impl_->midiSoFar(); }
std::vector<RecordedSegment> Engine::recordedRuns() { return impl_->recordedRuns(); }
bool Engine::recording() const { return impl_->recording(); }
void Engine::holdRenderer(bool hold) { impl_->holdRenderer(hold); }
bool Engine::awaitRendererHeld(double timeoutSeconds) {
    return impl_->awaitRendererHeld(timeoutSeconds);
}
void Engine::holdRendererFrom(std::int64_t stream) { impl_->holdRendererFrom(stream); }
const EngineOptions& Engine::options() const { return impl_->options(); }
unsigned Engine::liveHelpers() const { return impl_->liveHelpers(); }
std::vector<std::thread::native_handle_type> Engine::deadlineThreads() {
    return impl_->deadlineThreads();
}
const Engine::Scheduling& Engine::scheduling() const { return impl_->scheduling(); }
void Engine::service(const BackendStatus* device) { impl_->service(device); }
PluginOutputs Engine::takePluginOutputs() { return impl_->pluginOutputs().take(); }
std::vector<model::Id> Engine::takeDirtyStates() { return impl_->takeDirtyStates(); }
std::int64_t Engine::playedStream(std::uint64_t epoch) const { return impl_->playedStream(epoch); }
std::optional<RackLatencyInfo> Engine::rackLatencies(model::Id rack, std::uint64_t version) const {
    return impl_->rackLatencies(rack, version);
}
std::uint64_t Engine::planGeneration() const { return impl_->planGeneration(); }
std::uint64_t Engine::patchSequence() const { return impl_->patchSequence(); }
bool Engine::bridgedLive() const { return impl_->bridgedLive(); }
std::uint64_t Engine::pluginOutputDrops() const { return impl_->pluginOutputs().dropped(); }
std::uint64_t Engine::modulationDeferred() const {
    return impl_->pluginOutputs().modulationDeferred();
}
std::map<model::Id, double> Engine::modulationOffsets() const { return impl_->modulationOffsets(); }
Result<LaunchPlaced> Engine::launch(std::span<const LaunchRequest> requests,
                                    model::LaunchQuantize quantize) {
    return impl_->launcher().launch(requests, quantize);
}
std::optional<Error> Engine::launchRefusal(const LaunchRequest& request) const {
    return impl_->launcher().refusal(request);
}
const std::vector<LaunchLogEntry>& Engine::launchLog() const {
    return impl_->launcher().log().entries();
}
std::vector<LaunchPending> Engine::launchesPending() const { return impl_->launcher().pending(); }
std::vector<TrackLaunch> Engine::launchState() const { return impl_->launcher().state(); }
std::optional<ClipFollowed> Engine::clipFollowed(model::Id track, model::Id clip) const {
    return impl_->launcher().followed(track, clip);
}
Status Engine::captureLaunches(bool on, std::optional<model::LaunchQuantize> quantize) {
    return impl_->launcher().capture().set(on, quantize);
}
std::optional<LaunchCapture> Engine::launchCapture() { return impl_->launcher().capture().read(); }
std::set<std::uint64_t> Engine::launchVersions() { return impl_->launcher().versions(); }
bool Engine::launchCapturing() const { return impl_->launcher().capture().on(); }
bool Engine::launchesUnlogged() const { return impl_->launcher().unlogged(); }
void Engine::markCaptureCommitted(std::uint64_t version) {
    impl_->launcher().capture().committed(version);
}
bool Engine::launchCaptureEnding() const { return impl_->launcher().capture().ending(); }
std::optional<double> Engine::launchCaptureLeft() const {
    const auto frames = impl_->launcher().capture().left();
    if (!frames) return {};
    return static_cast<double>(*frames) / (config().sampleRate * effectivePlayrate());
}
std::uint64_t Engine::deviceMs(double seconds) const {
    if (seconds <= 0) return 0;
    const BackendConfig device = config();
    const double block = static_cast<double>(device.blockSize) / device.sampleRate;
    return static_cast<std::uint64_t>(std::ceil(std::max(seconds, block) * 1000));
}
std::uint32_t Engine::outputLatency() const { return impl_->outputLatency(); }
void Engine::setMidiPreferences(MidiPortPreferences inputs, MidiPortPreferences outputs) {
    impl_->setMidiPreferences(std::move(inputs), std::move(outputs));
}
std::uint64_t Engine::midiPortDropped(bool output, std::size_t port) const {
    return impl_->midiPortDropped(output, port);
}
std::uint32_t Engine::midiLeadFrames() const { return impl_->midiLeadFrames(); }
std::uint32_t Engine::midiLeadForOffset(std::size_t port, double offsetMs) const {
    return impl_->midiLeadForOffset(port, offsetMs);
}
const std::vector<std::string>& Engine::warnings() const { return impl_->warnings(); }
std::shared_ptr<MeterBank> Engine::meterBank() const { return impl_->meterBank(); }
Engine::MeterClock Engine::meterClock() const { return impl_->meterClock(); }
std::uint64_t Engine::processErrors() const { return impl_->processErrors(); }
std::uint64_t Engine::cycles() const { return impl_->cycles(); }
const BackendConfig& Engine::config() const { return impl_->config(); }
bool Engine::lastStopOnAudioThread() const { return impl_->lastStopOnAudioThread(); }

}  // namespace supple::engine
