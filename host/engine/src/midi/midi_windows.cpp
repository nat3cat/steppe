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

// This needs what mmsystem.h declares.
#include <mmddk.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <memory>
#include <string>
#include <string_view>
#include <utility>
#include <vector>
#include "midi/midi_input.h"
#include "midi/midi_output.h"
#include "supple/engine/midi_ports.h"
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

std::string utf8(const wchar_t* wide) {
    std::string text;
    if (const int size = WideCharToMultiByte(CP_UTF8, 0, wide, -1, nullptr, 0, nullptr, nullptr);
        size > 1) {
        text.resize(static_cast<std::size_t>(size));
        WideCharToMultiByte(CP_UTF8, 0, wide, -1, text.data(), size, nullptr, nullptr);
        text.pop_back();  // the terminator
    }
    return text;
}

// The devices of one direction as they were at the start. Caps: MIDIINCAPSW or MIDIOUTCAPSW,
// with Handle: HMIDIIN or HMIDIOUT.
template <class Caps, class Handle>
class Devices {
  public:
    using Count = UINT(WINAPI*)();
    using GetCaps = MMRESULT(WINAPI*)(UINT_PTR, Caps*, UINT);
    using Message = MMRESULT(WINAPI*)(Handle, UINT, DWORD_PTR, DWORD_PTR);
    // `kind`: what a device without a name is called, with its number.
    Devices(const char* kind, Count count, GetCaps getCaps, Message message)
        : kind_(kind), countNow_(count), getCaps_(getCaps), message_(message) {}

    void read() {
        count_ = countNow_();
        names_.clear();
        std::vector<std::string> keys;
        for (unsigned i = 0; i < used(); ++i) {
            devices_[i] = ask(i);
            auto name = utf8(devices_[i].caps.szPname);
            names_.push_back(name.empty() ? kind_ + " " + std::to_string(i + 1) : std::move(name));
            keys.push_back(utf8(devices_[i].path.c_str()));
        }
        numberMidiPorts(names_, keys);
    }
    unsigned used() const { return std::min<unsigned>(count_, BackendMidi::kMaxPorts); }
    MMRESULT error(unsigned i) const { return devices_[i].error; }
    const std::string& name(unsigned i) const { return names_[i]; }
    bool changed() const {
        if (countNow_() != count_) return true;
        for (unsigned i = 0; i < used(); ++i)
            if (!same(ask(i), devices_[i])) return true;
        return false;
    }
    // Whether device `i` of the start is among the system's now, under whatever number.
    bool there(unsigned i) const {
        const unsigned count = countNow_();
        for (unsigned k = 0; k < count; ++k)
            if (same(ask(k), devices_[i])) return true;
        return false;
    }

  private:
    struct Device {
        Caps caps{};
        MMRESULT error = MMSYSERR_NOERROR;
        std::wstring path;  // unlike a name, one device's alone
    };
    static bool same(const Device& now, const Device& then) {
        return now.error == then.error && now.caps.wMid == then.caps.wMid &&
               now.caps.wPid == then.caps.wPid &&
               std::wstring_view(now.caps.szPname) == then.caps.szPname && now.path == then.path;
    }
    Device ask(unsigned i) const {
        Device device;
        device.error = getCaps_(i, &device.caps, sizeof(device.caps));
        device.path = pathOf(i);
        return device;
    }
    // Its device interface, which Plug and Play names by the device and the socket it is in.
    // The system answers this itself, without the driver; empty for a device it did not
    // enumerate, such as the software synthesizer.
    std::wstring pathOf(unsigned i) const {
        const auto device = reinterpret_cast<Handle>(static_cast<UINT_PTR>(i));
        ULONG bytes = 0;
        if (message_(device, DRV_QUERYDEVICEINTERFACESIZE, reinterpret_cast<DWORD_PTR>(&bytes),
                     0) != MMSYSERR_NOERROR ||
            bytes < sizeof(wchar_t))
            return {};
        std::vector<wchar_t> path(bytes / sizeof(wchar_t) + 1);
        if (message_(device, DRV_QUERYDEVICEINTERFACE, reinterpret_cast<DWORD_PTR>(path.data()),
                     bytes) != MMSYSERR_NOERROR)
            return {};
        path.back() = 0;
        return path.data();
    }
    std::string kind_;
    Count countNow_;
    GetCaps getCaps_;
    Message message_;
    unsigned count_ = 0;
    std::vector<std::string> names_;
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
            auto name = devices_.name(i);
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
        for (unsigned i = 0; i < devices_.used(); ++i) {
            const bool there = !changed || devices_.there(i);
            if (std::exchange(ports_[i].there, there) && !there && ports_[i].handle)
                queues_->gone(ports_[i].index);
        }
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
        bool there = true;  // at the last look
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
        port.there = true;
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
    Devices<MIDIINCAPSW, HMIDIIN> devices_{"MIDI input", &midiInGetNumDevs, &midiInGetDevCapsW,
                                           &midiInMessage};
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
            auto name = devices_.name(i);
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
    Devices<MIDIOUTCAPSW, HMIDIOUT> devices_{"MIDI output", &midiOutGetNumDevs, &midiOutGetDevCapsW,
                                             &midiOutMessage};
    std::array<Port, BackendMidi::kMaxPorts> ports_;
    HANDLE mmcss_ = nullptr;  // the sender's thread
};

}  // namespace

std::unique_ptr<MidiSource> nativeMidiSource() { return std::make_unique<WinMidiSource>(); }
std::unique_ptr<MidiSink> nativeMidiSink(MidiSource*) { return std::make_unique<WinMidiSink>(); }
}  // namespace supple::engine::detail
