// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#pragma once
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
    void engineStopping() { engine_ = nullptr; }
    // What the settings are resolved against has changed: the ports' records or the project.
    void apply();
    void service();

  private:
    SyncConfig config(std::vector<std::string>& warnings) const;
    void follow(const SyncConfig& config, const SyncStatus& now, const SyncStatus& before);
    void followClock(const SyncConfig& config, const SyncStatus& now, const SyncStatus& before,
                     const TransportState& transport);
    void followTimecode(const SyncConfig& config, const SyncStatus& now, const SyncStatus& before,
                        const TransportState& transport);
    void locate(double seconds, bool play);

    const AppEnv& env_;
    TransportControl& transport_;
    const Client& client_;
    Engine* engine_ = nullptr;
    SyncSettings settings_;
    std::vector<std::string> warnings_;
    SyncStatus seen_;              // what service() last acted on
    double locateSeconds_ = 0.05;  // how long a seek takes to be heard, measured
};
}  // namespace supple::engine
