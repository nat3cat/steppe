// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// RT/offline equivalence through the bridges (shared and dedicated), run with
// the native headless engine; the in-process contract is test_realtime.cpp's.
#include "realtime_common.h"

TEST_CASE("native isolated engine output equals offline through shared and dedicated bridges") {
    host::setBridgeExecutable(BRIDGE_PATH);
    for (const auto isolation : {model::Isolation::SharedBridge, model::Isolation::Dedicated}) {
        const auto session = synthSession(-18, "com.suppleaudio.test.gain", 2, isolation);
        auto offlinePool = makePool();
        auto rendered = renderOffline(session, offlinePool, {.startSeconds = 0, .endSeconds = 0.1});
        REQUIRE(rendered);
        auto pool = makePool();
        MediaCache media;
        DummyBackend backend({.mode = DummyBackend::Mode::Manual, .captureFrames = 8192});
        Engine engine(pool, media, {.workers = 1});
        REQUIRE(engine.start(backend, {.sampleRate = 48000, .blockSize = 128}));
        REQUIRE(engine.load(session));
        engine.play();
        runAhead(engine, backend, 8192 / 128, 128);
        engine.stop();
        CHECK(engine.processErrors() == 0);
        CHECK(engine.outputLatency() == 64);
        CHECK(maxDiff(backend.capture().channels[0], 64, rendered->audio.channels[0], 4800) == 0);
        CHECK(maxDiff(backend.capture().channels[1], 64, rendered->audio.channels[1], 4800) == 0);
    }
}
