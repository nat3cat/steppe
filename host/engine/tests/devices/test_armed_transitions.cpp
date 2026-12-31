// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// A jump beside the edit that arms or disarms a track (test_device_transitions.cpp has the others).
#include "devices/transition_rig.h"

TEST_CASE("a jump just before or after the track that plays is armed fades as any other" *
          doctest::description("rt")) {
    // The renderer still plays the track when the callback cuts, and its playback goes on in the
    // callback, joined to an input there: neither may start or end at once, nor sound twice. The
    // same with an input on another track, before the edit or from it on, and where a plug-in on
    // the track or behind it still holds what played, or it waits for a late track beside it. And
    // where the callback takes another edit with that one, or played the track before it already,
    // for a recording that nobody hears.
    engine_fixture::ProcessTempDir dir("supple-transitions-", true);
    const fs::path file = dcFile(dir.path, kFile);
    double rate = 1;  // the master's
    bool keepsPitch = false;
    auto late = Layout::Late::None;
    const auto song = [&](bool own, bool other, bool records = false, bool more = false) {
        const model::Session plain = dcSession(file, {.late = late});
        model::EditTxn edit(plain, 1);
        model::Project project = edit.project();
        project.playrate = {rate, keepsPitch};
        edit.setProject(project);
        const auto listen = [&](Id track, model::Monitor monitor = model::Monitor::On) {
            model::Route input;
            input.from.hwChannels = std::vector<int>{1, 2};
            input.to.track = track;
            const Id in = edit.create(input);
            edit.modify<model::Track>(track, [&](model::Track& x) {
                x.record.input = in;
                x.record.monitor = monitor;
                x.record.armed = true;
            });
        };
        const auto add = [&] {
            model::Track empty;
            empty.parent = kMaster;
            const Id made = edit.create(empty);
            edit.modify<model::Track>(kMaster,
                                      [&](model::Track& x) { x.children.push_back(made); });
            return made;
        };
        const Id beside = add(), play = plain.tracks.find(kMaster)->children.front();
        if (own) listen(play);
        if (records) {
            const Id fx = edit.create(engine_fixture::fxOf("com.suppleaudio.test.gain"));
            edit.modify<model::Track>(play, [&](model::Track& x) { x.inputChain = {fx}; });
            listen(play, model::Monitor::Off);
        }
        if (other) listen(beside);
        if (more) add();
        return edit.commit().value();
    };
    struct Arms {
        bool own[2], other[2];  // before, and in the edit
        bool amid = false;      // the edit comes while what the jump ends still fades
        bool late = false;      // the device plays on before the renderer has either
        bool taken = false;     // the renderer has the edit before the jump
        bool meets = false;     // it takes the edit as the jump comes
        bool twice = false;     // another edit follows it at once
        bool records = false;   // the track recorded an input before
    };
    Arms recorded{{false, true}, {true, true}, false, true, true};
    recorded.records = true;
    const auto silence = [](std::int64_t, std::uint32_t) { return 0.0f; };
    for (const EngineOptions& options : {kInCallback, EngineOptions{.workers = 0}})
        for (const Arms& arms : {Arms{{false, true}, {false, false}},
                                 Arms{{false, true}, {true, true}},
                                 Arms{{false, false}, {false, true}},
                                 Arms{{false, true}, {false, true}},
                                 Arms{{true, false}, {true, true}},
                                 Arms{{false, true}, {true, true}, true},
                                 Arms{{true, false}, {true, true}, true},
                                 Arms{{true, false}, {false, false}},
                                 Arms{{true, false}, {false, false}, true},
                                 Arms{{false, true}, {false, false}, false, true},
                                 Arms{{false, true}, {true, true}, false, true},
                                 Arms{{true, false}, {true, true}, false, true},
                                 Arms{{true, false}, {false, false}, false, true},
                                 Arms{{false, true}, {false, false}, false, false, true},
                                 Arms{{false, true}, {true, true}, false, false, true},
                                 Arms{{false, false}, {false, true}, false, false, true},
                                 Arms{{true, false}, {true, true}, false, false, true},
                                 Arms{{true, false}, {false, false}, false, false, true},
                                 Arms{{false, true}, {false, false}, false, true, true},
                                 Arms{{false, true}, {true, true}, false, true, true},
                                 Arms{{false, false}, {false, true}, false, true, true},
                                 Arms{{true, false}, {true, true}, false, true, true},
                                 Arms{{true, false}, {false, false}, false, true, true},
                                 Arms{{false, true}, {false, false}, false, false, false, true},
                                 Arms{{false, true}, {true, true}, false, false, false, true},
                                 Arms{{false, false}, {false, true}, false, false, false, true},
                                 Arms{{true, false}, {true, true}, false, false, false, true},
                                 Arms{{true, false}, {false, false}, false, false, false, true},
                                 Arms{{false, true}, {true, true}, false, false, true, false, true},
                                 Arms{{false, true}, {true, true}, false, true, true, false, true},
                                 Arms{{true, false}, {true, true}, false, true, true, false, true},
                                 recorded})
            for (const auto& [to, playrate, pitch, holds] :
                 {std::tuple{-1., 1., false, Layout::Late::None},
                  {2., 1., false, Layout::Late::None},
                  {5., 1., false, Layout::Late::None},
                  {-1., 1.5, false, Layout::Late::None},
                  {2., 1.5, false, Layout::Late::None},
                  {-1., 1.5, true, Layout::Late::None},
                  {2., 1.5, true, Layout::Late::None},
                  {-1., 1., false, Layout::Late::Track},
                  {2., 1., false, Layout::Late::Track},
                  {5., 1., false, Layout::Late::Track},
                  {2., 1.5, false, Layout::Late::Track},
                  {-1., 1., false, Layout::Late::Master},
                  {2., 1., false, Layout::Late::Master},
                  {-1., 1., false, Layout::Late::Beside},
                  {2., 1., false, Layout::Late::Beside},
                  {5., 1., false, Layout::Late::Beside}}) {
                // A stop, or to where it plays or is over.
                rate = playrate;
                keepsPitch = pitch;
                late = holds;
                CAPTURE(options.anticipative);
                CAPTURE(rate);
                CAPTURE(keepsPitch);
                CAPTURE(int(late));
                CAPTURE(arms.own[1]);
                CAPTURE(arms.other[0]);
                CAPTURE(arms.other[1]);
                CAPTURE(arms.amid);
                CAPTURE(arms.late);
                CAPTURE(arms.taken);
                CAPTURE(arms.meets);
                CAPTURE(arms.twice);
                CAPTURE(arms.records);
                CAPTURE(to);
                const model::Session armed = song(arms.own[1], arms.other[1]);
                Rig rig(smoothing(options, true), song(arms.own[0], arms.other[0], arms.records),
                        silence);
                rig.play();
                rig.run(9600);
                const std::int64_t mark = rig.frame();
                const auto arm = [&] {
                    REQUIRE(rig.engine.load(armed));
                    if (!arms.twice) return;
                    rig.rendererRests();
                    REQUIRE(rig.engine.load(song(arms.own[1], arms.other[1], false, true)));
                };
                const auto jump = [&] {
                    if (to < 0)
                        rig.pause();
                    else
                        rig.engine.seek(to);
                };
                if (arms.meets && options.anticipative && rate == 1) {
                    rig.meet(arm, jump);
                } else {
                    const bool waits = arms.late && options.anticipative;
                    if (waits && !arms.taken) rig.holdAt(Rig::Step::Begins, false);
                    if (!arms.amid) arm();
                    if (arms.taken) rig.rendererRests();
                    if (waits && arms.taken) rig.holdAt(Rig::Step::Begins, false);
                    jump();
                    if (waits) {
                        rig.backend.run(1);
                        rig.goOn.release();
                    }
                }
                if (arms.amid) {
                    rig.runInStep(kBlock);
                    arm();
                    // (Under a playrate it is prepared for a place further on.)
                    for (int i = 0; rate != 1 && i < 60 && !rig.engine.awaitPlan(.05); ++i)
                        rig.run(kBlock);
                    REQUIRE(rig.engine.awaitPlan(60));
                }
                rig.runInStep(4800);
                rig.run(4800);
                CHECK(rig.engine.processErrors() == 0);
                const auto x = rig.out(0);
                const double level = double(x[std::size_t(mark - 1)]);
                CHECK(level > 0.1);
                // (What keeps the pitch keeps a level only nearly.)
                CHECK(double(x.back()) ==
                      doctest::Approx(to == 2 ? level : 0).epsilon(keepsPitch ? .01 : 1e-5));
                CHECK(largestStep(x, mark) <= kSmoothStep * level);
                // (What fades out and in may add up to a little more where the edit parts them.)
                const double most = arms.amid ? 1.4 : 1.01;
                CHECK(double(*std::max_element(x.begin() + mark, x.end())) < most * level);
            }
}
