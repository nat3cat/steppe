// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// How the windows run commands and what they tell the person using them.
// Every edit from the GUI goes through UiCommands
// (docs/specs/gui.md#one-process-one-thread), and every refusal ends in
// Notices: a sentence in the status line, with the code, path and hint in the
// log.
#pragma once

#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
#include <vector>

#include "shell/noted_ids.h"
#include "supple/base/result.h"
#include "supple/cmd/bus.h"
#include "supple/engine/app.h"
#include "supple/json/config.h"
#include "supple/json/value.h"

namespace supple::gui {

// One per app, shared by reference. A sink that is not set hears nothing.
struct Notices {
    std::function<void(const std::string&)> onSay;    // the status line
    std::function<void(const std::string&)> onError;  // the status line, for refusals
    std::function<void(const std::string&)> onLog;    // for developers: stderr

    // What an edit did, or what to do next ("Export: select an item").
    void say(const std::string& text) const;
    // A refusal. `what` names the action: "Paste: the track is frozen".
    void error(const Error& error, std::string_view what = {}) const;
    void error(const std::string& text) const;  // already in words

    // What a settings file gave. What it holds that could not be used is
    // logged, and gathered for settingsNotice().
    template <class T>
    T settings(json::Loaded<T> loaded) {
        if (!loaded) unusedSettings(loaded.problems, loaded.copy);
        return std::move(loaded.value);
    }
    // The settings files that were not wholly used and where each was kept,
    // for the status line; empty when all were.
    const std::string& settingsNotice() const { return settingsNotice_; }

  private:
    void unusedSettings(const std::vector<Error>& problems, const std::filesystem::path& copy);
    std::string settingsNotice_;
};

// The dispatcher as the GUI uses it. A refusal is in the GUI's words
// (views::modulationRefusal), and what a committed edit did besides, to modulation
// routes (views::modulationNote) for one, is said in the status line. run()
// and transact() say a refusal there too (`what` as for Notices::error) and
// return nothing then; the try… forms leave it to the caller. UI thread only.
class UiCommands {
  public:
    UiCommands(engine::EngineApp& app, cmd::Dispatcher& dispatcher, Notices& notices)
        : app_(app),
          dispatcher_(dispatcher),
          notices_(notices),
          heldIds_(std::make_shared<HeldIds>(app)) {}
    // For a window with a status line of its own.
    UiCommands(const UiCommands& app, Notices& notices)
        : app_(app.app_), dispatcher_(app.dispatcher_), notices_(notices), heldIds_(app.heldIds_) {}
    UiCommands(const UiCommands&) = delete;
    UiCommands& operator=(const UiCommands&) = delete;

    std::optional<json::Value> run(const std::string& command,
                                   json::Value args = json::Value::object(),
                                   std::string_view what = {});
    Result<json::Value> tryRun(const std::string& command, json::Value args = json::Value::object(),
                               const cmd::Origin& origin = cmd::Origin::gui());
    // Several commands (tryRun inside `body`) as one undo step.
    using Body = std::function<Status()>;
    bool transact(std::string_view label, const Body& body, std::string_view what = {});
    Status tryTransact(std::string_view label, const Body& body,
                       const cmd::Origin& origin = cmd::Origin::gui());

    engine::EngineApp& app() const { return app_; }
    cmd::Dispatcher& dispatcher() const { return dispatcher_; }
    Notices& notices() const { return notices_; }
    HeldIds& heldIds() const { return *heldIds_; }

    double playhead() const;  // where the song stands, in seconds

  private:
    engine::EngineApp& app_;
    cmd::Dispatcher& dispatcher_;
    Notices& notices_;
    std::shared_ptr<HeldIds> heldIds_;
    int open_ = 0;      // tryTransact calls in progress
    std::string note_;  // what the open one will say once committed
};

// Says that what was asked about isn't here any more.
void sayNotHere(UiCommands& commands);

// A callback about one object, for a prompt or a dialog: `run` gets what the object is called by
// then. Of one that isn't here that is said, and the callback is done (true).
template <class Run>
auto about(UiCommands& commands, model::Id id, Run run) {
    return
        [&commands, id, now = noteIds(commands.app()), run = std::move(run)](const auto&... args) {
            using R = std::invoke_result_t<const Run&, model::Id, decltype(args)...>;
            const auto here = now(id);
            if (here) return run(*here, args...);
            sayNotHere(commands);
            if constexpr (!std::is_void_v<R>) return R(true);
        };
}

}  // namespace supple::gui
