// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "test_signals.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <numbers>
#include <random>
#include <utility>

namespace supple::dsp_commands::test {
namespace fs = std::filesystem;

const char* signalName(Signal s) {
    switch (s) {
        case Signal::Sine:
            return "sine";
        case Signal::Sweep:
            return "sweep";
        case Signal::Impulse:
            return "impulse";
        case Signal::Noise:
            return "noise";
        case Signal::Notes:
            return "notes";
        case Signal::Note:
            return "note";
        case Signal::File:
            return "file";
        default:
            return "silence";
    }
}

schema::Schema<Signal> signalSchema() {
    return schema::enumeration<Signal>({{Signal::Sine, "sine"},
                                        {Signal::Sweep, "sweep"},
                                        {Signal::Impulse, "impulse"},
                                        {Signal::Noise, "noise"},
                                        {Signal::Silence, "silence"},
                                        {Signal::Notes, "notes"},
                                        {Signal::Note, "note"},
                                        {Signal::File, "file"}});
}

Status checkPlayable(Signal s, bool instrument, const std::string& plugin, bool fileGiven,
                     const std::string& path) {
    if (s != Signal::Silence && forInstruments(s) != instrument)
        return Error("dsp.signal",
                     plugin +
                         (instrument ? " is an instrument: it plays notes, not "
                                     : " is an effect: it takes audio, not ") +
                         signalName(s),
                     path,
                     instrument ? "use notes, note or silence"
                                : "use sine, sweep, impulse, noise, silence or file");
    if (s == Signal::File && !fileGiven)
        return Error("dsp.file", "the file signal plays audio_file, which is not given",
                     "/audio_file", "give audio_file a WAV, FLAC or MP3 to play");
    return {};
}

audio::AudioData stimulus(Signal s, double rate, double seconds, double levelDb, double hz) {
    const auto frames = static_cast<std::size_t>(std::llround(rate * seconds));
    audio::AudioData a;
    a.sampleRate = rate;
    std::vector<float> x(frames, 0.0f);
    const double amp = std::pow(10.0, levelDb / 20.0);
    const double twoPi = 2.0 * std::numbers::pi;
    switch (s) {
        case Signal::Sine:
            for (std::size_t i = 0; i < frames; ++i)
                x[i] =
                    static_cast<float>(amp * std::sin(twoPi * hz * static_cast<double>(i) / rate));
            break;
        case Signal::Sweep: {
            // Exponential, 20 Hz to 20 kHz (or 0.45 of the rate).
            const double f0 = 20.0, f1 = std::min(20000.0, 0.45 * rate);
            const double k = std::log(f1 / f0);
            for (std::size_t i = 0; i < frames; ++i) {
                const double t = static_cast<double>(i) / rate;
                const double phase = twoPi * f0 * seconds / k * (std::exp(t / seconds * k) - 1.0);
                x[i] = static_cast<float>(amp * std::sin(phase));
            }
            break;
        }
        case Signal::Impulse:
            if (frames > 0) x[0] = static_cast<float>(amp);
            break;
        case Signal::Noise: {
            // Pink (Paul Kellet's filter on seeded white noise), without DC,
            // peaking at the level like every other signal.
            std::mt19937 rng(0x5eed1234u);
            std::uniform_real_distribution<double> white(-1.0, 1.0);
            double b0 = 0, b1 = 0, b2 = 0, b3 = 0, b4 = 0, b5 = 0, b6 = 0, sum = 0;
            std::vector<double> y(frames);
            for (std::size_t i = 0; i < frames; ++i) {
                const double w = white(rng);
                b0 = 0.99886 * b0 + w * 0.0555179;
                b1 = 0.99332 * b1 + w * 0.0750759;
                b2 = 0.96900 * b2 + w * 0.1538520;
                b3 = 0.86650 * b3 + w * 0.3104856;
                b4 = 0.55000 * b4 + w * 0.5329522;
                b5 = -0.7616 * b5 - w * 0.0168980;
                y[i] = b0 + b1 + b2 + b3 + b4 + b5 + b6 + w * 0.5362;
                b6 = w * 0.115926;
                sum += y[i];
            }
            const double mean = frames ? sum / static_cast<double>(frames) : 0.0;
            double peak = 0.0;
            for (double& v : y) peak = std::max(peak, std::abs(v -= mean));
            const double scale = peak > 0.0 ? amp / peak : 0.0;
            for (std::size_t i = 0; i < frames; ++i) x[i] = static_cast<float>(y[i] * scale);
            break;
        }
        case Signal::Silence:
        case Signal::Notes:  // an instrument's: notes, no audio
        case Signal::Note:
        case Signal::File:  // the file's own (fileSignal)
            break;
    }
    a.channels.assign(2, x);
    return a;
}

Result<audio::AudioData> fileSignal(const std::string& path, double rate,
                                    std::vector<std::string>& log) {
    if (!fs::path(path).is_absolute())
        return Error("dsp.file", "audio_file is not an absolute path", "/audio_file",
                     "give the file's full path");
    auto info = audio::inspect(path);
    if (!info) return std::move(info).error().at("/audio_file");
    if (info->sampleRate > 0 &&
        static_cast<double>(info->frames) / info->sampleRate > kFileReadSeconds)
        return Error("dsp.file",
                     "audio_file is " +
                         std::to_string(std::lround(info->frames / info->sampleRate)) +
                         " s long; at most its first 60 s would play",
                     "/audio_file", "give a file of 10 minutes or less: a section of it");
    auto audio = audio::readAudio(path);
    if (!audio) return std::move(audio).error().at("/audio_file");
    if (audio->channels.empty() || audio->frames() == 0)
        return Error("dsp.file", "audio_file holds no audio", "/audio_file",
                     "give a WAV, FLAC or MP3 with at least one frame");
    if (audio->truncated) log.push_back("audio_file is truncated; playing what is there");
    if (audio->channels.size() > 2) {
        log.push_back("audio_file has " + std::to_string(audio->channels.size()) +
                      " channels; the first two played");
        audio->channels.resize(2);
    }
    if (audio->channels.size() == 1) audio->channels.push_back(audio->channels.front());
    // Cut before resampling, so only what plays is resampled.
    auto cut = [&](double at) {
        const auto most = static_cast<std::size_t>(std::llround(kFileSeconds * at));
        if (audio->frames() <= most) return false;
        for (auto& c : audio->channels) c.resize(most);
        return true;
    };
    if (cut(audio->sampleRate))
        log.push_back("audio_file is longer than 60 s; its first 60 s played");
    if (audio->sampleRate != rate) {
        log.push_back("audio_file is at " + std::to_string(std::lround(audio->sampleRate)) +
                      " Hz; resampled to " + std::to_string(std::lround(rate)) + " Hz");
        auto resampled = audio::resample(*audio, rate);
        if (!resampled) return std::move(resampled).error().at("/audio_file");
        audio = std::move(resampled);
        cut(rate);  // the resampler's rounding
    }
    audio->sampleRate = rate;
    return std::move(*audio);
}

std::vector<sandbox::TimedEvent> noteEvents(Signal s, double rate, double seconds) {
    std::vector<sandbox::TimedEvent> out;
    auto add = [&](double at, int key, bool on) {
        sandbox::TimedEvent e;
        e.sample = static_cast<std::int64_t>(std::llround(at * seconds * rate));
        e.event.kind = on ? host::Event::Kind::NoteOn : host::Event::Kind::NoteOff;
        e.event.key = static_cast<std::int16_t>(key);
        e.event.velocity = 0.8;
        out.push_back(e);
    };
    if (s == Signal::Notes) {
        add(0.0, 60, true);
        add(0.2, 60, false);
        for (int key : {60, 64, 67}) add(0.3, key, true);
        for (int key : {60, 64, 67}) add(0.8, key, false);
    } else if (s == Signal::Note) {
        add(0.0, 69, true);
        add(0.8, 69, false);
    }
    return out;
}

}  // namespace supple::dsp_commands::test
