// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "supple/engine/dummy_backend.h"

#include <algorithm>
#include <chrono>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include "supple/base/sleep.h"
#include "supple/base/thread.h"

namespace supple::engine {

DummyBackend::DummyBackend(Options options) : options_(options) {}

DummyBackend::~DummyBackend() {
    dismissUsers();
    stop();
}

void DummyBackend::requestRestart(std::string reason) {
    restartReason_ = std::move(reason);
    restartNeeded_.store(true);
    if (wake_) wake_->notify();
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
    midi().open();
    MidiPorts midiInputs, midiOutputs;
    if (config.midiInputs) midiInputs.names = options_.midiPorts;
    if (config.midiOutputs) midiOutputs.names = options_.midiOutputPorts;
    midiCapture_.clear();
    if (!midiOutputs.names.empty()) midiCapture_.reserve(options_.midiCaptureEvents);
    midi().publish(std::move(midiInputs), std::move(midiOutputs));
    midiEvents_.reserve(kMaxMidiInputEvents);
    syncEvents_.reserve(kMaxSyncMidiEvents);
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
            finish();
        });
    }
    return okStatus();
}

void DummyBackend::stop() {
    const bool wasRunning = running_.exchange(false);
    if (thread_.joinable()) {
        thread_.join();
    } else if (wasRunning && callback_) {
        finish();  // Manual: the caller is the audio thread
    }
}

// The callback may still write MIDI: note releases, a last Stop.
void DummyBackend::finish() {
    midi().begin(1);
    midi().block(0, 1);
    if (options_.otherMidiOutput) options_.otherMidiOutput(midi());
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
    midi().begin(config_.blockSize);
    if (config_.midiInputs) acceptMidi();
    midi().block(0, config_.blockSize);
    if (options_.otherMidiOutput) options_.otherMidiOutput(midi());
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

void DummyBackend::acceptMidi() {
    midiEvents_.clear();
    syncEvents_.clear();
    if (options_.midi) options_.midi(midiEvents_, config_.blockSize, inputFrame_);
    if (options_.sync) options_.sync(syncEvents_, config_.blockSize, inputFrame_);
    for (const auto& e : midiEvents_) midi().accept(e.port, e.frame, e.bytes, e.size);
    for (const auto& e : syncEvents_) midi().accept(e.port, e.frame, e.bytes.data(), e.size);
}

void DummyBackend::captureMidi() {
    for (const auto& event : midi().end()) {
        if (midiCapture_.size() == midiCapture_.capacity())
            midi().lostOutput(event.port);
        else
            midiCapture_.push_back({inputFrame_ + event.frame, event});
    }
}

std::vector<std::int64_t> DummyBackend::midiOutputLatency() const {
    auto result = options_.midiOutputLatency;
    result.resize(midi().outputs().names.size());
    return result;
}

}  // namespace supple::engine
