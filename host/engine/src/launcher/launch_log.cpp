// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "launcher/launch_log.h"

#include <algorithm>
#include <tuple>
#include <utility>

namespace supple::engine::detail {

void LaunchLog::add(const LaunchLogEntry& entry, const Meta& meta) {
    entries_.push_back(entry);
    metas_.push_back(meta);
    if (meta.slot < 0) metas_.back().tempo = {entry.epoch, retimesTo(entry.epoch)};
}

void LaunchLog::sort(std::size_t sorted) {
    const auto key = [](const LaunchLogEntry& e, const Meta& m) {
        return std::tuple{e.epoch, e.runningFrame, !m.isReturn};
    };
    const auto at = [&](std::size_t i) { return key(entries_[i], metas_[i]); };
    std::size_t first = std::max<std::size_t>(sorted, 1);
    while (first < size() && at(first - 1) <= at(first)) ++first;
    if (first >= size()) return;

    // Only the part of the sorted entries that a late one overtakes.
    auto earliest = at(first);
    for (auto i = first + 1; i < size(); ++i) earliest = std::min(earliest, at(i));
    while (first && earliest < at(first - 1)) --first;
    std::vector<std::pair<LaunchLogEntry, Meta>> tail;
    tail.reserve(size() - first);
    for (auto i = first; i < size(); ++i) tail.emplace_back(entries_[i], metas_[i]);
    std::stable_sort(tail.begin(), tail.end(), [&](const auto& a, const auto& b) {
        return key(a.first, a.second) < key(b.first, b.second);
    });
    for (const auto& [e, m] : tail) {
        entries_[first] = e;
        metas_[first++] = m;
    }
}

void LaunchLog::erase(std::size_t i) {
    entries_.erase(entries_.begin() + static_cast<std::ptrdiff_t>(i));
    metas_.erase(metas_.begin() + static_cast<std::ptrdiff_t>(i));
}

void LaunchLog::songMovedBack(std::uint64_t epoch, std::int64_t by) {
    for (LaunchLogEntry& e : entries_)
        if (e.epoch == epoch) e.songFrame -= by;
}

std::size_t LaunchLog::retimesTo(std::uint64_t epoch) const {
    const auto later = std::ranges::upper_bound(retimes_, epoch, {},
                                                [](const auto& retime) { return retime->epoch; });
    return static_cast<std::size_t>(later - retimes_.begin());
}

LaunchLogEntry LaunchLog::playedIn(std::uint64_t epoch, std::size_t i, std::size_t retimes) const {
    LaunchLogEntry e = entries_[i];
    LaunchTempo tempo = metas_[i].tempo;
    followTempos(LaunchRetimes(retimes_).first(std::min(retimes, retimes_.size())), epoch, e.clip,
                 e.anchorSample, e.anchorBeat, tempo);
    return e;
}

double LaunchLog::shiftIn(std::uint64_t epoch, std::size_t i) const {
    LaunchLogEntry e = entries_[i];
    LaunchTempo tempo = metas_[i].tempo;
    followTempos(retimes_, epoch, {}, e.anchorSample, e.anchorBeat, tempo);
    return tempo.shift;
}

void LaunchLog::settleSlot(int slot, std::uint64_t generation) {
    for (Meta& m : metas_)
        if (m.slot == slot && m.generation == generation) m.settled = true;
}

std::map<model::Id, std::size_t> LaunchLog::newestBefore(std::uint64_t epoch,
                                                         std::int64_t song) const {
    std::map<model::Id, std::size_t> out;
    for (std::size_t i = 0; i < size(); ++i) {
        const LaunchLogEntry& e = entries_[i];
        if (e.epoch < epoch || (e.epoch == epoch && e.songFrame < song)) out[e.track] = i;
    }
    return out;
}

std::map<model::Id, std::size_t> LaunchLog::newest() const {
    std::map<model::Id, std::size_t> out;
    for (std::size_t i = 0; i < size(); ++i) out[entries_[i].track] = i;
    return out;
}

}  // namespace supple::engine::detail
