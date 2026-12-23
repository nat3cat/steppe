// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
#include "clap_tool.h"

#include <clap/clap.h>

#include <algorithm>
#include <bit>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <numbers>
#include <span>

namespace supple::tool {

namespace {
int failures = 0;

std::optional<std::vector<host::PluginInfo>> scan(const std::string& file) {
    const std::filesystem::path path = file;
    auto list = host::scan(std::span<const std::filesystem::path>(&path, 1));
    if (list) return std::move(*list);
    std::fprintf(stderr, "scan failed: %s\n", list.error().toString().c_str());
    return {};
}
}  // namespace

void check(bool ok, const std::string& what) {
    std::printf("%s %s\n", ok ? "ok  " : "FAIL", what.c_str());
    if (!ok) ++failures;
}

int checkPlugins(const std::string& tool, const std::vector<std::string>& arguments,
                 const std::function<void(const host::PluginInfo&)>& test) {
    if (arguments.empty() || arguments.size() > 2) {
        std::fprintf(stderr, "usage: %s <plugin.clap> [plugin-id]\n", tool.c_str());
        return 2;
    }
    const auto list = scan(arguments[0]);
    if (!list) return 2;
    int tested = 0;
    for (const auto& info : *list) {
        if (arguments.size() == 2 && info.id != arguments[1]) continue;
        ++tested;
        std::printf("%s (%s)\n", info.id.c_str(), info.instrument ? "instrument" : "effect");
        test(info);
    }
    if (tested == 0) {
        std::fprintf(stderr, "no plugin found in %s\n", arguments[0].c_str());
        return 2;
    }
    std::printf("%s: %d failure(s)\n",
                std::filesystem::path(arguments[0]).filename().string().c_str(), failures);
    return failures ? 1 : 0;
}

std::optional<host::PluginInfo> findPlugin(const std::string& path, const std::string& id) {
    const auto list = scan(path);
    if (!list) return {};
    const auto found = std::ranges::find(*list, id, &host::PluginInfo::id);
    if (found != list->end()) return *found;
    std::fprintf(stderr, "no plugin %s in %s\n", id.c_str(), path.c_str());
    return {};
}

void sortEvents(std::vector<Timed>& events) { std::ranges::stable_sort(events, {}, &Timed::frame); }

host::Event note(bool on, int key, int id, double velocity) {
    host::Event e;
    e.kind = on ? host::Event::Kind::NoteOn : host::Event::Kind::NoteOff;
    e.key = static_cast<std::int16_t>(key);
    e.noteId = id;
    e.velocity = on ? velocity : 0.0;
    return e;
}

bool wantsNotes(const host::PluginInfo& info, const host::Instance& instance) {
    return info.instrument || instance.audioInputChannels() == 0;
}

std::vector<Timed> scatteredNotes(std::int64_t frames, int count) {
    std::vector<Timed> events;
    std::mt19937 rng(0x4073u);
    const auto last = static_cast<std::uint32_t>(std::max<std::int64_t>(frames - 8000, 1));
    for (int k = 0; k < count; ++k) {
        const auto start = static_cast<std::int64_t>(rng() % last);
        const int key = 40 + static_cast<int>(rng() % 40);
        const double velocity = 0.4 + static_cast<double>(rng() % 60) / 100.0;
        events.push_back({start, note(true, key, k, velocity)});
        events.push_back(
            {start + 1 + static_cast<std::int64_t>(rng() % 7000), note(false, key, k)});
    }
    sortEvents(events);
    return events;
}

std::vector<host::ParamInfo> writableParams(host::Instance& instance, bool automatable) {
    std::vector<host::ParamInfo> out;
    for (const auto& p : instance.params())
        if (!(p.flags & CLAP_PARAM_IS_READONLY) &&
            (!automatable || (p.flags & CLAP_PARAM_IS_AUTOMATABLE)))
            out.push_back(p);
    return out;
}

double randomValue(const host::ParamInfo& p, std::mt19937& rng) {
    const double v = p.min + (p.max - p.min) * std::uniform_real_distribution<>(0.0, 1.0)(rng);
    return p.flags & CLAP_PARAM_IS_STEPPED ? std::clamp(std::round(v), p.min, p.max) : v;
}

std::vector<Timed> automation(const std::vector<host::ParamInfo>& params, std::int64_t frames,
                              int count) {
    std::vector<Timed> events;
    if (params.empty()) return events;
    std::mt19937 rng(0xa070u);
    std::uniform_int_distribution<std::int64_t> frame(0, frames - 1);
    for (int k = 0; k < count; ++k) {
        const host::ParamInfo& p = params[rng() % params.size()];
        host::Event e;
        e.kind = host::Event::Kind::Param;
        e.paramId = p.id;
        e.value = randomValue(p, rng);
        events.push_back({frame(rng), e});
    }
    sortEvents(events);
    return events;
}

Stimulus::Stimulus(std::int64_t frames, double sampleRate) {
    std::mt19937 rng(0x0b10c5u);
    std::uniform_real_distribution<float> noise(-0.2f, 0.2f);
    for (std::int64_t i = 0; i < frames; ++i) {
        const float level = i < frames * 3 / 4 ? 1.0f : 0.01f;
        const auto tone = static_cast<float>(
            0.3 * std::sin(2.0 * std::numbers::pi * 220.0 * static_cast<double>(i) / sampleRate));
        left.push_back(level * (tone + noise(rng)));
        right.push_back(level * (noise(rng) - tone));
    }
}

double Capture::peak() const {
    double peak = 0.0;
    for (const auto& channel : channels)
        for (const float x : channel)
            if (std::isfinite(x)) peak = std::max(peak, std::abs(static_cast<double>(x)));
    return peak;
}

std::int64_t Capture::nonFinite() const {
    std::int64_t count = 0;
    for (const auto& channel : channels)
        count += std::ranges::count_if(channel, [](float x) { return !std::isfinite(x); });
    return count;
}

std::int64_t Capture::firstDifference(const Capture& other) const {
    if (channels.size() != other.channels.size()) return 0;
    std::int64_t first = -1;
    for (std::size_t c = 0; c < channels.size(); ++c) {
        const auto& a = channels[c];
        const auto& b = other.channels[c];
        const auto at =
            std::ranges::mismatch(a, b, [](float x, float y) {
                return std::bit_cast<std::uint32_t>(x) == std::bit_cast<std::uint32_t>(y);
            }).in1;
        if (at == a.end() && a.size() == b.size()) continue;
        const auto frame = static_cast<std::int64_t>(at - a.begin());
        first = first < 0 ? frame : std::min(first, frame);
    }
    return first;
}

Capture render(host::Instance& instance, const Stimulus& stimulus, const std::vector<Timed>& events,
               const std::vector<std::uint32_t>& blocks, const std::function<void(double)>& timed) {
    Capture out;
    const std::uint32_t mains = instance.audioOutputChannels();
    const std::uint32_t extras = instance.auxOutputChannels();
    if (mains < 1) return out;
    out.channels.assign(mains + extras,
                        std::vector<float>(static_cast<std::size_t>(stimulus.frames())));

    const std::uint32_t longest = *std::ranges::max_element(blocks);
    std::vector<std::vector<float>> in(instance.audioInputChannels(), std::vector<float>(longest)),
        block(mains + extras, std::vector<float>(longest));
    std::vector<float*> inputs, outputs;
    for (auto& channel : in) inputs.push_back(channel.data());
    for (auto& channel : block) outputs.push_back(channel.data());
    std::vector<const float*> key(instance.sidechainActive() ? instance.sidechainChannels() : 0);
    std::vector<host::OutputEvent> storage(1024);
    host::OutputEvents heard;
    heard.storage = storage;
    std::vector<host::Event> now;
    now.reserve(events.size());

    if (!instance.startProcessing()) return out;
    out.ok = true;
    std::size_t next = 0, cycle = 0;
    for (std::int64_t at = 0; at < stimulus.frames();) {
        const auto n = static_cast<std::uint32_t>(
            std::min<std::int64_t>(blocks[cycle++ % blocks.size()], stimulus.frames() - at));
        for (std::size_t c = 0; c < in.size(); ++c)
            std::copy_n((c % 2 ? stimulus.right : stimulus.left).begin() + at, n, in[c].begin());
        now.clear();
        for (; next < events.size() && events[next].frame < at + n; ++next) {
            now.push_back(events[next].event);
            now.back().time = static_cast<std::uint32_t>(events[next].frame - at);
        }
        host::ProcessBlock call;
        call.inputs = inputs.empty() ? nullptr : inputs.data();
        call.inputChannels = static_cast<std::uint32_t>(inputs.size());
        // An activated key hears the same passage with channels exchanged.
        // Use the unmodified stimulus even if the effect processes in place.
        for (std::size_t c = 0; c < key.size(); ++c)
            key[c] = (c % 2 ? stimulus.left : stimulus.right).data() + at;
        call.sidechain = key.empty() ? nullptr : key.data();
        call.sidechainChannels = static_cast<std::uint32_t>(key.size());
        call.outputs = outputs.data();
        call.outputChannels = mains;
        call.auxOutputs = extras ? outputs.data() + mains : nullptr;
        call.auxOutputChannels = extras;
        call.frames = n;
        call.events = now;
        call.steadyTime = at;
        heard.clear();
        const auto start = std::chrono::steady_clock::now();
        const bool processed = instance.process(call, &heard);
        const std::chrono::duration<double, std::milli> spent =
            std::chrono::steady_clock::now() - start;
        if (timed) timed(spent.count());
        out.ok = out.ok && processed;
        for (std::size_t c = 0; c < block.size(); ++c)
            std::copy_n(block[c].begin(), n, out.channels[c].begin() + at);
        at += n;
    }
    instance.stopProcessing();
    return out;
}

}  // namespace supple::tool
