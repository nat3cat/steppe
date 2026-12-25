// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "settings/audio_settings.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <utility>

#include "supple/model/objects.h"

namespace supple::gui {
namespace {

// As many as the engine opens.
constexpr std::uint32_t kMaxInputs = model::kMaxDeviceInputs;
constexpr std::uint32_t kMaxOutputs = model::kMaxDeviceOutputs;

Error audioError(const std::string& field, const std::string& message, const std::string& hint) {
    return Error("preferences.audio", message, "/audio/" + field, hint);
}

const engine::AudioDevice* findDevice(std::span<const engine::AudioDevice> devices,
                                      const std::string& host, const std::string& name,
                                      bool input) {
    for (const auto& d : devices) {
        if (d.hostApi != host || (input ? d.inputs : d.outputs) == 0) continue;
        if (name.empty() ? (input ? d.defaultInput : d.defaultOutput) : d.name == name) return &d;
    }
    return nullptr;
}

}  // namespace

Status validateAudioDevice(const AudioDeviceSettings& s) {
    if (!s.backend.empty() && s.backend != "jack" && s.backend != "portaudio" &&
        s.backend != "dummy")
        return audioError("backend", "backend is jack, portaudio or dummy",
                          "choose the audio system again, or remove the field for the default");
    if (!std::isfinite(s.rate) || s.rate < 0 || s.rate > 768000)
        return audioError("rate", "rate is out of range",
                          "use 0 for the device's own rate or a rate from 1 to 768000 Hz");
    if (s.block < 16 || s.block > 4096)
        return audioError("block", "block is out of range", "use a buffer size from 16 to 4096");
    return {};
}

std::string audioHost(const AudioDeviceSettings& s, std::span<const engine::AudioDevice> devices) {
    if (!s.hostApi.empty()) return s.hostApi;
    for (const auto& d : devices)
        if (d.hostApi == "Windows WASAPI") return d.hostApi;
    return devices.empty() ? std::string() : devices.front().hostApi;
}

std::string defaultAudioBackend() {
#if defined(__linux__)
    return "jack";
#else
    return "portaudio";
#endif
}

std::string effectiveBackend(const AudioDeviceSettings& settings) {
    return settings.backend.empty() ? defaultAudioBackend() : settings.backend;
}

Result<AudioDeviceSettings> parseAudioDevice(const json::Value& value) {
    if (!value.isObject())
        return audioError("", "audio must be an object", "remove the field to use the defaults");
    AudioDeviceSettings s;
    auto text = [&](const char* field, std::string& out) -> Status {
        if (const auto* v = value.find(field)) {
            if (!v->isString())
                return audioError(field, std::string(field) + " must be a string",
                                  "choose it again in Audio device, or remove the field");
            out = v->asString();
        }
        return {};
    };
    auto flag = [&](const char* field, bool& out) -> Status {
        if (const auto* v = value.find(field)) {
            if (!v->isBool())
                return audioError(field, std::string(field) + " must be a boolean",
                                  "use true or false");
            out = v->asBool();
        }
        return {};
    };
    SUPPLE_TRY(text("backend", s.backend));
    SUPPLE_TRY(text("host_api", s.hostApi));
    SUPPLE_TRY(text("output_device", s.outputDevice));
    SUPPLE_TRY(text("input_device", s.inputDevice));
    SUPPLE_TRY(flag("record", s.record));
    SUPPLE_TRY(flag("force_graph", s.forceGraph));
    if (const auto* v = value.find("rate")) {
        if (!v->isNumber())
            return audioError("rate", "rate must be a number",
                              "use 0 for the device's own rate or a rate in Hz");
        s.rate = v->isInt() ? static_cast<double>(v->asInt()) : v->asDouble();
    }
    if (const auto* v = value.find("block")) {
        if (!v->isInt() || v->asInt() < 16 || v->asInt() > 4096)
            return audioError("block", "block must be an integer from 16 to 4096",
                              "use a buffer size from 16 to 4096");
        s.block = static_cast<unsigned>(v->asInt());
    }
    SUPPLE_TRY(validateAudioDevice(s));
    return s;
}

json::Value audioDeviceJson(const AudioDeviceSettings& s) {
    json::Value v = json::Value::object();
    if (!s.backend.empty()) v["backend"] = s.backend;
    if (!s.hostApi.empty()) v["host_api"] = s.hostApi;
    if (!s.outputDevice.empty()) v["output_device"] = s.outputDevice;
    if (!s.inputDevice.empty()) v["input_device"] = s.inputDevice;
    v["record"] = s.record;
    if (s.rate == std::floor(s.rate))
        v["rate"] = static_cast<std::int64_t>(s.rate);
    else
        v["rate"] = s.rate;
    v["block"] = static_cast<std::int64_t>(s.block);
    v["force_graph"] = s.forceGraph;
    return v;
}

json::Value engineStartArgs(const AudioDeviceSettings& s,
                            std::span<const engine::AudioDevice> devices) {
    json::Value args = json::Value::object();
    const std::string backend = effectiveBackend(s);
    args["backend"] = backend;
    args["block"] = static_cast<std::int64_t>(s.block);
    double rate = s.rate;
    if (backend == "portaudio") {
        const std::string host = audioHost(s, devices);
        if (!host.empty()) args["host_api"] = host;
        if (!s.outputDevice.empty()) args["output_device"] = s.outputDevice;
        const auto* output = findDevice(devices, host, s.outputDevice, false);
        // Automatic: the output device's own rate, so nothing converts.
        if (rate <= 0 && output && output->defaultRate > 0) rate = output->defaultRate;
        if (s.record) {
            // ASIO opens one device for both directions.
            const std::string inputName =
                isAsio(host) ? (output ? output->name : s.outputDevice) : s.inputDevice;
            if (const auto* input = findDevice(devices, host, inputName, true)) {
                if (!inputName.empty()) args["input_device"] = inputName;
                args["inputs"] = static_cast<std::int64_t>(std::min(input->inputs, kMaxInputs));
            } else if (!inputName.empty()) {
                // Not listed now: engine.start names what is missing.
                args["input_device"] = inputName;
                args["inputs"] = std::int64_t{2};
            }
        }
        // Every output the device has, so any master can play to any of them
        // (ADR-0056).
        if (output && output->outputs > 2)
            args["outputs"] = static_cast<std::int64_t>(std::min(output->outputs, kMaxOutputs));
    } else if (backend == "jack" && s.forceGraph) {
        args["force_graph"] = true;
    }
    if (rate > 0) args["rate"] = rate;
    return args;
}

}  // namespace supple::gui
