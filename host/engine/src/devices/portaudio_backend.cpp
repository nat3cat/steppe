// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdlib>
#include <mutex>
#include "devices/portaudio_api.h"
#include "midi/midi_input.h"
#include "midi/midi_output.h"
#include "supple/base/rt.h"
#include "supple/engine/portaudio.h"
#include "supple/model/objects.h"

namespace supple::engine {
namespace {
Error unsupported() {
    return Error("backend.unsupported", "native device audio is unavailable on this platform",
                 "/backend", "select jack on Linux, or dummy without a device");
}
// A PortAudio failure classified by its error number and, where the meaning
// differs, the host API (`host`: its PaHostApiTypeId, or -1 before one is
// chosen). The message stays PortAudio's text; the code says the cause.
Error failure(const detail::PortAudioApi& api, PaError error, const char* path, int host = -1) {
    std::string text = api.errorText(error);
    if (error == paInvalidSampleRate)
        return Error("backend.rate", std::move(text), "/rate",
                     "name a rate the device supports: engine.devices lists its default_rate; on "
                     "ASIO also check that the interface is connected");
    if (error == paDeviceUnavailable)
        return Error("backend.busy", std::move(text), path,
                     "another stream or process holds the device: stop it, then start again");
    if (error == paInvalidDevice)
        return Error("backend.device.invalid", std::move(text), path,
                     "the device is gone or held in exclusive mode; list engine.devices again or "
                     "free the device");
    if (error == paUnanticipatedHostError && host == paASIO)
        return Error("backend.driver", std::move(text), path,
                     "the ASIO driver did not start: close any other app using it, check the "
                     "interface is connected, then start again");
    return Error("backend.open", std::move(text), path,
                 "use engine.devices to select a device and host API; check rate and channels");
}
struct Initialization {
    const detail::PortAudioApi* api;
    ~Initialization() {
        if (api) api->terminate();
    }
};
std::uint32_t latency(double seconds, double rate) {
    return static_cast<std::uint32_t>(
        std::clamp(std::ceil(seconds * rate), 0.0, double(UINT32_MAX)));
}

// The device's audio workgroup (macOS; ADR-0004). The live helpers join it on their own threads.
class DeviceWorkgroup {
  public:
    void find(const detail::PortAudioApi& api, PaStream* stream) {
        group_.reset();
        lookupError_ = joinError_ = {};
        joined_.store(0);
        failed_.store(0);
        if (!api.workgroup) return;
        auto group = api.workgroup(stream);
        if (group)
            group_ = std::move(*group);
        else
            lookupError_ = std::move(group).error();
    }
    // How many threads may run the device's cycle at once, its callback included; 0: no group.
    int maxParallelThreads() const { return group_ ? group_->maxParallelThreads() : 0; }
    void join() {
        if (!group_ || member_.group) return;
        if (auto joined = group_->join()) {
            member_ = {group_, &joined_};
            joined_.fetch_add(1, std::memory_order_relaxed);
        } else {
            std::lock_guard lock(mutex_);
            joinError_ = std::move(joined).error();
            failed_.fetch_add(1, std::memory_order_relaxed);
        }
    }
    static void leave() {
        if (!member_.group) return;
        member_.group->leave();
        member_.count->fetch_sub(1, std::memory_order_relaxed);
        member_ = {};
    }
    WorkgroupStatus status() const {
        WorkgroupStatus result;
        if (!group_ && lookupError_.code.empty()) return result;
        Error error = lookupError_;
        if (group_) {
            std::lock_guard lock(mutex_);
            error = joinError_;
        }
        result.joined = joined_.load(std::memory_order_relaxed);
        result.failed = failed_.load(std::memory_order_relaxed);
        result.state = !group_          ? "failed"
                       : !result.failed ? (result.joined ? "joined" : "ready")
                       : result.joined  ? "partial"
                                        : "failed";
        if (!error.code.empty() && result.state != "joined" && result.state != "ready") {
            result.message = error.message;
            result.hint = error.hint;
            result.osError = std::strtoll(error.path.c_str(), nullptr, 10);
        }
        return result;
    }

  private:
    // The calling helper's membership. The backend outlives its helpers.
    struct Member {
        std::shared_ptr<detail::AudioWorkgroup> group;
        std::atomic<std::uint32_t>* count = nullptr;
    };
    static thread_local Member member_;

    std::shared_ptr<detail::AudioWorkgroup> group_;
    Error lookupError_;  // why there is none, when the lookup was refused
    std::atomic<std::uint32_t> joined_{0}, failed_{0};
    mutable std::mutex mutex_;
    Error joinError_;  // the last refused join
};
thread_local DeviceWorkgroup::Member DeviceWorkgroup::member_;

int findHostApi(const detail::PortAudioApi& api, const std::string& name) {
    if (name.empty()) return api.defaultHostApi();
    for (int i = 0; i < api.hostApiCount(); ++i)
        if (const auto* info = api.hostApiInfo(i); info && name == info->name) return i;
    return -1;
}

Result<int> findDevice(const detail::PortAudioApi& api, int host, const std::string& name,
                       bool input) {
    const char* path = input ? "/input_device" : "/output_device";
    const auto* hostInfo = api.hostApiInfo(host);
    int found = input ? hostInfo->defaultInputDevice : hostInfo->defaultOutputDevice;
    bool listedWithout = false;  // the name is listed, without channels this way
    if (!name.empty()) {
        found = paNoDevice;
        for (int i = 0; i < api.deviceCount(); ++i) {
            const auto* device = api.deviceInfo(i);
            if (!device || device->hostApi != host || name != device->name) continue;
            if ((input ? device->maxInputChannels : device->maxOutputChannels) == 0) {
                listedWithout = true;
                continue;
            }
            if (found != paNoDevice)
                return Error(
                    "backend.device.ambiguous", "device name is ambiguous", path,
                    "rename duplicate devices in their driver, or choose another host API");
            found = i;
        }
    }
    if (found != paNoDevice) return found;
    if (input && listedWithout)
        return Error("backend.device.no_inputs", "device has no inputs", path,
                     "set inputs to zero for playback only, or choose an input_device with inputs "
                     "from engine.devices");
    return Error("backend.device.not_found", "device was not found", path,
                 "choose an exact name from engine.devices; set inputs to zero for playback only");
}

// Audio runs without this direction's MIDI, and says why.
void refuse(MidiPorts& ports, const char* device, const Error& error) {
    ports.names.clear();
    ports.warnings.push_back({device, 0, error.message, error.hint});
}

}  // namespace

struct PortAudioBackend::Impl {
    explicit Impl(BackendMidi& backendMidi) : midi(backendMidi) {}

    PortAudioOptions options;
    const detail::PortAudioApi* api = nullptr;
    BackendConfig config;
    Callback callback;
    MainThreadWake* wake = nullptr;

    PaStream* stream = nullptr;
    bool initialized = false;
    int hostType = -1;  // PaHostApiTypeId
    PaDeviceIndex outputDevice = paNoDevice;
    std::string inputName;
    std::uint32_t inputLatency = 0, outputLatency = 0;
    DeviceWorkgroup workgroup;

    BackendMidi& midi;
    std::unique_ptr<detail::MidiSource> source;
    std::unique_ptr<detail::MidiInputQueues> queues;  // while the source runs
    std::unique_ptr<detail::MidiSink> sink;
    std::unique_ptr<detail::MidiOutputSender> sender;  // while the sink has ports
    bool sinkRuns = false;

    std::atomic<bool> stopping{false}, gone{false}, rateChanged{false}, midiChanged{false};
    std::atomic<std::uint32_t> final{0}, period{0};
    std::atomic<std::uint64_t> xruns{0};
    std::thread monitor;
    std::atomic<std::uint32_t> monitorStop{0};

    void notify() SUPPLE_RT {
        if (wake) wake->notify();
    }

    // --- the audio thread ---

    static int process(const void* input, void* output, unsigned long frames,
                       const PaStreamCallbackTimeInfo* time, PaStreamCallbackFlags flags,
                       void* context) SUPPLE_RT {
        auto& self = *static_cast<Impl*>(context);
        // Read first: collecting input and the engine's work take time.
        const double sinkNow = self.sender ? self.sink->now() : 0;
        auto* out = static_cast<float* const*>(output);
        if (self.stopping.load(std::memory_order_acquire)) {
            if (!self.final.load(std::memory_order_acquire)) {
                self.finish(sinkNow);
                rt::wake(self.final);
            }
            if (out)
                for (std::uint32_t c = 0; c < self.config.outputs; ++c)
                    std::fill_n(out[c], frames, 0.0f);
            return paComplete;
        }
        const auto n = static_cast<std::uint32_t>(std::min<unsigned long>(frames, UINT32_MAX));
        bool changed = self.period.exchange(n, std::memory_order_relaxed) != n;
        if (flags & (paInputUnderflow | paInputOverflow | paOutputUnderflow | paOutputOverflow)) {
            self.xruns.fetch_add(1, std::memory_order_relaxed);
            changed = true;
        }
        self.run(static_cast<const float* const*>(input), out, n, self.leaveAt(time, sinkNow));
        if (changed) self.notify();
        return paContinue;
    }

    // When a MIDI message of the period's first frame leaves, on the sink's clock. PortAudio's
    // times share a clock that need not be the sink's: only their difference counts.
    double leaveAt(const PaStreamCallbackTimeInfo* time, double sinkNow) const SUPPLE_RT {
        if (!time || !std::isfinite(time->outputBufferDacTime) || !std::isfinite(time->currentTime))
            return sinkNow;
        return sinkNow +
               (time->outputBufferDacTime - time->currentTime - outputLatency / config.sampleRate);
    }

    // A period, in blocks of the size the engine asked for.
    void run(const float* const* in, float* const* out, std::uint32_t frames,
             double midiStart) SUPPLE_RT {
        // The engine writes stereo; the device's other channels stay silent.
        for (std::uint32_t c = 2; c < config.outputs; ++c) std::fill_n(out[c], frames, 0.0f);
        midi.begin(frames);
        if (queues) queues->collect(source->now(), config.sampleRate, frames);
        std::array<const float*, model::kMaxDeviceInputs> inputs{};
        std::array<float*, model::kMaxDeviceOutputs> outputs{};
        for (std::uint32_t offset = 0; offset < frames;) {
            const auto count = std::min(config.blockSize, frames - offset);
            for (std::uint32_t c = 0; c < config.inputs; ++c)
                inputs[c] = in ? in[c] + offset : nullptr;
            for (std::uint32_t c = 0; c < config.outputs; ++c) outputs[c] = out[c] + offset;
            midi.block(offset, count);
            callback(in ? inputs.data() : nullptr, outputs.data(), count);
            offset += count;
        }
        for (const auto& event : midi.end())
            if (sender) (void)sender->push({midiStart + event.frame / config.sampleRate, event});
    }

    // The callback that Backend::stop promises: on the audio thread, or on the main thread when
    // the device is gone. The MIDI it writes leaves as soon as it can.
    void finish(double sinkNow) SUPPLE_RT {
        midi.begin(1);
        midi.block(0, 1);
        callback(nullptr, nullptr, 0);
        for (const auto& event : midi.end())
            if (sender) (void)sender->push({sinkNow, event, true});
        final.store(1, std::memory_order_release);
    }

    static void finished(void* context) SUPPLE_RT {
        auto& self = *static_cast<Impl*>(context);
        if (!self.stopping.load(std::memory_order_acquire)) {
            self.gone.store(true, std::memory_order_release);
            self.notify();
        }
    }

    // --- the main thread ---

    Status open(const BackendConfig& wanted, Callback engine);
    Status openStream(const BackendConfig& wanted);
    void openMidi();
    void close();

    BackendStatus status() const;
    void watch();  // the monitor's thread
};

PortAudioBackend::PortAudioBackend(PortAudioOptions options)
    : impl_(std::make_unique<Impl>(midi())) {
    impl_->options = std::move(options);
    impl_->api = detail::nativePortAudioApi();
    impl_->source = detail::nativeMidiSource();
    impl_->sink = detail::nativeMidiSink(impl_->source.get());
}
PortAudioBackend::PortAudioBackend(PortAudioOptions options, const detail::PortAudioApi& api,
                                   std::unique_ptr<detail::MidiSource> source,
                                   std::unique_ptr<detail::MidiSink> sink)
    : impl_(std::make_unique<Impl>(midi())) {
    impl_->options = std::move(options);
    impl_->api = &api;
    impl_->source = std::move(source);
    impl_->sink = std::move(sink);
}
PortAudioBackend::~PortAudioBackend() {
    dismissUsers();
    stop();
}
void PortAudioBackend::setMainThreadWake(MainThreadWake* wake) { impl_->wake = wake; }
BackendConfig PortAudioBackend::config() const { return impl_->config; }
bool PortAudioBackend::ownsThread() const { return !impl_->api || impl_->api->threaded; }

Status PortAudioBackend::start(const BackendConfig& config, Callback callback) {
    auto& self = *impl_;
    if (self.stream)
        return Error("engine.running", "the device stream is already running", "/backend",
                     "stop the engine before starting another stream");
    if (!self.api) return unsupported();
    if (!std::isfinite(config.sampleRate) || config.sampleRate < 1 || config.sampleRate > 768000 ||
        !config.blockSize || config.blockSize > 65536 || config.inputs > model::kMaxDeviceInputs ||
        config.outputs < 2 || config.outputs > model::kMaxDeviceOutputs || !callback ||
        !std::isfinite(self.options.stopTimeoutSeconds) || self.options.stopTimeoutSeconds <= 0)
        return Error("backend.config", "invalid rate, block, channels or stop timeout", "/backend",
                     "use 1..768000 Hz, a positive block, 0.." +
                         std::to_string(model::kMaxDeviceInputs) + " inputs and 2.." +
                         std::to_string(model::kMaxDeviceOutputs) + " outputs");
    midi().open();
    const PaError error = self.api->initialize();
    if (error != paNoError) return failure(*self.api, error, "/backend");
    self.initialized = true;
    auto opened = self.open(config, std::move(callback));
    if (!opened) self.close();
    return opened;
}

Status PortAudioBackend::Impl::open(const BackendConfig& wanted, Callback engine) {
    config = wanted;
    callback = std::move(engine);
    stopping.store(false);
    gone.store(false);
    final.store(0);
    period.store(wanted.blockSize);
    xruns.store(0);
    rateChanged.store(false);
    midiChanged.store(false);
    monitorStop.store(0);
    SUPPLE_TRY(openStream(wanted));
    openMidi();
    if (const auto error = api->finished(stream, &Impl::finished); error != paNoError)
        return failure(*api, error, "/backend", hostType);
    if (const auto error = api->start(stream); error != paNoError)
        return failure(*api, error, "/backend", hostType);
    if (!api->native) return okStatus();
    try {
        monitor = std::thread([this] { watch(); });
    } catch (const std::system_error& error) {
        return Error("backend.open", "device monitor creation failed: " + std::string(error.what()),
                     "/backend", "reduce the process thread count and retry");
    }
    return okStatus();
}

Status PortAudioBackend::Impl::openStream(const BackendConfig& wanted) {
    const int host = findHostApi(*api, options.hostApi);
    const auto* hostInfo = api->hostApiInfo(host);
    if (!hostInfo)
        return Error("backend.host_api.not_found", "host API was not found", "/host_api",
                     "choose an exact host_api from engine.devices");
    hostType = hostInfo->type;
    const auto side = [&](bool input) -> Result<PaStreamParameters> {
        auto device =
            findDevice(*api, host, input ? options.inputDevice : options.outputDevice, input);
        if (!device) return std::move(device).error();
        const auto* info = api->deviceInfo(*device);
        const auto channels = input ? wanted.inputs : wanted.outputs;
        if (!info || channels > static_cast<unsigned>(input ? info->maxInputChannels
                                                            : info->maxOutputChannels))
            return Error("backend.device.channels", "device has too few channels",
                         input ? "/inputs" : "/outputs",
                         "reduce the channel count to the capacity shown by engine.devices");
        PaStreamParameters parameters{};
        parameters.device = *device;
        parameters.channelCount = static_cast<int>(channels);
        parameters.sampleFormat = paFloat32 | paNonInterleaved;
        parameters.suggestedLatency =
            input ? info->defaultLowInputLatency : info->defaultLowOutputLatency;
        parameters.hostApiSpecificStreamInfo =
            api->streamInfo ? api->streamInfo(hostInfo->type, options.changeDeviceRate) : nullptr;
        if (input) inputName = info->name;
        return parameters;
    };
    PaStreamParameters input{};
    if (wanted.inputs) {
        auto found = side(true);
        if (!found) return std::move(found).error();
        input = *found;
    }
    const auto output = side(false);
    if (!output) return output.error();
    outputDevice = output->device;
    const auto* in = wanted.inputs ? &input : nullptr;
    PaError error = api->formatSupported(in, &*output, wanted.sampleRate);
    if (error != paFormatIsSupported) return failure(*api, error, "/backend", hostType);
    error = api->open(&stream, in, &*output, wanted.sampleRate, wanted.blockSize,
                      paClipOff | paDitherOff, &Impl::process, this);
    if (error != paNoError) return failure(*api, error, "/backend", hostType);
    const auto* info = api->info(stream);
    if (!info || !std::isfinite(info->sampleRate) || info->sampleRate < 1 ||
        info->sampleRate > 768000)
        return Error("backend.config", "device returned an invalid stream rate", "/rate",
                     "select another device or supported sample rate");
    config.sampleRate = info->sampleRate;
    inputLatency = latency(info->inputLatency, info->sampleRate);
    outputLatency = latency(info->outputLatency, info->sampleRate);
    workgroup.find(*api, stream);
    return okStatus();
}

void PortAudioBackend::Impl::openMidi() {
    MidiPorts inputs, outputs;
    if (config.midiInputs && source) {
        queues = std::make_unique<detail::MidiInputQueues>(midi);
        if (const auto started = source->start(*queues, inputs); !started) {
            source->stop();
            queues.reset();
            refuse(inputs, "MIDI inputs", started.error());
        }
    }
    if (config.midiOutputs && sink) {
        auto started = sink->start(outputs);
        if (started && !outputs.names.empty()) {
            sender = std::make_unique<detail::MidiOutputSender>(*sink, midi);
            started = sender->start();
        }
        sinkRuns = started.ok();
        if (!started) {
            sender.reset();
            sink->stop();
            refuse(outputs, "MIDI outputs", started.error());
        }
    }
    midi.publish(std::move(inputs), std::move(outputs));
}

void PortAudioBackend::Impl::close() {
    if (stream) api->close(stream);  // joins the callback
    stream = nullptr;
    if (sender) sender->stop();
    sender.reset();
    if (sinkRuns) sink->stop();
    sinkRuns = false;
    if (queues) source->stop();
    queues.reset();
    midi.close();
    callback = {};
    if (initialized) api->terminate();
    initialized = false;
}

void PortAudioBackend::stop() {
    auto& self = *impl_;
    if (!self.stream) return;
    self.monitorStop.store(1, std::memory_order_release);
    rt::wake(self.monitorStop);
    if (self.monitor.joinable()) self.monitor.join();
    self.stopping.store(true, std::memory_order_release);
    if (self.api->threaded && self.api->active(self.stream) == 1) {
        const auto deadline = std::chrono::steady_clock::now() +
                              std::chrono::duration_cast<std::chrono::steady_clock::duration>(
                                  std::chrono::duration<double>(self.options.stopTimeoutSeconds));
        (void)rt::waitUntil(self.final, 0, deadline);
    }
    self.api->stop(self.stream);
    self.api->close(self.stream);  // joins the callback, device or not
    self.stream = nullptr;
    // A device that is gone makes no last callback. The engine still needs one, and MIDI may
    // still be connected and hold notes.
    if (!self.final.load(std::memory_order_acquire))
        self.finish(self.sender ? self.sink->now() : 0);
    self.close();
}

BackendStatus PortAudioBackend::Impl::status() const {
    bool lost = gone.load(std::memory_order_acquire);
    bool otherRate = rateChanged.load(std::memory_order_acquire);
    if (stream) {
        lost = lost || api->active(stream) != 1;
        const auto* info = api->info(stream);
        otherRate = otherRate || (info && info->sampleRate != config.sampleRate);
    }
    return {period.load(),
            xruns.load(),
            outputLatency,
            inputLatency,
            lost || otherRate,
            lost        ? "device lost"
            : otherRate ? "sample rate changed"
                        : "",
            midiChanged.load(std::memory_order_acquire)};
}

void PortAudioBackend::Impl::watch() {
    double startedRate = 0;  // the hardware's, which the stream's need not be
    while (!monitorStop.load(std::memory_order_acquire)) {
        const auto observed = status();
        bool hardwareRateChanged = false;
        if (!observed.restartNeeded && api->deviceRate) {
            const double rate = api->deviceRate(stream, outputDevice);
            if (rate > 0) {
                if (startedRate <= 0) startedRate = rate;
                hardwareRateChanged = rate != startedRate;
            }
        }
        // Both: WinMM's input gives its buffers back here.
        const bool inputsChanged = queues && source->changed();
        const bool outputsChanged = sinkRuns && sink->changed();
        if ((inputsChanged || outputsChanged) &&
            !midiChanged.exchange(true, std::memory_order_acq_rel))
            notify();
        if (observed.restartNeeded || hardwareRateChanged) {
            if (hardwareRateChanged || observed.restartReason == "sample rate changed")
                rateChanged.store(true, std::memory_order_release);
            else
                gone.store(true, std::memory_order_release);
            notify();
            return;
        }
        (void)rt::waitUntil(monitorStop, 0,
                            std::chrono::steady_clock::now() + std::chrono::milliseconds(250));
    }
}

BackendStatus PortAudioBackend::status() const { return impl_->status(); }
std::vector<std::string> PortAudioBackend::inputNames() const {
    return std::vector<std::string>(impl_->config.inputs, impl_->inputName);
}
// Neither CoreMIDI nor WinMM says how long a port takes, so MIDI counts as immediate.
std::vector<std::int64_t> PortAudioBackend::midiOutputLatency() const {
    return std::vector<std::int64_t>(midi().outputs().names.size(), impl_->outputLatency);
}

bool PortAudioBackend::nativeThreadPolicy() const { return impl_->api && impl_->api->native; }
Result<CpuPlacement> PortAudioBackend::placeLiveThreads(const LiveThreads& threads) {
    if (!nativeThreadPolicy() || threads.helpers.empty()) return CpuPlacement{};
    // The HAL callback is already in the device's workgroup. Count it as
    // one of the parallel threads. The renderer works to a different deadline.
    if (threads.automatic)
        if (const int width = impl_->workgroup.maxParallelThreads(); width > 0)
            return CpuPlacement{CpuPlacement::Method::Workgroup,
                                std::min(width - 1, static_cast<int>(threads.helpers.size()))};
    // Hints keep every helper available, so an explicit count gets them too.
    if (impl_->api->hintLiveThreads)
        if (const auto hinted = impl_->api->hintLiveThreads(threads.helpers))
            return CpuPlacement{CpuPlacement::Method::Ideal, static_cast<std::int64_t>(hinted)};
    return CpuPlacement{};
}
Status PortAudioBackend::prepareCurrentThread(bool live) {
    if (!nativeThreadPolicy()) return okStatus();
    auto& self = *impl_;
    if (self.api->osThreadPolicy)
        SUPPLE_TRY(
            detail::prepareDeviceThread(self.config.sampleRate, self.config.blockSize, live));
    // Only helpers that run the device's own cycle join: the renderer and
    // background pool work ahead of it. A refusal keeps the time-constraint
    // policy and is reported through workgroup().
    if (live) self.workgroup.join();
    return okStatus();
}
void PortAudioBackend::releaseCurrentThread() {
    if (!nativeThreadPolicy()) return;
    DeviceWorkgroup::leave();
    if (impl_->api->osThreadPolicy) detail::releaseDeviceThread();
}
WorkgroupStatus PortAudioBackend::workgroup() const { return impl_->workgroup.status(); }
Status PortAudioBackend::prepareLiveThread(std::thread::native_handle_type thread) {
    if (nativeThreadPolicy())
        return Error("engine.live_threads", "native device helpers must apply their own policy", {},
                     "use prepareCurrentThread on each helper before publishing live work");
    return setThreadPolicy(thread, {ThreadPolicy::Kind::Normal, 0});
}
ThreadPolicy PortAudioBackend::callbackPolicy() {
    // PortAudio does not expose its callback thread handle/policy. Do not
    // claim a priority we cannot verify; native helper setup is independent.
    return nativeThreadPolicy() ? ThreadPolicy{} : ThreadPolicy{ThreadPolicy::Kind::Normal, 0};
}
Result<std::vector<AudioDevice>> PortAudioBackend::driverDevices() const {
    const auto* api = impl_->api;
    if (!api) return unsupported();
    auto error = api->initialize();
    if (error != paNoError) return failure(*api, error, "/backend");
    Initialization cleanup{api};
    const int count = api->deviceCount();
    if (count < 0) return failure(*api, count, "/backend");
    std::vector<AudioDevice> devices;
    for (int i = 0; i < count; ++i) {
        const auto* info = api->deviceInfo(i);
        if (!info) continue;
        const auto* host = api->hostApiInfo(info->hostApi);
        if (!host) continue;
        devices.push_back({host->name, info->name, static_cast<unsigned>(info->maxInputChannels),
                           static_cast<unsigned>(info->maxOutputChannels), info->defaultSampleRate,
                           host->defaultInputDevice == i, host->defaultOutputDevice == i});
    }
    return devices;
}
Result<std::vector<AudioDevice>> PortAudioBackend::devices() {
    return PortAudioBackend().driverDevices();
}
}  // namespace supple::engine
