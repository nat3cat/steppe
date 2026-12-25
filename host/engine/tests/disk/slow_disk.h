// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// A disk that stops when a test says so, and audio to play from it.
#pragma once

#include <doctest/doctest.h>
#include <supple/audio/audio_file.h>
#include <supple/engine/media_cache.h>
#include <supple/test/result.h>

#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <limits>
#include <memory>
#include <mutex>
#include <random>
#include <string>
#include <thread>
#include <utility>

#include "disk/disk_reader.h"
#include "engine_fixture.h"

namespace disk_audio {

inline constexpr std::int64_t kPage = 4096;

class SlowDisk {
  public:
    explicit SlowDisk(const std::string& name) : folder(name, true) {
        supple::engine::detail::DiskOptions disk;
        disk.pageFrames = kPage;
        disk.beforeRead = [this] {
            std::unique_lock lock(mutex_);
            opened_.wait(lock, [&] { return open_; });
            if (onRead) onRead();
        };
        reader = std::make_shared<supple::engine::detail::DiskReader>(std::move(disk));
    }
    ~SlowDisk() { open(true); }

    void open(bool isOpen) {
        std::lock_guard lock(mutex_);
        open_ = isOpen;
        opened_.notify_all();
    }
    // Until everything asked for is there.
    void settle() const {
        const auto give = std::chrono::steady_clock::now() + std::chrono::minutes(2);
        while (reader->stats().waiting > 0) {
            REQUIRE_MESSAGE(std::chrono::steady_clock::now() < give, "the disk never finished");
            std::this_thread::sleep_for(std::chrono::microseconds(100));
        }
    }

    // A cache that plays everything from this disk, and one that holds it.
    supple::engine::MediaCacheOptions streamed() const {
        return {.streamAbove = 0, .folder = folder.path / "cache", .reader = reader};
    }
    static supple::engine::MediaCacheOptions held() {
        return {.streamAbove = std::numeric_limits<std::int64_t>::max()};
    }

    engine_fixture::ProcessTempDir folder;
    std::shared_ptr<supple::engine::detail::DiskReader> reader;
    std::function<void()> onRead;  // on a disk thread, before each page; set before any is read

  private:
    std::mutex mutex_;
    std::condition_variable opened_;
    bool open_ = true;
};

inline supple::audio::AudioData noise(double seconds, std::size_t channels, unsigned seed,
                                      double rate = 48000) {
    supple::audio::AudioData data;
    data.sampleRate = rate;
    std::minstd_rand random(seed);
    data.channels.assign(channels, std::vector<float>(static_cast<std::size_t>(seconds * rate)));
    for (auto& channel : data.channels)
        for (float& sample : channel)
            sample = (static_cast<float>(random() % 65536) - 32768.f) / 65536.f;
    return data;
}

}  // namespace disk_audio
