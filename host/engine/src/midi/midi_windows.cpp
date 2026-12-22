// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// WinMM input and output.
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

// These need the Windows base types above.
#include <avrt.h>
#include <mmsystem.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <memory>
#include <string>
#include <string_view>
#include "midi/midi_input.h"
#include "midi/midi_output.h"
namespace supple::engine::detail {
namespace {

class PerformanceClock {
  public:
    PerformanceClock() {
        LARGE_INTEGER frequency;
        QueryPerformanceFrequency(&frequency);
        frequency_ = static_cast<double>(frequency.QuadPart);
    }
    double now() const SUPPLE_RT {
        LARGE_INTEGER ticks;
        QueryPerformanceCounter(&ticks);
        return static_cast<double>(ticks.QuadPart) / frequency_;
    }

  private:
    double frequency_;
};

// The devices of one direction as they were at the start. Caps: MIDIINCAPSW or MIDIOUTCAPSW.
template <class Caps>
class Devices {
  public:
    using Count = UINT(WINAPI*)();
    using GetCaps = MMRESULT(WINAPI*)(UINT_PTR, Caps*, UINT);
    Devices(Count count, GetCaps getCaps) : countNow_(count), getCaps_(getCaps) {}

    void read() {
        count_ = countNow_();
        for (unsigned i = 0; i < used(); ++i) devices_[i] = ask(i);
    }
    unsigned used() const { return std::min<unsigned>(count_, BackendMidi::kMaxPorts); }
    MMRESULT error(unsigned i) const { return devices_[i].error; }
    // What the system calls device `i`, or `kind` and its number.
    std::string name(unsigned i, const char* kind) const {
        const wchar_t* wide = devices_[i].caps.szPname;
        std::string text;
        if (const int size =
                WideCharToMultiByte(CP_UTF8, 0, wide, -1, nullptr, 0, nullptr, nullptr);
            size > 1) {
            text.resize(static_cast<std::size_t>(size));
            WideCharToMultiByte(CP_UTF8, 0, wide, -1, text.data(), size, nullptr, nullptr);
            text.pop_back();  // the terminator
        }
        return text.empty() ? std::string(kind) + " " + std::to_string(i + 1) : text;
    }
    bool changed() const {
        if (countNow_() != count_) return true;
        for (unsigned i = 0; i < used(); ++i) {
            const Device now = ask(i);
            const Device& then = devices_[i];
            if (now.error != then.error || now.caps.wMid != then.caps.wMid ||
                now.caps.wPid != then.caps.wPid ||
                std::wstring_view(now.caps.szPname) != then.caps.szPname)
                return true;
        }
        return false;
    }

  private:
    struct Device {
        Caps caps{};
        MMRESULT error = MMSYSERR_NOERROR;
    };
    Device ask(unsigned i) const {
        Device device;
        device.error = getCaps_(i, &device.caps, sizeof(device.caps));
        return device;
    }
    Count countNow_;
    GetCaps getCaps_;
    unsigned count_ = 0;
    std::array<Device, BackendMidi::kMaxPorts> devices_{};
};

class WinMidiSource final : public MidiSource {
  public:
    ~WinMidiSource() override { stop(); }

    Status start(MidiInputQueues& queues, MidiPorts& ports) override {
        stop();
        queues_ = &queues;
        devices_.read();
        for (unsigned i = 0; i < devices_.used(); ++i) {
            Port& port = ports_[i];
            port.index = static_cast<unsigned>(ports.names.size());
            auto name = devices_.name(i, "MIDI input");
            if (const auto error = open(port, i)) {
                close(port);
                queues.discard(port.index);
                ports.warnings.push_back({std::move(name), error, "WinMM MIDI input setup failed"});
            } else {
                ports.names.push_back(std::move(name));
            }
        }
        return okStatus();
    }
    void stop() override {
        for (auto& port : ports_) close(port);
        queues_ = nullptr;
    }
    double now() const SUPPLE_RT override { return clock_.now(); }
    // Also gives the SysEx buffers back to the driver, which receive() must not do.
    bool changed() override {
        bool changed = devices_.changed();
        for (Port& port : ports_)
            for (auto& buffer : port.buffers)
                if (port.handle && !port.recycleFailed &&
                    buffer.returned.exchange(false, std::memory_order_acq_rel))
                    port.recycleFailed = midiInAddBuffer(port.handle, &buffer.header,
                                                         sizeof(MIDIHDR)) != MMSYSERR_NOERROR;
        for (const Port& port : ports_) changed = changed || port.recycleFailed;
        return changed;
    }

  private:
    struct SysExBuffer {
        MIDIHDR header{};
        std::array<char, 256> bytes{};
        std::atomic<bool> returned{false};
        bool prepared = false;
    };
    struct Port {
        WinMidiSource* owner = nullptr;
        HMIDIIN handle = nullptr;
        unsigned index = 0;
        double anchor = 0;  // when the device was started, from which WinMM counts
        std::array<SysExBuffer, 2> buffers;
        bool recycleFailed = false;
    };

    static void CALLBACK receive(HMIDIIN, UINT message, DWORD_PTR context, DWORD_PTR data,
                                 DWORD_PTR stamp) SUPPLE_RT {
        auto& port = *reinterpret_cast<Port*>(context);
        MidiInputQueues& queues = *port.owner->queues_;
        const auto seconds = [&]() SUPPLE_RT {
            return winMidiSeconds(static_cast<std::uint32_t>(stamp), port.anchor,
                                  port.owner->now());
        };
        if (message == MIM_DATA || message == MIM_MOREDATA) {
            queues.pushShort(port.index, seconds(), static_cast<std::uint32_t>(data));
        } else if (message == MIM_LONGDATA || message == MIM_LONGERROR) {
            const auto* header = reinterpret_cast<const MIDIHDR*>(data);
            const auto* bytes = reinterpret_cast<const std::uint8_t*>(header->lpData);
            const auto size = static_cast<std::size_t>(header->dwBytesRecorded);
            // A SysEx longer than the buffer comes in parts. Only a full frame of timecode is of
            // use, and it comes whole.
            if (message == MIM_LONGERROR && size)
                queues.lost();
            else if (syncMidiSize(bytes, size))
                queues.push(port.index, seconds(), bytes, size);
            for (auto& buffer : port.buffers)
                if (&buffer.header == header)
                    buffer.returned.store(true, std::memory_order_release);
        } else if (message == MIM_ERROR) {
            queues.lost();
        }
    }

    MMRESULT open(Port& port, unsigned device) {
        port.owner = this;
        port.recycleFailed = false;
        if (const auto error = devices_.error(device)) return error;
        if (const auto error =
                midiInOpen(&port.handle, device, reinterpret_cast<DWORD_PTR>(&receive),
                           reinterpret_cast<DWORD_PTR>(&port), CALLBACK_FUNCTION | MIDI_IO_STATUS))
            return error;
        for (auto& buffer : port.buffers) {
            buffer.returned.store(false);
            buffer.header = {};
            buffer.header.lpData = buffer.bytes.data();
            buffer.header.dwBufferLength = static_cast<DWORD>(buffer.bytes.size());
            if (const auto error =
                    midiInPrepareHeader(port.handle, &buffer.header, sizeof(MIDIHDR)))
                return error;
            buffer.prepared = true;
            if (const auto error = midiInAddBuffer(port.handle, &buffer.header, sizeof(MIDIHDR)))
                return error;
        }
        port.anchor = now();
        return midiInStart(port.handle);
    }
    static void close(Port& port) {
        if (!port.handle) return;
        midiInStop(port.handle);
        midiInReset(port.handle);
        for (auto& buffer : port.buffers) {
            if (buffer.prepared)
                midiInUnprepareHeader(port.handle, &buffer.header, sizeof(MIDIHDR));
            buffer.prepared = false;
        }
        midiInClose(port.handle);
        port.handle = nullptr;
    }

    PerformanceClock clock_;
    Devices<MIDIINCAPSW> devices_{&midiInGetNumDevs, &midiInGetDevCapsW};
    MidiInputQueues* queues_ = nullptr;
    std::array<Port, BackendMidi::kMaxPorts> ports_;
};

class WinMidiSink final : public MidiSink {
  public:
    ~WinMidiSink() override { stop(); }

    Status start(MidiPorts& ports) override {
        stop();
        devices_.read();
        for (unsigned i = 0; i < devices_.used(); ++i) {
            Port& port = ports_[ports.names.size()];
            auto name = devices_.name(i, "MIDI output");
            if (const auto error = open(port, i)) {
                close(port);
                ports.warnings.push_back(
                    {std::move(name), error, "WinMM MIDI output setup failed"});
            } else {
                ports.names.push_back(std::move(name));
            }
        }
        return okStatus();
    }
    void stop() override {
        for (auto& port : ports_) close(port);
    }
    double now() const SUPPLE_RT override { return clock_.now(); }
    void prepareThread() override {
        DWORD task = 0;
        mmcss_ = AvSetMmThreadCharacteristicsW(L"Pro Audio", &task);
        if (mmcss_)
            AvSetMmThreadPriority(mmcss_, AVRT_PRIORITY_HIGH);
        else
            SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_HIGHEST);
    }
    void releaseThread() override {
        if (mmcss_) AvRevertMmThreadCharacteristics(mmcss_);
        mmcss_ = nullptr;
    }
    bool send(const TimedMidiOutput& message) override {
        const auto& e = message.event;
        Port& port = ports_[e.port];
        if (e.bytes[0] != 0xf0) {
            DWORD packed = 0;
            for (unsigned b = 0; b < e.size; ++b) packed |= DWORD(e.bytes[b]) << (8 * b);
            return midiOutShortMsg(port.handle, packed) == MMSYSERR_NOERROR;
        }
        for (auto& buffer : port.buffers) {
            if (!buffer.free.exchange(false, std::memory_order_acq_rel)) continue;
            std::copy_n(e.bytes, e.size, buffer.bytes.data());
            buffer.header.dwBufferLength = e.size;
            const auto error = midiOutLongMsg(port.handle, &buffer.header, sizeof(MIDIHDR));
            if (error) buffer.free.store(true, std::memory_order_release);
            return error == MMSYSERR_NOERROR;
        }
        return false;  // every buffer is still going out
    }
    bool changed() override { return devices_.changed(); }

  private:
    struct SysExBuffer {
        MIDIHDR header{};
        std::array<char, 10> bytes{};
        std::atomic<bool> free{true};
        bool prepared = false;
    };
    struct Port {
        HMIDIOUT handle = nullptr;
        std::array<SysExBuffer, 8> buffers;
    };

    static void CALLBACK sent(HMIDIOUT, UINT message, DWORD_PTR, DWORD_PTR data, DWORD_PTR) {
        if (message != MOM_DONE) return;
        const auto* header = reinterpret_cast<const MIDIHDR*>(data);
        reinterpret_cast<SysExBuffer*>(header->dwUser)->free.store(true, std::memory_order_release);
    }

    MMRESULT open(Port& port, unsigned device) {
        if (const auto error = devices_.error(device)) return error;
        if (const auto error = midiOutOpen(&port.handle, device, reinterpret_cast<DWORD_PTR>(&sent),
                                           0, CALLBACK_FUNCTION))
            return error;
        for (auto& buffer : port.buffers) {
            buffer.free.store(true);
            buffer.header = {};
            buffer.header.lpData = buffer.bytes.data();
            buffer.header.dwBufferLength = static_cast<DWORD>(buffer.bytes.size());
            buffer.header.dwUser = reinterpret_cast<DWORD_PTR>(&buffer);
            if (const auto error =
                    midiOutPrepareHeader(port.handle, &buffer.header, sizeof(MIDIHDR)))
                return error;
            buffer.prepared = true;
        }
        return MMSYSERR_NOERROR;
    }
    static void close(Port& port) {
        if (!port.handle) return;
        midiOutReset(port.handle);  // gives back every buffer, so their storage may go
        for (auto& buffer : port.buffers) {
            if (buffer.prepared)
                midiOutUnprepareHeader(port.handle, &buffer.header, sizeof(MIDIHDR));
            buffer.prepared = false;
        }
        midiOutClose(port.handle);
        port.handle = nullptr;
    }

    PerformanceClock clock_;
    Devices<MIDIOUTCAPSW> devices_{&midiOutGetNumDevs, &midiOutGetDevCapsW};
    std::array<Port, BackendMidi::kMaxPorts> ports_;
    HANDLE mmcss_ = nullptr;  // the sender's thread
};

}  // namespace

std::unique_ptr<MidiSource> nativeMidiSource() { return std::make_unique<WinMidiSource>(); }
std::unique_ptr<MidiSink> nativeMidiSink(MidiSource*) { return std::make_unique<WinMidiSink>(); }
}  // namespace supple::engine::detail
