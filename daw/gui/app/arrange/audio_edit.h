// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// The item edits that take a while: importing files, finding an audio item's hits
// and quantizing or slicing at them, consolidating items, mixing them to a new
// track, rendering them with their FX and exporting them. Each is a job of its own:
// the status line says how far they are.
#pragma once

#include <cstdint>
#include <filesystem>
#include <functional>
#include <optional>
#include <string>
#include <vector>

#include "arrange/import_question.h"
#include "shell/ui_commands.h"
#include "supple/model/ids.h"
#include "supple/model/session.h"

namespace supple::gui {

class AudioEdit {
  public:
    explicit AudioEdit(UiCommands& commands) : commands_(commands) {}
    // On items or clips. `operation`: detect, warp, slice or reset. Hits not
    // known yet are found first, and the edit runs when they are (poll).
    void run(const std::vector<model::Id>& items, const std::string& operation, double grid);
    void consolidate(const std::vector<model::Id>& items);
    void mixToTrack(const std::vector<model::Id>& items);  // the result lands muted
    // `take`: in place of the heard one of its item. `mode`: take or replace.
    void renderFx(const std::vector<model::Id>& items, std::optional<model::Id> take,
                  const std::string& mode, bool deleteFx);
    void exportItem(model::Id item, const std::filesystem::path& to);
    // The first of `files` onto `track`, every other one onto a new track, at `beat`.
    // `ended` hears how it went, once; without it the status line says so. What a
    // file's import warns of is in the status line either way.
    using Ended = std::function<void(const Status&)>;
    void import(const std::vector<std::filesystem::path>& files, std::optional<model::Id> track,
                double beat, Ended ended = {}, ImportChoice choice = {});
    // Into the launcher: the track's cell of `scene`, and those of the scenes after it.
    void importClips(const std::vector<std::filesystem::path>& files, model::Id track,
                     model::Id scene, Ended ended = {}, ImportChoice choice = {});
    void poll();  // each pass of the app
    // What is under way, for the status line: "Exporting… 42%". Empty: nothing.
    std::string underway() const;
    void cancel();  // all of it

  private:
    struct Background {  // a job and what is said as it runs and ends
        std::string job, command, name, running, done, cancelled;
        Ended ended{};
    };
    struct Pending {  // the edit that waits for its items' hits
        std::string job;
        json::Value args;  // audio.quantize's; null when only the hits were asked for
        model::Session session;
        std::string branch;
        views::Selection::Renamed now;  // since `session`
    };
    void start(Background background, json::Value args);
    void startImport(const char* command, const std::vector<std::filesystem::path>& files,
                     json::Value args, ImportChoice choice, Ended ended);
    void ended(const Background& background, const Result<json::Value>& job);
    void detected(const Pending& pending, const Result<json::Value>& job);
    bool unchanged(const Pending& pending) const;
    UiCommands& commands_;
    std::vector<Pending> pending_;
    std::vector<Background> background_;
};

}  // namespace supple::gui
