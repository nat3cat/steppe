// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// The launches the executors applied and the returns to the arrangement, in
// playing order, each with what decides whether it was heard. Main thread.
#pragma once

#include <cstddef>
#include <cstdint>
#include <map>
#include <memory>
#include <vector>

#include "supple/engine/launch.h"
#include "supple/model/objects.h"
#include "supple/time/timeline.h"

namespace supple::engine::detail {

class LaunchLog {
  public:
    struct Meta {
        // A return to the arrangement, acked by an executor that adopted a plan
        // without the track's clip (carryLaunch) or logged by the main thread.
        bool isReturn = false;
        // Its switch frame as heard: its ack's key, or a return's frame plus the
        // channel's shift.
        std::int64_t key = 0;
        bool settled = false;  // judged heard: never judged again
        // The slot and generation it applied, whose verdict judges it (none: a
        // return).
        int slot = -1;
        std::uint64_t generation = 0;
    };

    const std::vector<LaunchLogEntry>& entries() const { return entries_; }
    std::size_t size() const { return entries_.size(); }
    bool empty() const { return entries_.empty(); }
    const LaunchLogEntry& operator[](std::size_t i) const { return entries_[i]; }
    const Meta& meta(std::size_t i) const { return metas_[i]; }

    // At the end: call sort() with the size before the first one added.
    void add(const LaunchLogEntry& entry, const Meta& meta);
    // By epoch and frame. At a shared frame a return sorts first, since a
    // launch there was applied after the adoption; other ties keep their order.
    void sort(std::size_t sorted);
    void erase(std::size_t i);
    void settle(std::size_t i) { metas_[i].settled = true; }
    // The song's running count in `epoch` is `by` less from now on.
    void songMovedBack(std::uint64_t epoch, std::int64_t by);
    // From `epoch` on the song has the tempo of `map` at `rate`, and stayed on its beat there.
    void retimed(std::uint64_t epoch, std::shared_ptr<const time::TimeMap> map, double rate);
    void notRetimed() { retimed_.pop_back(); }  // takes the last one back
    // Entry `i` as `epoch`, its own or a later one, plays it: on the anchor's beat, whose sample a
    // new tempo has moved.
    LaunchLogEntry playedIn(std::uint64_t epoch, std::size_t i) const;
    // The entries of the launch slot `slot` held in `generation`: heard.
    void settleSlot(int slot, std::uint64_t generation);

    // Each track's newest entry that switched before song frame `song` of
    // `epoch`; and of all.
    std::map<model::Id, std::size_t> newestBefore(std::uint64_t epoch, std::int64_t song) const;
    std::map<model::Id, std::size_t> newest() const;

  private:
    std::vector<LaunchLogEntry> entries_;
    std::vector<Meta> metas_;  // beside each entry
    struct Retimed {
        std::uint64_t epoch = 0;
        std::shared_ptr<const time::TimeMap> map;
        double rate = 0;
    };
    std::vector<Retimed> retimed_;  // by epoch
};

}  // namespace supple::engine::detail
