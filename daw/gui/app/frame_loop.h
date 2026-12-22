// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// The UI thread's loop (docs/specs/gui.md#the-loop). It is the model thread
// too: a pass pumps the command bus and the engine's service work, brings each
// part of the window up to date, draws what changed, then sleeps until the next
// event or deadline.
#pragma once

#include <SDL3/SDL_events.h>

#include <chrono>
#include <functional>
#include <optional>
#include <vector>

#include "supple/cmd/bus.h"
#include "supple/engine/app.h"
#include "supple/gui/window.h"
#include "supple/rpc/model_loop.h"
#include "supple/ui/root.h"

namespace supple::gui {

class FloatingPanel;
class PluginWindows;
class UiPersistence;

class FrameLoop {
  public:
    using Clock = std::chrono::steady_clock;
    struct Pass {
        Clock::time_point now;
        bool event = false;  // input, or a change to the model, since the last pass
    };
    // A part of the window that follows the model: synced once per pass, in
    // the order added; its deadline wakes the loop for the next one.
    struct Part {
        std::function<void(const Pass&)> sync;
        std::function<std::optional<Clock::time_point>()> deadline{};
    };

    FrameLoop(const Platform& platform, const Window& window, ui::Root& root, rpc::ModelLoop& model,
              engine::EngineApp& app, cmd::Dispatcher& dispatcher, PluginWindows& editors,
              UiPersistence& state);
    void add(Part part) { parts_.push_back(std::move(part)); }
    void add(FloatingPanel& panel) { panels_.push_back(&panel); }

    // The app's hooks. An unset one does nothing.
    std::function<void()> onPumped;     // commands and engine work ran: publish their events
    std::function<void()> beforeInput;  // an event is about to reach a window
    // The main window's events that are not the root's (close, dropped files):
    // true when it took one.
    std::function<bool(const SDL_Event&)> onEvent;
    std::function<void()> beforeFrame;       // each pass, before anything is drawn
    std::function<void(double ms)> onFrame;  // the main window was drawn, in this much CPU time

    // Draw and poll on every pass instead of sleeping (counted runs).
    bool everyPass = false;

    // Until stop(); returns the status given to it. A stop asked for by an
    // agent (the bus) is 0; a lost file descriptor watcher is 1.
    int run();
    void stop(int status = 0) {
        status_ = status;
        stopped_ = true;
    }
    bool stopped() const { return stopped_ || model_.stopRequested(); }

    // One pass without drawing; returns the time to the next in ms (-1: none).
    int pass();
    void sync(bool event);  // the parts alone
    // Runs `work` as input does: what it changes in the layout is saved.
    void input(const std::function<void()>& work);
    // Lets the app sleep for `seconds` with no input; its CPU use in percent.
    double idle(double seconds);

    // Work on this thread is to finish in 2 ms (docs/benchmarks.md#gui),
    // frames aside: what took longer.
    struct Tasks {
        int late = 0;
        double longestMs = 0;
    };
    const Tasks& tasks() const { return tasks_; }

  private:
    void guarded(const std::function<void()>& work);
    void timed(const std::function<void()>& work);
    void flushMotion();
    void draw();
    int waitMs(int next);
    void takeEvents(int wait);
    void take(const SDL_Event& event);

    const Platform& platform_;
    const Window& window_;
    ui::Root& root_;
    rpc::ModelLoop& model_;
    engine::EngineApp& app_;
    cmd::Dispatcher& dispatcher_;
    PluginWindows& editors_;
    UiPersistence& state_;
    std::vector<Part> parts_;
    std::vector<FloatingPanel*> panels_;
    bool input_ = true;  // since the last pass
    bool stopped_ = false;
    int status_ = 0;
    Tasks tasks_;
};

}  // namespace supple::gui
