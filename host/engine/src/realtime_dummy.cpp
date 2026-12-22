// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// The dummy audio backend (supple/engine/realtime.h).
#include "supple/engine/dummy_backend.h"

#include <algorithm>
#include <chrono>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include "midi_message.h"
#include "supple/base/sleep.h"
#include "supple/base/thread.h"
#include "time_sort.h"

namespace supple::engine {

// --- dummy backend -----------------------------------------------------------------

DummyBackend::DummyBackend(Options options) : options_(options) {}

DummyBackend::~DummyBackend() { stop(); }

void DummyBackend::requestRestart(std::string reason) {
    restartReason_ = std::move(reason);
    restartNeeded_.store(true);
}

BackendStatus DummyBackend::status() const {
    BackendStatus s{config_.blockSize, 0, 0, 0, false, {}};
    s.restartNeeded = restartNeeded_.load();
    if (s.restartNeeded) s.restartReason = restartReason_;
    return s;
}

Status DummyBackend::start(const BackendConfig& config, Callback callback) {
    if (running_)
        return Error("backend.running", "the backend is already running", {},
                     "stop this backend before starting it again or changing its configuration");
    if (onStart_) onStart_();
    if (failStarts_ > 0) {
        --failStarts_;
        return Error("backend.open", "the dummy device did not open (a test's failStarts)", {},
                     "a test asked for it; start again");
    }
    restartNeeded_.store(false);
    config_ = config;
    if (options_.grantedRate > 0) config_.sampleRate = options_.grantedRate;
    callback_ = std::move(callback);
    outputs_.assign(config.outputs, std::vector<float>(config.blockSize, 0.0f));
    outPtrs_.clear();
    for (auto& c : outputs_) outPtrs_.push_back(c.data());
    inputs_.assign(config.inputs, std::vector<float>(config.blockSize, 0.0f));
    inPtrs_.clear();
    for (auto& c : inputs_) inPtrs_.push_back(c.data());
    inputFrame_ = 0;
    midiOutput_.reset();
    midiCapture_.clear();
    for (auto& drop : midiAsyncDrops_) drop.store(0);
    if (config.midiOutputs && !options_.midiOutputPorts.empty())
        midiCapture_.reserve(options_.midiCaptureEvents);
    midi_.clear();
    midi_.reserve(kMaxMidiInputEvents);
    midiScratch_.resize(kMaxMidiInputEvents);
    sync_.clear();
    sync_.reserve(kMaxSyncMidiEvents);
    syncScratch_.resize(kMaxSyncMidiEvents);
    midiDropped_.store(0, std::memory_order_relaxed);
    capture_.sampleRate = config.sampleRate;
    capture_.channels.assign(
        config.outputs, std::vector<float>(static_cast<std::size_t>(options_.captureFrames), 0.0f));
    captured_ = 0;
    cycles_ = 0;
    running_ = true;
    if (options_.mode == Mode::Thread) {
        thread_ = std::thread([this] {
            nameThread("audio-dummy");
            const auto period =
                std::chrono::duration<double>(config_.blockSize / config_.sampleRate);
            auto next = std::chrono::steady_clock::now();
            while (running_.load()) {
                cycle();
                if (options_.paced) {
                    next += std::chrono::duration_cast<std::chrono::steady_clock::duration>(period);
                    supple::sleepUntil(next);
                }
            }
            finishMidi();  // the final callback (Backend::stop contract)
        });
    }
    return okStatus();
}

void DummyBackend::stop() {
    const bool wasRunning = running_.exchange(false);
    if (thread_.joinable()) {
        thread_.join();
    } else if (wasRunning && callback_) {
        finishMidi();  // Manual: the caller is the audio thread
    }
}

// The final callback may still write MIDI (note releases, a sync runtime's
// farewell): one frame, captured.
void DummyBackend::finishMidi() {
    midiOutput_.begin(1, config_.midiOutputs ? options_.midiOutputPorts.size() : 0);
    callback_(nullptr, outPtrs_.data(), 0);
    captureMidi();
}

ThreadPolicy DummyBackend::callbackPolicy() {
    return thread_.joinable() ? threadPolicy(thread_.native_handle()) : ThreadPolicy{};
}

void DummyBackend::run(std::int64_t n) {
    for (std::int64_t i = 0; i < n && running_; ++i) cycle();
}

void DummyBackend::cycle() {
    float* const* out = outPtrs_.data();
    if (options_.input && !inPtrs_.empty())
        options_.input(inPtrs_.data(), config_.inputs, config_.blockSize, inputFrame_);
    midi_.clear();
    if (options_.midi && config_.midiInputs) {
        options_.midi(midi_, config_.blockSize, inputFrame_);
        std::size_t keep = 0;
        for (auto& event : midi_) {
            if (!config_.blockSize || !detail::validMidiInput(event) ||
                keep == kMaxMidiInputEvents) {
                midiDropped_.fetch_add(1, std::memory_order_relaxed);
                continue;
            }
            event.frame = std::min<std::uint32_t>(event.frame, config_.blockSize - 1);
            midi_[keep++] = event;
        }
        midi_.resize(keep);
        detail::stableFrameSort(std::span<MidiInputEvent>(midi_),
                                std::span<MidiInputEvent>(midiScratch_));
    }
    sync_.clear();
    if (options_.sync && config_.midiInputs) {
        options_.sync(sync_, config_.blockSize, inputFrame_);
        std::size_t keep = 0;
        for (auto& event : sync_) {
            if (!config_.blockSize || !detail::validSyncMidi(event) || keep == kMaxSyncMidiEvents) {
                midiDropped_.fetch_add(1, std::memory_order_relaxed);
                continue;
            }
            event.frame = std::min<std::uint32_t>(event.frame, config_.blockSize - 1);
            sync_[keep++] = event;
        }
        sync_.resize(keep);
        detail::stableFrameSort(std::span<SyncMidiEvent>(sync_),
                                std::span<SyncMidiEvent>(syncScratch_));
    }
    midiOutput_.begin(config_.blockSize, config_.midiOutputs ? options_.midiOutputPorts.size() : 0);
    callback_(inPtrs_.empty() ? nullptr : inPtrs_.data(), out, config_.blockSize);
    captureMidi();
    inputFrame_ += config_.blockSize;
    const auto room = std::min<std::int64_t>(config_.blockSize, options_.captureFrames - captured_);
    if (room > 0) {
        for (std::size_t c = 0; c < outputs_.size(); ++c)
            std::copy_n(outputs_[c].begin(), room, capture_.channels[c].begin() + captured_);
        captured_ += room;
    }
    cycles_.fetch_add(1);
}

void DummyBackend::captureMidi() {
    for (const auto& event : midiOutput_.sorted()) {
        if (midiCapture_.size() == midiCapture_.capacity()) {
            midiOutput_.drop();
            midiAsyncDrops_[event.port].fetch_add(1);
        } else
            midiCapture_.push_back({inputFrame_ + event.frame, event});
    }
}

std::vector<std::string> DummyBackend::midiOutputPorts() const {
    return config_.midiOutputs ? options_.midiOutputPorts : std::vector<std::string>{};
}
std::vector<std::int64_t> DummyBackend::midiOutputLatency() const {
    auto result = options_.midiOutputLatency;
    result.resize(midiOutputPorts().size());
    return result;
}

}  // namespace supple::engine
