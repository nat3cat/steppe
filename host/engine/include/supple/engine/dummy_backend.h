// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// A backend without a device, for tests and tools.
#pragma once

#include <array>
#include <atomic>
#include <cstdint>
#include <functional>
#include <span>
#include <string>
#include <thread>
#include <vector>

#include "supple/audio/audio_file.h"
#include "supple/engine/backend.h"

namespace supple::engine {

// No device. `Manual` runs cycles on the caller's thread (deterministic
// tests); `Thread` runs them on its own thread, paced like a device or free.
// Either can capture the output.
class DummyBackend : public Backend {
  public:
    enum class Mode { Manual, Thread };
    struct Options {
        Mode mode = Mode::Manual;
        bool paced = false;              // Thread mode: sleep one block period per cycle
        std::int64_t captureFrames = 0;  // frames of output to keep
        // Tests: the rate start() grants, as a device may, instead of the
        // one requested (0: the requested rate).
        double grantedRate = 0;
        // Tests: fills the input channels before each cycle (on the audio
        // thread; `frame` counts input frames since start). Null: silence.
        std::function<void(float* const* in, std::uint32_t channels, std::uint32_t frames,
                           std::int64_t frame)>
            input;
        // Tests: MIDI input ports and the events of each cycle (appended to
        // `events`, frames within the cycle; `frame` as for `input`).
        std::vector<std::string> midiOutputPorts;
        std::vector<std::int64_t> midiOutputLatency;
        // Captured events use absolute frames since start. Fixed capacity
        // chosen before start; overflow counts as output drops.
        std::size_t midiCaptureEvents = 65536;
        std::vector<std::string> midiPorts;
        std::function<void(std::vector<MidiInputEvent>& events, std::uint32_t frames,
                           std::int64_t frame)>
            midi;
        // Tests: the sync messages of each cycle (ADR-0071), likewise.
        std::function<void(std::vector<SyncMidiEvent>& events, std::uint32_t frames,
                           std::int64_t frame)>
            sync;
    };
    explicit DummyBackend(Options options);
    ~DummyBackend() override;

    Status start(const BackendConfig& config, Callback callback) override;
    void stop() override;
    BackendConfig config() const override { return config_; }
    std::string name() const override { return "dummy"; }
    bool ownsThread() const override { return options_.mode == Mode::Thread; }
    Status prepareLiveThread(std::thread::native_handle_type) override { return okStatus(); }
    ThreadPolicy callbackPolicy() override;  // Thread mode: its thread's
    std::span<const MidiInputEvent> midiInput() const override { return midi_; }
    std::span<const SyncMidiEvent> syncMidi() const override { return sync_; }
    std::uint64_t midiDropped() const override {
        return midiDropped_.load(std::memory_order_relaxed);
    }
    std::vector<std::string> midiPorts() const override { return options_.midiPorts; }

    bool writeMidi(const MidiOutputEvent& event) SUPPLE_RT override {
        return midiOutput_.write(event);
    }
    std::size_t midiOutputUsed() const SUPPLE_RT override { return midiOutput_.size(); }
    std::vector<std::string> midiOutputPorts() const override;
    std::vector<std::int64_t> midiOutputLatency() const override;
    std::uint64_t midiOutDropped() const override { return midiOutput_.dropped(); }
    std::uint64_t midiOutAsyncDropped(std::size_t port) const override {
        return port < 16 ? midiAsyncDrops_[port].load() : 0;
    }
    struct CapturedMidi {
        std::int64_t frame = 0;
        MidiOutputEvent event;
    };
    std::span<const CapturedMidi> midiCapture() const { return midiCapture_; }  // after run/stop

    void run(std::int64_t cycles);  // Manual mode: run cycles now, on this thread
    std::int64_t cycles() const { return cycles_.load(); }
    // Tests: the device changed, as a backend reports it (status() asks for
    // a restart until the next start()); the next `n` starts fail, as a
    // device that will not open; the rate later starts grant.
    void requestRestart(std::string reason);
    void failStarts(int n) { failStarts_ = n; }
    // Tests: runs at each start(), before it opens (a device slow to answer:
    // the test moves its clock there).
    void onStart(std::function<void()> hook) { onStart_ = std::move(hook); }
    void grantRate(double rate) { options_.grantedRate = rate; }
    BackendStatus status() const override;
    // Every output channel; read after stop() / run().
    const audio::AudioData& capture() const { return capture_; }

  private:
    detail::MidiOutputCycle midiOutput_;
    std::vector<CapturedMidi> midiCapture_;
    void captureMidi();  // this callback's MIDI output, into midiCapture_
    std::array<std::atomic<std::uint64_t>, 16> midiAsyncDrops_{};
    std::vector<MidiInputEvent> midi_, midiScratch_;  // this cycle's (preallocated)
    std::vector<SyncMidiEvent> sync_, syncScratch_;   // likewise
    std::atomic<std::uint64_t> midiDropped_{0};
    void cycle();
    void finishMidi();
    Options options_;
    BackendConfig config_;
    Callback callback_;
    std::atomic<bool> restartNeeded_{false};
    std::string restartReason_;
    int failStarts_ = 0;
    std::function<void()> onStart_;
    std::thread thread_;
    std::atomic<bool> running_{false};
    std::atomic<std::int64_t> cycles_{0};
    std::vector<std::vector<float>> outputs_;  // config.outputs channels
    std::vector<float*> outPtrs_;
    std::vector<std::vector<float>> inputs_;
    std::vector<float*> inPtrs_;
    std::int64_t inputFrame_ = 0;
    audio::AudioData capture_;
    std::int64_t captured_ = 0;
};

}  // namespace supple::engine
