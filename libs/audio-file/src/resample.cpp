// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "supple/audio/audio_file.h"

#include <algorithm>
#include <cmath>
#include <optional>

#include "supple/dsp/dsp.h"

namespace supple::audio {
namespace {
Status check(double sourceRate, std::size_t channels, double targetRate) {
    if (std::isfinite(targetRate) && targetRate > 0 && std::isfinite(sourceRate) &&
        sourceRate > 0 && channels > 0)
        return {};
    return Error{"audio.resample", "Invalid audio data or sample rate", "",
                 "Provide planar audio and positive finite source and target rates"};
}
}  // namespace

Status resample(FrameSource& source, double targetRate, FrameSink& to) {
    const std::size_t channels = source.channels();
    if (auto sound = check(source.sampleRate(), channels, targetRate); !sound) return sound;
    const dsp::WindowedResampler rates(source.frames(), source.sampleRate(), targetRate);
    if (auto begun = to.begin(targetRate, channels, rates.frames()); !begun) return begun;
    FrameBlock out(channels);
    std::optional<FrameBlock> in;
    for (std::int64_t at = 0; at < rates.frames();) {
        const auto count =
            std::min(static_cast<std::int64_t>(FrameBlock::kRun), rates.frames() - at);
        const auto window = rates.reads(at, count);
        const auto needed = static_cast<std::size_t>(window.count);
        if (!in || in->frames() < needed) in.emplace(channels, needed);
        if (auto got = source.read(window.first, needed, in->data()); !got) return got;
        for (std::size_t c = 0; c < channels; ++c)
            rates.process(at, {in->channel(c), needed},
                          {out.channel(c), static_cast<std::size_t>(count)});
        if (auto put = to.write(out.data(), static_cast<std::size_t>(count)); !put) return put;
        at += count;
    }
    return {};
}

Result<AudioData> resample(const AudioData& data, double targetRate) {
    if (auto sound = check(data.sampleRate, data.channelCount(), targetRate); !sound)
        return std::move(sound).error();
    const auto frames = data.frames();
    for (const auto& channel : data.channels)
        if (channel.size() != frames)
            return Error{"audio.resample", "Channel lengths differ", "",
                         "Use the same frame count for each channel"};
    AudioData out;
    out.sampleRate = targetRate;
    out.truncated = data.truncated;
    out.channels.reserve(data.channelCount());
    for (const auto& channel : data.channels)
        out.channels.push_back(dsp::resample(channel, data.sampleRate, targetRate));
    return out;
}
}  // namespace supple::audio
