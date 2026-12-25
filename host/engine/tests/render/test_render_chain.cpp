// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// The steps between a render and its files, a run of frames at a time: what
// they make is what working on the whole sound at once makes, sample for sample.
#include <doctest/doctest.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <random>

#include "disk/disk_audio.h"
#include "engine_fixture.h"
#include "render/render_chain.h"
#include "supple/audio/audio_store.h"
#include "supple/base/files.h"
#include "supple/dsp/dsp.h"
#include "supple/test/result.h"

using namespace supple;
using namespace supple::engine;
using engine_fixture::ProcessTempDir;
namespace fs = std::filesystem;

namespace {
// Sound that is kept goes to a folder of the test's, `most` samples of it held.
struct Scratch {
    ProcessTempDir dir{"render-chain-scratch-", true};
    MediaCacheOptions before = MediaCacheTestAccess::defaults();
    explicit Scratch(std::int64_t most) {
        MediaCacheTestAccess::defaults().folder = dir.path;
        MediaCacheTestAccess::defaults().streamAbove = most;
    }
    ~Scratch() { MediaCacheTestAccess::defaults() = before; }
};

// Noise with silence at both ends and peaks far over full scale.
audio::AudioData burst(std::size_t frames, double rate, unsigned seed) {
    std::mt19937 random(seed);
    std::uniform_real_distribution<float> level(-0.4f, 0.4f);
    audio::AudioData data;
    data.sampleRate = rate;
    data.channels.assign(2, std::vector<float>(frames));
    for (auto& channel : data.channels) {
        for (std::size_t i = frames / 10; i < frames - frames / 5; ++i) channel[i] = level(random);
        for (std::size_t i = frames / 7; i < frames; i += 1 + frames / 5) channel[i] *= 6;
        if (frames > 40) channel[frames - frames / 5 - 1] = 1.9f;
    }
    return data;
}

RenderSound soundOf(const audio::AudioData& data) {
    RenderSound sound;
    audio::HeldAudio held(data);
    REQUIRE(copyFrames(held, sound.sink()));
    return sound;
}

// The gain envelope over the whole sound, as the limiter defines it, without
// the final trim.
void limitWhole(audio::AudioData& data, double ceiling) {
    const std::size_t frames = data.frames();
    const int factor = data.sampleRate <= 48000 ? 4 : data.sampleRate <= 96000 ? 2 : 1;
    std::vector<double> gain(frames, 1.0), peaks(frames);
    for (const auto& channel : data.channels) {
        dsp::PolyphaseUpsampler between;
        if (factor > 1) between.prepare(factor);
        std::array<double, 4> phases{};
        for (std::size_t i = 0; i < frames + 16; ++i) {
            const float sample = i < frames ? channel[i] : 0.0f;
            if (i < frames) peaks[i] = std::max(peaks[i], std::abs(double(sample)));
            if (factor == 1) continue;
            between.process(sample, std::span<double>(phases.data(), std::size_t(factor)));
            if (i >= 16)
                for (int p = 0; p < factor; ++p)
                    peaks[i - 16] = std::max(peaks[i - 16], std::abs(phases[std::size_t(p)]));
        }
    }
    for (std::size_t i = 0; i < frames; ++i)
        if (peaks[i] > ceiling) gain[i] = ceiling / peaks[i];
    const double attack = 1.0 / std::max(1.0, data.sampleRate * 0.005);
    for (std::size_t i = frames; i-- > 1;) gain[i - 1] = std::min(gain[i - 1], gain[i] + attack);
    double envelope = 1.0;
    for (std::size_t i = 0; i < frames; ++i) {
        envelope = std::min(gain[i], envelope + 1.0 / std::max(1.0, data.sampleRate * 0.05));
        for (auto& channel : data.channels) channel[i] = float(double(channel[i]) * envelope);
    }
}

void scale(audio::AudioData& data, double gain) {
    for (auto& channel : data.channels)
        for (float& sample : channel) sample = float(double(sample) * gain);
}
double truePeak(const audio::AudioData& data) {
    audio::HeldAudio held(data);
    return requireValue(measureRender(held)).truePeak;
}
}  // namespace

TEST_CASE("a render's sound is the same, worked on in runs or whole, held or on the disk") {
    for (const std::int64_t held : {std::int64_t{1} << 24, std::int64_t{1000}}) {
        const Scratch scratch(held);
        for (const auto& [rate, frames] : {std::pair{48000., 150001},
                                           {48000., 16384},
                                           {48000., 16385},
                                           {48000., 16400},
                                           {44100., 100003},
                                           {96000., 90001},
                                           {192000., 70001},
                                           {8000., 40009},
                                           {48000., 60},
                                           {48000., 16},
                                           {48000., 7}}) {
            INFO(rate << " Hz, " << frames << " frames, " << held << " held");
            auto whole = burst(std::size_t(frames), rate, unsigned(frames));
            RenderSound sound = soundOf(whole);

            // The tail of a loop wraps, more than once where it is longer.
            const std::size_t range = std::size_t(frames) * 2 / 5;
            sound.foldLoop(std::int64_t(range));
            for (auto& channel : whole.channels) {
                for (std::size_t i = range; i < channel.size(); ++i)
                    channel[i % range] += channel[i];
                channel.resize(range);
            }
            CHECK(bool(requireValue(audio::readAll(sound)).channels == whole.channels));

            REQUIRE(sound.normalize(rs::NormalizeMode::Rms, -9, false));
            audio::HeldAudio level(whole);
            const double gain = requireValue(normalizationGain(
                requireValue(measureLevel(level, rs::NormalizeMode::Rms)), -9, false));
            scale(whole, gain);
            CHECK(bool(requireValue(audio::readAll(sound)).channels == whole.channels));

            REQUIRE(sound.limitTruePeak(-3));
            limitWhole(whole, std::pow(10.0, -3 / 20.0));
            if (const double peak = truePeak(whole); peak > -3)
                scale(whole, std::pow(10.0, (-3 - peak) / 20.0));
            CHECK(bool(requireValue(audio::readAll(sound)).channels == whole.channels));

            sound.foldMono();
            for (std::size_t i = 0; i < range; ++i)
                whole.channels[0][i] =
                    float(0.5 * (double(whole.channels[0][i]) + double(whole.channels[1][i])));
            whole.channels.resize(1);
            const auto cut = requireValue(sound.trimSilence(true, true, -20));
            const auto loud = [](float v) { return std::abs(double(v)) >= 0.1; };
            auto& mono = whole.channels[0];
            auto first = std::find_if(mono.begin(), mono.end(), loud);
            if (first == mono.end()) first = mono.end() - 1;
            const auto last = std::find_if(mono.rbegin(), std::make_reverse_iterator(first), loud);
            CHECK(cut == first - mono.begin());
            CHECK(bool(requireValue(audio::readAll(sound)).channels[0] ==
                       std::vector<float>(first, std::max(last.base(), first + 1))));

            auto trimmed = requireValue(audio::readAll(sound));
            const double other = rate == 44100 ? 48000 : 44100;
            auto converted = requireValue(sound.resampled(other));
            CHECK(bool(requireValue(audio::readAll(converted)).channels ==
                       requireValue(audio::resample(trimmed, other)).channels));
        }
        // What the disk kept has gone with the sounds.
        CHECK(fs::is_empty(scratch.dir.path));
    }
}

TEST_CASE("a render's sound stops where its reader says so, whatever reads it") {
    const auto data = burst(100000, 48000, 1);
    int runs = 0, most = 1 << 30;
    RenderSound sound([&](std::size_t) -> Status {
        if (++runs > most) return Error("test.stop", "stopped", {}, "go on");
        return {};
    });
    audio::HeldAudio held(data);
    REQUIRE(copyFrames(held, sound.sink()));
    const auto stopped = [&](const Status& status) {
        REQUIRE_FALSE(status);
        CHECK(status.error().code == "test.stop");
        CHECK(runs == most + 1);
        runs = 0;
    };
    most = 0;
    stopped(sound.resample(44100));
    stopped(sound.normalize(rs::NormalizeMode::LufsI, -14, false));
    stopped(sound.limitTruePeak(-1));
    most = 3;
    stopped(sound.limitTruePeak(-1));
    if (const auto trimmed = sound.trimSilence(true, true, 20); !trimmed)
        stopped(trimmed.error());
    else
        FAIL("it was not stopped");
    // The file it was going to has no name yet, and leaves nothing.
    const ProcessTempDir dir("render-chain-", true);
    stopped(writeRenderFile(dir.path / "out.wav", sound, {}, {}));
    CHECK(fs::is_empty(dir.path));
    most = 1 << 30;
    REQUIRE(writeRenderFile(dir.path / "out.wav", sound, {}, {}));
    CHECK(requireValue(audio::readAudio(dir.path / "out.wav")).frames() == 100000);
}

TEST_CASE("a written render is measured as it decodes, and one that was cut is refused") {
    const ProcessTempDir dir("render-chain-", true);
    const auto data = burst(60000, 48000, 2);
    audio::HeldAudio held(data);
    for (const auto format : {rs::Format::Wav, rs::Format::Aiff, rs::Format::Flac, rs::Format::Mp3,
                              rs::Format::Vorbis}) {
        RenderEncoding encoding;
        encoding.format = format;
        encoding.bitDepth = format == rs::Format::Mp3 || format == rs::Format::Vorbis ? 0 : 24;
        const fs::path path = dir.path / ("out" + encoding.extension());
        INFO(path);
        REQUIRE(writeRenderFile(path, held, encoding, {}));
        const auto decoded = requireValue(audio::readAudio(path));
        audio::HeldAudio whole(decoded);
        const auto expected = requireValue(measureRender(whole));
        const auto measured = requireValue(measureFile(path));
        CHECK(measured.integrated == expected.integrated);
        CHECK(measured.lra == expected.lra);
        CHECK(measured.truePeak == expected.truePeak);
        CHECK(measured.seconds == expected.seconds);
    }
    const fs::path cut = dir.path / "out.wav";
    fs::resize_file(cut, fs::file_size(cut) / 2);
    CHECK(requireError(measureFile(cut)).code == "audio.read");
}

TEST_CASE("normalization takes no sound that is not finite, nor makes any") {
    for (const double target : {1e308, 800.0}) {
        audio::AudioData data;
        data.sampleRate = 48000;
        data.channels.assign(2, std::vector<float>(4800, 0.25f));
        RenderSound sound = soundOf(data);
        const auto error = requireError(sound.normalize(rs::NormalizeMode::Peak, target, false));
        CHECK(error.code == "render.normalize");
        CHECK_FALSE(error.hint.empty());
        CHECK(bool(requireValue(audio::readAll(sound)).channels == data.channels));
    }
    for (const float sample :
         {std::numeric_limits<float>::infinity(), std::numeric_limits<float>::quiet_NaN()}) {
        audio::AudioData data;
        data.sampleRate = 48000;
        data.channels.assign(2, std::vector<float>(4800, 0.25f));
        data.channels[1][100] = sample;
        RenderSound sound = soundOf(data);
        const auto error = requireError(sound.normalize(rs::NormalizeMode::Peak, -1, false));
        CHECK(error.code == "render.normalize");
        CHECK(error.path == "/normalize");
        CHECK_FALSE(error.hint.empty());
        CHECK(requireError(sound.limitTruePeak(-1)).code == "render.normalize");
        CHECK(requireValue(audio::readAll(sound)).channels[0] == data.channels[0]);
    }
}
