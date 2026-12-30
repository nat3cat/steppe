// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// What the tests see of the media cache and of audio read from the disk.
#pragma once

#include <doctest/doctest.h>

#include <cstddef>
#include <memory>

#include "disk/disk_reader.h"
#include "supple/engine/media_cache.h"

namespace supple::engine {

struct MediaCacheTestAccess {
    // What a cache made without options has.
    static MediaCacheOptions& defaults() { return MediaCache::defaults(); }
    static std::weak_ptr<const audio::AudioData> decoded(const MediaCache& cache) {
        REQUIRE(cache.decoded_.size() == 1);
        return cache.decoded_.begin()->second;
    }
    // Those that something still has.
    static std::vector<std::weak_ptr<const audio::AudioData>> allDecoded(const MediaCache& cache) {
        std::vector<std::weak_ptr<const audio::AudioData>> out;
        for (const auto& entry : cache.decoded_)
            if (!entry.second.expired()) out.push_back(entry.second);
        return out;
    }
    static std::size_t decodedEntries(const MediaCache& cache) { return cache.decoded_.size(); }
};

}  // namespace supple::engine

namespace disk_audio {

// Pages of a few blocks, and room for a few of them: what an executor plays comes
// and goes all the time.
inline supple::engine::detail::DiskOptions tinyPages() {
    supple::engine::detail::DiskOptions options;
    options.pageFrames = 512;
    options.budget = std::size_t{1} << 16;
    options.patient = true;
    return options;
}

}  // namespace disk_audio
