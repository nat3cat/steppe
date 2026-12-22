// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// How the renderer hands rendered blocks to the device callback.
#pragma once

#include <algorithm>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <vector>

#include "buffer_pool.h"
#include "supple/base/rt.h"

namespace supple::engine::detail {

// One render block of a signal (the master's, or a frontier edge's tap),
// tagged with the transport epoch it belongs to (ADR-0012, ADR-0014).
struct Chunk {
    std::uint64_t epoch = 0;
    std::int64_t start = 0;   // plan (timeline) sample of the first frame
    std::int64_t stream = 0;  // frames rendered in this epoch before it (ADR-0015)
    std::uint32_t frames = 0;
    std::vector<float> l, r;
    // The root ring only: device output channels 3 and up (ADR-0056).
    std::vector<std::vector<float>> extra;
    std::vector<double> timeline, rates;  // root ring only, per consumed boundary
    std::uint32_t width() const SUPPLE_RT { return 2 + static_cast<std::uint32_t>(extra.size()); }
    float* channel(std::uint32_t c) SUPPLE_RT {
        return c == 0 ? l.data() : c == 1 ? r.data() : extra[c - 2].data();
    }
    const float* channel(std::uint32_t c) const SUPPLE_RT {
        return c == 0 ? l.data() : c == 1 ? r.data() : extra[c - 2].data();
    }
};

// ChunkRings constructed in this process (route E stage 1 counts them).
std::uint64_t chunkRingAllocations();
void countChunkRing();

// Single producer (the renderer), single consumer (the audio callback).
struct ChunkRing {
    std::vector<Chunk> chunks;
    std::size_t mask = 0;
    alignas(64) std::atomic<std::size_t> write{0};
    alignas(64) std::atomic<std::size_t> read{0};

    // `channels`: 2, or the device's outputs for the root ring.
    ChunkRing(std::size_t capacity, std::uint32_t frames, bool metadata = false,
              std::uint32_t channels = 2) {
        countChunkRing();
        chunks.resize(std::bit_ceil(std::max<std::size_t>(capacity, 4)));
        mask = chunks.size() - 1;
        for (Chunk& c : chunks) {
            c.l.assign(frames, 0.0f);
            c.r.assign(frames, 0.0f);
            c.extra.assign(channels > 2 ? channels - 2 : 0, std::vector<float>(frames, 0.0f));
            if (metadata) {
                c.timeline.resize(frames + 1);
                c.rates.resize(frames + 1, 1.);
            }
        }
    }
    // A frontier or record ring of this shape (route E stage 1): stereo, no
    // metadata, `capacity` chunks rounded up as the constructor does.
    bool fits(std::size_t capacity, std::uint32_t frames) const {
        return chunks.size() == std::bit_ceil(std::max<std::size_t>(capacity, 4)) &&
               chunks.front().l.size() == frames && chunks.front().extra.empty() &&
               chunks.front().timeline.empty();
    }
    // Main thread, while no executor can reach the ring: empty again. Old
    // chunk contents stay; the producer writes every field of a chunk before
    // it publishes it, and the consumer reads only published ones.
    void restart() {
        write.store(0, std::memory_order_relaxed);
        read.store(0, std::memory_order_relaxed);
    }
    // Producer: the next free chunk, or null when the ring is full.
    Chunk* slot() {
        const std::size_t w = write.load(std::memory_order_relaxed);
        return w - read.load(std::memory_order_acquire) > mask ? nullptr : &chunks[w & mask];
    }
    void publish() {
        write.store(write.load(std::memory_order_relaxed) + 1, std::memory_order_release);
    }
    // Consumer.
    const Chunk* front() const SUPPLE_RT {
        const std::size_t r = read.load(std::memory_order_relaxed);
        return r == write.load(std::memory_order_acquire) ? nullptr : &chunks[r & mask];
    }
    void pop() SUPPLE_RT {
        read.store(read.load(std::memory_order_relaxed) + 1, std::memory_order_release);
    }
    // Consumer: drops the chunks of epochs before `e` (flushed by a seek).
    void dropBefore(std::uint64_t e) SUPPLE_RT {
        while (const Chunk* c = front()) {
            if (c->epoch >= e) break;
            pop();
        }
    }
    // Consumer: frames [stream, stream + n) of epoch `e` into l/r, dropping
    // older chunks; frames not rendered yet are zero. Returns the frames
    // found. Stream positions only grow, so a loop wrap needs nothing here.
    std::uint32_t pullAt(std::uint64_t e, std::int64_t stream, float* l, float* r,
                         std::uint32_t n) SUPPLE_RT {
        std::uint32_t found = 0;
        for (std::uint32_t done = 0; done < n;) {
            const Chunk* c = front();
            if (c && (c->epoch < e || (c->epoch == e && c->stream + c->frames <= stream + done))) {
                pop();  // flushed, or behind the play position
                continue;
            }
            if (!c || c->epoch != e || c->stream > stream + done) {
                std::fill_n(l + done, n - done, 0.0f);
                std::fill_n(r + done, n - done, 0.0f);
                break;
            }
            const auto at = static_cast<std::uint32_t>(stream + done - c->stream);
            const std::uint32_t take = std::min(n - done, c->frames - at);
            std::copy_n(c->l.begin() + at, take, l + done);
            std::copy_n(c->r.begin() + at, take, r + done);
            done += take;
            found += take;
            if (at + take == c->frames) pop();
        }
        return found;
    }
};

}  // namespace supple::engine::detail
