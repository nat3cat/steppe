// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// The test controls of the stand-in libjack (fake_jack.cpp). The backend
// dlopens the same file, so both share one copy of its state.
#pragma once

#include <dlfcn.h>

#include <cstdint>
#include <stdexcept>
#include <string>

struct FakeJack {
    static constexpr const char* kPath = FAKE_JACK_PATH;

    void* handle = ::dlopen(kPath, RTLD_NOW | RTLD_LOCAL);

    template <class F>
    F fn(const char* name) const {
        auto f = reinterpret_cast<F>(::dlsym(handle, name));
        if (!f) throw std::runtime_error(std::string("fake libjack lacks ") + name);
        return f;
    }

    void (*setPeriod)(std::uint32_t) = fn<void (*)(std::uint32_t)>("fakejack_set_period");
    void (*setRate)(std::uint32_t) = fn<void (*)(std::uint32_t)>("fakejack_set_rate");
    // PipeWire's start-up: this rate until the first cycle (0: off).
    void (*setStaleRate)(std::uint32_t) = fn<void (*)(std::uint32_t)>("fakejack_set_stale_rate");
    void (*xrun)() = fn<void (*)()>("fakejack_xrun");
    void (*stall)(int) = fn<void (*)(int)>("fakejack_stall");
    void (*failOpen)(int) = fn<void (*)(int)>("fakejack_fail_open");
    void (*failCapture)(int) = fn<void (*)(int)>("fakejack_fail_capture");
    void (*setInput)(float) = fn<void (*)(float)>("fakejack_set_input");
    // How many capture ports the device has, and the only one with the input value (0: all).
    void (*capturePorts)(int) = fn<void (*)(int)>("fakejack_capture_ports");
    void (*inputPort)(int) = fn<void (*)(int)>("fakejack_input_port");
    // The audio ports' latencies (playback: out_*, capture: in_*); the
    // client hears of it as a graph change.
    void (*setLatency)(std::uint32_t, std::uint32_t) =
        fn<void (*)(std::uint32_t, std::uint32_t)>("fakejack_set_latency");
    void (*shutdown)() = fn<void (*)()>("fakejack_shutdown");
    int (*realtime)(int) = fn<int (*)(int)>("fakejack_realtime");
    int (*open)() = fn<int (*)()>("fakejack_open");
    std::uint64_t (*cycles)() = fn<std::uint64_t (*)()>("fakejack_cycles");
    std::uint32_t (*bufferSizeRequest)() = fn<std::uint32_t (*)()>("fakejack_buffer_size_request");
    int (*connections)() = fn<int (*)()>("fakejack_connections");
    void (*midi)(int, std::uint32_t, int, int,
                 int) = fn<void (*)(int, std::uint32_t, int, int, int)>("fakejack_midi");
    void (*midiRaw)(int, std::uint32_t, const unsigned char*, int) =
        fn<void (*)(int, std::uint32_t, const unsigned char*, int)>("fakejack_midi_raw");
    const char* (*latencyEnv)() = fn<const char* (*)()>("fakejack_latency_env");
    const char* (*rateEnv)() = fn<const char* (*)()>("fakejack_rate_env");
    const char* (*propsEnv)() = fn<const char* (*)()>("fakejack_props_env");
    float (*outputPeak)(const char*) = fn<float (*)(const char*)>("fakejack_output_peak");

    struct WrittenMidi {
        std::uint32_t port = 0, frame = 0;
        std::uint64_t cycle = 0;
        std::uint8_t size = 0, bytes[10]{};
    };
    unsigned (*midiWritten)() = fn<unsigned (*)()>("fakejack_midi_written");
    unsigned (*midiClears)() = fn<unsigned (*)()>("fakejack_midi_clears");
    void (*midiRead)(unsigned, void*) = fn<void (*)(unsigned, void*)>("fakejack_midi_read");
    // Another program's port came (1) or went (0).
    void (*topology)(int) = fn<void (*)(int)>("fakejack_topology");
    // A third MIDI capture port of a device: plugged in, or gone again.
    void (*midiDevice)(int) = fn<void (*)(int)>("fakejack_midi_device");
    // Every MIDI connection is taken by hand; the ports stay.
    void (*midiDisconnect)() = fn<void (*)()>("fakejack_midi_disconnect");
    void (*failMidiInput)(int) = fn<void (*)(int)>("fakejack_fail_midi_input");
    void (*midiFail)(int, int, int) = fn<void (*)(int, int, int)>("fakejack_midi_fail");

    // Back to a healthy server at 48 kHz with the given period.
    void reset(std::uint32_t period = 1024) {
        stall(0);
        failOpen(0);
        failCapture(0);
        midiFail(0, 0, 0);
        midiDevice(0);
        failMidiInput(0);
        setInput(0.0f);
        capturePorts(2);
        inputPort(0);
        setLatency(512, 0);
        setRate(48000);
        setStaleRate(0);
        setPeriod(period);
    }
};

inline FakeJack& fakeJack() {
    static FakeJack f;
    return f;
}
