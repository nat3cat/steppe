// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#pragma once
#include <cstdint>
#include <optional>
#include <string>
#include <vector>
#include "supple/engine/app_env.h"
#include "supple/engine/midi_ports.h"
#include "supple/engine/realtime.h"
#include "supple/engine/sync_settings.h"
#include "supple/engine/transport_control.h"
#include "supple/model/session.h"

namespace supple::engine {

// External sync (ADR-0070): gives the engine the settings as its device and ports can meet them,
// and turns what it hears from the master into transport moves and the live chase rate. Model
// thread.
class SyncFollower {
  public:
    class Client {
      public:
        virtual ~Client() = default;
        virtual const model::Session& head() const = 0;
        virtual const MidiPortPreferences& midiInputsPreferences() const = 0;
        virtual const MidiPortPreferences& midiOutputsPreferences() const = 0;
    };

    SyncFollower(const AppEnv& env, TransportControl& transport, const Client& client);

    // Reach the engine now and on every start.
    const SyncSettings& settings() const { return settings_; }
    Status set(const SyncSettings& settings);
    SyncReport report() const;
    // The device output LTC is written to, counted from 1; 0 when it is not written.
    int ltcOutputChannel() const;
    // As the transport has been told: one that has started since is still to start the song.
    FollowedMaster master() const;

    // --- called by the app ------------------------------------------------------------
    // Before the engine's first plan, so that it syncs from the start.
    void engineStarted(Engine& engine);
    void engineStopping() {
        engine_ = nullptr;
        held_.reset();
    }
    // What the settings are resolved against has changed: the ports' records or the project.
    void apply();
    void service();
    // When service() will act on a Stop that is held, on AppEnv::serviceMs, as far as the device's
    // clock says so far.
    std::optional<std::uint64_t> nextStop() const;

  private:
    SyncConfig config(std::vector<std::string>& warnings) const;
    void follow(const SyncConfig& config, const SyncStatus& now, const SyncStatus& before);
    void followClock(const SyncConfig& config, const SyncStatus& now, const SyncStatus& before,
                     const TransportState& transport);
    void followTimecode(const SyncConfig& config, const SyncStatus& now, const SyncStatus& before,
                        const TransportState& transport);
    // Whether a clock master's Stop, new or held, is to be acted on now.
    bool stopsNow(const SyncStatus& now, const SyncStatus& before, const TransportState& transport);
    void locate(double seconds, bool play);
    double holdLeft(const SyncStatus& now) const;  // of held_, in device frames

    // A Stop that came while recording, not acted on yet: more may follow that takes it back.
    struct HeldStop {
        std::int64_t device = 0;  // the device frame it was seen at
        std::uint32_t jumps = 0;  // SyncStatus::jumps before it
    };

    const AppEnv& env_;
    TransportControl& transport_;
    const Client& client_;
    Engine* engine_ = nullptr;
    SyncSettings settings_;
    std::vector<std::string> warnings_;
    SyncStatus seen_;  // what service() last acted on
    std::optional<HeldStop> held_;
    double locateSeconds_ = 0.05;  // how long a seek takes to be heard, measured
};
}  // namespace supple::engine
