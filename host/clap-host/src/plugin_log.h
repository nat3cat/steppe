// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#pragma once

#include <cstdint>
#include <deque>
#include <mutex>
#include <string>
#include <utility>
#include <vector>

namespace supple::host {

// What a plug-in said through its host, oldest first. Any thread but an audio
// one adds; the newest lines are kept, so a plug-in that logs for hours costs
// a fixed amount of memory.
class PluginLog {
  public:
    static constexpr std::size_t kMaxLines = 256, kMaxLineBytes = 2048;

    void add(std::string line) {
        if (line.size() > kMaxLineBytes) line.resize(kMaxLineBytes);
        std::lock_guard lock(mutex_);
        if (lines_.size() == kMaxLines) {
            lines_.pop_front();
            ++lost_;
        }
        lines_.push_back(std::move(line));
    }
    // The lines kept, led by a note of how many older ones were let go.
    std::vector<std::string> lines() const {
        std::lock_guard lock(mutex_);
        return withNote();
    }
    std::vector<std::string> take() {
        std::lock_guard lock(mutex_);
        auto out = withNote();
        lines_.clear();
        lost_ = 0;
        return out;
    }

  private:
    std::vector<std::string> withNote() const {
        std::vector<std::string> out;
        out.reserve(lines_.size() + 1);
        if (lost_) out.push_back("(" + std::to_string(lost_) + " earlier lines were dropped)");
        out.insert(out.end(), lines_.begin(), lines_.end());
        return out;
    }
    mutable std::mutex mutex_;
    std::deque<std::string> lines_;
    std::uint64_t lost_ = 0;
};

}  // namespace supple::host
