// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// The item edits that take a while: finding an audio item's hits and
// quantizing or slicing at them, consolidating items, and mixing them to a new
// track. One runs at a time; what it does shows in the status line.
#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include "shell/ui_commands.h"
#include "supple/model/ids.h"
#include "supple/model/session.h"

namespace supple::gui {

class AudioEdit {
  public:
    explicit AudioEdit(UiCommands& commands) : commands_(commands) {}
    // `operation`: detect, quantize, slice or reset. Hits not known yet are
    // found first, and the edit runs when they are (poll).
    void run(const std::vector<model::Id>& items, const std::string& operation, double grid);
    void consolidate(const std::vector<model::Id>& items);
    void mixToTrack(const std::vector<model::Id>& items);  // the result lands muted
    void poll();                                           // each pass of the app

  private:
    struct Background {  // a job and what is said as it runs and ends
        std::string job, command, name, running, done, cancelled;
    };
    struct Pending {  // the edit that waits for its items' hits
        std::string job;
        json::Value args;  // audio.quantize's; null when only the hits were asked for
        model::Session session;
        std::uint64_t generation;
        std::string branch;
    };
    bool idle() const;  // says so when it is not
    void start(Background background, const std::vector<model::Id>& items);
    void pollBackground();
    void pollHits();
    bool unchanged(const Pending& pending) const;
    UiCommands& commands_;
    std::optional<Pending> pending_;
    std::optional<Background> background_;
};

}  // namespace supple::gui
