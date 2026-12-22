// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "ui_commands.h"

#include <utility>

#include "supple/views/modulation_words.h"

namespace supple::gui {
namespace {

std::string named(std::string_view what, const std::string& text) {
    return what.empty() ? text : std::string(what) + ": " + text;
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
    if (!r) return views::modulationRefusal(before, command, std::move(r).error());
    if (open_ > 0)
        views::appendModulationNote(note_, before, command, *r);
    else if (const std::string note = views::modulationNote(before, command, *r); !note.empty())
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
