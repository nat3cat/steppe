// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "shell/ui_commands.h"

#include <cctype>
#include <utility>

#include "supple/engine/realtime.h"
#include "supple/json/get.h"
#include "supple/views/envelope_lane.h"
#include "supple/views/modulation_words.h"

namespace supple::gui {
namespace {

std::string named(std::string_view what, const std::string& text) {
    return what.empty() ? text : std::string(what) + ": " + text;
}

// What a committed edit did besides, or didn't do, for the status line, which puts names for the
// ids: "" when it said nothing.
std::string editNote(const model::Session& before, const model::Session& after,
                     const json::Value& result) {
    std::string note = views::modulationNote(before, result);
    const auto say = [&](const std::string& text) { note += (note.empty() ? "" : " ") + text; };
    int unheard = 0, playing = 0;  // lanes
    for (const json::Value& w : json::items(result, "warnings")) {
        const std::string code = json::text(w, "code"), path = json::text(w, "path");
        if (code == "fx.not_copied" || code == "track.not_copied" || code == "tempo.audio") {
            std::string said = json::text(w, "message");
            if (said.empty()) continue;
            said[0] = static_cast<char>(std::toupper(static_cast<unsigned char>(said[0])));
            say(said + ".");
        } else if (code == "automation.not_moved") {
            say(json::text(w, "message") + ".");
        } else if (code == "automation.ignored") {
            const auto id = model::Id::parse(path.substr(path.rfind('/') + 1));
            const auto* env = id ? after.envelopes.find(*id) : nullptr;
            if (env && ++unheard == 1)
                say("The " + views::envTitle(*env) + " automation of " + env->target.object.str() +
                    " is kept, but isn't heard in this pan mode.");
        } else if (code == "automation.overrides" && ++playing == 1) {
            const auto id = model::Id::parse(path.substr(path.rfind('/') + 1));
            if (const auto* env = id ? after.envelopes.find(*id) : nullptr)
                say("The " + views::envTitle(*env) + " automation of " + env->target.object.str() +
                    " plays instead. Set its lane to touch to write moves, or bypass it.");
        }
    }
    if (unheard > 1)
        say("Nor " + std::string(unheard == 2
                                     ? "is 1 more lane."
                                     : "are " + std::to_string(unheard - 1) + " more lanes."));
    return note;
}

}  // namespace

void Notices::say(const std::string& text) const {
    if (onSay) onSay(text);
}

void Notices::error(const Error& error, std::string_view what) const {
    if (onLog) onLog(named(what, error.toString()));
    if (onError) onError(named(what, error.message));
}

void Notices::error(const std::string& text) const {
    if (onLog) onLog(text);
    if (onError) onError(text);
}

void Notices::unusedSettings(const std::vector<Error>& problems,
                             const std::filesystem::path& copy) {
    for (const Error& e : problems)
        if (onLog) onLog(e.toString());
    if (!settingsNotice_.empty()) settingsNotice_ += ' ';
    settingsNotice_ += "Settings not used: " + problems.front().message;
    if (problems.size() > 1)
        settingsNotice_ += ", and " + std::to_string(problems.size() - 1) + " more";
    settingsNotice_ += '.';
    if (!copy.empty()) settingsNotice_ += " The file is kept as " + copy.filename().string() + '.';
}

// Without transport().state(): that services the engine (plug-in timers, failures), and this is
// read from paint (a toolbar toggle's checked). A plug-in editor drawing there leaves another GL
// context current mid-frame.
double UiCommands::playhead() const {
    if (const engine::Engine* engine = app_.engine()) return engine->transport().seconds;
    return stoppedPlayhead ? stoppedPlayhead() : 0;
}

std::optional<json::Value> UiCommands::run(const std::string& command, json::Value args,
                                           std::string_view what) {
    auto r = tryRun(command, std::move(args));
    if (r) return std::move(*r);
    notices_.error(r.error(), what);
    return std::nullopt;
}

Result<json::Value> UiCommands::tryRun(const std::string& command, json::Value args,
                                       const cmd::Origin& origin) {
    // Worded on the session from before: a route that goes with what was
    // deleted is still named there.
    const model::Session before = app_.head();
    auto r = dispatcher_.execute({command, std::move(args), origin});
    if (!r) return views::modulationRefusal(command, std::move(r).error());
    if (const std::string note = editNote(before, app_.view(), *r); note.empty())
        return r;
    else if (open_ > 0)
        note_ += (note_.empty() ? "" : " ") + note;
    else
        notices_.say(note);
    return r;
}

bool UiCommands::transact(std::string_view label, const Body& body, std::string_view what) {
    const Status done = tryTransact(label, body);
    if (!done) notices_.error(done.error(), what);
    return done.ok();
}

Status UiCommands::tryTransact(std::string_view label, const Body& body,
                               const cmd::Origin& origin) {
    ++open_;
    const std::size_t outer = note_.size();
    auto r = dispatcher_.transact(label, origin, [&]() -> Result<json::Value> {
        SUPPLE_TRY(body());
        return json::Value::object();
    });
    --open_;
    if (!r) note_.resize(outer);  // rolled back: nothing to tell
    if (open_ == 0 && !note_.empty()) notices_.say(std::exchange(note_, {}));
    if (!r) return std::move(r).error();
    return {};
}

}  // namespace supple::gui
