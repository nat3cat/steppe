// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// A song with a branch "idea", saved as this build or an older one writes it, whose steps a merge
// runs again.
#pragma once

#include <condition_variable>
#include <fstream>
#include <functional>
#include <memory>
#include <mutex>
#include <sstream>
#include <string>
#include <vector>

#include "edits/warp_host.h"
#include "project/saved_song.h"
#include "supple/model/schemas.h"

namespace warp_test {
using model::Id;
using model::Kind;

struct Call {
    const char* command;
    const char* args;
};
using Calls = std::vector<Call>;

struct Branched : WarpHost {
    struct Jobs {
        std::mutex mutex;
        std::condition_variable wake;
        bool done = false;
    };
    std::shared_ptr<Jobs> jobs;
    explicit Branched(std::shared_ptr<Jobs> j = std::make_shared<Jobs>())
        : WarpHost([j] {
              std::lock_guard lock(j->mutex);
              j->done = true;
              j->wake.notify_all();
          }),
          jobs(j) {}
    // Runs a command to the end of its job.
    void finish(const char* command, const json::Value& args) {
        jobs->done = false;
        const auto job =
            requireValue(bus->execute({command, args, {cmd::Origin::Type::Test, "warp", {}}}));
        {
            std::unique_lock lock(jobs->mutex);
            jobs->wake.wait(lock, [&] { return jobs->done; });
        }
        bus->flushJobEvents();
        const auto status = requireValue(bus->jobs().status(job.find("job")->asString()));
        REQUIRE_MESSAGE(status.find("status")->asString() == "done", json::writeCompact(status));
    }
    // Saves the song and opens it as an older build's. Main has a step of its own, so that
    // a merge runs those of the branch again.
    void age(const std::function<void(json::Value&)>& edit = {}) {
        run("branch.switch", R"({"name":"main"})");
        run("track.set", R"({"track":"tr_1","name":"Main went on"})");
        run("project.save", R"({"path":"song.json"})");
        std::stringstream text;
        text << std::ifstream(root / "song.json").rdbuf();
        auto song = requireValue(json::parse(text.str()));
        song["schema"] = "supple.project/2.31";
        if (edit) edit(song);
        saved_song::signMain(song);
        std::ofstream(root / "older.json") << json::writeCompact(song);
        const auto opened = json::writeCompact(run("project.open", R"({"path":"older.json"})"));
        CAPTURE(opened);
        REQUIRE(app->versions().branches().size() == 2);
    }
    void merge() {
        if (app->versions().branch() != "main") run("branch.switch", R"({"name":"main"})");
        run("branch.merge", R"({"from":"idea"})");
        CHECK(app->versions().branch() == "main");
    }
    void merge(const char* from, const char* into) {
        run("branch.merge", std::string(R"({"from":")") + from + R"(","into":")" + into + "\"}");
    }
    void on(const char* branch) {
        run("branch.switch", std::string(R"({"name":")") + branch + "\"}");
    }
    void all(const Calls& calls) {
        for (const auto& [command, args] : calls) run(command, args);
    }
    // Without its history the file has fewer steps, each of several edits.
    void reopen(bool history = true) {
        run("project.save", history ? R"({"path":"song.json","history":true})"
                                    : R"({"path":"song.json","history":false})");
        run("project.open", R"({"path":"song.json"})");
    }
    // In what the current branch differs from that of another app, whose files lie in another
    // folder.
    std::string differs(const Branched& other) const {
        std::string out;
        for (const auto& d : model::diff(other.app->head(), app->head()))
            if (d.id.kind != Kind::Media)
                for (const auto& field :
                     d.fields.empty() ? std::vector<std::string>{"all"} : d.fields)
                    out += d.id.str() + "." + field + " ";
        return out;
    }
    model::Take take(unsigned n, const char* branch = "main") const {
        return *app->versions().head(branch)->takes.find({Kind::Take, n});
    }
    bool loops(const char* branch = "main") const {
        return app->versions().head(branch)->items.find({Kind::Item, 1})->loop;
    }
    void warp() {
        run("take.stretch.add", R"({"take":"tk_1","item_pos":0.2})");
        run("take.stretch.move", R"({"take":"tk_1","index":1,"item_pos":0.25})");
    }
    void loop(bool on) {
        run("item.set", on ? R"({"item":"it_1","loop":true})" : R"({"item":"it_1","loop":false})");
    }
    void branch() { run("branch.create", R"({"name":"idea","switch":true})"); }
};

// For age(): the file is this build's.
inline void thisBuild(json::Value& song) { song["schema"] = std::string(model::kProjectSchema); }
}  // namespace warp_test
