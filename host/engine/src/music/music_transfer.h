// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// Moving a song's generated instruments between studios: one check that
// writes nothing, and one publication of exactly what it approved.
// music.collect, music.bring and project.collect share both.
#pragma once
#include "music/music_publish.h"

#include <supple/commands/dsp.h>
#include <functional>
#include <map>
#include <optional>
#include <string>
#include <vector>

namespace supple::engine::music_code::transfer {
using Cancel = std::function<bool()>;
using Progress = std::function<void(double, const std::string&)>;
enum class Direction { Collect, Bring };

struct Options {
    bool dry = true, job = false, recordings = false;
    std::optional<std::string> expected;
    std::optional<std::vector<std::string>> only;
};

struct Use {
    std::string branch;
    Id id;
    std::string path;
    bool operator==(const Use&) const = default;
};
struct Group {
    std::string plugin, name, script, sample;
    fs::path home;  // the folder its script and recording are in: the library, or the project's
    std::vector<Use> uses;
    bool unsupported = false, disabled = false;
    bool operator==(const Group&) const = default;
};
struct Snapshot {
    fs::path project, folder, library;
    std::uint64_t generation;
    std::string branch;
    std::map<std::string, Group> groups;
    bool operator==(const Snapshot&) const = default;
};

using Files = std::map<fs::path, std::string>;
struct Row {
    Files files;
    json::Value info;
    std::optional<Error> error;
    std::optional<Export> file;
    std::optional<Live> install;
};
struct Transfer {
    Direction direction;
    Options options;
    Snapshot song;
    std::map<std::string, Row> rows;
    dsp_commands::ScriptLibrary library{};
    json::Value report = json::Value::object();
    std::size_t preparedBytes = 0;
    std::size_t create = 0, newRecordings = 0, existing = 0;
    double newSeconds = 0;
    bool unsaved = false, catalogueEmpty = false;
    json::Value otherPlugins = json::Value::array(), missingPlugins = json::Value::array();
};

// Reads the song on the main thread. No instrument file is opened yet.
Result<Transfer> plan(EngineApp& host, Direction direction, const Options& options);
// Validates every row and fills the report, on a worker for a job.
Status inspect(Transfer& work, const Cancel& cancel = {}, const Progress& progress = {});
// Writes what an approved plan lists, if nothing it relied on has changed.
Result<json::Value> publishTransfer(EngineApp& host, Transfer& work);

// A command built on a plan: its own check and publication, which may call
// the two above, and what a job says while it publishes.
struct Steps {
    std::function<Status(Transfer&, const Cancel&, const Progress&)> check;
    std::function<Result<json::Value>(EngineApp&, Transfer&)> publish;
    std::string publishing;
};
Result<json::Value> run(Transfer&& planned, cmd::Context& context, Steps steps);

Error conflict(const fs::path& file);
// Refuses a folder outside `root` or behind a link.
Status checkInside(const fs::path& root, const fs::path& folder, const std::string& what);
// Whether an ordinary file is there. A link or folder is a conflict.
Result<bool> present(const fs::path& file);
}  // namespace supple::engine::music_code::transfer
