// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#pragma once
#include <cstdint>
#include <functional>
#include <map>
#include <optional>
#include <string>
#include <vector>
#include "supple/engine/app_env.h"
#include "supple/engine/edit_history.h"

namespace supple::engine {
class Engine;

// Automation written while the transport plays (ADR-0061). A pass runs from play to pause or stop:
// a move of a control whose envelope is in a writing mode goes into that envelope, and the engine
// plays the control's own value instead of the curve (a hold) for as long as the mode says. Touch
// holds until a while after the last move, latch and write to the end of the pass, which then
// extends their last value to it. Model thread.
class AutomationWriter final : public EditHistory::Companion {
  public:
    AutomationWriter(const AppEnv& env, EditHistory& history);

    void engineStarted(Engine& engine) { engine_ = &engine; }
    void engineStopping();  // a pass it interrupts is never finished

    void beginPass(double seconds);
    // Undo, redo or another branch in mid-pass: what was written belongs to the version left
    // behind, so the pass starts again where the transport is.
    void restartPass();
    // Writes the tails of latch and write, as one step ("Automation written").
    Status finishPass(double seconds);

    // Whether a move of the control would be written now.
    bool writes(model::Id object, const std::string& param) const;
    // Writes a move into the control's envelope, if writes() says so, in the open transaction.
    void record(model::Id object, const std::string& param, double value);
    // The same for a move that happened at `seconds`.
    void recordAt(model::Id object, const std::string& param, double value, double seconds);
    // Edits one envelope in the open transaction as a pass does: the points with
    // after < pos <= through go, `points` come in, each where its position sorts.
    void write(model::Id envelope, double after, double through,
               const std::vector<model::EnvPoint>& points);
    // write(), recorded as the env.write.commit a merge replays: what the pass computed from the
    // transport cannot be computed again on another branch.
    void writeStep(model::Id envelope, double after, double through,
                   const std::vector<model::EnvPoint>& points);

    void release(model::Id envelope) { pass_.erase(envelope); }  // its control was let go
    // Ends the holds on the parameters of the FX that `lost` names.
    void releaseFx(const std::function<bool(model::Id fx)>& lost);

    // Hands the engine what this pass holds. True when a released curve needs a compile to play,
    // which the caller does; without `compile`, a load that follows at once does it.
    bool updateHolds(bool compile = true);
    // When the next touch hold ends, on the service clock.
    std::optional<std::uint64_t> nextRelease() const;

    // EditHistory::Companion
    std::function<void()> saved() override;

  private:
    struct Written {
        double startSeconds = 0, lastSeconds = 0, lastValue = 0;
        bool touched = false;      // by a move; write mode is in the pass from its start
        std::uint64_t lastMs = 0;  // service clock of the last move
    };
    bool playing() const;
    std::vector<model::EnvTarget> holds() const;

    const AppEnv& env_;
    EditHistory& history_;
    Engine* engine_ = nullptr;
    std::map<model::Id, Written> pass_;  // by envelope
};
}  // namespace supple::engine
