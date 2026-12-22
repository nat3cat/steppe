// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// Bridges as processes: who shares one, how it ends, and how its audio thread is scheduled.
#include <doctest/doctest.h>
#include <sched.h>
#include <sys/resource.h>
#include <unistd.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

#include "host_fixture.h"
#include "supple/host/bridge.h"
#include "supple/host/bridge_live.h"
#include "supple/host/instance.h"
#include "supple/test/result.h"

using namespace supple;
using namespace supple::host;

namespace {
// The threads of process `pid` with name `name` (by /proc/<pid>/task/<tid>/comm).
std::vector<pid_t> tasksNamed(int pid, std::string_view name) {
    std::vector<pid_t> tasks;
    std::error_code ec;
    const auto dir = std::filesystem::path("/proc") / std::to_string(pid) / "task";
    for (const auto& task : std::filesystem::directory_iterator(dir, ec)) {
        std::ifstream comm(task.path() / "comm");
        std::string text;
        if (std::getline(comm, text) && text == name)
            tasks.push_back(static_cast<pid_t>(std::stol(task.path().filename().string())));
    }
    return tasks;
}
template <class Predicate>
bool eventually(Predicate predicate) {  // the deadline only bounds a failure
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);
    while (!predicate() && std::chrono::steady_clock::now() < deadline)
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    return predicate();
}
}  // namespace

TEST_CASE("a bridged instance's audio thread is named audio-bridge") {
    setBridgeExecutable(BRIDGE_PATH);
    auto remote = create(find("com.suppleaudio.test.gain"), true);
    Instance& r = *remote;
    REQUIRE(r.activate(48000, 1, 256));
    CHECK(eventually([&] { return tasksNamed(r.bridgePid(), "audio-bridge").size() == 1; }));
    r.deactivate();
}

TEST_CASE("a bridged audio thread takes the bridge audio policy when processing starts") {
    using Kind = ThreadPolicy::Kind;
    const ThreadPolicy normal{Kind::Normal, 0};
    auto policyOf = [](pid_t tid) {
        sched_param params{};
        const int policy = ::sched_getscheduler(tid);
        if (policy < 0 || ::sched_getparam(tid, &params) != 0) return ThreadPolicy{};
        switch (policy & ~SCHED_RESET_ON_FORK) {
            case SCHED_FIFO:
                return ThreadPolicy{Kind::Fifo, params.sched_priority};
            case SCHED_RR:
                return ThreadPolicy{Kind::RoundRobin, params.sched_priority};
            default:
                return ThreadPolicy{Kind::Normal, 0};
        }
    };
    rlimit rtprio{}, rttime{};
    const bool realtime = ::getrlimit(RLIMIT_RTPRIO, &rtprio) == 0 && rtprio.rlim_cur >= 1 &&
                          ::getrlimit(RLIMIT_RTTIME, &rttime) == 0 &&
                          rttime.rlim_cur == RLIM_INFINITY;
    setBridgeExecutable(BRIDGE_PATH);
    auto remote = create(find("com.suppleaudio.test.gain"), true);
    Instance& r = *remote;
    REQUIRE(r.activate(48000, 1, 256));
    REQUIRE(eventually([&] { return tasksNamed(r.bridgePid(), "audio-bridge").size() == 1; }));
    const pid_t audio = tasksNamed(r.bridgePid(), "audio-bridge").front();
    CHECK(policyOf(audio) == normal);
    const ThreadPolicy fifo{Kind::Fifo, 1};
    setBridgeAudioPolicy(realtime ? fifo : normal);
    REQUIRE(r.startProcessing());  // applied on the audio thread before it replies
    CHECK(policyOf(audio) == (realtime ? fifo : normal));
    r.stopProcessing();
    setBridgeAudioPolicy(normal);
    REQUIRE(r.startProcessing());
    CHECK(policyOf(audio) == normal);
    r.stopProcessing();
    CHECK_FALSE(r.failed());
    r.deactivate();
    if (!realtime) MESSAGE("no real-time scheduling permission: only the normal policy checked");
}

TEST_CASE("shared bridge routes two instances through one process and fails both on a crash") {
    setBridgeExecutable(BRIDGE_PATH);
    auto process = requireValue(createBridgeProcess());
    const auto gain = find("com.suppleaudio.test.gain");
    const auto crash = find("com.suppleaudio.test.crash");
    auto first = Instance::create(gain, {}, true, process);
    auto second = Instance::create(crash, {}, true, process);
    auto local = Instance::create(gain, {});
    auto dedicated = Instance::create(gain, {}, true);
    REQUIRE(first);
    REQUIRE(second);
    REQUIRE(local);
    REQUIRE(dedicated);
    CHECK((*first)->bridgePid() > 0);
    CHECK((*first)->bridgePid() == (*second)->bridgePid());
    CHECK((*first)->bridgePid() != (*dedicated)->bridgePid());
    auto transient = requireValue(Instance::create(gain, {}, true, process));
    CHECK(transient->bridgePid() == (*first)->bridgePid());
    transient.reset();  // Destroy removes only this instance.
    REQUIRE((*second)->paramValue(1));

    for (Instance* instance : {first->get(), second->get(), local->get(), dedicated->get()}) {
        REQUIRE(instance->activate(48000, 1, 256));
        REQUIRE(instance->startProcessing());
    }
    Buffers a(256), b(256), l(256), d(256);
    for (std::size_t i = 0; i < a.l.size(); ++i) {
        const float sample = std::sin(0.02f * static_cast<float>(i));
        a.l[i] = a.r[i] = b.l[i] = b.r[i] = l.l[i] = l.r[i] = d.l[i] = d.r[i] = sample;
    }
    REQUIRE((*first)->process(a.block(256)));
    REQUIRE((*second)->process(b.block(256)));
    REQUIRE((*local)->process(l.block(256)));
    REQUIRE((*dedicated)->process(d.block(256)));
    CHECK(a.ol == l.ol);
    CHECK(a.orr == l.orr);
    CHECK(b.ol == l.ol);  // the crash fixture passes audio through until triggered
    CHECK(b.orr == l.orr);
    CHECK(d.ol == l.ol);

    REQUIRE((*second)->setParam(1, 1.0));
    REQUIRE((*second)->process(b.block(256)));  // crash is isolated
    CHECK((*first)->failed());
    CHECK((*second)->failed());
    CHECK_FALSE((*dedicated)->failed());
    REQUIRE((*first)->process(a.block(256)));
    CHECK(std::all_of(a.ol.begin(), a.ol.end(), [](float v) { return v == 0.0f; }));
    REQUIRE((*dedicated)->process(d.block(256)));
    CHECK(d.ol == l.ol);
    for (Instance* instance : {first->get(), second->get(), local->get(), dedicated->get()}) {
        stopAndDeactivate(*instance);
    }
}

TEST_CASE("isolation: a crashing plugin fails its instance, not the host") {
    setBridgeExecutable(BRIDGE_PATH);
    auto inst = create(find("com.suppleaudio.test.crash"), true);
    Instance& c = *inst;
    REQUIRE(c.activate(48000, 1, 256));
    REQUIRE(c.startProcessing());
    Buffers buf(256);
    std::fill(buf.l.begin(), buf.l.end(), 0.25f);
    std::fill(buf.r.begin(), buf.r.end(), 0.25f);
    REQUIRE(c.process(buf.block(256)));
    CHECK(buf.ol[10] == 0.25f);          // passes audio through
    REQUIRE(c.setParam(1, 1.0));         // crash in the next process()
    REQUIRE(c.process(buf.block(256)));  // the node goes silent; no error for the host
    CHECK(c.failed());
    CHECK(buf.ol[10] == 0.0f);
    CHECK_FALSE(c.failure().empty());
    auto after = requireError(c.paramValue(1));
    CHECK(after.code == "host.bridge_failed");
    stopAndDeactivate(c);
}  // destruction after a crash must not hang or throw

TEST_CASE("isolation: a hanging plugin is killed at the deadline") {
    setBridgeExecutable(BRIDGE_PATH);
    auto inst = create(find("com.suppleaudio.test.crash"), true);
    Instance& c = *inst;
    REQUIRE(c.activate(48000, 1, 256));
    REQUIRE(c.startProcessing());
    REQUIRE(c.setParam(1, 2.0));  // hang in the next process()
    Buffers buf(256);
    // The binary's deadline is patient (bridge_patience.cpp): this instance's
    // own, short one is set only for the call that must hang.
    c.setCallDeadlineMs(200);
    REQUIRE(c.process(buf.block(256)));
    CHECK(c.failed());
    CHECK(c.failure().find("stopped responding") != std::string::npos);
    c.stopProcessing();
}

namespace {
// The scheduling policy (SCHED_*) of the bridge process's audio thread, read
// from /proc; -1 when it is not found.
int bridgeAudioThreadPolicy(int pid) {
    std::error_code ec;
    for (const auto& task :
         std::filesystem::directory_iterator("/proc/" + std::to_string(pid) + "/task", ec)) {
        std::string name;
        std::getline(std::ifstream(task.path() / "comm"), name);
        if (name != "audio-bridge") continue;
        std::string stat;
        std::getline(std::ifstream(task.path() / "stat"), stat);
        std::istringstream fields(stat.substr(stat.rfind(')') + 2));
        std::string field;
        for (int i = 3; i <= 41 && fields >> field; ++i)
            if (i == 41) return std::stoi(field);  // proc(5): policy
    }
    return -1;
}
}  // namespace

TEST_CASE("a bridged audio thread takes the class each call asks for, and says when refused") {
    // ADR-0081 point 5: live calls run in the callback's class, others in the
    // background class; a refusal is reported (it used to leave no trace).
    setBridgeExecutable(BRIDGE_PATH);
    auto inst = create(find("com.suppleaudio.test.gain"), true);
    Instance& g = *inst;
    activateAndStart(g);
    Buffers buf(64);
    auto live = [&] {
        LiveBridgeDeadline deadline(steadyNanoseconds() + 5'000'000'000);
        REQUIRE(g.process(buf.block(64)));
    };
    struct Restore {
        ~Restore() { setLiveBridgeAudioPolicy({ThreadPolicy::Kind::Normal, 0}); }
    } restore;
    rlimit limit{};
    REQUIRE(::getrlimit(RLIMIT_RTPRIO, &limit) == 0);
    if (::geteuid() != 0 && limit.rlim_cur < 99) {
        setLiveBridgeAudioPolicy({ThreadPolicy::Kind::Fifo, 99});  // beyond RLIMIT_RTPRIO
        live();
        CHECK(g.bridgeThreadRefused());
        CHECK(bridgeAudioThreadPolicy(g.bridgePid()) == SCHED_OTHER);
        REQUIRE(g.process(buf.block(64)));  // background: normal, granted
        CHECK_FALSE(g.bridgeThreadRefused());
    } else {
        MESSAGE("skipped the refusal: real-time priority 99 is allowed here");
    }
    if (limit.rlim_cur >= 1) {
        setLiveBridgeAudioPolicy({ThreadPolicy::Kind::Fifo, 1});
        live();
        CHECK_FALSE(g.bridgeThreadRefused());
        CHECK(bridgeAudioThreadPolicy(g.bridgePid()) == SCHED_FIFO);
        REQUIRE(g.process(buf.block(64)));  // back to the background class
        CHECK(bridgeAudioThreadPolicy(g.bridgePid()) == SCHED_OTHER);
    } else {
        MESSAGE("skipped the live class: RLIMIT_RTPRIO is 0");
    }
    stopAndDeactivate(g);
}

TEST_CASE("isolation: a missing bridge is a clean error") {
    setBridgeExecutable("/nonexistent/supple-bridge");
    auto inst = requireError(Instance::create(find("com.suppleaudio.test.gain"), {}, true));
    CHECK(inst.code.rfind("host.bridge", 0) == 0);
    setBridgeExecutable(BRIDGE_PATH);
}

TEST_CASE("bridged calls report where their time went") {
    // ADR-0081 diagnostics: a call's wait splits into the bridge seeing it,
    // running it and the host seeing its answer; live calls apart, with the
    // late ones and those posted after their deadline.
    setBridgeExecutable(BRIDGE_PATH);
    resetBridgeTiming();
    auto gain = create(find("com.suppleaudio.test.gain"), true);
    Instance& g = *gain;
    activateAndStart(g);
    Buffers buf(256);
    resetBridgeTiming();
    for (int i = 0; i < 50; ++i) REQUIRE(g.process(buf.block(64)));
    BridgeTiming t = bridgeTiming();
    CHECK(t.background.calls == 50);
    CHECK(t.live.calls == 0);
    CHECK(t.background.late == 0);
    CHECK(t.background.workSumNs > 0);
    CHECK(t.background.waitMaxNs >= t.background.workMaxNs);
    CHECK(t.background.wakeSumNs >= 0);
    CHECK(t.background.returnSumNs >= 0);
    CHECK(t.background.classMismatches == 0);
    {
        // Every answered call is counted once in each distribution.
        std::uint64_t wakes = 0, returns = 0;
        for (std::size_t b = 0; b < t.background.wakeBuckets.size(); ++b) {
            wakes += t.background.wakeBuckets[b];
            returns += t.background.returnBuckets[b];
        }
        CHECK(wakes == 50);
        CHECK(returns == 50);
    }
#if defined(__linux__) || defined(_WIN32)
    CHECK(t.background.bridgeCpus != 0);
#endif
    {
        // A deadline already past: the call is still made, and counted so.
        LiveBridgeDeadline deadline(steadyNanoseconds() - 1);
        (void)g.process(buf.block(64));
    }
    t = bridgeTiming();
    CHECK(t.live.calls == 1);
    CHECK(t.live.pastDeadline == 1);
    stopAndDeactivate(g);

    auto hang = requireValue(Instance::create(find("com.suppleaudio.test.crash"), {}, true));
    Instance& h = *hang;
    REQUIRE(h.activate(48000, 1, 256));
    REQUIRE(h.startProcessing());
    REQUIRE(h.setParam(1, 2.0));  // hang in the next process()
    // The binary's deadline is patient (bridge_patience.cpp), and stopProcessing
    // below waits for this hung call: its own, short one ends that wait.
    h.setCallDeadlineMs(200);
    resetBridgeTiming();
    // The wait is timed from when the call was posted, a little after the
    // deadline was set, so it can fall short of the span; what holds is
    // that the call gave up only once the deadline passed, and that its
    // wait lies within the call.
    const std::int64_t before = steadyNanoseconds();
    // A deadline far enough off that the thread posting the call is not
    // descheduled past it before the post (the call is counted as past its
    // deadline if it is).
    const std::int64_t due = before + 250'000'000;
    {
        LiveBridgeDeadline deadline(due);
        CHECK(h.process(buf.block(256)));  // silent for the block, not failed
    }
    const std::int64_t after = steadyNanoseconds();
    t = bridgeTiming();
    CHECK(t.live.calls == 1);
    CHECK(t.live.late == 1);
    // Counted past its deadline only if the call was posted at or after `due`
    // (remote_audio.cpp, post()). The one live wait runs from the post to
    // the return, so the post was at or before after - waitMaxNs: a call
    // counted past while that bound is before `due` is a fault whatever the
    // test thread was doing, and a stall of the thread before the post (more
    // than the 250 ms margin) is the one thing that excuses it.
    CHECK((t.live.pastDeadline == 0 || after - t.live.waitMaxNs >= due));
    CHECK(after >= due);
    CHECK(t.live.waitMaxNs > 0);
    CHECK(t.live.waitMaxNs <= after - before);
    h.stopProcessing();
}
