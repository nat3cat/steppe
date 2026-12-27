// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#pragma once
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <vector>
#include "supple/engine/app_env.h"
#include "supple/engine/edit_history.h"
#include "supple/model/env_curve.h"

namespace supple::engine {
class Engine;

// Automation written while the transport plays (ADR-0061). A pass runs from play or record to pause
// or stop: a move of a control whose envelope is in a writing mode goes into that envelope, and the
// engine plays the control's own value instead of the curve (a hold) for as long as the mode says.
// Latch and write hold to the end of the pass, touch until the control is let go; then the curve
// that was there before goes on. A control nobody moves is written where it rests. Every place is
// in the project's seconds (TransportControl::shown). Model thread.
class AutomationWriter final : public EditHistory::Companion {
  public:
    // What the writer asks of the app around it.
    class Client {
      public:
        // The scale the envelope's curve is even in.
        virtual model::EvenScale evenScale(const model::Session& s,
                                           const model::EnvTarget& target) = 0;
        // Where a plug-in's parameter or a rack's knob stands, in the envelope's unit. Nothing
        // where it cannot be asked.
        virtual std::optional<double> ownValue(const model::Session& s,
                                               const model::EnvTarget& target) = 0;
        // Whether it goes from value to value without what lies between: a switch, a choice.
        virtual bool stepped(const model::Session& s, const model::EnvTarget& target) = 0;
        // Puts a plug-in's parameter at that own value, off which its curve may have moved it.
        virtual void takeBack(const model::Session& s, const model::EnvTarget& target) = 0;
        // Where the project has a place of the engine's, which may still play another tempo.
        virtual double shown(double engineSeconds) const = 0;
        // Whether the song goes on at its beat when the tempo changes, not at its second.
        virtual bool keepsBeat() const = 0;

      protected:
        ~Client() = default;
    };

    AutomationWriter(const AppEnv& env, EditHistory& history, Client& client);

    void engineStarted(Engine& engine) { engine_ = &engine; }
    // Its clock still reads: notes where a pass it interrupts ends. engineStopped() writes that
    // pass as a stop would, once no plan is made of it for an engine that goes.
    void engineStopping();
    void engineStopped();

    // Before the transport plays from `seconds`. What is in write mode is written, and held, from
    // there: updateHolds() follows.
    void beginPass(double seconds);
    // Undo, redo or another branch in mid-pass: what was written belongs to the version left
    // behind, so the pass starts again where the transport is.
    void restartPass();
    // Whether a pass runs that a stop would write into the project.
    bool passRuns() const;
    // Writes every control in the pass where it rests up to `seconds`, and lets go of it there, as
    // one step ("Automation written").
    Status finishPass(double seconds);
    void dropPass() { pass_.clear(); }  // it ends without having played
    // A seek in mid-pass: what is written ends at `from` and goes on at `to`.
    Status relocated(double from, double to);
    // The tempo may have changed: the pass goes on at the same beats if the song does.
    void retime();

    // A control was moved: writes it into the envelope that plays the control, in the open
    // transaction, where the envelope's mode says so and the transport plays. Elsewhere a lane that
    // is only a level moves with it. The envelope that plays instead of the value, if one does.
    std::optional<model::Id> record(const model::EnvTarget& target, double value);
    // Writes a move that happened at `seconds`.
    void recordAt(const model::EnvTarget& target, double value, double seconds);
    // Moves the envelope's point if it is only a level (model::levelEnvelope).
    bool setLevel(model::Id envelope, double value);
    // The control was let go at `seconds`: ends a touch, in the open transaction.
    void letGo(model::Id envelope, double seconds);
    // Whether a mouse button is down on something in the interface. A touch that a drag made is
    // held until it is up again, also while the hand rests. Unset, there is no interface.
    std::function<bool()> handDown;
    // Edits one envelope in the open transaction as a pass does: the points with
    // after < pos <= through go, `points` come in, each where its position sorts.
    void write(model::Id envelope, double after, double through,
               const std::vector<model::EnvPoint>& points);

    // Ends the holds on the parameters of the FX that `lost` names.
    void releaseFx(const std::function<bool(model::Id fx)>& lost);

    // Ends the touches nobody holds any more. No transaction may be open.
    void service();
    // Hands the engine what this pass holds. True when a released curve needs a compile to play,
    // which the caller does; without `compile`, a load that follows at once does it.
    bool updateHolds(bool compile = true);
    // When the next touch ends by itself, on the service clock.
    std::optional<std::uint64_t> nextRelease() const;
    // When service() must have looked at the song again, on AppEnv::serviceMs, while what is
    // written goes round a loop: it counts the rounds by where it sees the song.
    std::optional<std::uint64_t> nextRound() const;

    // EditHistory::Companion
    std::function<void()> saved() override;
    // The pass goes on in the same envelopes.
    void renumbered(const std::map<model::Id, model::Id>& ids) override;

  private:
    // An envelope the pass writes. What it wrote runs from where it `entered` the curve to
    // `seconds`, without a gap; a loop's wrap or a seek starts another stretch.
    struct Written {
        double seconds = 0, value = 0;
        std::shared_ptr<const model::Envelope> before;  // as the stretch began
        double beforeValue = 0;                         // the control's own value then
        bool entered = false;                           // the stretch has its first point
        bool touched = false;      // by a move; write mode is in the pass from its start
        bool stepped = false;      // Client::stepped
        std::uint64_t lastMs = 0;  // service clock of the last move
        cmd::Origin origin;        // who made it
        bool hand = false;         // by a drag in the interface
        int wraps = 0;             // of the loop, since `seconds`
    };
    // Where the engine has the song, in the project's seconds.
    struct Place {
        double seconds = 0;
        bool loops = false;
        double loopStart = 0, loopEnd = 0;
    };
    Place place() const;
    bool playing() const;
    double now() const;  // where the transport is
    bool hand() const { return handDown && handDown(); }
    std::optional<double> controlValue(const model::Session& s,
                                       const model::EnvTarget& target) const;
    bool stepped(const model::Session& s, const model::EnvTarget& target) const;
    double follow(double seconds);
    std::vector<model::EnvTarget> holds() const;
    bool held(const Written& written) const;  // a touch's control
    std::vector<model::Id> written();
    std::vector<model::Id> played(double seconds);  // … that has something to write by then

    bool move(const model::EnvTarget& target, double value, double seconds, bool now);
    static void begin(Written& written, double seconds);
    static bool waits(const Written& written, double seconds);
    static bool intact(const model::Session& s, model::Id envelope, const Written& written);
    void enter(model::Id envelope, Written& written);
    void rest(model::Id envelope, Written& written, double seconds);
    void fill(model::Id envelope, Written& written, double seconds);
    void leave(model::Id envelope, const Written& written);
    // write(), recorded as the env.write.commit a merge replays: what the pass computed from the
    // transport cannot be computed again on another branch.
    void writeStep(model::Id envelope, double after, double through,
                   const std::vector<model::EnvPoint>& points);
    Status finish(std::vector<model::Id> envelopes,
                  const std::function<void(model::Id, Written&)>& each);

    const AppEnv& env_;
    EditHistory& history_;
    Client& client_;
    Engine* engine_ = nullptr;
    std::optional<Place> ended_;                  // where an engine that went stopped the pass
    std::map<model::Id, Written> pass_;           // by envelope
    double start_ = 0;                            // where it began, or a seek sent it
    double followed_ = 0;                         // where the transport was last seen,
    std::uint64_t followedMs_ = 0;                // and when
    std::shared_ptr<const time::TimeMap> under_;  // the tempo all these places are in
};
}  // namespace supple::engine
