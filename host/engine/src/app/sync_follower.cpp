// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "supple/engine/sync_follower.h"
#include <algorithm>
#include <bit>
#include <chrono>
#include <cmath>
#include <iterator>
#include <utility>
#include "supple/sync/chase.h"
#include "sync/midi_clock_outputs.h"

namespace supple::engine {
namespace {
std::string_view stateName(sync::ChaseState s) {
    switch (s) {
        case sync::ChaseState::Idle:
            return "idle";
        case sync::ChaseState::Acquiring:
            return "acquiring";
        case sync::ChaseState::Relocating:
            return "relocating";
        case sync::ChaseState::Chasing:
            return "chasing";
        case sync::ChaseState::Locked:
            return "locked";
    }
    return "idle";
}

double clampedLocate(double seconds) { return std::clamp(seconds, 0.0, 0.5); }

// How near a playing song may be to the place a clock master starts at, to go on without a cut: as
// near as the chase counts for arrived and, without one, no further off than is heard.
double nearEnough(bool followTempo) {
    return followTempo ? sync::ChaseConfig{}.relocateBelowSeconds : 0.005;
}

// How long a recording goes on after a Stop, for the Continue of a master that jumped: longer than
// the messages between them take on a MIDI cable (about 2 ms) or through the buffer of a computer
// that sends them, and shorter than anybody notices at the end of a take.
constexpr double kStopHoldSeconds = 0.05;
}  // namespace

SyncFollower::SyncFollower(const AppEnv& env, TransportControl& transport, const Client& client)
    : env_(env), transport_(transport), client_(client) {
    if (const auto fixed = env.options.syncLocateSeconds) locateSeconds_ = clampedLocate(*fixed);
}

Status SyncFollower::set(const SyncSettings& settings) {
    SUPPLE_TRY(validateSyncSettings(settings));
    settings_ = settings;
    // No other machine will start it any more.
    if (settings_.source == "off" && transport_.waitingForSync()) transport_.pauseWithMaster();
    apply();
    return okStatus();
}

void SyncFollower::engineStarted(Engine& engine) {
    engine_ = &engine;
    apply();
}

// --- the engine's configuration -------------------------------------------------------------

int SyncFollower::ltcOutputChannel() const {
    if (!engine_ || !settings_.ltcOutput) return 0;
    return std::min(settings_.ltcOutputChannel, static_cast<int>(engine_->config().outputs));
}

void SyncFollower::apply() {
    warnings_.clear();
    const SyncConfig resolved = config(warnings_);
    if (!engine_) return;
    if (auto set = engine_->setSync(resolved); !set) warnings_.push_back(set.error().toString());
}

SyncConfig SyncFollower::config(std::vector<std::string>& warnings) const {
    SyncConfig c;
    const SyncSettings& s = settings_;
    c.source = syncSourceNamed(s.source).value_or(SyncSource::Off);
    c.timecode = client_.head().project->timecode;
    c.followTempo = s.followTempo;
    c.offsetSeconds = s.offsetMs / 1000.0;
    c.freewheelSeconds =
        s.onLoss == "freewheel" ? sync::toSeconds(s.freewheelFrames, c.timecode.rate) : 0.0;
    c.ltcLevelDb = s.ltcLevelDb;
    if (!engine_) return c;
    const BackendConfig device = engine_->config();
    if (c.source == SyncSource::MidiClock || c.source == SyncSource::Mtc) {
        // The port named exactly, else the first whose name contains it.
        const std::vector<std::string> ports = engine_->midiPorts();
        for (std::size_t i = 0; i < ports.size() && c.midiPort < 0; ++i)
            if (ports[i] == s.midiInput) c.midiPort = static_cast<int>(i);
        if (const auto mask = midiInputPorts(ports, s.midiInput, {});
            c.midiPort < 0 && !s.midiInput.empty() && mask)
            c.midiPort = std::countr_zero(mask);
        if (c.midiPort < 0)
            warnings.push_back(s.midiInput.empty()
                                   ? "sync: choose the MIDI input the master is on (sync.set "
                                     "{midi_input})"
                                   : "sync: no MIDI input is named \"" + s.midiInput +
                                         "\"; engine.devices lists them");
        // A disabled input feeds nothing, the chase included (ADR-0068's
        // port settings); its offset_ms is for played and recorded MIDI,
        // the chase has its own (sync.set offset_ms, ADR-0070).
        if (c.midiPort >= 0 && !midiPortSettings(client_.midiInputsPreferences(),
                                                 ports[static_cast<std::size_t>(c.midiPort)])
                                    .enabled) {
            warnings.push_back("sync: the MIDI input \"" +
                               ports[static_cast<std::size_t>(c.midiPort)] +
                               "\" is disabled, so nothing is followed; enable it with "
                               "midi.inputs.set {enabled: true}");
            c.midiPort = -1;
        }
    }
    if (c.source == SyncSource::Ltc) {
        if (static_cast<std::uint32_t>(s.ltcInput) <= device.inputs)
            c.ltcInput = s.ltcInput - 1;
        else
            warnings.push_back("sync: the device has " + std::to_string(device.inputs) +
                               " inputs, so LTC input " + std::to_string(s.ltcInput) +
                               " is silent; start the engine with its inputs");
    }
    if (s.ltcOutput) {
        // The stored channel, else the device's last output (the setting is
        // kept for a device that has it).
        c.ltcOutput = ltcOutputChannel() - 1;
        if (c.ltcOutput < 0)
            warnings.push_back("sync: the device has no outputs, so LTC output is not written");
        else if (c.ltcOutput != s.ltcOutputChannel - 1)
            warnings.push_back("sync: the device has " + std::to_string(device.outputs) +
                               " outputs, so LTC goes to output " +
                               std::to_string(c.ltcOutput + 1) + " instead of " +
                               std::to_string(s.ltcOutputChannel) +
                               "; choose another with sync.set {ltc_output_channel}");
        // The channel is the LTC's: a master playing to it is overwritten.
        const int channel = c.ltcOutput + 1;
        if (c.ltcOutput >= 0)
            for (model::Id id : client_.head().project->masters)
                if (const model::Track* m = client_.head().tracks.find(id)) {
                    const auto out = model::hardwareOutputs(*m, id);
                    if (std::find(out.begin(), out.end(), channel) != out.end())
                        warnings.push_back("sync: " + (m->name.empty() ? id.str() : m->name) +
                                           " plays to output " + std::to_string(channel) +
                                           ", which LTC output replaces; move one of them");
                }
    }
    for (auto& port : resolveClockOutputs(c, *engine_, client_.midiOutputsPreferences()))
        std::move(port.begin(), port.end(), std::back_inserter(warnings));
    return c;
}

FollowedMaster SyncFollower::master() const {
    if (!engine_) return FollowedMaster::None;
    const SyncConfig& c = engine_->syncConfig();
    if (c.source == SyncSource::Off || (c.midiPort < 0 && c.ltcInput < 0))
        return FollowedMaster::None;
    // A clock whose signal was lost has not said that it stopped, but does not run either.
    return seen_.present && seen_.running && seen_.source == c.source ? FollowedMaster::Running
                                                                      : FollowedMaster::Standing;
}

SyncReport SyncFollower::report() const {
    SyncReport r;
    r.source = settings_.source;
    r.warnings = warnings_;
    if (!engine_) return r;
    const SyncConfig& c = engine_->syncConfig();
    const SyncStatus s = engine_->syncStatus();
    if (c.midiPort >= 0) {
        const auto ports = engine_->midiPorts();
        if (static_cast<std::size_t>(c.midiPort) < ports.size())
            r.input = ports[static_cast<std::size_t>(c.midiPort)];
    } else if (c.ltcInput >= 0) {
        r.input = "input " + std::to_string(c.ltcInput + 1);
    }
    r.present = s.present;
    r.running = s.running;
    r.locked = s.locked;
    r.state = std::string(stateName(static_cast<sync::ChaseState>(s.chase)));
    r.bpm = s.bpm;
    if (s.present && (s.source == SyncSource::Mtc || s.source == SyncSource::Ltc)) {
        r.timecode = sync::format(s.timecode, s.rate);
        r.rate = std::string(sync::rateName(s.rate));
    }
    r.chaseRate = engine_->syncRate();
    r.errorMs = s.errorSeconds * 1000.0;
    r.locateMs = locateSeconds_ * 1000.0;
    r.ltcOutput = s.ltcOutput;
    return r;
}

// --- following the master -------------------------------------------------------------------

void SyncFollower::service() {
    if (!engine_) return;
    // The project's timecode or the MIDI ports may have changed; the engine ignores a
    // configuration it already has.
    apply();
    const SyncStatus now = engine_->syncStatus();
    const SyncStatus before = std::exchange(seen_, now);
    const SyncConfig& running = engine_->syncConfig();
    // Nothing more can take a held Stop back once another master is followed, or none.
    if (held_ && (now.source != running.source || now.runtime != before.runtime)) {
        held_.reset();
        transport_.pauseWithMaster();
    }
    if (running.source == SyncSource::Off || now.source != running.source) {
        engine_->setSyncRate(1.0);
        return;
    }
    // A new runtime counts from zero: nothing has changed for the master.
    if (now.runtime == before.runtime) follow(running, now, before);
}

void SyncFollower::follow(const SyncConfig& config, const SyncStatus& now,
                          const SyncStatus& before) {
    const TransportState transport = engine_->transport();
    if (config.source == SyncSource::MidiClock)
        followClock(config, now, before, transport);
    else
        followTimecode(config, now, before, transport);
    if (now.losses != before.losses && engine_->transport().playing) transport_.pauseWithMaster();
    // The chase rate, while the transport plays with the master.
    engine_->setSyncRate(engine_->transport().playing ? now.chaseRate : 1.0);
}

void SyncFollower::followClock(const SyncConfig& config, const SyncStatus& now,
                               const SyncStatus& before, const TransportState& transport) {
    const std::shared_ptr<const time::TimeMap> map = client_.head().timeMap;
    const auto secondsAt = [&](double beat) {
        return map->secondsAt(std::max(beat, 0.0)) - config.offsetSeconds;
    };
    // Several messages may have come since the last look, and what they leave counts: a master
    // that jumps while it runs sends Stop, the new position and Continue at once.
    if (now.running && (!before.running || now.starts != before.starts)) {
        // The first clock after Start or Continue: play from the beat the master will be at when
        // the audio is heard, ahead by the seek's measured time and the output latency at the
        // master's tempo (the project's until a second clock gives one). Without follow tempo
        // nothing would take a late start in afterwards. A song that plays already, by hand or
        // since the last Start, comes along.
        held_.reset();
        const double bpm = now.bpm > 0 ? now.bpm : map->bpmAt(std::max(now.position, 0.0));
        const double heard = now.position + now.heardLatency * bpm / 60.0;
        const bool there =
            transport.playing && !transport.countingIn &&
            std::abs(secondsAt(heard) - now.songSeconds) <= nearEnough(config.followTempo);
        if (!there) locate(secondsAt(heard + locateSeconds_ * bpm / 60.0), true);
        return;
    }
    // (One that starts again goes on until the first clock says where.)
    const std::uint32_t jumps = held_ ? held_->jumps : before.jumps;
    const bool stops = stopsNow(now, before, transport);
    if (held_) return;
    if (stops) transport_.pauseWithMaster();
    if (!now.running && now.jumps != jumps && (stops || !transport.playing)) {
        (void)transport_.seek(std::max(0.0, secondsAt(now.songPosition)));  // SPP while stopped
    } else if (config.followTempo && transport.playing && !stops &&
               now.relocates != before.relocates) {
        locate(now.relocateSeconds + locateSeconds_ * std::max(now.externalRate, 0.25), false);
    }
}

bool SyncFollower::stopsNow(const SyncStatus& now, const SyncStatus& before,
                            const TransportState& transport) {
    if (now.starting || !transport.playing) {
        held_.reset();
        return false;
    }
    if (now.stops != before.stops) {
        // The song can stop and go on again. A recording can't: it would end here, at a place
        // that depends on when the main thread looked.
        if (!engine_->recording()) return true;
        if (!held_) held_ = HeldStop{now.device, before.jumps};
    }
    if (!held_ || holdLeft(now) > 0) return false;
    held_.reset();
    return true;
}

double SyncFollower::holdLeft(const SyncStatus& now) const {
    return kStopHoldSeconds * engine_->config().sampleRate -
           static_cast<double>(now.device - held_->device);
}

std::optional<std::uint64_t> SyncFollower::nextStop() const {
    if (!engine_ || !held_) return {};
    const double left = holdLeft(engine_->syncStatus());
    return env_.serviceMs() + engine_->deviceMs(left / engine_->config().sampleRate);
}

void SyncFollower::followTimecode(const SyncConfig& config, const SyncStatus& now,
                                  const SyncStatus& before, const TransportState& transport) {
    const double ahead = locateSeconds_ * std::max(now.externalRate, 0.25);
    if (now.running && (!transport.playing || transport.countingIn) &&
        !(before.running && now.losses != before.losses)) {
        locate(now.relocateSeconds + ahead, true);
    } else if (transport.playing && now.direction < 0) {
        transport_.pauseWithMaster();  // the master runs backwards, which the transport cannot
    } else if (transport.playing && now.relocates != before.relocates) {
        locate(now.relocateSeconds + ahead, false);
    } else if (config.source == SyncSource::Mtc && !transport.playing && !now.running &&
               now.jumps != before.jumps) {
        // MTC's full frame: the master located while stopped. It names a position, with no
        // quarter frames to track.
        (void)transport_.seek(
            std::max(0.0, now.position - config.timecode.startSeconds() - config.offsetSeconds));
    }
}

void SyncFollower::locate(double seconds, bool play) {
    const auto began = std::chrono::steady_clock::now();
    (void)transport_.seek(std::max(0.0, seconds));
    const TransportState now = engine_->transport();
    if (play && (!now.playing || now.countingIn)) (void)transport_.startWithMaster();
    if (env_.options.syncLocateSeconds) return;  // fixed: nothing to measure
    const double took =
        std::chrono::duration<double>(std::chrono::steady_clock::now() - began).count();
    locateSeconds_ = clampedLocate(0.5 * locateSeconds_ + 0.5 * took);
}

}  // namespace supple::engine
