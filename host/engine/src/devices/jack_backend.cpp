// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "devices/jack_placement.h"
#include "supple/base/main_thread_wake.h"
#include "supple/engine/bench_probe.h"
#include "supple/engine/jack.h"
#include "supple/model/objects.h"

#include <dlfcn.h>
#include <pthread.h>
#include <sched.h>
#include <sys/resource.h>
#include <cerrno>
#include <cstring>

#include <algorithm>
#include <array>
#include <atomic>
#include <bitset>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <map>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace supple::engine {

namespace {

// PipeWire requests read when the client opens (pipewire-jack's variables),
// set for that call only. A variable the user set is left as it is.
class ClientEnvironment {
  public:
    ClientEnvironment() = default;
    ClientEnvironment(const ClientEnvironment&) = delete;
    ClientEnvironment& operator=(const ClientEnvironment&) = delete;
    ~ClientEnvironment() {
        for (const char* name : set_) ::unsetenv(name);
    }
    void request(const char* name, const std::string& value) {
        if (std::getenv(name)) return;
        ::setenv(name, value.c_str(), 0);
        set_.push_back(name);
    }

  private:
    std::vector<const char*> set_;
};

// The part of the JACK API we use, declared from its documentation: opaque
// handles, frame counts, flags and callback signatures.
using Frames = std::uint32_t;
struct JackClient;
struct JackPort;
struct LatencyRange {
    Frames min, max;
};
constexpr int kNoStartServer = 0x01;
constexpr unsigned long kPortIsInput = 0x1, kPortIsOutput = 0x2, kPortIsPhysical = 0x4;
constexpr int kCaptureLatency = 0, kPlaybackLatency = 1;
constexpr const char* kAudioType = "32 bit float mono audio";
constexpr const char* kMidiType = "8 bit raw midi";
constexpr unsigned long kCapturePorts = kPortIsPhysical | kPortIsOutput;  // devices' sources
constexpr unsigned long kPlaybackPorts = kPortIsPhysical | kPortIsInput;
struct MidiEvent {  // jack_midi_event_t
    Frames time;
    std::size_t size;
    unsigned char* buffer;
};

struct Api {
    pthread_t (*clientThreadId)(JackClient*) = nullptr;
    int (*acquireRealtime)(pthread_t, int) = nullptr;
    JackClient* (*clientOpen)(const char*, int, int*, ...) = nullptr;
    int (*clientClose)(JackClient*) = nullptr;
    int (*activate)(JackClient*) = nullptr;
    int (*deactivate)(JackClient*) = nullptr;
    int (*setProcessCallback)(JackClient*, int (*)(Frames, void*), void*) = nullptr;
    int (*setXrunCallback)(JackClient*, int (*)(void*), void*) = nullptr;
    int (*setBufferSizeCallback)(JackClient*, int (*)(Frames, void*), void*) = nullptr;
    int (*setSampleRateCallback)(JackClient*, int (*)(Frames, void*), void*) = nullptr;
    void (*onShutdown)(JackClient*, void (*)(void*), void*) = nullptr;
    int (*setPortRegistrationCallback)(JackClient*, void (*)(std::uint32_t, int, void*),
                                       void*) = nullptr;
    int (*setGraphOrderCallback)(JackClient*, int (*)(void*), void*) = nullptr;  // optional
    JackPort* (*portRegister)(JackClient*, const char*, const char*, unsigned long,
                              unsigned long) = nullptr;
    void* (*portGetBuffer)(JackPort*, Frames) = nullptr;
    const char* (*portName)(const JackPort*) = nullptr;
    void (*portGetLatencyRange)(JackPort*, int, LatencyRange*) = nullptr;
    Frames (*getSampleRate)(JackClient*) = nullptr;
    Frames (*getBufferSize)(JackClient*) = nullptr;
    int (*setBufferSize)(JackClient*, Frames) = nullptr;
    const char** (*getPorts)(JackClient*, const char*, const char*, unsigned long) = nullptr;
    int (*connect)(JackClient*, const char*, const char*) = nullptr;
    int (*portConnectedTo)(const JackPort*, const char*) = nullptr;  // optional
    void (*free)(void*) = nullptr;
    std::uint32_t (*midiGetEventCount)(void*) = nullptr;  // optional: MIDI (ADR-0068)
    int (*midiEventGet)(MidiEvent*, void*, std::uint32_t) = nullptr;
    void (*midiClearBuffer)(void*) = nullptr;
    int (*midiEventWrite)(void*, Frames, const unsigned char*, std::size_t) = nullptr;
};

template <class F>
bool bind(void* handle, const char* name, F& out, std::string& missing) {
    out = reinterpret_cast<F>(::dlsym(handle, name));
    if (!out) missing += (missing.empty() ? "" : ", ") + std::string(name);
    return out != nullptr;
}

// Libraries are loaded once per path and never unloaded: libjack
// implementations keep threads and state that do not survive dlclose.
Result<const Api*> loadApi(const std::string& library) {
    static std::mutex mutex;
    static std::map<std::string, Api> loaded;
    std::lock_guard lock(mutex);
    if (auto it = loaded.find(library); it != loaded.end()) return &it->second;
    void* h = ::dlopen(library.c_str(), RTLD_NOW | RTLD_LOCAL);
    if (!h) {
        const char* why = ::dlerror();
        return Error("backend.unavailable",
                     "JACK is not available: " + std::string(why ? why : library), {},
                     "install JACK or PipeWire's JACK support (pipewire-jack)");
    }
    Api api;
    std::string missing;
    bind(h, "jack_client_open", api.clientOpen, missing);
    bind(h, "jack_client_close", api.clientClose, missing);
    bind(h, "jack_activate", api.activate, missing);
    bind(h, "jack_deactivate", api.deactivate, missing);
    bind(h, "jack_set_process_callback", api.setProcessCallback, missing);
    bind(h, "jack_set_xrun_callback", api.setXrunCallback, missing);
    bind(h, "jack_set_buffer_size_callback", api.setBufferSizeCallback, missing);
    bind(h, "jack_set_sample_rate_callback", api.setSampleRateCallback, missing);
    bind(h, "jack_on_shutdown", api.onShutdown, missing);
    bind(h, "jack_port_register", api.portRegister, missing);
    bind(h, "jack_port_get_buffer", api.portGetBuffer, missing);
    bind(h, "jack_port_name", api.portName, missing);
    bind(h, "jack_get_sample_rate", api.getSampleRate, missing);
    bind(h, "jack_get_buffer_size", api.getBufferSize, missing);
    bind(h, "jack_set_buffer_size", api.setBufferSize, missing);
    bind(h, "jack_get_ports", api.getPorts, missing);
    bind(h, "jack_connect", api.connect, missing);
    bind(h, "jack_free", api.free, missing);
    std::string optional;  // latency reporting is informational
    bind(h, "jack_client_thread_id", api.clientThreadId, optional);
    bind(h, "jack_acquire_real_time_scheduling", api.acquireRealtime, optional);
    bind(h, "jack_port_get_latency_range", api.portGetLatencyRange, optional);
    bind(h, "jack_midi_get_event_count", api.midiGetEventCount, optional);
    bind(h, "jack_midi_event_get", api.midiEventGet, optional);
    bind(h, "jack_set_port_registration_callback", api.setPortRegistrationCallback, optional);
    bind(h, "jack_set_graph_order_callback", api.setGraphOrderCallback, optional);
    bind(h, "jack_port_connected_to", api.portConnectedTo, optional);
    bind(h, "jack_midi_clear_buffer", api.midiClearBuffer, optional);
    bind(h, "jack_midi_event_write", api.midiEventWrite, optional);
    if (!missing.empty()) {
        ::dlclose(h);
        return Error("backend.unavailable", library + " lacks JACK symbols: " + missing, {},
                     "provide a JACK library exporting the required JACK API, or choose backend "
                     "dummy for engine.start");
    }
    return &loaded.emplace(library, api).first->second;
}

std::string statusText(int status) {
    static constexpr std::pair<int, const char*> kBits[] = {
        {0x01, "failure"},           {0x02, "invalid option"}, {0x04, "name not unique"},
        {0x10, "server failed"},     {0x20, "server error"},   {0x40, "no such client"},
        {0x80, "load failure"},      {0x100, "init failure"},  {0x200, "shared memory failure"},
        {0x400, "version mismatch"}, {0x800, "backend error"}, {0x1000, "client zombie"}};
    std::string out;
    for (const auto& [bit, text] : kBits)
        if (status & bit) out += (out.empty() ? "" : ", ") + std::string(text);
    return out.empty() ? "unknown error" : out;
}

// The server's ports of one type and kind, in its order.
std::vector<std::string> portNames(const Api& api, JackClient* client, const char* type,
                                   unsigned long flags) {
    std::vector<std::string> names;
    const char** ports = api.getPorts(client, nullptr, type, flags);
    if (!ports) return names;
    for (std::size_t i = 0; ports[i]; ++i) names.emplace_back(ports[i]);
    api.free(static_cast<void*>(ports));
    return names;
}

Error noServer(int status) {
    return Error("backend.driver",
                 "could not connect to the JACK server (" + statusText(status) + ")", {},
                 "is PipeWire (with pipewire-jack) or a JACK server running? Use backend dummy if "
                 "JACK is unavailable");
}

// From a client that lives for this call and is never activated.
Result<std::vector<std::string>> audioPortNames(const JackOptions& options, unsigned long flags) {
    auto api = loadApi(options.library);
    if (!api) return std::move(api).error();
    int status = 0;
    JackClient* client =
        (*api)->clientOpen((options.clientName + "-probe").c_str(), kNoStartServer, &status);
    if (!client) return noServer(status);
    auto names = portNames(**api, client, kAudioType, flags);
    (*api)->clientClose(client);
    return names;
}

}  // namespace

struct JackBackend::Impl {
    static constexpr std::size_t kMaxMidiPorts = BackendMidi::kMaxPorts;
    enum State : int { kRunning, kStopping, kStopped };

    Impl(const Api& jack, BackendMidi& backendMidi, const BackendConfig& wanted)
        : api(&jack), midi(backendMidi), config(wanted) {}

    const Api* api;
    BackendMidi& midi;
    const BackendConfig config;  // as asked for
    Callback callback;
    MainThreadWake* mainWake = nullptr;
    BenchProbe* benchProbe = nullptr;
    JackClient* client = nullptr;
    detail::JackPlacement placement;

    std::array<JackPort*, model::kMaxDeviceInputs> inPorts{};
    std::array<JackPort*, model::kMaxDeviceOutputs> outPorts{};
    std::vector<std::string> inputNames, outputNames;  // what each is connected to

    // One of our ports for each device's, by BackendMidi index. The process callback serves them
    // from BackendMidi::publish.
    std::array<JackPort*, kMaxMidiPorts> midiInPorts{}, midiOutPorts{};
    // The devices' MIDI ports as we started, and whether one came or went since. The server only
    // says that some port did, and most of them are other programs'. A device can be back under its
    // name by the time we look, but it has lost its connection to us: `midiLinks` are those there
    // were at the last look, by BackendMidi index, the inputs' first.
    using MidiLinks = std::bitset<2 * kMaxMidiPorts>;
    std::vector<std::string> midiDevices;
    mutable MidiLinks midiLinks;
    mutable std::atomic<bool> portsChanged{false}, portGone{false}, graphChanged{false};
    mutable std::atomic<bool> midiDevicesChanged{false};

    // The rate the client runs at (read once it processes) and the latest one
    // the server reported. PipeWire reports a stale rate until the client's
    // first cycle (its default, or the latency request's denominator, before
    // activation, and flips during it), so only a later difference counts.
    std::atomic<Frames> rate{0}, reportedRate{0};
    std::atomic<int> state{kRunning};
    std::atomic<std::uint32_t> period{0};
    std::atomic<std::uint64_t> xruns{0}, cycles{0};
    std::atomic<bool> serverGone{false};

    void notify() {
        if (mainWake) mainWake->notify();
    }

    // --- the audio thread ---

    int process(Frames n) SUPPLE_RT {
        BenchProbe::Timer timer(benchProbe, true, n);
        std::array<float*, model::kMaxDeviceOutputs> out;
        for (std::uint32_t c = 0; c < config.outputs; ++c)
            out[c] = static_cast<float*>(api->portGetBuffer(outPorts[c], n));
        const auto open = midi.begin(n);
        std::array<void*, kMaxMidiPorts> midiOut{};
        for (std::size_t p = 0; p < open.outputs; ++p) {
            midiOut[p] = api->portGetBuffer(midiOutPorts[p], n);
            if (midiOut[p]) api->midiClearBuffer(midiOut[p]);
        }
        const int now = state.load(std::memory_order_acquire);
        if (now == kRunning) {
            acceptMidi(open.inputs, n);
            run(out, n);
        } else {
            for (std::uint32_t c = 0; c < config.outputs; ++c) std::fill_n(out[c], n, 0.0f);
            if (now == kStopping) {
                midi.block(0, 1);
                callback(nullptr, out.data(), 0);  // the final callback (Backend::stop)
                state.store(kStopped, std::memory_order_release);
            }
        }
        for (const auto& event : midi.end())
            if (!midiOut[event.port] ||
                api->midiEventWrite(midiOut[event.port], event.frame, event.bytes, event.size))
                midi.lostOutput(event.port);
        // Publishes the thread of the first callback to start(), for placement.
        cycles.fetch_add(1, std::memory_order_release);
        return 0;
    }

    void acceptMidi(std::size_t ports, Frames n) SUPPLE_RT {
        for (std::size_t p = 0; p < ports; ++p) {
            void* buffer = api->portGetBuffer(midiInPorts[p], n);
            const std::uint32_t count = buffer ? api->midiGetEventCount(buffer) : 0;
            for (std::uint32_t k = 0; k < count; ++k) {
                MidiEvent event{};
                if (api->midiEventGet(&event, buffer, k) == 0)
                    midi.accept(p, event.time, event.buffer, event.size);
            }
        }
    }

    // A period, in blocks of the size the engine asked for.
    void run(const std::array<float*, model::kMaxDeviceOutputs>& out, Frames n) SUPPLE_RT {
        // The engine writes stereo; the device's other ports stay silent.
        for (std::uint32_t c = 2; c < config.outputs; ++c) std::fill_n(out[c], n, 0.0f);
        std::array<const float*, model::kMaxDeviceInputs> in;
        for (std::uint32_t c = 0; c < config.inputs; ++c)
            in[c] = static_cast<const float*>(api->portGetBuffer(inPorts[c], n));
        std::array<float*, model::kMaxDeviceOutputs> blockOut;
        std::array<const float*, model::kMaxDeviceInputs> blockIn;
        for (Frames at = 0; at < n;) {
            const Frames frames = std::min<Frames>(config.blockSize, n - at);
            for (std::uint32_t c = 0; c < config.outputs; ++c) blockOut[c] = out[c] + at;
            for (std::uint32_t c = 0; c < config.inputs; ++c) blockIn[c] = in[c] + at;
            midi.block(at, frames);
            callback(config.inputs ? blockIn.data() : nullptr, blockOut.data(), frames);
            at += frames;
        }
    }

    // --- the server's threads ---

    static int onProcess(Frames n, void* self) SUPPLE_RT {
        return static_cast<Impl*>(self)->process(n);
    }
    static int onXrun(void* context) {
        auto& self = *static_cast<Impl*>(context);
        self.xruns.fetch_add(1, std::memory_order_relaxed);
        self.notify();
        return 0;
    }
    static int onPeriod(Frames n, void* context) {
        auto& self = *static_cast<Impl*>(context);
        if (self.period.exchange(n, std::memory_order_acq_rel) != n) self.notify();
        return 0;
    }
    static int onRate(Frames n, void* context) {
        auto& self = *static_cast<Impl*>(context);
        if (self.reportedRate.exchange(n, std::memory_order_acq_rel) != n) self.notify();
        return 0;
    }
    static void onShutdown(void* context) {
        auto& self = *static_cast<Impl*>(context);
        self.serverGone.store(true, std::memory_order_release);
        self.notify();
    }
    // A port came or went. Asking which is not allowed here: status() does.
    static void onPorts(std::uint32_t, int registered, void* context) {
        auto& self = *static_cast<Impl*>(context);
        if (!registered) self.portGone.store(true, std::memory_order_release);
        if (!self.portsChanged.exchange(true, std::memory_order_acq_rel)) self.notify();
    }
    // A connection was made or broken, or a device's latency set again: the
    // engine reads the latencies again (Engine::service).
    static int onGraph(void* context) {
        auto& self = *static_cast<Impl*>(context);
        self.graphChanged.store(true, std::memory_order_release);
        self.notify();
        return 0;
    }

    // --- the main thread ---

    static Status refused(const std::string& what) {
        return Error("backend.open", "JACK: " + what, {},
                     "use backend dummy if JACK is unavailable; for JACK, use a running server and "
                     "a client/port configuration it can accept");
    }

    Status openClient(const JackOptions& options);
    Status registerAudio();
    MidiPorts registerMidi(bool input);
    void setCallbacks();
    void awaitFirstCycle();
    void connectAudio();
    void connectMidi(MidiPorts& ports, bool input);
    std::vector<std::string> midiDeviceNames() const;
    MidiLinks connectedMidi() const;
    bool checkMidiDevices() const;
    Frames latency(JackPort* port, int mode) const;
    void close() {
        if (client) api->clientClose(client);
        client = nullptr;
    }
};

// The block as the client's latency, and any rate, are requests to the graph,
// read when the client opens; forcing makes both hold while we run.
Status JackBackend::Impl::openClient(const JackOptions& options) {
    ClientEnvironment environment;
    const auto block = std::to_string(config.blockSize);
    const auto wantedRate = std::to_string(
        static_cast<long>(options.requestRate > 0 ? options.requestRate : config.sampleRate));
    if (options.requestLatency) environment.request("PIPEWIRE_LATENCY", block + "/" + wantedRate);
    if (options.requestRate > 0) environment.request("PIPEWIRE_RATE", "1/" + wantedRate);
    if (options.forceGraph)
        environment.request("PIPEWIRE_PROPS",
                            "{ node.force-quantum=" + block +
                                (options.requestRate > 0 ? " node.force-rate=" + wantedRate : "") +
                                " }");
    int status = 0;
    client = api->clientOpen(options.clientName.c_str(), kNoStartServer, &status);
    if (!client) return noServer(status);
    return okStatus();
}

Status JackBackend::Impl::registerAudio() {
    const auto add = [&](auto& ports, std::uint32_t count, const std::string& prefix,
                         unsigned long direction) -> Status {
        for (std::uint32_t c = 0; c < count; ++c) {
            const std::string name = prefix + std::to_string(c + 1);
            ports[c] = api->portRegister(client, name.c_str(), kAudioType, direction, 0);
            if (!ports[c]) return refused("could not register port " + name);
        }
        return okStatus();
    };
    SUPPLE_TRY(add(outPorts, config.outputs, "out_", kPortIsOutput));
    return add(inPorts, config.inputs, "in_", kPortIsInput);
}

// A port of ours for each of the devices' MIDI ports. What fails is a warning, not an error.
MidiPorts JackBackend::Impl::registerMidi(bool input) {
    MidiPorts ports;
    if (input ? !config.midiInputs : !config.midiOutputs) return ports;
    if (input ? !api->midiGetEventCount || !api->midiEventGet
              : !api->midiClearBuffer || !api->midiEventWrite) {
        ports.warnings.push_back(
            input
                ? MidiPortWarning{"JACK MIDI inputs", 0, "JACK MIDI input symbols unavailable"}
                : MidiPortWarning{"JACK MIDI outputs", 0, "JACK MIDI output symbols unavailable"});
        return ports;
    }
    auto& ours = input ? midiInPorts : midiOutPorts;
    const auto devices = portNames(*api, client, kMidiType, input ? kCapturePorts : kPlaybackPorts);
    for (std::size_t k = 0; k < std::min(devices.size(), kMaxMidiPorts); ++k) {
        const std::string name = (input ? "midi_in_" : "midi_out_") + std::to_string(k + 1);
        if (auto* port = api->portRegister(client, name.c_str(), kMidiType,
                                           input ? kPortIsInput : kPortIsOutput, 0)) {
            ours[ports.names.size()] = port;
            ports.names.push_back(devices[k]);
        } else {
            ports.warnings.push_back({devices[k], 0,
                                      input ? "could not register JACK MIDI input"
                                            : "could not register JACK MIDI output"});
        }
    }
    return ports;
}

void JackBackend::Impl::setCallbacks() {
    api->setXrunCallback(client, &Impl::onXrun, this);
    api->setBufferSizeCallback(client, &Impl::onPeriod, this);
    api->setSampleRateCallback(client, &Impl::onRate, this);
    api->onShutdown(client, &Impl::onShutdown, this);
    if ((config.midiInputs || config.midiOutputs) && api->setPortRegistrationCallback)
        api->setPortRegistrationCallback(client, &Impl::onPorts, this);
    if (api->setGraphOrderCallback) api->setGraphOrderCallback(client, &Impl::onGraph, this);
}

// The rate is settled once the client has run a cycle (a few ms); a server
// that does not run us within a second is asked anyway.
void JackBackend::Impl::awaitFirstCycle() {
    const auto settle = std::chrono::steady_clock::now() + std::chrono::seconds(1);
    while (cycles.load(std::memory_order_acquire) == 0 &&
           !serverGone.load(std::memory_order_acquire) && std::chrono::steady_clock::now() < settle)
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    rate.store(api->getSampleRate(client), std::memory_order_relaxed);
    reportedRate.store(rate.load(std::memory_order_relaxed), std::memory_order_relaxed);
}

// The devices' audio ports and ours, in order. What a side has more of stays unconnected.
void JackBackend::Impl::connectAudio() {
    const auto playback = portNames(*api, client, kAudioType, kPlaybackPorts);
    for (std::size_t c = 0; c < std::min<std::size_t>(config.outputs, playback.size()); ++c)
        if (api->connect(client, api->portName(outPorts[c]), playback[c].c_str()) == 0)
            outputNames[c] = playback[c];
    const auto capture = portNames(*api, client, kAudioType, kCapturePorts);
    for (std::size_t c = 0; c < std::min<std::size_t>(config.inputs, capture.size()); ++c)
        if (api->connect(client, capture[c].c_str(), api->portName(inPorts[c])) == 0)
            inputNames[c] = capture[c];
}

// Connects our MIDI ports to the devices they are named after, and leaves out those it cannot.
void JackBackend::Impl::connectMidi(MidiPorts& ports, bool input) {
    auto& ours = input ? midiInPorts : midiOutPorts;
    std::size_t open = 0;
    for (std::size_t p = 0; p < ports.names.size(); ++p) {
        const char* device = ports.names[p].c_str();
        const char* own = api->portName(ours[p]);
        const int error = api->connect(client, input ? device : own, input ? own : device);
        if (error && error != EEXIST) {
            ports.warnings.push_back({ports.names[p], error,
                                      input ? "could not connect JACK MIDI input"
                                            : "could not connect JACK MIDI output"});
            continue;
        }
        midiLinks.set((input ? 0 : kMaxMidiPorts) + open);
        ours[open] = ours[p];
        std::swap(ports.names[open++], ports.names[p]);
    }
    ports.names.resize(open);
}

std::vector<std::string> JackBackend::Impl::midiDeviceNames() const {
    std::vector<std::string> names;
    if (config.midiInputs) names = portNames(*api, client, kMidiType, kCapturePorts);
    if (config.midiOutputs)
        for (auto& name : portNames(*api, client, kMidiType, kPlaybackPorts))
            names.push_back(std::move(name));
    std::sort(names.begin(), names.end());
    return names;
}

JackBackend::Impl::MidiLinks JackBackend::Impl::connectedMidi() const {
    if (!api->portConnectedTo) return midiLinks;
    MidiLinks links;
    const auto look = [&](const MidiPorts& ports, const auto& ours, std::size_t first) {
        for (std::size_t p = 0; p < ports.names.size(); ++p)
            links[first + p] = api->portConnectedTo(ours[p], ports.names[p].c_str()) != 0;
    };
    look(midi.inputs(), midiInPorts, 0);
    look(midi.outputs(), midiOutPorts, kMaxMidiPorts);
    return links;
}

bool JackBackend::Impl::checkMidiDevices() const {
    if (!serverGone.load(std::memory_order_acquire)) {
        const bool ports = portsChanged.exchange(false, std::memory_order_acq_rel);
        const bool gone = portGone.exchange(false, std::memory_order_acq_rel);
        const bool graph = graphChanged.exchange(false, std::memory_order_acq_rel);
        if (ports || gone || graph) {
            // A connection taken in a patchbay is the user's doing: no port went with it.
            const MidiLinks links = connectedMidi();
            const MidiLinks broken = midiLinks & ~links;
            const bool lost = gone && broken.any();
            midiLinks = links;
            for (std::size_t p = 0; p < kMaxMidiPorts; ++p)
                if (broken[p]) midi.inputGone(p);
            if (lost || (ports && midiDeviceNames() != midiDevices))
                midiDevicesChanged.store(true, std::memory_order_release);
        }
    }
    return midiDevicesChanged.load(std::memory_order_acquire);
}

Frames JackBackend::Impl::latency(JackPort* port, int mode) const {
    LatencyRange range{0, 0};
    if (api->portGetLatencyRange && !serverGone.load(std::memory_order_relaxed))
        api->portGetLatencyRange(port, mode, &range);
    return range.max;
}

JackBackend::JackBackend(Options options) : options_(std::move(options)) {}
JackBackend::~JackBackend() {
    dismissUsers();
    stop();
}

std::vector<std::string> JackBackend::inputNames() const {
    return impl_ ? impl_->inputNames : std::vector<std::string>(config_.inputs);
}
std::vector<std::string> JackBackend::outputNames() const {
    return impl_ ? impl_->outputNames : std::vector<std::string>(config_.outputs);
}
Result<std::vector<std::string>> JackBackend::captureNames(const Options& options) {
    return audioPortNames(options, kCapturePorts);
}
Result<std::vector<std::string>> JackBackend::playbackNames(const Options& options) {
    return audioPortNames(options, kPlaybackPorts);
}

Status JackBackend::start(const BackendConfig& config, Callback callback) {
    if (impl_)
        return Error("backend.running", "the backend is already running", {},
                     "stop this backend before starting it again or changing its configuration");
    if (!std::isfinite(config.sampleRate) || config.sampleRate < 1 || config.sampleRate > 768000)
        return Error("backend.config", "invalid requested sample rate", "/sample_rate",
                     "use a finite rate from 1 to 768000 Hz");
    if (!std::isfinite(options_.requestRate) || options_.requestRate < 0 ||
        options_.requestRate > 768000)
        return Error("backend.config", "invalid requested graph rate", "/rate",
                     "use a finite rate from 1 to 768000 Hz, or 0 for the graph's own rate");
    if (config.blockSize == 0 || config.outputs == 0 || config.outputs > model::kMaxDeviceOutputs ||
        config.inputs > model::kMaxDeviceInputs)
        return Error("backend.config",
                     "the JACK backend needs a block size, 1 to " +
                         std::to_string(model::kMaxDeviceOutputs) + " outputs and at most " +
                         std::to_string(model::kMaxDeviceInputs) + " inputs",
                     {},
                     "provide a positive block_size and an output/input channel count within the "
                     "backend port limit");
    auto api = loadApi(options_.library);
    if (!api) return std::move(api).error();
    midi().open();
    auto impl = std::make_unique<Impl>(**api, midi(), config);
    impl->callback = std::move(callback);
    impl->mainWake = mainWake_;
    impl->benchProbe = options_.benchProbe;
    impl->inputNames.resize(config.inputs);
    impl->outputNames.resize(config.outputs);
    SUPPLE_TRY(impl->openClient(options_));
    const auto fail = [&](Status why) {
        impl->close();
        return why;
    };
    if (auto registered = impl->registerAudio(); !registered) return fail(std::move(registered));
    impl->midiDevices = impl->midiDeviceNames();
    MidiPorts inputs = impl->registerMidi(true), outputs = impl->registerMidi(false);
    if (options_.forceBufferSize && impl->api->getBufferSize(impl->client) != config.blockSize)
        impl->api->setBufferSize(impl->client, config.blockSize);  // granted or not: see the period
    impl->period = impl->api->getBufferSize(impl->client);
    if (impl->api->setProcessCallback(impl->client, &Impl::onProcess, impl.get()) != 0)
        return fail(Impl::refused("could not set the process callback"));
    impl->setCallbacks();
    if (impl->api->activate(impl->client) != 0)
        return fail(Impl::refused("could not activate the client"));
    // An active client, and only one, may connect ports.
    impl->awaitFirstCycle();
    if (options_.connectOutputs) impl->connectAudio();
    impl->connectMidi(inputs, true);
    impl->connectMidi(outputs, false);
    midi().publish(std::move(inputs), std::move(outputs));
    config_ = config;
    config_.sampleRate = static_cast<double>(impl->rate.load(std::memory_order_relaxed));
    impl_ = std::move(impl);
    return okStatus();
}

void JackBackend::stop() {
    if (!impl_) return;
    Impl& m = *impl_;
    m.state.store(Impl::kStopping, std::memory_order_release);
    const auto deadline = std::chrono::steady_clock::now() +
                          std::chrono::duration<double>(options_.stopTimeoutSeconds);
    while (m.state.load(std::memory_order_acquire) != Impl::kStopped &&
           !m.serverGone.load(std::memory_order_acquire) &&
           std::chrono::steady_clock::now() < deadline)
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    // After deactivate() the process callback never runs again; without the
    // final callback, the engine stops its plugins on this thread.
    if (!m.serverGone.load()) {
        if (m.api->clientThreadId) m.placement.restore(m.api->clientThreadId(m.client));
        m.api->deactivate(m.client);
    }
    m.close();
    midi().close();
    impl_.reset();
}

JackBackend::Stats JackBackend::stats() const {
    Stats s;
    if (!impl_) return s;
    const Impl& m = *impl_;
    s.period = m.period.load(std::memory_order_relaxed);
    s.xruns = m.xruns.load(std::memory_order_relaxed);
    s.cycles = m.cycles.load(std::memory_order_relaxed);
    s.rateChanged =
        m.reportedRate.load(std::memory_order_relaxed) != m.rate.load(std::memory_order_relaxed);
    s.serverGone = m.serverGone.load(std::memory_order_relaxed);
    s.outputLatency = m.latency(m.outPorts[0], kPlaybackLatency);
    return s;
}

BackendStatus JackBackend::status() const {
    if (!impl_) return {};
    const Stats s = stats();
    const std::string_view reason = s.serverGone    ? "the audio server went away"
                                    : s.rateChanged ? "the device's rate changed"
                                                    : std::string_view{};
    return {s.period,
            s.xruns,
            s.outputLatency,
            impl_->config.inputs ? impl_->latency(impl_->inPorts[0], kCaptureLatency) : 0,
            s.rateChanged || s.serverGone,
            reason,
            impl_->checkMidiDevices()};
}

std::vector<std::int64_t> JackBackend::midiOutputLatency() const {
    std::vector<std::int64_t> result;
    if (!impl_) return result;
    const auto audio = static_cast<std::int64_t>(stats().outputLatency);
    for (std::size_t p = 0; p < midi().outputs().names.size(); ++p)
        result.push_back(audio - impl_->latency(impl_->midiOutPorts[p], kPlaybackLatency));
    return result;
}

unsigned JackBackend::liveThreadCapacity() const {
    if (!impl_ || !impl_->api->clientThreadId) return 0;
    cpu_set_t callback, caller, common;
    CPU_ZERO(&callback);
    CPU_ZERO(&caller);
    const auto thread = impl_->api->clientThreadId(impl_->client);
    if (!thread || ::pthread_getaffinity_np(thread, sizeof(callback), &callback) != 0 ||
        ::sched_getaffinity(0, sizeof(caller), &caller) != 0)
        return 0;
    CPU_AND(&common, &callback, &caller);
    const int count = CPU_COUNT(&common);
    return count > 1 ? static_cast<unsigned>(count - 1) : 0;
}

Result<CpuPlacement> JackBackend::placeLiveThreads(const LiveThreads& threads) {
    // Both observations must identify the same active client thread. In
    // particular a server can activate a client without ever running it.
    if (!impl_ || !impl_->api->clientThreadId || impl_->serverGone.load() || !threads.callback ||
        threads.callback != impl_->api->clientThreadId(impl_->client))
        return CpuPlacement{};
    // At normal priority, other applications can keep all the fast cores
    // busy. Leave the callback and its helpers free to use any idle CPU.
    if (!threadPolicy(threads.callback).realtime()) return CpuPlacement{};
    return impl_->placement.apply(threads);
}

ThreadPolicy JackBackend::callbackPolicy() {
    if (!impl_ || !impl_->api->clientThreadId) return {};
    const auto thread = impl_->api->clientThreadId(impl_->client);
    return thread ? threadPolicy(thread) : ThreadPolicy{};
}

Status JackBackend::prepareLiveThread(std::thread::native_handle_type thread) {
    auto fail = [](int error) -> Status {
        return Error("engine.live_threads",
                     "live helper scheduling failed: " + std::string(std::strerror(error)), {},
                     "use Audio processing threads Limit 1, or grant this process RT scheduling "
                     "at the JACK callback priority and restart the engine");
    };
    if (!impl_ || !impl_->api->clientThreadId) return fail(ENOSYS);
    const auto callback = impl_->api->clientThreadId(impl_->client);
    if (!callback) return fail(ESRCH);
    const ThreadPolicy wanted = threadPolicy(callback);
    if (wanted.kind == ThreadPolicy::Kind::Normal) return okStatus();  // non-RT server
    if (!wanted.realtime()) return fail(ENOTSUP);
    const int error =
        impl_->api->acquireRealtime ? impl_->api->acquireRealtime(thread, wanted.priority) : ENOSYS;
    if (error != 0) {
        rlimit limit{};
        if (::getrlimit(RLIMIT_RTPRIO, &limit) != 0) return fail(errno);
        if (limit.rlim_cur < static_cast<rlim_t>(wanted.priority)) return fail(EPERM);
        sched_param params{};
        params.sched_priority = wanted.priority;
        if (const int refused = ::pthread_setschedparam(thread, SCHED_FIFO, &params))
            return fail(refused);
    }
    // RealtimeKit grants round robin, JACK's own servers FIFO: either keeps
    // the helper at the callback's priority.
    const ThreadPolicy got = threadPolicy(thread);
    if (!got.realtime() || got.priority != wanted.priority) return fail(EPERM);
    return okStatus();
}

}  // namespace supple::engine
