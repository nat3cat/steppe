// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// CoreMIDI input and output.
#include <CoreMIDI/CoreMIDI.h>
#include <mach/mach_time.h>
#include <algorithm>
#include <memory>
#include <string>
#include <utility>
#include <vector>
#include "midi/midi_input.h"
#include "midi/midi_output.h"
#include "midi/midi_ump.h"
#include "supple/engine/midi_ports.h"
#include "supple/product.h"
namespace supple::engine::detail {
namespace {

// CoreMIDI's stamps are in the host's ticks.
class HostClock {
  public:
    HostClock() {
        mach_timebase_info_data_t timebase{};
        mach_timebase_info(&timebase);
        secondsPerTick_ = static_cast<double>(timebase.numer) / timebase.denom * 1e-9;
    }
    double seconds(std::uint64_t ticks) const SUPPLE_RT {
        return static_cast<double>(ticks) * secondsPerTick_;
    }
    std::uint64_t ticks(double seconds) const {
        return static_cast<std::uint64_t>(std::max(0.0, seconds) / secondsPerTick_);
    }
    double now() const SUPPLE_RT { return seconds(mach_absolute_time()); }

  private:
    double secondsPerTick_ = 1e-9;
};

class ProductTitle {
  public:
    ProductTitle()
        : text_(CFStringCreateWithCString(nullptr, product::kName.data(), kCFStringEncodingUTF8)) {}
    ~ProductTitle() { CFRelease(text_); }
    ProductTitle(const ProductTitle&) = delete;
    ProductTitle& operator=(const ProductTitle&) = delete;
    operator CFStringRef() const { return text_; }

  private:
    CFStringRef text_;
};

// What the system calls an endpoint, or `kind` and its number.
std::string endpointName(MIDIEndpointRef endpoint, const char* kind, ItemCount index) {
    CFStringRef name = nullptr;
    MIDIObjectGetStringProperty(endpoint, kMIDIPropertyDisplayName, &name);
    std::string text;
    if (name) {
        const auto capacity =
            CFStringGetMaximumSizeForEncoding(CFStringGetLength(name), kCFStringEncodingUTF8) + 1;
        text.resize(static_cast<std::size_t>(capacity));
        if (CFStringGetCString(name, text.data(), capacity, kCFStringEncodingUTF8))
            text.resize(std::char_traits<char>::length(text.c_str()));
        else
            text.clear();
        CFRelease(name);
    }
    return text.empty() ? std::string(kind) + " " + std::to_string(index + 1) : text;
}

std::string uniqueId(MIDIObjectRef object) {
    SInt32 id = 0;
    if (!object || MIDIObjectGetIntegerProperty(object, kMIDIPropertyUniqueID, &id)) return {};
    return std::to_string(id);
}

// What the system knows an endpoint by, its device first, so that the inputs and the
// outputs of two devices come in one order. A program's endpoint has no device.
std::string endpointKey(MIDIEndpointRef endpoint) {
    MIDIEntityRef entity = 0;
    MIDIDeviceRef device = 0;
    if (!MIDIEndpointGetEntity(endpoint, &entity) && entity)
        if (MIDIEntityGetDevice(entity, &device)) device = 0;
    return uniqueId(device) + "/" + uniqueId(endpoint);
}

// The endpoints of one direction as they were at the start.
class Endpoints {
  public:
    using Count = ItemCount (*)();
    using At = MIDIEndpointRef (*)(ItemCount);
    // `kind`: what an endpoint without a name is called, with its number.
    Endpoints(const char* kind, Count count, At at) : kind_(kind), countNow_(count), at_(at) {}

    void read() {
        count_ = countNow_();
        names_.clear();
        std::vector<std::string> keys;
        for (ItemCount i = 0; i < used(); ++i) {
            refs_[i] = at_(i);
            names_.push_back(endpointName(refs_[i], kind_, i));
            keys.push_back(endpointKey(refs_[i]));
        }
        numberMidiPorts(names_, keys);
    }
    ItemCount used() const { return std::min<ItemCount>(count_, refs_.size()); }
    MIDIEndpointRef operator[](ItemCount i) const { return refs_[i]; }
    const std::string& name(ItemCount i) const { return names_[i]; }
    bool changed() const {
        if (countNow_() != count_) return true;
        for (ItemCount i = 0; i < used(); ++i)
            if (at_(i) != refs_[i]) return true;
        return false;
    }
    // Whether endpoint `i` of the start is among the system's now.
    bool there(ItemCount i) const {
        const ItemCount count = countNow_();
        for (ItemCount k = 0; k < count; ++k)
            if (at_(k) == refs_[i]) return true;
        return false;
    }

  private:
    const char* kind_;
    Count countNow_;
    At at_;
    ItemCount count_ = 0;
    std::vector<std::string> names_;
    std::array<MIDIEndpointRef, BackendMidi::kMaxPorts> refs_{};
};

// The client the input and the output share while either has a port. Main thread.
struct CoreMidiClient {
    MIDIClientRef handle = 0;
    unsigned users = 0;
    OSStatus acquire() {
        if (!handle)
            if (const auto error = MIDIClientCreate(ProductTitle(), nullptr, nullptr, &handle))
                return error;
        ++users;
        return noErr;
    }
    void release() {
        if (users && !--users) {
            MIDIClientDispose(handle);
            handle = 0;
        }
    }
};

// A use of the client, and the port it makes there.
class CoreMidiPort {
  public:
    explicit CoreMidiPort(std::shared_ptr<CoreMidiClient> client) : client_(std::move(client)) {}
    ~CoreMidiPort() { close(); }
    template <class Create>  // OSStatus(MIDIClientRef, CFStringRef title, MIDIPortRef*)
    OSStatus open(Create&& create) {
        close();
        if (const auto error = client_->acquire()) return error;
        acquired_ = true;
        return create(client_->handle, ProductTitle(), &port_);
    }
    void close() {
        if (port_) MIDIPortDispose(port_);
        port_ = 0;
        if (acquired_) client_->release();
        acquired_ = false;
    }
    MIDIPortRef get() const { return port_; }

  private:
    std::shared_ptr<CoreMidiClient> client_;
    bool acquired_ = false;
    MIDIPortRef port_ = 0;
};

class CoreMidiSink final : public MidiSink {
  public:
    explicit CoreMidiSink(std::shared_ptr<CoreMidiClient> client) : port_(std::move(client)) {}

    Status start(MidiPorts& ports) override {
        const auto error =
            port_.open([](MIDIClientRef client, CFStringRef title, MIDIPortRef* port) {
                return MIDIOutputPortCreate(client, title, port);
            });
        devices_.read();
        if (error && !devices_.used())
            ports.warnings.push_back({"MIDI outputs", error, kSetupFailed});
        for (ItemCount i = 0; i < devices_.used(); ++i) {
            auto name = devices_.name(i);
            if (error || !devices_[i]) {
                ports.warnings.push_back({std::move(name), error, kSetupFailed});
                continue;
            }
            destinations_[ports.names.size()] = devices_[i];
            ports.names.push_back(std::move(name));
        }
        return okStatus();
    }
    // What CoreMIDI has accepted goes out at its time. Flushing an endpoint would cancel other
    // programs' messages too, so the engine releases its notes and the sender waits for them.
    void stop() override { port_.close(); }
    double now() const SUPPLE_RT override { return clock_.now(); }
    bool timestamped() const override { return true; }
    bool send(const TimedMidiOutput& message) override {
        const auto ump = midiOutputUmp(message.event);
        MIDIEventList list{};
        auto* packet = MIDIEventListInit(&list, kMIDIProtocol_1_0);
        return ump.count &&
               MIDIEventListAdd(&list, sizeof(list), packet, clock_.ticks(message.seconds),
                                ump.count, ump.words.data()) &&
               MIDISendEventList(port_.get(), destinations_[message.event.port], &list) == noErr;
    }
    bool changed() override { return devices_.changed(); }

  private:
    static constexpr const char* kSetupFailed = "CoreMIDI output setup failed";
    HostClock clock_;
    CoreMidiPort port_;
    Endpoints devices_{"MIDI output", &MIDIGetNumberOfDestinations, &MIDIGetDestination};
    std::array<MIDIEndpointRef, BackendMidi::kMaxPorts> destinations_{};
};

class CoreMidiSource final : public MidiSource {
  public:
    std::unique_ptr<MidiSink> sink() const { return std::make_unique<CoreMidiSink>(client_); }

    Status start(MidiInputQueues& queues, MidiPorts& ports) override {
        stop();
        queues_ = &queues;
        readers_ = {};
        const auto setupError = port_.open([this](MIDIClientRef client, CFStringRef title,
                                                  MIDIPortRef* port) {
            return MIDIInputPortCreateWithProtocol(
                client, title, kMIDIProtocol_1_0, port, ^(const MIDIEventList* list, void* index) {
                  receive(list, reinterpret_cast<std::uintptr_t>(index));
                });
        });
        devices_.read();
        if (setupError && !devices_.used())
            ports.warnings.push_back({"MIDI inputs", setupError, kSetupFailed});
        for (ItemCount i = 0; i < devices_.used(); ++i) {
            auto name = devices_.name(i);
            const auto error =
                setupError ? setupError
                           : MIDIPortConnectSource(port_.get(), devices_[i],
                                                   reinterpret_cast<void*>(ports.names.size()));
            opened_[i] = {ports.names.size(), !error};
            if (error)
                ports.warnings.push_back({std::move(name), error, kSetupFailed});
            else
                ports.names.push_back(std::move(name));
        }
        return okStatus();
    }
    void stop() override {
        port_.close();
        queues_ = nullptr;
        opened_ = {};
    }
    double now() const SUPPLE_RT override { return clock_.now(); }
    bool changed() override {
        const bool changed = devices_.changed();
        for (ItemCount i = 0; i < devices_.used(); ++i) {
            Opened& device = opened_[i];
            // (One that is back is connected still.)
            const bool there = !changed || devices_.there(i);
            if (std::exchange(device.there, device.open && there) && !there)
                queues_->gone(device.port);
        }
        return changed;
    }

  private:
    static constexpr const char* kSetupFailed = "CoreMIDI input setup failed";
    // A device of the start: its port, whether it opened, and whether it was there at the last
    // look.
    struct Opened {
        std::size_t port = 0;
        bool open = false, there = open;
    };
    void receive(const MIDIEventList* list, std::size_t port) SUPPLE_RT {
        const auto* packet = &list->packet[0];
        for (UInt32 p = 0; p < list->numPackets; ++p) {
            const double seconds = packet->timeStamp ? clock_.seconds(packet->timeStamp) : now();
            readers_[port].read({packet->words, packet->wordCount}, *queues_, port, seconds);
            packet = MIDIEventPacketNext(packet);
        }
    }

    HostClock clock_;
    std::shared_ptr<CoreMidiClient> client_ = std::make_shared<CoreMidiClient>();
    MidiInputQueues* queues_ = nullptr;
    std::array<UmpReader, BackendMidi::kMaxPorts> readers_{};
    std::array<Opened, BackendMidi::kMaxPorts> opened_{};
    Endpoints devices_{"MIDI input", &MIDIGetNumberOfSources, &MIDIGetSource};
    CoreMidiPort port_{client_};  // last: closed first, it stops receive()
};

}  // namespace

std::unique_ptr<MidiSource> nativeMidiSource() { return std::make_unique<CoreMidiSource>(); }
std::unique_ptr<MidiSink> nativeMidiSink(MidiSource* source) {
    if (auto* native = dynamic_cast<CoreMidiSource*>(source)) return native->sink();
    return std::make_unique<CoreMidiSink>(std::make_shared<CoreMidiClient>());
}
}  // namespace supple::engine::detail
