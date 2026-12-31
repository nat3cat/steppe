// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include <doctest/doctest.h>
#include <supple/test/result.h>

#include <algorithm>
#include <cmath>
#include <string_view>
#include <thread>

#include <supple/base/files.h>
#include <supple/codecs/codecs.h>
#include "../../../tests/file_platform.h"

using namespace supple;

namespace {
audio::AudioData tone(double rate, std::size_t channels, double seconds) {
    audio::AudioData d;
    d.sampleRate = rate;
    d.channels.assign(channels, std::vector<float>(static_cast<std::size_t>(rate * seconds)));
    for (std::size_t c = 0; c < channels; ++c)
        for (std::size_t i = 0; i < d.frames(); ++i)
            d.channels[c][i] = static_cast<float>(
                0.5 * std::sin(2 * M_PI * (440.0 + 110.0 * double(c)) * double(i) / rate));
    return d;
}
bool contains(const std::vector<std::uint8_t>& bytes, std::string_view text) {
    return std::search(bytes.begin(), bytes.end(), text.begin(), text.end()) != bytes.end();
}
double rms(const std::vector<float>& x, std::size_t from, std::size_t to) {
    double sum = 0;
    for (std::size_t i = from; i < to; ++i) sum += double(x[i]) * double(x[i]);
    return std::sqrt(sum / double(to - from));
}
}  // namespace

TEST_CASE("MP3: CBR and VBR decode to the same length and level, with tags, deterministically") {
    const auto d = tone(48000, 2, 1.0);
    for (bool vbr : {false, true}) {
        codecs::Mp3Options options;
        options.vbr = vbr;
        options.bitrateKbps = 192;
        options.tags.title = "Café";
        options.tags.isrc = "USRC17607839";
        options.tags.software = "Test";
        auto bytes = requireValue(codecs::encodeMp3(d, options));
        CHECK(codecs::encodeMp3(d, options).value() == bytes);  // byte-identical
        CHECK(contains(bytes, "ID3"));
        CHECK(contains(bytes, "TIT2"));
        CHECK(contains(bytes, "TSRC"));
        CHECK(contains(bytes, vbr ? "Xing" : "Info"));
        CHECK(contains(bytes, "LAME3.100"));
        auto decoded = requireValue(audio::readAudio(bytes));
        CHECK(decoded.sampleRate == 48000);
        CHECK(decoded.channelCount() == 2);
        // Gapless: the LAME header's delay and padding give back the length.
        CHECK(std::abs(double(decoded.frames()) - double(d.frames())) <= 1152);
        CHECK(rms(decoded.channels[0], 4800, 43200) ==
              doctest::Approx(rms(d.channels[0], 4800, 43200)).epsilon(0.05));
    }
    auto mono = requireValue(codecs::encodeMp3(tone(44100, 1, 0.2)));
    CHECK(audio::readAudio(mono)->channelCount() == 1);
    CHECK_FALSE(codecs::encodeMp3(tone(96000, 2, 0.1)));
    CHECK_FALSE(codecs::encodeMp3(tone(48000, 3, 0.1)));
}

TEST_CASE("Ogg Vorbis: a round trip keeps length and level; comments; deterministic") {
    const auto d = tone(44100, 2, 1.0);
    codecs::VorbisOptions options;
    options.quality = 5;
    options.serial = 1234;
    options.tags.title = "Loop";
    options.tags.picture = {0x89, 'P', 'N', 'G'};
    options.tags.pictureMime = "image/png";
    auto bytes = requireValue(codecs::encodeVorbis(d, options));
    CHECK(codecs::encodeVorbis(d, options).value() == bytes);
    CHECK(contains(bytes, "OggS"));
    CHECK(contains(bytes, "TITLE=Loop"));
    CHECK(contains(bytes, "METADATA_BLOCK_PICTURE="));
    auto decoded = requireValue(audio::readAudio(bytes));
    CHECK(decoded.sampleRate == 44100);
    CHECK(decoded.frames() == d.frames());  // granule positions trim exactly
    CHECK(rms(decoded.channels[1], 4410, 39690) ==
          doctest::Approx(rms(d.channels[1], 4410, 39690)).epsilon(0.05));
    options.serial = 99;
    CHECK(codecs::encodeVorbis(d, options).value() != bytes);
    CHECK_FALSE(audio::readAudio(std::span<const std::uint8_t>(bytes).first(60)));
    options.quality = 11;
    CHECK_FALSE(codecs::encodeVorbis(d, options));
}

TEST_CASE("Ogg Vorbis files are read like the others") {
    const auto dir = test::uniqueTempDir("supple-vorbis-");
    const auto file = dir / "sound.ogg";
    const auto bytes = requireValue(codecs::encodeVorbis(tone(44100, 2, 1.0)));
    REQUIRE(writeFileAtomic(file, bytes));
    const auto whole = requireValue(audio::readAudio(bytes));
    REQUIRE(whole.frames() == 44100);
    CHECK_FALSE(whole.truncated);
    CHECK(requireValue(audio::readAudio(file)).channels == whole.channels);
    const auto info = requireValue(audio::inspect(file));
    CHECK(info.container == audio::Container::Vorbis);
    CHECK(info.sampleRate == 44100);
    CHECK(info.channels == 2);
    CHECK(info.frames == 44100);
    bool cut = false;
    const auto head =
        requireValue(audio::readAudioHead(file, {.maxFrames = 1000, .firstFrame = 30000}, &cut));
    CHECK(cut);
    REQUIRE(head.frames() == 1000);
    CHECK(std::equal(head.channels[1].begin(), head.channels[1].end(),
                     whole.channels[1].begin() + 30000));
    CHECK(requireError(audio::FrameReader::open(file)).code == "audio.sequential");

    // Two files in one: played on when they are alike, refused when they are not.
    const auto joined = [&](double rate, std::size_t channels) {
        auto both = bytes;
        const auto more = requireValue(
            codecs::encodeVorbis(tone(rate, channels, 0.5), {.serial = 2, .tags = {}}));
        both.insert(both.end(), more.begin(), more.end());
        return audio::readAudio(both);
    };
    CHECK(requireValue(joined(44100, 2)).frames() == 44100 + 22050);
    CHECK(requireError(joined(44100, 1)).code == "audio.decode");
    CHECK(requireError(joined(48000, 2)).code == "audio.decode");

    // A page lost in the middle: what is left, and it says so.
    auto damaged = requireValue(codecs::encodeVorbis(tone(44100, 2, 10.0)));
    REQUIRE(damaged.size() > 30000);
    damaged[damaged.size() / 2] ^= 0x55;
    const auto rest = requireValue(audio::readAudio(damaged));
    CHECK(rest.truncated);
    CHECK(rest.frames() > 300000);
    CHECK(rest.frames() < 441000);
    std::filesystem::remove_all(dir);
}

TEST_CASE("a distant place in an MP3 or Ogg file is what decoding up to it gives") {
    const auto dir = test::uniqueTempDir("supple-seek-");
    // Bursts of noise between quiet tones: MP3 saves up bits for them, so that its
    // frames need those before them.
    const auto sound = [](double rate, std::size_t channels) {
        auto d = tone(rate, channels, 40.0);
        std::uint32_t noise = 1;
        for (std::size_t c = 0; c < channels; ++c)
            for (std::size_t i = 0; i < d.frames(); ++i) {
                noise = noise * 1664525u + 1013904223u;
                const bool burst = i % 30000 > 28000;
                d.channels[c][i] *= burst ? 0.5f : 0.02f;
                if (burst) d.channels[c][i] += static_cast<float>(noise >> 8) / (1u << 25);
            }
        return d;
    };
    struct Kind {
        const char* name;
        std::vector<std::uint8_t> bytes;
    };
    std::vector<Kind> kinds;
    const auto mp3 = [&](const char* name, double rate, std::size_t channels, bool vbr, int kbps) {
        codecs::Mp3Options options;
        options.vbr = vbr;
        options.bitrateKbps = kbps;
        kinds.push_back({name, requireValue(codecs::encodeMp3(sound(rate, channels), options))});
    };
    mp3("320.mp3", 48000, 2, false, 320);
    mp3("64.mp3", 44100, 2, false, 64);
    mp3("vbr.mp3", 44100, 2, true, 0);
    mp3("low.mp3", 22050, 1, false, 32);
    kinds.push_back({"sound.ogg", requireValue(codecs::encodeVorbis(sound(44100, 2)))});
    for (const Kind& kind : kinds) {
        CAPTURE(kind.name);
        REQUIRE(writeFileAtomic(dir / kind.name, kind.bytes));
        const auto whole = requireValue(audio::readAudio(dir / kind.name));
        const auto frames = static_cast<std::int64_t>(whole.frames());
        auto reader = requireValue(audio::SeekReader::open(dir / kind.name));
        std::vector<std::vector<float>> got(whole.channelCount(), std::vector<float>(3000));
        std::vector<float*> into;
        for (auto& channel : got) into.push_back(channel.data());
        // Far apart, so that none of them is near the one before.
        for (int i = 0; i < 40; ++i) {
            const std::int64_t first = (std::int64_t{i} * 17 % 40) * (frames - 3000) / 40 + i;
            CAPTURE(first);
            REQUIRE(reader.read(first, 3000, into.data()));
            for (std::size_t c = 0; c < got.size(); ++c)
                CHECK(std::equal(got[c].begin(), got[c].end(), whole.channels[c].begin() + first));
        }
        // And back from a place that it doesn't have, once it is cut off.
        std::filesystem::resize_file(dir / kind.name, kind.bytes.size() / 2);
        auto cut = requireValue(audio::SeekReader::open(dir / kind.name));
        for (const std::int64_t first : {std::int64_t{0}, frames / 4, std::int64_t{0}}) {
            CAPTURE(first);
            REQUIRE(cut.read(frames - 1, 1, into.data()));
            REQUIRE(cut.read(first, 3000, into.data()));
            for (std::size_t c = 0; c < got.size(); ++c)
                CHECK(std::equal(got[c].begin(), got[c].end(), whole.channels[c].begin() + first));
        }
    }
    std::filesystem::remove_all(dir);
}

TEST_CASE("encoders on several threads at once give the same bytes (run under tsan)") {
    const auto d = tone(44100, 2, 0.2);
    const auto mp3 = codecs::encodeMp3(d).value();
    const auto ogg = codecs::encodeVorbis(d).value();
    std::vector<std::vector<std::uint8_t>> results(8);
    std::vector<std::thread> threads;
    for (std::size_t i = 0; i < results.size(); ++i)
        threads.emplace_back([&d, &results, i] {
            results[i] = i % 2 ? codecs::encodeVorbis(d).value() : codecs::encodeMp3(d).value();
        });
    for (auto& t : threads) t.join();
    for (std::size_t i = 0; i < results.size(); ++i) CHECK(results[i] == (i % 2 ? ogg : mp3));
}
