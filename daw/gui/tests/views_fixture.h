// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// The arrange view over a session made through the command bus, drawn offscreen
// in one window the tests share.
#pragma once
#include <doctest/doctest.h>
#include <supple/test/result.h>

#include <chrono>
#include <cstring>
#include <filesystem>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "../app/shell/generate.h"
#include "generated_media.h"
#include "gui_fixture.h"
#include "image_checks.h"
#include "mixer/meter_feed.h"
#include "shell/ui_persistence.h"
#include "supple/engine/app.h"
#include "supple/model/session.h"
#include "supple/ui/root.h"
#include "supple/ui/text_field.h"
#include "supple/ui/widgets.h"
#include "supple/views/arrange.h"
#include "supple/views/envelope_edit.h"
#include "supple/views/launcher.h"
#include "supple/views/mouse_map.h"
#include "test_support.h"

namespace supple::gui::test::arrangement {

inline const bool kTransportPatient = [] {
    supple::engine::setTransportWaitSeconds(supple::engine::kPatientTransportSeconds);
    return true;
}();

// One offscreen window shared by the tests (GL contexts are not free).
struct Gl : gui::test::OffscreenWindow {
    bool ok = false;
    Gl() { ok = openWindow("arrange-test", 1000, 560); }
};

inline Gl& gl() {
    static Gl instance;
    return instance;
}

// A session built through the bus, with a peak service.
struct Session {
    std::filesystem::path dir;
    std::unique_ptr<engine::EngineApp> app;
    cmd::Registry registry = engine::engineCommands();
    std::unique_ptr<cmd::Dispatcher> dispatcher;
    std::unique_ptr<peaks::PeakService> peaks;
    std::vector<std::function<void()>> posted;
    std::mutex m;

    // `name` keeps two songs of a program apart on disk.
    bool build(int trackCount, const std::string& name = {}) {
        dir = std::filesystem::temp_directory_path() /
              ("supple-arrange-test-" + std::to_string(testProcessId()) + "-" +
               std::to_string(trackCount) + name);
        std::error_code ec;
        std::filesystem::remove_all(dir, ec);
        std::filesystem::create_directories(dir, ec);
        engine::AppOptions options;
        options.workdir = dir;
        auto a = engine::EngineApp::create(options);
        if (!a) return false;
        app = std::move(*a);
        gui::test::installScanned(*app, {});
        dispatcher = std::make_unique<cmd::Dispatcher>(registry, *app);
        app->attachCommands(*dispatcher);
        gui::test::linkGeneratedMedia(app->mediaDir());
        if (!gui::generateSession(*dispatcher, app->mediaDir(), trackCount)) return false;
        peaks =
            std::make_unique<peaks::PeakService>(dir / "cache", [this](std::function<void()> fn) {
                std::lock_guard lock(m);
                posted.push_back(std::move(fn));
            });
        return true;
    }
    ~Session() {
        peaks.reset();
        dispatcher.reset();
        app.reset();
        std::error_code ec;
        std::filesystem::remove_all(dir, ec);
    }
    void drain() {
        std::vector<std::function<void()>> now;
        {
            std::lock_guard lock(m);
            now.swap(posted);
        }
        for (auto& fn : now) fn();
    }
    views::ArrangeView::Resolve resolve() const {
        return [this](const model::MediaSource& src) {
            const std::filesystem::path p(src.path);
            return p.is_absolute() ? p : app->mediaDir() / p;
        };
    }
};

inline Session& session6() {
    static Session s;
    static const bool once = s.build(6);
    (void)once;
    return s;
}

// Frames until the view has every visible pyramid. A deadline, not a frame
// count: under a parallel ctest the peak worker can take several seconds.
inline void settle(ui::Root& root, views::Lanes& lanes, Session& session = session6()) {
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(60);
    while (std::chrono::steady_clock::now() < deadline) {
        session.drain();
        root.damageAll();
        root.frame(false);
        if (lanes.stats().pending == 0) return;
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    FAIL("peaks never became ready");
}

inline views::ArrangeView* mount(ui::Root& root) {
    Session& s = session6();
    auto arrange =
        std::make_unique<views::ArrangeView>(*s.peaks, s.resolve(), views::TransportSource{});
    arrange->show(s.app->head());
    views::ArrangeView* view = arrange.get();
    root.setContent(std::move(arrange));
    return view;
}

// Golden images. The session is shared across the suite (and some tests edit
// it: renames, mute/solo, faders), so regenerate goldens with a FULL run
// (SUPPLE_UPDATE_GOLDEN=1, no -tc filter) — a single-test run would write them
// from a different session state.
inline void golden(ui::Root& root, const char* name) {
    gui::test::checkGolden(root.readBack(), name);
}

// One channel with one item of one take: the track's colour, the take's
// name and its media path are the test's to choose.
struct OneItem {
    model::Session session;
    model::Id track, item;
};

inline OneItem oneItem(const std::string& trackColor, const std::string& takeName,
                       const std::string& mediaPath, int emptyTracksAfter = 0) {
    model::Session s = model::Session::create();
    model::EditTxn txn(s, 1);
    model::Track track;
    track.type = model::StripType::Channel;
    track.parent = model::kMaster;
    track.name = "T";
    track.color = trackColor;
    const model::Id tid = txn.create(track);
    txn.modify<model::Track>(model::kMaster, [&](model::Track& m) { m.children.push_back(tid); });
    for (int i = 0; i < emptyTracksAfter; ++i) {  // rows to scroll by
        model::Track more;
        more.type = model::StripType::Channel;
        more.parent = model::kMaster;
        more.name = "E";
        const model::Id id = txn.create(more);
        txn.modify<model::Track>(model::kMaster,
                                 [&](model::Track& m) { m.children.push_back(id); });
    }
    model::Take take;
    take.name = takeName;
    if (!mediaPath.empty()) {
        model::MediaSource media;
        media.path = mediaPath;
        media.format = "wav";
        media.sampleRate = 48000;
        media.channels = 1;
        media.frames = 48000;
        take.source = txn.create(media);
    }
    const model::Id takeId = txn.create(take);
    model::Item item;
    item.track = tid;
    item.length = 8;
    const model::Id iid = txn.create(item);
    txn.modify<model::Item>(iid, [&](model::Item& i) {
        i.takes.push_back(takeId);
        i.activeTake = takeId;
    });
    auto committed = requireValue(txn.commit());
    return {committed, tid, iid};
}

// Mounts an arrange view whose TCP commits through the fixture's bus, the way
// the shell wires it (Origin::Ui, drag gestures).
struct TcpHarness {
    Session* session = nullptr;
    std::string error;
    std::vector<std::string> gestures;  // every commit's coalescing key (tests)
    gui::MeterFeed* feed = nullptr;
    views::ArrangeView* view = nullptr;
    std::string pickedTrack;  // the input button was clicked for this strip
    ui::Rect pickedAnchor{};  // and it handed this window rect to the app
    bool mixerOpen = false,
         racksOpen = false;  // the app's windows, as the header's toggles see them

    views::ArrangeView* mount(ui::Root& root, Session& s, gui::MeterFeed* meters = nullptr) {
        session = &s;
        feed = meters;
        auto arrange =
            std::make_unique<views::ArrangeView>(*s.peaks, s.resolve(), views::TransportSource{});
        views::TcpCallbacks cb;
        cb.commit = [this](std::string_view command, json::Value args, std::string gesture) {
            gestures.push_back(gesture);
            cmd::Origin origin{cmd::Origin::Type::Ui, "gui", {}};
            origin.gesture = std::move(gesture);
            auto r = session->dispatcher->execute(
                {std::string(command), std::move(args), std::move(origin)});
            if (!r) error = r.error().code;
        };
        cb.addStrip = [this](std::string_view type) {
            auto args = json::Value::object({{"type", std::string(type)}});
            cmd::Origin origin{cmd::Origin::Type::Ui, "gui", {}};
            auto r =
                session->dispatcher->execute({"track.add", std::move(args), std::move(origin)});
            if (!r) {
                error = r.error().code;
                return;
            }
            view->selection().selectTracks({*views::idIn(*r, "track")});  // as the app does
        };
        // The app names the ports (engine.inputs); these tests stand in for it.
        cb.inputText = [](const model::Id&, const std::string& channels) {
            std::string out;
            for (std::size_t i = 0; i < channels.size();) {
                std::size_t j = channels.find('/', i);
                if (j == std::string::npos) j = channels.size();
                out += (out.empty() ? "" : "+") +
                       ("AUX" + std::to_string(std::stoi(channels.substr(i, j - i)) - 1));
                i = j + 1;
            }
            return out.empty() ? std::string("in \u2014") : out;
        };
        cb.pickInput = [this](const model::Id& id, const ui::Rect& rect) {
            pickedTrack = id.str();
            pickedAnchor = rect;
        };
        if (meters) {
            cb.meterShown = [meters](const std::string& track, ui::Meter* meter) {
                meters->attach(track, meter);
            };
            cb.meterHidden = [meters](ui::Meter* meter) { meters->detach(meter); };
        }
        cb.mixer = [this] { mixerOpen = !mixerOpen; };
        cb.mixerShown = [this] { return mixerOpen; };
        cb.racks = [this] { racksOpen = !racksOpen; };
        cb.racksShown = [this] { return racksOpen; };
        arrange->setTcpCallbacks(std::move(cb));
        arrange->show(s.app->head());
        views::ArrangeView* view_ = arrange.get();
        view = view_;
        root.setContent(std::move(arrange));
        return view_;
    }

    // Undo steps on the branch so far. (history.list stops at the last 20.)
    std::size_t versions() const { return session->app->versions().history(10000).size(); }
    const std::vector<model::Id>& selected() const { return view->selection().tracks(); }
    bool is(const char* track) const {
        return view->selection().hasTrack(*model::Id::parse(track));
    }
};

// Clicks the middle of a node through the root (the same path SDL input takes).
inline void press(ui::Root& root, ui::Node* node, int clicks = 1, unsigned mods = 0) {
    const ui::Rect b = node->bounds();
    const ui::Point at{b.x + b.w / 2, b.y + b.h / 2};
    root.pointer({ui::PointerEvent::Type::Down, at, 1, clicks, mods});
    root.pointer({ui::PointerEvent::Type::Up, at, 1, clicks, mods});
}

// A control's rect as it is laid out (the toolkit arranges a container's
// children in the container's own space, so this is the point to press).
inline void pressAt(ui::Root& root, const ui::Node& node) {
    const ui::Rect b = node.bounds();
    const ui::Point at{b.x + b.w / 2, b.y + b.h / 2};
    root.pointer({ui::PointerEvent::Type::Move, at});
    root.pointer({ui::PointerEvent::Type::Down, at, 1});
    root.pointer({ui::PointerEvent::Type::Up, at, 1});
}

}  // namespace supple::gui::test::arrangement
