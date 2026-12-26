// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "shell/frame_loop.h"

#include <algorithm>
#include <cstdio>
#include <span>
#include <string_view>
#include <utility>

#include "panels/floating_panel.h"
#include "plugins/plugin_windows.h"
#include "shell/ui_persistence.h"
#include "supple/base/waitable.h"
#include "supple/gui/process.h"

namespace supple::gui {
namespace {

// The commands that put another project in this one's place.
constexpr std::string_view kReplaceProject[] = {"project.new", "project.open", "project.recover",
                                                "project.template.load"};

}  // namespace

FrameLoop::FrameLoop(const Platform& platform, const Window& window, ui::Root& root,
                     rpc::ModelLoop& model, engine::EngineApp& app, cmd::Dispatcher& dispatcher,
                     PluginWindows& editors, UiPersistence& state)
    : platform_(platform),
      window_(window),
      root_(root),
      model_(model),
      app_(app),
      dispatcher_(dispatcher),
      editors_(editors),
      state_(state) {}

void FrameLoop::timed(const std::function<void()>& work) {
    const double start = wallMs();
    work();
    if (const double ms = wallMs() - start; ms > 2.0) {
        ++tasks_.late;
        tasks_.longestMs = std::max(tasks_.longestMs, ms);
    }
}

// Any command `work` runs, by whatever route, may change what the UI file
// keeps, and a new project's replaces it.
void FrameLoop::guarded(const std::function<void()>& work) {
    (void)dispatcher_.guarded(
        [&](const cmd::Invocation& invocation) -> Status {
            state_.arm();
            input_ = true;
            const auto name = invocation.command.substr(0, invocation.command.find('@'));
            if (std::ranges::count(kReplaceProject, name) > 0) state_.prepareProjectSwitch();
            return {};
        },
        [&]() -> Result<json::Value> {
            work();
            return json::Value();
        });
}

void FrameLoop::input(const std::function<void()>& work) {
    state_.arm();
    input_ = true;
    guarded(work);
}

void FrameLoop::sync(bool event) {
    const Pass pass{Clock::now(), event};
    for (Part& part : parts_)
        if (part.sync) part.sync(pass);
}

int FrameLoop::pass() {
    bool event = std::exchange(input_, false);
    int next = -1;
    timed([&] {
        event = editors_.dispatchFds() || event;
        // A deadline may beat the FD worker to a newly readable relay. Look
        // before tick drains it, so a stopped engine's status or error is not
        // taken for a pass without events.
        WaitItem relay{app_.serviceWaitable(), kWaitRead};
        if (waitFor(std::span(&relay, 1), 0) > 0 && relay.ready) event = true;
        guarded([&] {
            event = editors_.runKeys() || event;
            next = model_.pump();
            app_.tick();
            if (onPumped) onPumped();
        });
        event = std::exchange(input_, false) || event;
        state_.tick(app_.projectPath(), app_.projectGeneration());
    });
    timed([&] { sync(event); });
    return next;
}

// A control's drag reaches the model once per frame (Root::handle): its latest
// position goes now, as input, when a frame is due.
void FrameLoop::flushMotion() {
    auto flush = [&](ui::Root& root) {
        if (root.motionPending() && root.frameReady(Clock::now()))
            timed([&] { guarded([&] { root.flushMotion(); }); });
    };
    flush(root_);
    for (FloatingPanel* panel : panels_)
        if (panel->isOpen()) flush(panel->root());
}

void FrameLoop::draw() {
    for (FloatingPanel* panel : panels_) panel->frame();
    if (everyPass) root_.requestAnimationFrame();
    if (everyPass ? !root_.wantsFrame() : !root_.frameReady(Clock::now())) return;
    const double start = threadCpuMs();
    root_.frame();
    if (onFrame) onFrame(threadCpuMs() - start);
}

int FrameLoop::waitMs(int next) {
    const int editors = editors_.service();
    // A bridge-owned editor window moved: no input event told the UI file.
    if (editors_.takeLayoutChanged()) state_.arm();
    if (editors_.keysWaiting()) next = 0;
    const auto now = Clock::now();
    auto within = [&](int ms) { next = next < 0 ? ms : std::min(next, ms); };
    auto until = [&](std::optional<Clock::time_point> deadline) {
        if (deadline) within(rpc::detail::waitMilliseconds(*deadline - now));
    };
    if (editors >= 0) within(editors);
    until(app_.nextServiceDeadline());
    until(state_.nextDeadline());
    until(root_.frameDeadline());  // a frame held back by the frame cap
    for (const FloatingPanel* panel : panels_) until(panel->frameDeadline());
    for (const Part& part : parts_)
        if (part.deadline) until(part.deadline());
    if (const auto error = editors_.fdError()) {
        std::fprintf(stderr, "%s\n", error->toString().c_str());
        stop(1);  // nothing polls in its place: plug-in editors would hang
    }
    return next;
}

void FrameLoop::take(const SDL_Event& event) {
    if (event.type != platform_.wakeEvent()) {  // which only ends the wait
        state_.arm();
        input_ = true;
    }
    bool taken = false;
    timed([&] {
        guarded([&] {
            if (beforeInput) beforeInput();
            taken =
                std::ranges::any_of(panels_, [&](FloatingPanel* p) { return p->handle(event); });
        });
    });
    if (taken || editors_.handle(event)) return;
    // Bridged Cocoa editors follow the app's window back to the front (ADR-0005).
    if (event.type == SDL_EVENT_WINDOW_FOCUS_GAINED &&
        SDL_GetWindowFromEvent(&event) == window_.sdl())
        editors_.appActivated();
    if (onEvent && onEvent(event)) return;
    timed([&] { guarded([&] { root_.handle(event); }); });
}

void FrameLoop::takeEvents(int wait) {
    SDL_Event event;
    bool have = everyPass ? SDL_PollEvent(&event) : SDL_WaitEventTimeout(&event, wait);
    if (have) input_ = editors_.dispatchFds() || input_;
    for (; have; have = SDL_PollEvent(&event)) take(event);
}

int FrameLoop::run() {
    while (!stopped()) {
        int next = pass();
        flushMotion();
        if (input_) next = pass();
        if (beforeFrame) beforeFrame();
        if (stopped()) break;
        draw();
        if (stopped()) break;
        const int wait = waitMs(next);
        if (stopped()) break;
        takeEvents(wait);
    }
    return status_;
}

double FrameLoop::idle(double seconds) {
    const double cpu = processCpuMs(), start = wallMs(), length = seconds * 1000;
    while (!stopped() && wallMs() - start < length) {
        const int next = pass();
        for (FloatingPanel* panel : panels_) panel->frame();
        if (root_.frameReady(Clock::now())) root_.frame();
        const int left = static_cast<int>(length - (wallMs() - start));
        const int wait = waitMs(next);
        SDL_Event event;
        if (SDL_WaitEventTimeout(&event, std::max(1, wait < 0 ? left : std::min(wait, left))))
            while (SDL_PollEvent(&event)) {
            }
    }
    return 100.0 * (processCpuMs() - cpu) / (wallMs() - start);
}

}  // namespace supple::gui
