// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include <doctest/doctest.h>
#include <string>
#include <vector>

#include "../app/music/music_jobs.h"

// The music editor's job runner without a window, an engine or a registry:
// a bare job manager stands in for the bus.
namespace {
using supple::Error;
using supple::Result;
using supple::json::Value;
namespace cmd = supple::cmd;

struct Work {
    std::string what;
};
using Jobs = supple::gui::MusicJobs<Work>;

struct Bus {
    cmd::JobManager jobs;
    std::vector<std::string> commands;
    std::uint64_t revision = 0, audition = 0;
    bool refuse = false;

    Jobs runner() {
        return Jobs(
            jobs,
            [this](std::string command, Value) -> Result<Value> {
                commands.push_back(command);
                if (refuse) return Error("music.args", "refused", "/source");
                return Value::object({{"job", jobs.create(cmd::JobManager::Retention::Transient)}});
            },
            [this] { return revision; },
            {[this] { return ++audition; }, [this](std::uint64_t t) { return t == audition; }});
    }
};
}  // namespace

TEST_CASE("music jobs: a job is stamped, polled once and released") {
    Bus bus;
    auto jobs = bus.runner();
    CHECK_FALSE(jobs.poll());
    bus.revision = 7;
    REQUIRE(jobs.start("music.check", Value::object(), {"check"}));
    REQUIRE(jobs.running());
    CHECK(bus.commands == std::vector<std::string>{"music.check"});
    const auto id = jobs.id();
    CHECK(jobs.active()->what == "check");
    CHECK(jobs.active()->revision == 7);
    CHECK_FALSE(jobs.poll());  // still running

    REQUIRE(bus.jobs.complete(id, Value::object({{"kind", "audio"}})));
    auto finished = jobs.poll();
    REQUIRE(finished);
    CHECK_FALSE(jobs.running());
    CHECK(finished->done());
    CHECK_FALSE(finished->error());
    REQUIRE(finished->result());
    CHECK(finished->result()->find("kind")->asString() == "audio");
    CHECK(finished->job.what == "check");
    CHECK(jobs.current(finished->job));
    bus.revision = 8;
    CHECK_FALSE(jobs.current(finished->job));
    // Released: the manager no longer knows it.
    CHECK_FALSE(bus.jobs.status(id));
}

TEST_CASE("music jobs: failures arrive as RPC errors") {
    Bus bus;
    auto jobs = bus.runner();
    bus.refuse = true;
    auto refused = jobs.start("music.preview", Value::object(), {"preview"});
    REQUIRE_FALSE(refused);
    CHECK(refused.error().code == "music.args");
    CHECK_FALSE(jobs.running());

    bus.refuse = false;
    REQUIRE(jobs.start("music.preview", Value::object(), {"preview"}));
    REQUIRE(bus.jobs.fail(jobs.id(), Error("music.stage", "no stage", "/swap", "pick one")));
    auto failed = jobs.poll();
    REQUIRE(failed);
    CHECK_FALSE(failed->done());
    auto error = failed->error();
    REQUIRE(error);
    CHECK(error->find("code")->asString() == "music.stage");

    // A job which vanished from the manager reports why.
    REQUIRE(jobs.start("music.check", Value::object(), {"check"}));
    bus.jobs.release(jobs.id());
    auto lost = jobs.poll();
    REQUIRE(lost);
    CHECK_FALSE(lost->snapshot);
    CHECK(lost->error());
    CHECK_FALSE(lost->result());
}

TEST_CASE("music jobs: cancel hands back a result that already arrived") {
    Bus bus;
    auto jobs = bus.runner();
    CHECK_FALSE(jobs.cancel());
    REQUIRE(jobs.start("music.preview", Value::object(), {"preview"}));
    const auto first = jobs.id();
    auto cancelled = jobs.cancel();
    REQUIRE(cancelled);
    CHECK(cancelled->job.what == "preview");
    CHECK_FALSE(cancelled->result);
    CHECK_FALSE(jobs.running());
    CHECK_FALSE(bus.jobs.status(first));

    REQUIRE(jobs.start("music.preview", Value::object(), {"preview"}));
    REQUIRE(bus.jobs.complete(jobs.id(), Value::object({{"audition", "take.wav"}})));
    cancelled = jobs.cancel();
    REQUIRE(cancelled);
    REQUIRE(cancelled->result);
    CHECK(cancelled->result->find("audition")->asString() == "take.wav");
}

TEST_CASE("music jobs: release drops a job and stops its worker") {
    Bus bus;
    auto jobs = bus.runner();
    REQUIRE(jobs.start("music.trace", Value::object(), {"trace"}));
    const auto id = jobs.id();
    const auto flag = bus.jobs.cancellationFlag(id);
    REQUIRE(flag);
    jobs.release();
    CHECK_FALSE(jobs.running());
    CHECK(flag->load());
    CHECK_FALSE(bus.jobs.status(id));
    CHECK_FALSE(jobs.poll());
    jobs.release();  // idle: nothing to do

    // Starting over a held job releases it the same way.
    REQUIRE(jobs.start("music.trace", Value::object(), {"first"}));
    const auto first = jobs.id();
    REQUIRE(jobs.start("music.trace", Value::object(), {"second"}));
    CHECK_FALSE(bus.jobs.status(first));
    CHECK(jobs.id() != first);
    CHECK(jobs.active()->what == "second");
}

TEST_CASE("music jobs: an audition ticket goes stale on a newer reservation") {
    Bus bus;
    auto jobs = bus.runner();
    CHECK_FALSE(jobs.reserve());
    REQUIRE(jobs.start("music.check", Value::object(), {"check"}));
    CHECK_FALSE(jobs.auditionCurrent(*jobs.active()));  // never reserved
    REQUIRE(jobs.reserve());
    CHECK(jobs.auditionCurrent(*jobs.active()));
    ++bus.audition;  // another panel took the device
    REQUIRE(bus.jobs.complete(jobs.id(), Value::object()));
    auto finished = jobs.poll();
    REQUIRE(finished);
    CHECK_FALSE(jobs.auditionCurrent(finished->job));
}
