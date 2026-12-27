// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#pragma once
#include <cstdint>
#include <deque>
#include <functional>
#include <map>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <utility>
#include <vector>
#include "supple/engine/app_env.h"
#include "supple/engine/automation_writer.h"
#include "supple/engine/edit_history.h"
#include "supple/engine/realtime.h"
#include "supple/model/project_file.h"
#include "supple/model/session.h"
#include "supple/schema/schema.h"

namespace supple::engine {
class EngineHost;
class InstancePool;

// What running plug-ins do to their own parameters and states, as edits of the project: a knob
// moved in a plug-in's editor, a value it sends while it plays, a state it says has changed. A
// movement is one undo step, and goes into the parameter's envelope while that is being written.
// None of it is sent back to the plug-in. Model thread.
class PluginEdits {
  public:
    class Client {
      public:
        virtual InstancePool& instances() = 0;
        // Where the project has a place of the engine's, in seconds (TransportControl::shown).
        virtual double shown(double engineSeconds) const = 0;

      protected:
        ~Client() = default;
    };
    PluginEdits(const AppEnv& env, const EngineHost& host, EditHistory& history,
                AutomationWriter& automation, Client& client)
        : env_(env), host_(host), history_(history), automation_(automation), client_(client) {}
    PluginEdits(const PluginEdits&) = delete;
    PluginEdits& operator=(const PluginEdits&) = delete;

    // Takes what the plug-ins reported since the last call, and does their main-thread work while
    // no engine runs. Reports wait while a transaction is open, and those of audio rendered ahead
    // until it is heard.
    void service();
    // The song stops or jumps under a hand on a plug-in's knob: what was heard of the movement goes
    // into the parameter's envelope if that is being written. The hand may go on.
    void writeHeld();
    // Another version of the project took the place of the one that what is moving belongs to.
    void headJumped();
    // Somebody else has edited the project, or a merge has. What the plug-ins have reported so far
    // was before that. While an engine runs, its reports say so themselves.
    void headEdited();
    // `before`'s effects have other ids in the head from here on (EditHistory::Client::lineChanged,
    // InstancePool::renamed): a movement, and all else about one, goes on under its new id.
    void renamed(const model::Session& before,
                 const std::function<std::optional<model::Id>(model::Id)>& now);
    // While no engine plays, a plug-in with its editor open, or one that asked for it, processes
    // a moment of silence at a time: many take what was set in their editor over only then.
    // service() does so when it is due; none is while an engine plays (serviceMs() time).
    std::optional<std::uint64_t> nextSettle() const;
    // Someone turns to the open editor of `fx`: it opened, or its window has the keyboard.
    void editorEntered(model::Id fx);
    // They turn away, or it is about to close. What was set in it goes into the project: also a
    // state that changed without a word (a sampler's file), as a step "Plug-in state".
    void editorLeft(model::Id fx);
    // Reads the states that plug-ins said have changed, once no transaction is open. What
    // automation did to one whose editor is closed is no edit, whatever it says.
    void captureChanged();
    // What the file of a save has that no step says: every running plug-in is asked for its state
    // (a sampler's loaded files, where automation took it), as hosts do. A save is no edit, so
    // that makes no step. What someone changed in an open editor is one first, as if they turned
    // away, unless there is something to redo: then it waits until they do. `failures` names those
    // that could not be read: what the save before found (`last`) goes for them.
    std::vector<model::HeldSettings> unsaid(std::span<const model::HeldSettings> last,
                                            std::vector<schema::Warning>* failures);
    // Puts a value that was already set on the running instance into the project, as a movement in
    // the plug-in's editor. It is not a touch.
    Status commit(model::Id fx, std::uint32_t param, double value);

    // The parameter edited last in the window or in a plug-in's own editor: what "FX: last touched
    // parameter" acts on. Agents' edits and learned controls do not count.
    struct Touched {
        model::Id fx;
        std::string param;         // as fx learn names it: a semantic key or a plain id
        std::uint64_t serial = 0;  // grows with every touch
    };
    std::optional<Touched> lastTouched() const;
    void touch(model::Id fx, std::string param);

    // Reports lost since the engine started, because they came faster than they were taken, and
    // notes it could not follow.
    std::uint64_t dropped() const { return engineDrops_ + ownDrops_; }
    std::uint64_t voicesDropped() const { return voiceDrops_; }

    void forget(model::Id fx);  // its instance goes
    void engineStopped();
    void clear();  // another project

  private:
    using Param = std::pair<model::Id, std::uint32_t>;
    // One parameter moving, from the plug-in's gesture begin to its end; a value without them is a
    // movement of its own.
    struct Movement {
        std::optional<PluginOutput> latest;
        std::vector<PluginOutput> recording;  // for the envelopes being written
        bool begun = false, ended = false;
        bool overtaken = false;  // an edit gave the parameter another value after `latest`
        std::optional<std::int64_t> endedAt;  // the timeline sample of the plug-in's gesture end
    };
    // What the engine played when it made a report.
    struct Source {
        std::uint64_t plan = 0, patches = 0, epoch = 0;
        bool operator==(const Source&) const = default;
    };
    // The FX whose reports were lost: what they hold is read instead.
    struct Losses {
        bool all = false;  // it is not known whose
        std::vector<model::Id> fx;
        bool any() const { return all || !fx.empty(); }
        bool of(model::Id id) const;
        void add(model::Id id);
    };
    // A moment, to tell whether automation has moved a plug-in since.
    struct Moment {
        std::uint64_t epoch = 0;    // of what the engine played
        std::uint64_t returns = 0;  // InstancePool::returns()
    };
    // What a plug-in held as someone turned to its editor.
    struct Visit {
        std::string held;                    // the hash of its state; empty: not known
        std::optional<std::string> project;  // the state the project had for it
        Moment at;
    };
    struct Address;
    // The effects that a merge gave other ids: in the reports of the plans up to `plan` they have
    // those from before. None: another one has its id now, and it is gone.
    struct Renaming {
        std::uint64_t plan = 0;
        std::map<model::Id, std::optional<model::Id>> ids;
        std::optional<model::Id> now(model::Id id) const {
            const auto it = ids.find(id);
            return it == ids.end() ? id : it->second;
        }
    };

    Source source() const;
    Moment now(model::Id fx) const;
    bool movedSince(model::Id fx, const Moment& then) const;
    bool reporting(model::Id fx) const;
    void remember(model::Id fx, Visit& visit);
    void remember(model::Id fx, const std::string& state);  // both hold it
    bool changedIn(model::Id fx, Visit& visit);
    void followVisits();
    bool settles(model::Id fx) const;
    void settle(model::Id fx);
    void settleEdited();
    PluginOutputs take();
    void takeReports(bool edited = false);  // `edited`: an edit has just come after all of them
    std::optional<model::Id> named(
        const PluginOutput& output) const;  // as the project names it now
    template <class F>
    void eachName(model::Id fx, F&& f) const;  // of one that may be named as before a merge
    void noteLosses(const PluginOutputs& taken);
    bool overtaken(const Param& param) const;
    void seen();              // what others edit from here on is news
    void seen(model::Id fx);  // the project has what an edit of ours gave it
    void dropPending();
    void recover();
    void follow();
    void follow(const PluginOutput& output);
    void begin(const Param& param);
    void move(const Param& param, const PluginOutput& output);
    void end(const Param& param, std::int64_t timelineSample);
    void loseTrack();
    void wakeWhenHeard();
    bool losesEdit(const PluginOutput& output);
    void handTakesOver(const Param& param);

    static Result<std::optional<Address>> address(host::Instance& instance, std::uint32_t param);
    std::optional<Movement> movementTo(model::Id fx, std::uint32_t param, double value);
    void apply(const Param& param, const Movement& movement);
    Status commit(const Param& param, const Movement& movement, bool touches);
    double modulationOn(model::Id id, const model::FxInstance& fx, const Address& at) const;
    bool held(model::Id id, const Address& at, const Movement& movement) const;

    void stateChanged(model::Id fx);
    schema::Warning unreadable(model::Id fx, const Error& why) const;
    Status capture(model::Id fx);

    const AppEnv& env_;
    const EngineHost& host_;
    EditHistory& history_;
    AutomationWriter& automation_;
    Client& client_;
    std::deque<PluginOutput> pending_;
    std::map<Param, Movement> movements_;
    // As of the last look: what the engine played, and what the project gave the plug-ins.
    Source source_;
    model::IdMap<model::FxInstance> seenFx_;
    // An FX that was forgotten while the engine ran, with the last plan that knew it. What plans up
    // to that one report under its id is not about what has the id now.
    std::map<model::Id, std::uint64_t> others_;
    std::vector<Renaming> renamings_;  // while this engine runs, oldest first
    bool ownStep_ = false;             // the edit being committed is a plug-in's
    Losses lost_;
    std::uint64_t engineDrops_ = 0, voiceDrops_ = 0, ownDrops_ = 0;
    std::uint64_t settledMs_ = 0;       // the last time all were
    std::vector<model::Id> changed_;    // whose states to read
    std::map<model::Id, Moment> read_;  // when that was last done
    std::map<model::Id, Visit> visits_;
    std::set<model::Id> left_;  // visits that are over once their reports are in
    std::optional<Touched> touched_;
    std::uint64_t touches_ = 0;
};
}  // namespace supple::engine
