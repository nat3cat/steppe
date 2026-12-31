// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include <doctest/doctest.h>
#include <supple/test/result.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <limits>
#include <thread>

#include <supple/audio/audio_file.h>
#include <supple/audio/wav_stream.h>
#include <supple/base/files.h>
#include "../../../tests/file_platform.h"
#include "../../../tests/wav_stream_test_support.h"
#if defined(_WIN32)
#include <io.h>
#include <windows.h>
#include <winioctl.h>
#else
#include <sys/stat.h>
#endif

using namespace supple::audio;
namespace fs = std::filesystem;

namespace {
AudioData tone(std::size_t frames, double rate, unsigned channels) {
    AudioData d;
    d.sampleRate = rate;
    d.channels.assign(channels, std::vector<float>(frames));
    for (unsigned c = 0; c < channels; ++c)
        for (std::size_t i = 0; i < frames; ++i)
            d.channels[c][i] = static_cast<float>(
                0.5 * std::sin(2 * M_PI * 440.0 * static_cast<double>(i) / rate + c));
    return d;
}
const fs::path kData = fs::path(__FILE__).parent_path() / "data";

// Lets a file grow by GiB without committing the storage. False where the file
// system cannot; elsewhere than on Windows a file is sparse by itself.
bool makeSparse([[maybe_unused]] const fs::path& path) {
#if defined(_WIN32)
    std::error_code why;
    auto* stream = supple::openRegular(path, supple::FileOpen::Update, why);
    if (!stream) return false;
    DWORD bytes = 0;
    const auto handle = reinterpret_cast<HANDLE>(_get_osfhandle(_fileno(stream)));
    const bool sparse =
        DeviceIoControl(handle, FSCTL_SET_SPARSE, nullptr, 0, nullptr, 0, &bytes, nullptr) != 0;
    std::fclose(stream);
    return sparse;
#else
    return true;
#endif
}
}  // namespace

TEST_CASE("float32 WAV round trip is bit-exact") {
    auto d = tone(1000, 48000, 2);
    auto bytes = requireValue(encodeWav(d));
    CHECK(detect(bytes) == Container::Wav);
    auto back = requireValue(readAudio(bytes));
    CHECK(back.sampleRate == 48000);
    REQUIRE(back.channelCount() == 2);
    REQUIRE(back.frames() == 1000);
    CHECK(back.channels == d.channels);
}

TEST_CASE("RF64 header carries 64-bit sizes without allocating a payload") {
    constexpr std::uint64_t frames = (std::uint64_t{1} << 32) / 8 + 100;
    auto h = requireValue(wavHeader(frames, 2, 48000, SampleFormat::Float32));
    REQUIRE(h.size() == 80);
    CHECK(std::string(reinterpret_cast<const char*>(h.data()), 4) == "RF64");
    CHECK(std::string(reinterpret_cast<const char*>(h.data() + 12), 4) == "ds64");
    CHECK(std::string(reinterpret_cast<const char*>(h.data() + 72), 4) == "data");
    auto get64 = [&](std::size_t at) {
        std::uint64_t v = 0;
        for (int i = 7; i >= 0; --i) v = (v << 8) | h[at + i];
        return v;
    };
    CHECK(get64(20) == frames * 8 + 72);
    CHECK(get64(28) == frames * 8);
    CHECK(get64(36) == frames);
    auto small = requireValue(wavHeader(10, 2, 48000, SampleFormat::Pcm16));
    CHECK(small.size() == 44);
    CHECK(std::string(reinterpret_cast<const char*>(small.data()), 4) == "RIFF");
}

TEST_CASE("inspect reads little-endian RF64 and BW64 sizes from sparse files") {
    const auto path = fs::temp_directory_path() /
                      ("supple-inspect-rf64-" + std::to_string(supple::test::processId()) + ".wav");
    constexpr std::uint64_t frames = (std::uint64_t{1} << 30) + 3;
    auto header = requireValue(wavHeader(frames, 1, 48000, SampleFormat::Float32));
    for (const auto tag : {"RF64", "BW64"}) {
        std::copy_n(tag, 4, header.begin());
        {
            std::ofstream file(path, std::ios::binary | std::ios::trunc);
            file.write(reinterpret_cast<const char*>(header.data()),
                       static_cast<std::streamsize>(header.size()));
            file.seekp(static_cast<std::streamoff>(header.size() + frames * 4 - 1));
            file.put(0);
            REQUIRE(file.good());
        }
        auto info = requireValue(inspect(path));
        CHECK(info.frames == static_cast<std::int64_t>(frames));
        CHECK(info.sampleRate == 48000);
        CHECK_FALSE(info.truncated);
    }
    fs::remove(path);
}

TEST_CASE("inspect rejects short fmt chunks and overflowing chunk skips") {
    const auto path =
        fs::temp_directory_path() /
        ("supple-inspect-invalid-" + std::to_string(supple::test::processId()) + ".wav");
    auto header = wavHeader(0, 1, 48000, SampleFormat::Float32);
    REQUIRE(header);
    (*header)[16] = 0;  // fmt declares no payload, despite bytes that resemble one
    REQUIRE(supple::writeFileAtomic(path, *header));
    CHECK_FALSE(inspect(path));
    header = wavHeader(0, 1, 48000, SampleFormat::Float32);
    REQUIRE(header);
    std::vector<std::uint8_t> oversized{'J', 'U', 'N', 'K', 255, 255, 255, 255};
    header->insert(header->begin() + 12, oversized.begin(), oversized.end());
    REQUIRE(supple::writeFileAtomic(path, *header));
    CHECK_FALSE(inspect(path));  // must not wrap the skip and parse the following fmt
    fs::remove(path);
}

TEST_CASE("streamed WAV validates rates and rejects overflowing append sizes") {
    const auto path =
        fs::temp_directory_path() /
        ("supple-stream-bounds-" + std::to_string(supple::test::processId()) + ".wav");
    fs::remove(path);
    WavStreamWriter writer;
    for (double rate : {0.25, std::numeric_limits<double>::infinity(), 1e20}) {
        CHECK_FALSE(writer.open(path, rate, 2));
        CHECK_FALSE(fs::exists(path));
    }
    REQUIRE(writer.open(path, 48000, 2));
    CHECK(writer.append(nullptr, std::size_t{1} << (sizeof(std::size_t) * 8 - 3)).error().code ==
          "audio.stream_full");
    REQUIRE(writer.close());
    CHECK(readAudio(path)->frames() == 0);
    fs::remove(path);
}

TEST_CASE("inspect rejects malformed FLAC STREAMINFO") {
    const auto path =
        fs::temp_directory_path() /
        ("supple-inspect-flac-invalid-" + std::to_string(supple::test::processId()) + ".flac");
    auto encoded = requireValue(encodeFlac(tone(32, 48000, 1)));
    REQUIRE(supple::writeFileAtomic(path, encoded));
    REQUIRE(inspect(path));
    for (const unsigned size : {0u, 33u, 35u}) {
        auto malformed = encoded;
        malformed[7] = static_cast<std::uint8_t>(size);
        REQUIRE(supple::writeFileAtomic(path, malformed));
        auto result = requireError(inspect(path));
        CHECK(result.code == "audio.format");
    }
    auto zeroRate = encoded;
    zeroRate[18] = zeroRate[19] = 0;
    zeroRate[20] &= 0x0f;
    REQUIRE(supple::writeFileAtomic(path, zeroRate));
    CHECK_FALSE(inspect(path));
    fs::remove(path);
}

TEST_CASE("PCM WAV round trips within quantization + dither, deterministic by seed") {
    auto d = tone(4800, 44100, 1);
    for (auto fmt : {SampleFormat::Pcm16, SampleFormat::Pcm24}) {
        const double lsb = fmt == SampleFormat::Pcm16 ? 1.0 / 32768 : 1.0 / 8388608;
        auto a = encodeWav(d, {fmt, true, 7});
        auto b = encodeWav(d, {fmt, true, 7});
        auto c = encodeWav(d, {fmt, true, 8});
        REQUIRE(a);
        CHECK(*a == *b);
        CHECK(*a != *c);
        auto back = requireValue(readAudio(*a));
        double maxErr = 0;
        for (std::size_t i = 0; i < d.frames(); ++i)
            maxErr = std::max(
                maxErr, std::fabs(static_cast<double>(back.channels[0][i] - d.channels[0][i])));
        CHECK(maxErr <= 1.5 * lsb + 1e-9);
    }
    // Without dither, quantization error is at most half an LSB.
    auto nd = requireValue(readAudio(*encodeWav(d, {SampleFormat::Pcm16, false, 0})));
    double maxErr = 0;
    for (std::size_t i = 0; i < d.frames(); ++i)
        maxErr =
            std::max(maxErr, std::fabs(static_cast<double>(nd.channels[0][i] - d.channels[0][i])));
    CHECK(maxErr <= 0.5 / 32768 + 1e-9);
}

TEST_CASE("clipping at full scale, invalid inputs rejected") {
    AudioData d;
    d.sampleRate = 48000;
    d.channels = {{2.0f, -2.0f, 1.0f}};
    auto back = requireValue(readAudio(*encodeWav(d, {SampleFormat::Pcm16, false, 0})));
    CHECK(static_cast<double>(back.channels[0][0]) == doctest::Approx(32767.0 / 32768));
    CHECK(static_cast<double>(back.channels[0][1]) == -1.0);
    AudioData empty;
    CHECK(encodeWav(empty).error().code == "audio.encode");
    AudioData ragged;
    ragged.channels = {{0.f, 0.f}, {0.f}};
    CHECK_FALSE(encodeWav(ragged));
    std::vector<std::uint8_t> junk = {1, 2, 3, 4, 5};
    CHECK(readAudio(junk).error().code == "audio.format");
    CHECK(readAudio(fs::path("/nonexistent/x.wav")).error().code == "audio.open");
}

TEST_CASE("WAV encoding rejects rates below the header minimum") {
    AudioData data;
    data.channels = {{0.f}};
    for (double rate : {0.25, 0.75, 0.0, -1.0, std::numeric_limits<double>::quiet_NaN(),
                        std::numeric_limits<double>::infinity()}) {
        data.sampleRate = rate;
        auto encoded = requireError(encodeWav(data));
        CHECK(encoded.code == "audio.encode");
    }
    data.sampleRate = 1.0;
    auto encoded = requireValue(encodeWav(data));
    auto decoded = requireValue(readAudio(encoded));
    CHECK(decoded.sampleRate == 1.0);
}

TEST_CASE("FLAC and MP3 fixtures decode") {
    auto flac = requireValue(readAudio(kData / "sine440.flac"));
    CHECK(flac.sampleRate == 44100);
    CHECK(flac.channelCount() == 2);
    CHECK(flac.frames() == 11025);
    float peak = 0;
    for (float s : flac.channels[0]) peak = std::max(peak, std::fabs(s));
    CHECK(static_cast<double>(peak) == doctest::Approx(0.5).epsilon(0.01));
    auto mp3 = requireValue(readAudio(kData / "sine440.mp3"));
    CHECK(mp3.sampleRate == 44100);
    CHECK(mp3.channelCount() == 2);
    CHECK(mp3.frames() > 10000);
}

TEST_CASE("writeWav is atomic and creates directories") {
    const fs::path dir = fs::temp_directory_path() / "supple-audio-file-test";
    fs::remove_all(dir);
    const fs::path file = dir / "sub" / "out.wav";
    REQUIRE(writeWav(file, tone(100, 48000, 2)));
    CHECK(fs::exists(file));
    CHECK_FALSE(fs::exists(file.string() + ".tmp"));
    auto back = requireValue(readAudio(file));
    CHECK(back.frames() == 100);
    fs::remove_all(dir);
}

TEST_CASE("truncated WAV data decodes what is there and is flagged") {
    AudioData a;
    a.sampleRate = 48000;
    a.channels.assign(2, std::vector<float>(1000, 0.25f));
    WavOptions o;
    o.format = SampleFormat::Pcm16;
    auto bytes = encodeWav(a, o).value();
    CHECK_FALSE(readAudio(bytes).value().truncated);
    bytes.resize(bytes.size() - 100);
    auto r = requireValue(readAudio(bytes));
    CHECK(r.truncated);
    CHECK(r.frames() == 975);
}

TEST_CASE("PCM encoding maps NaN to zero and clamps infinities") {
    AudioData a;
    a.sampleRate = 48000;
    a.channels = {{std::nanf(""), std::numeric_limits<float>::infinity(),
                   -std::numeric_limits<float>::infinity(), 0.5f}};
    for (auto f : {SampleFormat::Pcm16, SampleFormat::Pcm24}) {
        WavOptions o;
        o.format = f;
        o.dither = false;
        auto back = requireValue(readAudio(encodeWav(a, o).value()));
        const auto& c = back.channels[0];
        CHECK(c[0] == 0.0f);
        CHECK(c[1] == doctest::Approx(1.0).epsilon(1e-4));
        CHECK(c[2] == -1.0f);
        CHECK(c[3] == 0.5f);
    }
}

TEST_CASE("resampling preserves channel layout and duration") {
    auto input = tone(4800, 48000, 2);
    auto output = requireValue(resample(input, 44100));
    CHECK(output.sampleRate == 44100);
    CHECK(output.channelCount() == 2);
    CHECK(output.frames() == 4410);
    input.truncated = true;
    CHECK(resample(input, 44100)->truncated);
    CHECK(std::abs(output.seconds() - input.seconds()) < 1e-12);
    CHECK_FALSE(resample(input, -1));
}

TEST_CASE("a streamed WAV is readable after every header update and after close") {
    const auto path = std::filesystem::temp_directory_path() /
                      ("supple-wav-stream-" + std::to_string(supple::test::processId()) + ".wav");
    supple::audio::WavStreamWriter w;
    REQUIRE(w.open(path, 48000, 2));
    std::vector<float> block(2 * 1000);
    for (std::size_t i = 0; i < 1000; ++i) {
        block[2 * i] = static_cast<float>(i) / 1000.0f;
        block[2 * i + 1] = -static_cast<float>(i) / 1000.0f;
    }
    REQUIRE(w.append(block.data(), 1000));
    REQUIRE(w.updateHeader());
    auto partial = supple::audio::readAudio(path);  // as a crash would leave it
    REQUIRE(partial);
    CHECK(partial->frames() == 1000);
    REQUIRE(w.append(block.data(), 500));
    REQUIRE(w.close());
    auto whole = requireValue(supple::audio::readAudio(path));
    CHECK(whole.frames() == 1500);
    CHECK(whole.channelCount() == 2);
    CHECK(whole.sampleRate == 48000.0);
    CHECK(double(whole.channels[0][999]) == doctest::Approx(0.999));
    CHECK(double(whole.channels[1][1499]) == doctest::Approx(-0.499));
    std::filesystem::remove(path);
}

TEST_CASE("streamed WAV sync failures keep the prefix and stop further appends") {
    const auto path = fs::temp_directory_path() /
                      ("supple-wav-sync-" + std::to_string(supple::test::processId()) + ".wav");
    struct Cleanup {
        fs::path path;
        ~Cleanup() { fs::remove(path); }
    } cleanup{path};
    WavStreamWriterTestAccess::Fault fault;
    WavStreamWriter writer;
    REQUIRE(writer.open(path, 48000, 1));
    WavStreamWriterTestAccess::inject(writer, fault);
    const std::array<float, 4> data{.25f, -.25f, .5f, -.5f};
    REQUIRE(writer.append(data.data(), data.size()));
    REQUIRE(writer.sync());
    CHECK(fault.syncCalls.load() == 1);
    REQUIRE(writer.append(data.data(), data.size()));
    fault.failSync = true;
    const auto synced = writer.sync();
    REQUIRE_FALSE(synced);
    CHECK(synced.error().code == "file.sync");
    CHECK(writer.frames() == 8);
    CHECK_FALSE(writer.append(data.data(), 1));
    fault.failSync = false;
    REQUIRE(writer.close());
    const auto read = requireValue(readAudio(path));
    CHECK(read.channels[0] == std::vector<float>{.25f, -.25f, .5f, -.5f, .25f, -.25f, .5f, -.5f});
}

TEST_CASE("streamed WAV write failures retain every complete physical frame") {
    const auto path = fs::temp_directory_path() /
                      ("supple-wav-short-" + std::to_string(supple::test::processId()) + ".wav");
    struct Cleanup {
        fs::path path;
        ~Cleanup() { fs::remove(path); }
    } cleanup{path};
    fs::remove(path);
    WavStreamWriter writer;
    REQUIRE(writer.open(path, 48000, 1));
    const std::vector<float> samples(128, .25f);
    REQUIRE(writer.append(samples.data(), 64));
    REQUIRE(writer.updateHeader());
    WavStreamWriterTestAccess::Fault fault{.bytes = 106};  // 26 frames and two trailing bytes
    WavStreamWriterTestAccess::inject(writer, fault);
    SUBCASE("short append") { CHECK_FALSE(writer.append(samples.data(), samples.size())); }
    SUBCASE("a buffered append fails at flush") {
        fault.buffered = true;
        REQUIRE(writer.append(samples.data(), samples.size()));
        fault.failFlush = true;
        CHECK_FALSE(writer.flush());
        fault.failFlush = false;
    }
    CHECK(writer.frames() == 90);
    CHECK_FALSE(writer.append(samples.data(), 1));  // failed targets never resume
    REQUIRE(writer.close());
    const auto info = requireValue(inspectWavStream(path));
    CHECK(info.headerFrames == 90);
    CHECK(info.fileFrames == 90);
    const auto decoded = requireValue(readAudio(path));
    CHECK(decoded.channels[0] == std::vector<float>(90, .25f));
}

TEST_CASE("streamed WAV repair validates both byte counts, not only complete frames") {
    const auto path = std::filesystem::temp_directory_path() /
                      ("supple-wav-lengths-" + std::to_string(supple::test::processId()) + ".wav");
    struct Cleanup {
        std::filesystem::path path;
        ~Cleanup() { std::filesystem::remove(path); }
    } cleanup{path};
    supple::audio::WavStreamWriter writer;
    REQUIRE(writer.open(path, 48000, 2));
    std::vector<float> data(2000, .25f);
    REQUIRE(writer.append(data.data(), 1000));
    REQUIRE(writer.close());
    const bool legacy = GENERATE(false, true);
    if (legacy) {
        AudioData old;
        old.sampleRate = 48000;
        old.channels.assign(2, std::vector<float>(1000, .25f));
        REQUIRE(writeWav(path, old));
    }
    const std::uint32_t headerBytes = legacy ? 44 : 80;
    auto write32 = [&](std::streamoff offset, std::uint32_t value) {
        std::fstream file(path, std::ios::in | std::ios::out | std::ios::binary);
        REQUIRE(file);
        const std::array<char, 4> bytes{char(value), char(value >> 8), char(value >> 16),
                                        char(value >> 24)};
        file.seekp(offset);
        file.write(bytes.data(), bytes.size());
        REQUIRE(file.good());
    };
    auto read32 = [&](std::streamoff offset) {
        std::ifstream file(path, std::ios::binary);
        std::array<unsigned char, 4> bytes{};
        file.seekg(offset);
        file.read(reinterpret_cast<char*>(bytes.data()), bytes.size());
        REQUIRE(file.good());
        return std::uint32_t(bytes[0]) | (std::uint32_t(bytes[1]) << 8) |
               (std::uint32_t(bytes[2]) << 16) | (std::uint32_t(bytes[3]) << 24);
    };
    SUBCASE("a torn RIFF size with a correct data size") { write32(4, headerBytes - 8); }
    SUBCASE("a torn data size whose whole-frame count is unchanged") {
        write32(headerBytes - 4, 8001);
    }
    const auto info = requireValue(supple::audio::inspectWavStream(path));
    REQUIRE(info.headerFrames == info.fileFrames);
    REQUIRE(supple::audio::repairWavStream(path));
    CHECK(read32(4) == 8000 + headerBytes - 8);
    CHECK(read32(headerBytes - 4) == 8000);
    const auto restored = requireValue(supple::audio::readAudio(path));
    CHECK(restored.frames() == 1000);
    CHECK(supple::audio::repairWavStream(path).value() == 1000);
}

TEST_CASE("repairing a streamed WAV recovers the frames written after the last header update") {
    const auto path = std::filesystem::temp_directory_path() /
                      ("supple-wav-repair-" + std::to_string(supple::test::processId()) + ".wav");
    {
        supple::audio::WavStreamWriter w;
        REQUIRE(w.open(path, 44100, 1));
        std::vector<float> ramp(1500);
        for (std::size_t i = 0; i < ramp.size(); ++i) ramp[i] = static_cast<float>(i) / 2000.0f;
        REQUIRE(w.append(ramp.data(), 1000));
        REQUIRE(w.updateHeader());
        REQUIRE(w.append(ramp.data() + 1000, 500));
        REQUIRE(w.flush());
        // A crash now: the header says 1000 frames, the file holds 1500 (and
        // half a frame the OS got before the end).
        const float half = 0.25f;
        std::ofstream f(path, std::ios::binary | std::ios::app);
        REQUIRE(f);
        f.write(reinterpret_cast<const char*>(&half), 2);
        f.close();
        auto info = requireValue(supple::audio::inspectWavStream(path));
        CHECK(info.headerFrames == 1000);
        CHECK(info.fileFrames == 1500);
        CHECK(info.channels == 1);
        CHECK(info.sampleRate == 44100.0);
        auto repaired = requireValue(supple::audio::repairWavStream(path));
        CHECK(repaired == 1500);
        auto audio = requireValue(supple::audio::readAudio(path));
        CHECK(audio.frames() == 1500);
        CHECK(double(audio.channels[0][1499]) == doctest::Approx(1499.0 / 2000.0));
        CHECK(*supple::audio::repairWavStream(path) == 1500);  // idempotent
        // (The writer's destructor would rewrite the header; a crash would not.)
        (void)w.close();
    }
    const auto other = path.string() + ".txt";
    REQUIRE(supple::writeFileAtomic(other,
                                    std::string_view("RIFF but not really a wave file at all...."))
                .ok());
    auto bad = requireError(supple::audio::inspectWavStream(other));
    CHECK(bad.code == "audio.not_stream");
    std::filesystem::remove(path);
    std::filesystem::remove(other);
}

TEST_CASE("inspect reads metadata without decoding, and agrees with readAudio") {
    // The fixtures: FLAC and MP3 metadata must equal what the decoders report.
    auto flac = requireValue(inspect(kData / "sine440.flac"));
    auto flacRef = requireValue(readAudio(kData / "sine440.flac"));
    CHECK(flac.container == Container::Flac);
    CHECK(flac.sampleRate == flacRef.sampleRate);
    CHECK(flac.channels == static_cast<int>(flacRef.channelCount()));
    CHECK(flac.frames == static_cast<std::int64_t>(flacRef.frames()));

    auto mp3 = requireValue(inspect(kData / "sine440.mp3"));
    auto mp3Ref = requireValue(readAudio(kData / "sine440.mp3"));
    CHECK(mp3.container == Container::Mp3);
    CHECK(mp3.sampleRate == mp3Ref.sampleRate);
    CHECK(mp3.channels == static_cast<int>(mp3Ref.channelCount()));
    // A Xing header (or the frame walk when there is none) must land on the
    // decoder's own frame count.
    CHECK(mp3.frames == static_cast<std::int64_t>(mp3Ref.frames()));

    const auto dir = std::filesystem::temp_directory_path() /
                     ("supple-inspect-" + std::to_string(supple::test::processId()));
    std::filesystem::remove_all(dir);
    std::filesystem::create_directories(dir);

    // WAV: float32 (what the recorder writes) and PCM 24.
    AudioData tone;
    tone.sampleRate = 48000;
    tone.channels.assign(2, std::vector<float>(12345));
    for (std::size_t i = 0; i < tone.frames(); ++i)
        tone.channels[0][i] = tone.channels[1][i] =
            static_cast<float>(0.5 * std::sin(2 * 3.141592653589793 * 440.0 * double(i) / 48000));
    REQUIRE(writeWav(dir / "float.wav", tone));
    auto wav = requireValue(inspect(dir / "float.wav"));
    CHECK(wav.container == Container::Wav);
    CHECK(wav.sampleRate == 48000);
    CHECK(wav.channels == 2);
    CHECK(wav.frames == 12345);
    CHECK_FALSE(wav.truncated);
    CHECK(wav.bitsPerSample == 32);
    CHECK(wav.floatSamples);
    WavOptions pcm;
    pcm.format = SampleFormat::Pcm24;
    REQUIRE(writeWav(dir / "pcm.wav", tone, pcm));
    auto pcmInfo = requireValue(inspect(dir / "pcm.wav"));
    CHECK(pcmInfo.frames == 12345);
    CHECK(pcmInfo.sampleRate == 48000);
    CHECK(pcmInfo.channels == 2);
    CHECK(pcmInfo.bitsPerSample == 24);
    CHECK_FALSE(pcmInfo.floatSamples);
    CHECK(flac.bitsPerSample == 0);

    // An interrupted file: the data chunk is shorter than it declares.
    const auto bytes = encodeWav(tone, pcm).value();
    auto shortBytes = bytes;
    shortBytes.resize(shortBytes.size() - 1000);
    REQUIRE(supple::writeFileAtomic(dir / "short.wav", shortBytes));
    auto shortInfo = requireValue(inspect(dir / "short.wav"));
    CHECK(shortInfo.truncated);
    CHECK(shortInfo.frames == 12345 - (1000 + 5) / 6);  // 24-bit: 6 bytes a frame

    // Errors: an unknown container, and a file that is not there.
    REQUIRE(
        supple::writeFileAtomic(dir / "junk.bin", std::string_view("definitely not audio")).ok());
    CHECK(inspect(dir / "junk.bin").error().code == "audio.format");
    CHECK(inspect(dir / "missing.wav").error().code == "audio.open");
    std::filesystem::remove_all(dir);
}

TEST_CASE("FLAC encoding decodes to exactly what the same WAV holds (16 and 24 bit, mono to 3)") {
    for (const int bits : {16, 24}) {
        for (const std::size_t channels : {std::size_t{1}, std::size_t{2}, std::size_t{3}}) {
            INFO("bits " << bits << ", channels " << channels);
            AudioData data;
            data.sampleRate = 44100;
            const std::size_t frames = 10000;  // two full blocks and a short one
            data.channels.assign(channels, std::vector<float>(frames));
            for (std::size_t i = 0; i < frames; ++i) {
                const double t = static_cast<double>(i) / 44100.0;
                data.channels[0][i] = static_cast<float>(0.5 * std::sin(2 * M_PI * 220 * t));
                if (channels > 1)  // near the left: side coding pays
                    data.channels[1][i] =
                        static_cast<float>(0.48 * std::sin(2 * M_PI * 220 * t + 0.01));
                if (channels > 2)  // noise: verbatim or high-order subframes
                    data.channels[2][i] =
                        static_cast<float>((static_cast<int>(i * 7919 % 2003) - 1001) / 1200.0);
            }
            data.channels[0][100] = 2.0f;  // clipped
            data.channels[0][101] = -2.0f;
            for (std::size_t i = 5000; i < 5200; ++i) data.channels[0][i] = 0.25f;  // constant run
            FlacOptions flac;
            flac.bitsPerSample = bits;
            flac.ditherSeed = 7;
            auto bytes = requireValue(encodeFlac(data, flac));
            CHECK(detect(bytes) == Container::Flac);
            // For checking with the reference decoder (flac -t: CRCs and MD5).
            if (const char* dir = std::getenv("SUPPLE_FLAC_OUT"))
                REQUIRE(supple::writeFileAtomic(
                    std::filesystem::path(dir) /
                        ("t" + std::to_string(bits) + "-" + std::to_string(channels) + ".flac"),
                    bytes));
            WavOptions wav;
            wav.format = bits == 16 ? SampleFormat::Pcm16 : SampleFormat::Pcm24;
            wav.ditherSeed = 7;
            auto wavBytes = requireValue(encodeWav(data, wav));
            auto fromFlac = readAudio(bytes);
            auto fromWav = readAudio(wavBytes);
            REQUIRE(fromFlac);
            REQUIRE(fromWav);
            CHECK(fromFlac->sampleRate == 44100);
            REQUIRE(fromFlac->channelCount() == channels);
            REQUIRE(fromFlac->frames() == frames);
            std::size_t diffs = 0;
            for (std::size_t c = 0; c < channels; ++c)
                for (std::size_t i = 0; i < frames; ++i)
                    diffs += fromFlac->channels[c][i] != fromWav->channels[c][i];
            CHECK(diffs == 0);
            // Smaller than the PCM it holds (the sine compresses).
            if (channels == 2) CHECK(bytes.size() < wavBytes.size() / 2);
        }
    }
    // Silence and a file shorter than one block.
    AudioData tiny;
    tiny.channels.assign(2, std::vector<float>(37, 0.0f));
    auto bytes = requireValue(encodeFlac(tiny));
    auto back = requireValue(readAudio(bytes));
    CHECK(back.frames() == 37);
    CHECK(encodeFlac(tiny, {.bitsPerSample = 20}).error().code == "audio.encode");
    auto minimumBlock = requireValue(encodeFlac(tiny, {.blockSize = -1}));
    CHECK(minimumBlock[8] == 0);
    CHECK(minimumBlock[9] == 16);  // STREAMINFO minimum block size clamps to 16, not 65535
    CHECK(readAudio(minimumBlock)->frames() == tiny.frames());
}

TEST_CASE("inspect rejects inconsistent PCM and float block alignment") {
    const auto path = fs::temp_directory_path() /
                      ("supple-align-" + std::to_string(supple::test::processId()) + ".wav");
    const std::uint8_t formats[][2] = {{1, 8}, {1, 16}, {1, 24}, {1, 32}, {3, 32}, {3, 64}};
    for (const auto& format : formats) {
        for (unsigned channels : {1u, 2u}) {
            for (bool extensible : {false, true}) {
                auto bytes = requireValue(wavHeader(4, channels, 48000, SampleFormat::Float32));
                const auto tag = format[0];
                const auto align = channels * (format[1] / 8);
                bytes[20] = tag;
                bytes[32] = static_cast<std::uint8_t>(align);
                bytes[34] = format[1];
                bytes[40] = static_cast<std::uint8_t>(4 * align);
                bytes.resize(44 + 4 * align);
                const auto byteRate = 48000u * align;
                for (unsigned i = 0; i < 4; ++i)
                    bytes[28 + i] = static_cast<std::uint8_t>(byteRate >> (8 * i));
                if (extensible) {
                    bytes.insert(bytes.begin() + 36, 24, 0);
                    bytes[16] = 40;
                    bytes[20] = 0xfe;
                    bytes[21] = 0xff;
                    bytes[36] = 22;
                    bytes[38] = bytes[34];
                    bytes[44] = tag;
                    // Standard PCM/IEEE-float subformat GUID tail.
                    bytes[50] = 0x10;
                    bytes[52] = 0x80;
                    bytes[55] = 0xaa;
                    bytes[57] = 0x38;
                    bytes[58] = 0x9b;
                    bytes[59] = 0x71;
                    const auto size = static_cast<std::uint32_t>(bytes.size() - 8);
                    for (unsigned i = 0; i < 4; ++i)
                        bytes[4 + i] = static_cast<std::uint8_t>(size >> (8 * i));
                }
                const auto riffSize = static_cast<std::uint32_t>(bytes.size() - 8);
                for (unsigned i = 0; i < 4; ++i)
                    bytes[4 + i] = static_cast<std::uint8_t>(riffSize >> (8 * i));
                REQUIRE(supple::writeFileAtomic(path, bytes));
                auto good = requireValue(inspect(path));
                CHECK(good.frames == 4);
                for (auto badAlign : {0u, 1u, align + 1}) {
                    if (badAlign == align) continue;
                    bytes[32] = static_cast<std::uint8_t>(badAlign);
                    REQUIRE(supple::writeFileAtomic(path, bytes));
                    auto bad = requireError(inspect(path));
                    CHECK(bad.code == "audio.format");
                }
            }
        }
    }
    auto other = requireValue(encodeWav(tone(4, 48000, 1)));
    other[20] = 6;
    other[32] = 1;  // Other format tags retain their existing handling.
    REQUIRE(supple::writeFileAtomic(path, other));
    REQUIRE(inspect(path));
    fs::remove(path);
}

TEST_CASE("recording creation is exclusive and native paths survive recovery") {
    const auto dir = fs::temp_directory_path() /
                     ("supple-native-wav-" + std::to_string(supple::test::processId()));
    fs::create_directories(dir);
    struct Cleanup {
        fs::path path;
        ~Cleanup() { fs::remove_all(path); }
    } cleanup{dir};
    const auto path = dir / fs::path(std::u8string(u8"take-音.wav"));
    WavStreamWriter writer;
    REQUIRE(writer.open(path, 48000, 2));
    const float frames[] = {0.25f, -0.5f, 0.75f, -1.0f};
    REQUIRE(writer.append(frames, 2));
    REQUIRE(writer.flush());
    WavStreamWriter second;
    CHECK_FALSE(second.open(path, 48000, 2));
    writer.abandon();
    REQUIRE(repairWavStream(path));
    auto restored = requireValue(readAudio(path));
    CHECK(restored.channels == std::vector<std::vector<float>>{{0.25f, 0.75f}, {-0.5f, -1.0f}});
    const auto alias = dir / "link.wav";
    std::error_code ec;
    fs::create_symlink(path, alias, ec);
    if (!ec) {
        CHECK_FALSE(inspectWavStream(alias));
        CHECK_FALSE(repairWavStream(alias));
        CHECK_FALSE(second.open(alias, 48000, 2));
    } else {
        MESSAGE("symlink probe unavailable: ", ec.message());
    }
}

#if !defined(_WIN32)
TEST_CASE("a recording's WAV stream is read and repaired only as a regular file") {
    // Crash recovery must never wait in open() on a named pipe left where a
    // recording was.
    const fs::path dir = fs::temp_directory_path() /
                         ("supple-wav-pipe-" + std::to_string(supple::test::processId()));
    fs::remove_all(dir);
    fs::create_directories(dir);
    struct Cleanup {
        fs::path path;
        ~Cleanup() { fs::remove_all(path); }
    } cleanup{dir};
    const fs::path pipe = dir / "take.wav";
    REQUIRE(::mkfifo(pipe.c_str(), 0600) == 0);
    bool inspected = true, repaired = true, written = true;
    CHECK_FALSE(supple::test::waitsOnFifo(pipe, [&] {
        inspected = inspectWavStream(pipe).ok();
        repaired = repairWavStream(pipe).ok();
        WavStreamWriter writer;
        written = writer.open(pipe, 48000, 2).ok();
    }));
    CHECK_FALSE(inspected);
    CHECK_FALSE(repaired);
    CHECK_FALSE(written);
    CHECK_FALSE(inspectWavStream(dir));  // a folder neither
    CHECK(fs::is_fifo(pipe));
}
#endif

TEST_CASE("recording recovery uses 64-bit positions past Windows long range") {
    const auto path =
        fs::temp_directory_path() /
        ("supple-large-recording-" + std::to_string(supple::test::processId()) + ".wav");
    WavStreamWriter writer;
    REQUIRE(writer.open(path, 48000, 2));
    REQUIRE(writer.flush());
    writer.abandon();
    struct Cleanup {
        fs::path path;
        ~Cleanup() { fs::remove(path); }
    } cleanup{path};
    if (!makeSparse(path)) {
        MESSAGE("filesystem cannot create a sparse test file");
        return;
    }
    const std::int64_t payload = GENERATE((std::int64_t{1} << 31) + 8, (std::int64_t{1} << 32) + 8);
    const std::int64_t end = payload + 80;
    fs::resize_file(path, static_cast<std::uintmax_t>(end));
    auto info = requireValue(inspectWavStream(path));
    CHECK(info.fileFrames == static_cast<std::uint64_t>(end - 80) / 8);
    auto repaired = requireValue(repairWavStream(path));
    CHECK(repaired == info.fileFrames);
    CHECK(inspectWavStream(path)->headerFrames == repaired);
    const auto metadata = requireValue(inspect(path));
    CHECK(metadata.frames == static_cast<std::int64_t>(repaired));
    std::ifstream input(path, std::ios::binary);
    std::array<char, 4> marker{};
    input.read(marker.data(), marker.size());
    CHECK(std::string(marker.data(), marker.size()) ==
          (payload > UINT32_MAX - 72 ? "RF64" : "RIFF"));
}

namespace {
bool contains(const std::vector<std::uint8_t>& bytes, std::string_view text) {
    return std::search(bytes.begin(), bytes.end(), text.begin(), text.end()) != bytes.end();
}
}  // namespace

TEST_CASE("AIFF: 16 and 24 bits decode as the same WAV does, with markers and names") {
    const AudioData d = tone(4410, 44100, 2);
    for (int bits : {16, 24}) {
        AiffOptions aiff;
        aiff.bitsPerSample = bits;
        aiff.ditherSeed = 9;
        aiff.metadata.tags.title = "Song";
        aiff.metadata.cues = {{100, 0, "Verse"}, {2000, 500, "Chorus"}};
        auto bytes = requireValue(encodeAiff(d, aiff));
        CHECK(contains(bytes, "FORM"));
        CHECK(contains(bytes, "MARK"));
        CHECK(contains(bytes, "Verse"));
        CHECK(contains(bytes, "NAME"));
        auto decoded = requireValue(readAudio(bytes));
        CHECK(decoded.sampleRate == 44100);
        WavOptions wav{bits == 16 ? SampleFormat::Pcm16 : SampleFormat::Pcm24, true, 9};
        auto reference = requireValue(readAudio(*encodeWav(d, wav)));
        CHECK(decoded.channels == reference.channels);
        CHECK(encodeAiff(d, aiff).value() == bytes);  // deterministic
    }
    AiffOptions bad;
    bad.bitsPerSample = 32;
    CHECK_FALSE(encodeAiff(d, bad));
}

TEST_CASE("noise-shaped dither is deterministic and moves the error up the band") {
    AudioData d;
    d.sampleRate = 48000;
    d.channels.assign(1, std::vector<float>(48000));
    for (std::size_t i = 0; i < d.frames(); ++i)
        d.channels[0][i] =
            static_cast<float>(0.3 * std::sin(2 * M_PI * 997.0 * static_cast<double>(i) / 48000));
    const WavOptions pcm{SampleFormat::Pcm16, true, 3};
    EncodeExtras shaped;
    shaped.shaped = true;
    auto a = requireValue(encodeWav(d, pcm, shaped));
    CHECK(encodeWav(d, pcm, shaped).value() == a);
    CHECK(*encodeWav(d, pcm) != a);
    // Error spectrum: the ratio of first-difference energy (high frequencies)
    // to plain energy is larger when the error is shaped.
    auto tilt = [&](const std::vector<std::uint8_t>& bytes) {
        auto back = requireValue(readAudio(bytes));
        double low = 0, high = 0, previous = 0;
        for (std::size_t i = 0; i < d.frames(); ++i) {
            const double e = double(back.channels[0][i]) - double(d.channels[0][i]);
            low += e * e;
            high += (e - previous) * (e - previous);
            previous = e;
        }
        return high / low;
    };
    CHECK(tilt(a) > 1.5 * tilt(*encodeWav(d, pcm)));
    // FLAC and AIFF quantize alike.
    FlacOptions flac{16, true, 3, 4096};
    CHECK(readAudio(*encodeFlac(d, flac, shaped))->channels == readAudio(a)->channels);
}

TEST_CASE("WAV and FLAC metadata: INFO, bext v2, cue points and Vorbis comments") {
    const AudioData d = tone(4800, 48000, 2);
    EncodeExtras extras;
    extras.metadata.tags.title = "Song";
    extras.metadata.tags.artist = "Band";
    extras.metadata.tags.isrc = "USRC17607839";
    extras.metadata.tags.software = "Test";
    Bext bext;
    bext.originator = "Test";
    bext.timeReference = 48000ull * 3600;
    bext.loudness = -14.0;
    bext.maxTruePeak = -1.0;
    bext.codingHistory = "A=PCM,F=48000,W=24,M=stereo\r\n";
    extras.metadata.bext = bext;
    extras.metadata.cues = {{0, 0, "Start"}, {2400, 1200, "Hook"}};
    const WavOptions wav{SampleFormat::Pcm24, true, 1};
    auto bytes = requireValue(encodeWav(d, wav, extras));
    for (const char* id :
         {"bext", "LIST", "INFO", "INAM", "IART", "ISFT", "cue ", "adtl", "labl", "ltxt", "Hook"})
        CHECK_MESSAGE(contains(bytes, id), id);
    CHECK(bytes[4] + (bytes[5] << 8) + (bytes[6] << 16) + (bytes[7] << 24) ==
          static_cast<int>(bytes.size() - 8));
    // bext: version 2 and the loudness in hundredths right after the time reference.
    const std::string_view id = "bext";
    const auto at = static_cast<std::size_t>(
        std::search(bytes.begin(), bytes.end(), id.begin(), id.end()) - bytes.begin() + 8);
    const std::size_t time = at + 256 + 32 + 32 + 10 + 8;
    std::uint64_t reference = 0;
    for (int i = 0; i < 8; ++i)
        reference |= std::uint64_t(bytes[time + static_cast<std::size_t>(i)]) << (8 * i);
    CHECK(reference == 48000ull * 3600);
    CHECK(bytes[time + 8] == 2);
    const auto loudness = static_cast<std::int16_t>(bytes[time + 74] | (bytes[time + 75] << 8));
    CHECK(loudness == -1400);
    // The audio reads back exactly as without metadata.
    CHECK(readAudio(bytes)->channels == readAudio(*encodeWav(d, wav))->channels);
    // inspect() tells when it began, if it does.
    const auto path = fs::temp_directory_path() / "supple-bext.wav";
    const auto began = [&](std::uint64_t frames) {
        extras.metadata.bext->timeReference = frames;
        REQUIRE(writeWav(path, d, wav, extras));
        const auto info = requireValue(inspect(path));
        fs::remove(path);
        return info.timeReference;
    };
    CHECK(began(1ull << 33) == 1ull << 33);
    CHECK_FALSE(began(0));
    auto flac = requireValue(encodeFlac(d, FlacOptions{}, extras));
    CHECK(contains(flac, "TITLE=Song"));
    CHECK(contains(flac, "ISRC=USRC17607839"));
    CHECK(readAudio(flac)->channels == readAudio(*encodeFlac(d))->channels);
}

namespace {
std::uint32_t le32(const std::vector<std::uint8_t>& b, std::size_t at) {
    return b[at] | (b[at + 1] << 8) | (b[at + 2] << 16) | (std::uint32_t{b[at + 3]} << 24);
}
std::string tagAt(const std::vector<std::uint8_t>& b, std::size_t at) {
    return {b.begin() + static_cast<std::ptrdiff_t>(at),
            b.begin() + static_cast<std::ptrdiff_t>(at) + 4};
}
}  // namespace

TEST_CASE("a WAV written before its length is known is the same audio, RIFF or RF64") {
    const AudioData d = tone(20001, 48000, 1);
    EncodeExtras extras;
    extras.metadata.tags.title = "Song";
    extras.metadata.cues = {{100, 0, "Verse"}};
    const WavOptions options{SampleFormat::Pcm24, true, 3};
    const auto held = requireValue(encodeWav(d, options, extras));
    const auto audio = requireValue(readAudio(held));
    const auto encoded = [&](std::int64_t atMost, std::uint64_t limit) {
        supple::ByteBuffer out;
        WavEncoder encoder(out, options, extras, limit);
        REQUIRE(encoder.begin(48000, 1, atMost));
        for (std::size_t at = 0; at < d.frames();) {  // runs of any length
            const std::size_t n = std::min<std::size_t>(at % 7000 + 1, d.frames() - at);
            const float* in[] = {d.channels[0].data() + at};
            REQUIRE(encoder.write(in, n));
            at += n;
        }
        REQUIRE(encoder.finish());
        return out.bytes;
    };
    // Announced as longer than it was, but nothing a RIFF header cannot count.
    CHECK(encoded(1000000, UINT32_MAX) == held);
    // It could have passed 4 GiB and did not: the room for the sizes stays unused.
    const auto junk = encoded(std::int64_t{1} << 40, UINT32_MAX);
    CHECK(tagAt(junk, 0) == "RIFF");
    CHECK(tagAt(junk, 12) == "JUNK");
    CHECK(le32(junk, 4) == junk.size() - 8);
    CHECK(requireValue(readAudio(junk)).channels == audio.channels);
    CHECK(contains(junk, "Verse"));
    // It did.
    const auto big = encoded(20001, 60000);
    CHECK(tagAt(big, 0) == "RF64");
    CHECK(tagAt(big, 12) == "ds64");
    CHECK(le32(big, 4) == UINT32_MAX);
    CHECK(le32(big, 20) == big.size() - 8);
    CHECK(le32(big, 28) == 60003);
    CHECK(le32(big, 36) == 20001);
    CHECK(contains(big, "Verse"));
    CHECK(tagAt(big, 80 + 60003 + 1) == "LIST");  // after the pad byte of odd audio
    const auto back = requireValue(readAudio(big));
    CHECK(back.channels == audio.channels);
    CHECK_FALSE(back.truncated);
    const auto dir = supple::test::uniqueTempDir("supple-audio-rf64-");
    REQUIRE(supple::writeFileAtomic(dir / "big.wav", big));
    CHECK(requireValue(inspect(dir / "big.wav")).frames == 20001);
    fs::remove_all(dir);
    // More than was announced, where the header has no room for it.
    supple::ByteBuffer out;
    WavEncoder encoder(out, options, {}, 60000);
    REQUIRE(encoder.begin(48000, 1, 10));
    const float* in[] = {d.channels[0].data()};
    REQUIRE(encoder.write(in, d.frames()));
    CHECK(requireError(encoder.finish()).code == "audio.encode");
}

TEST_CASE("FLAC: a long silence keeps the frame count its header gives") {
    // Far more frames than the file has bytes.
    AudioData d;
    d.sampleRate = 48000;
    d.channels.assign(1, std::vector<float>(48000 * 60));
    const auto dir = supple::test::uniqueTempDir("supple-audio-silence-");
    REQUIRE(writeFlac(dir / "silence.flac", d, {.dither = false}));
    REQUIRE(fs::file_size(dir / "silence.flac") * 2 < d.frames());
    std::int64_t expected = 0;
    const auto decoded = requireValue(decodeAudio(
        dir / "silence.flac", {.begin =
                                   [&](double, int, std::int64_t frames) {
                                       expected = frames;
                                       return supple::okStatus();
                                   },
                               .frames = [](std::span<const float>) { return supple::okStatus(); },
                               .stop = {}}));
    CHECK(expected == static_cast<std::int64_t>(d.frames()));
    CHECK(decoded.frames == expected);
    fs::remove_all(dir);
}

namespace {
// A WAV of a compressed format, whose fmt chunk carries its samples per block.
void writeCodedWav(const fs::path& path, std::uint32_t format, std::uint32_t align,
                   std::uint32_t bits, std::uint32_t fact, const std::vector<std::uint8_t>& data,
                   std::uint32_t channels = 1) {
    std::vector<std::uint8_t> wav;
    auto put = [&](std::uint32_t value, int bytes) {
        for (int b = 0; b < bytes; ++b) wav.push_back(static_cast<std::uint8_t>(value >> (8 * b)));
    };
    auto tag = [&](const char* text) { wav.insert(wav.end(), text, text + 4); };
    tag("RIFF");
    put(static_cast<std::uint32_t>(4 + 28 + 12 + 8 + data.size()), 4);
    tag("WAVE");
    tag("fmt ");
    put(20, 4);
    put(format, 2);
    put(channels, 2);
    put(8000, 4);
    put(8000, 4);
    put(align, 2);
    put(bits, 2);
    put(2, 2);
    put(65, 2);
    tag("fact");
    put(4, 4);
    put(fact, 4);
    tag("data");
    put(static_cast<std::uint32_t>(data.size()), 4);
    wav.insert(wav.end(), data.begin(), data.end());
    REQUIRE(supple::writeFileAtomic(path, wav));
}
// An AIFC of one channel at 44.1 kHz.
std::vector<std::uint8_t> aifc(const char* compression, int bits, std::uint32_t frames,
                               const std::vector<std::uint8_t>& audio, std::uint32_t offset = 0) {
    std::vector<std::uint8_t> out;
    const auto tag = [&](const char* id) { out.insert(out.end(), id, id + 4); };
    const auto be = [&](std::uint32_t v, int bytes) {
        while (bytes-- > 0) out.push_back(static_cast<std::uint8_t>(v >> (8 * bytes)));
    };
    tag("FORM");
    be(static_cast<std::uint32_t>(4 + 8 + 24 + 8 + 8 + offset + audio.size()), 4);
    tag("AIFC");
    tag("COMM");
    be(24, 4);
    be(1, 2);
    be(frames, 4);
    be(static_cast<std::uint32_t>(bits), 2);
    for (int v : {0x40, 0x0E, 0xAC, 0x44, 0, 0, 0, 0, 0, 0}) out.push_back(std::uint8_t(v));
    tag(compression);
    be(0, 2);  // no name
    tag("SSND");
    be(static_cast<std::uint32_t>(8 + offset + audio.size()), 4);
    be(offset, 4);
    be(0, 4);
    out.insert(out.end(), offset, 0x55);
    out.insert(out.end(), audio.begin(), audio.end());
    return out;
}
}  // namespace

TEST_CASE("AIFF and AIFC files are read like WAV files") {
    const auto dir = supple::test::uniqueTempDir("supple-audio-aiff-");
    const auto file = dir / "sound.aif";
    const auto read = [&](const std::vector<std::uint8_t>& bytes) {
        REQUIRE(supple::writeFileAtomic(file, bytes));
        const auto whole = requireValue(readAudio(bytes));
        CHECK(requireValue(readAudio(file)).channels == whole.channels);
        const auto info = requireValue(inspect(file));
        CHECK(info.container == Container::Aiff);
        CHECK(info.sampleRate == whole.sampleRate);
        CHECK(info.channels == static_cast<int>(whole.channelCount()));
        CHECK(info.frames == static_cast<std::int64_t>(whole.frames()));
        CHECK(info.truncated == whole.truncated);
        return whole;
    };
    const std::vector<float> steps{0.5f, -0.5f, 0.25f};
    CHECK(read(aifc("NONE", 16, 3, {0x40, 0, 0xC0, 0, 0x20, 0})).channels[0] == steps);
    CHECK(read(aifc("sowt", 16, 3, {0, 0x40, 0, 0xC0, 0, 0x20})).channels[0] == steps);
    CHECK(read(aifc("fl32", 32, 3, {0x3F, 0, 0, 0, 0xBF, 0, 0, 0, 0x3E, 0x80, 0, 0})).channels[0] ==
          steps);
    CHECK(requireValue(inspect(file)).floatSamples);
    // A-law and u-law say the same in every container: these are +0.5 and -0.5, roughly.
    for (const auto& [compression, wavFormat, coded] :
         {std::tuple{"alaw", 6u, std::vector<std::uint8_t>{0xA5, 0x25}},
          std::tuple{"ulaw", 7u, std::vector<std::uint8_t>{0x8F, 0x0F}}}) {
        CAPTURE(compression);
        const auto sound = read(aifc(compression, 8, 2, coded)).channels[0];
        REQUIRE(sound.size() == 2);
        CHECK(sound[0] == doctest::Approx(0.5).epsilon(0.1));
        CHECK(sound[1] == -sound[0]);
        writeCodedWav(dir / "sound.wav", wavFormat, 1, 8, 2, coded);
        CHECK(requireValue(readAudio(dir / "sound.wav")).channels[0] == sound);
    }
    // Samples of 14 bits fill the upper part of two bytes.
    CHECK(read(aifc("NONE", 14, 3, {0x40, 0, 0xC0, 0, 0x20, 0})).channels[0] == steps);
    CHECK(read(aifc("NONE", 20, 3, {0x40, 0, 0, 0xC0, 0, 0, 0x20, 0, 0})).channels[0] == steps);
    // The audio may start further in.
    CHECK(read(aifc("NONE", 16, 3, {0x40, 0, 0xC0, 0, 0x20, 0}, 4)).channels[0] == steps);
    // Fewer frames than it announces: the audio that is there, and it says so.
    const auto cut = read(aifc("NONE", 16, 100, {0x40, 0, 0xC0, 0, 0x20, 0}));
    CHECK(cut.channels[0] == steps);
    CHECK(cut.truncated);
    CHECK(requireError(readAudio(aifc("ima4", 16, 3, {0, 0, 0, 0, 0, 0}))).code == "audio.decode");

    // Ours, cut short in the middle of a frame.
    auto bytes = requireValue(encodeAiff(tone(4410, 44100, 2)));
    const auto whole = read(bytes);
    CHECK_FALSE(whole.truncated);
    bytes.resize(bytes.size() / 2);
    const auto half = read(bytes);
    CHECK(half.truncated);
    REQUIRE(half.frames() > 2000);
    REQUIRE(half.frames() < 2210);
    CHECK(std::equal(half.channels[1].begin(), half.channels[1].end(), whole.channels[1].begin()));
    fs::remove_all(dir);
}

TEST_CASE("streamed recordings reserve ds64 space while short takes remain RIFF") {
    const auto path =
        fs::temp_directory_path() /
        ("supple-stream-reserved-" + std::to_string(supple::test::processId()) + ".wav");
    struct Cleanup {
        fs::path path;
        ~Cleanup() { fs::remove(path); }
    } cleanup{path};
    WavStreamWriter writer;
    REQUIRE(writer.open(path, 48000, 2));
    REQUIRE(writer.close());
    auto bytes = requireValue(supple::readFile(path));
    REQUIRE(bytes.size() == 80);
    CHECK(std::string(reinterpret_cast<const char*>(bytes.data()), 4) == "RIFF");
    CHECK(std::string(reinterpret_cast<const char*>(bytes.data() + 12), 4) == "JUNK");
    CHECK(bytes[16] == 28);
    CHECK(std::string(reinterpret_cast<const char*>(bytes.data() + 72), 4) == "data");
    REQUIRE(readAudio(path));
}

TEST_CASE("streamed RF64 repair recovers whole frames after its last header update") {
    const auto path =
        fs::temp_directory_path() /
        ("supple-stream-rf64-repair-" + std::to_string(supple::test::processId()) + ".wav");
    struct Cleanup {
        fs::path path;
        ~Cleanup() { fs::remove(path); }
    } cleanup{path};
    auto bytes = requireValue(wavHeader(std::uint64_t{1} << 30, 1, 48000, SampleFormat::Float32));
    auto put64 = [&](std::size_t offset, std::uint64_t value) {
        for (int i = 0; i < 8; ++i) bytes[offset + i] = static_cast<std::uint8_t>(value >> (8 * i));
    };
    put64(20, 72 + 8 * 4);
    put64(28, 8 * 4);
    put64(36, 8);
    bytes.resize(80 + 12 * 4 + 2);  // complete tail plus an interrupted frame
    const std::array<float, 12> data{.25f, -.25f, .5f, -.5f, 0, .125f, 1, -1, .5f, .25f, -.5f, 0};
    std::memcpy(bytes.data() + 80, data.data(), sizeof(data));
    REQUIRE(supple::writeFileAtomic(path, bytes));
    REQUIRE(readAudio(path));
    CHECK(readAudio(path)->frames() == 8);
    auto info = requireValue(inspectWavStream(path));
    CHECK(info.headerFrames == 8);
    CHECK(info.fileFrames == 12);
    auto repaired = requireValue(repairWavStream(path));
    CHECK(repaired == 12);
    const auto decoded = requireValue(readAudio(path));
    CHECK(decoded.channels[0] == std::vector<float>(data.begin(), data.end()));
    CHECK(inspect(path)->frames == 12);
}

TEST_CASE("streamed WAV promotes in place at an injected limit and repairs interrupted promotion") {
    const auto path =
        fs::temp_directory_path() /
        ("supple-stream-promote-" + std::to_string(supple::test::processId()) + ".wav");
    struct Cleanup {
        fs::path path;
        ~Cleanup() { fs::remove(path); }
    } cleanup{path};
    WavStreamWriter writer;
    REQUIRE(writer.open(path, 48000, 2));
    WavStreamWriterTestAccess::riffLimit(writer, 256);
    std::vector<float> block(32, .25f);
    REQUIRE(writer.append(block.data(), 16));
    REQUIRE(writer.updateHeader());
    auto bytes = supple::readFile(path);
    REQUIRE(bytes);
    CHECK(std::string(reinterpret_cast<const char*>(bytes->data()), 4) == "RIFF");
    REQUIRE(writer.append(block.data(), 16));  // 256 bytes data + 72 bytes container
    bytes = supple::readFile(path);
    REQUIRE(bytes);
    CHECK(std::string(reinterpret_cast<const char*>(bytes->data()), 4) == "RF64");
    CHECK(std::string(reinterpret_cast<const char*>(bytes->data() + 12), 4) == "ds64");
    CHECK((*bytes)[4] == 255);
    CHECK((*bytes)[76] == 255);
    auto decoded = readAudio(path);
    REQUIRE(decoded);
    CHECK(decoded->channels == std::vector<std::vector<float>>(2, std::vector<float>(32, .25f)));
    REQUIRE(writer.append(block.data(), 8));
    REQUIRE(writer.flush());
    writer.abandon();
    SUBCASE("complete RF64 promotion") {}
    SUBCASE("crash before publishing RF64 marker") {
        std::fstream edit(path, std::ios::in | std::ios::out | std::ios::binary);
        edit.write("RIFF", 4);
        REQUIRE(edit.good());
    }
    const auto before = requireValue(inspectWavStream(path));
    CHECK(before.headerFrames == 32);
    CHECK(before.fileFrames == 40);
    REQUIRE(repairWavStream(path));
    decoded = readAudio(path);
    REQUIRE(decoded);
    CHECK(decoded->channels == std::vector<std::vector<float>>(2, std::vector<float>(40, .25f)));
    REQUIRE(repairWavStream(path));  // unchanged valid-header fast path
}

TEST_CASE("RF64 promotion repairs every interrupted header byte and tag mixture") {
    const auto root = fs::temp_directory_path() /
                      ("supple-rf64-bytewise-" + std::to_string(supple::test::processId()));
    REQUIRE(fs::create_directory(root));
    struct Cleanup {
        fs::path path;
        ~Cleanup() { fs::remove_all(path); }
    } cleanup{root};
    const auto original = root / "original.wav", tornFile = root / "torn.wav";
    WavStreamWriter writer;
    REQUIRE(writer.open(original, 48000, 2));
    WavStreamWriterTestAccess::riffLimit(writer, 256);
    std::vector<float> block(32);
    for (std::size_t i = 0; i < block.size(); ++i) block[i] = static_cast<float>(i) / 32;
    REQUIRE(writer.append(block.data(), 16));
    REQUIRE(writer.sync());  // an earlier durable prefix must never become inaccessible
    const auto before = requireValue(supple::readFile(original));
    REQUIRE(writer.append(block.data(), 16));
    REQUIRE(writer.close());
    const auto after = requireValue(supple::readFile(original));
    auto state = after;
    std::copy_n(before.begin(), 80, state.begin());  // complete retained audio, old header
    auto verify = [&](const std::vector<std::uint8_t>& bytes) {
        REQUIRE(supple::writeFileAtomic(tornFile, bytes));
        const auto inspected = inspectWavStream(tornFile);
        CHECK(inspected);
        if (!inspected) return;
        CHECK(inspected->fileFrames == 32);
        const auto repaired = requireValue(repairWavStream(tornFile));
        CHECK(repaired == 32);
        const auto decoded = requireValue(readAudio(tornFile));
        for (std::size_t c = 0; c < 2; ++c)
            for (std::size_t frame = 0; frame < 32; ++frame)
                CHECK(decoded.channels[c][frame] == block[2 * (frame % 16) + c]);
        CHECK(inspectWavStream(tornFile)->headerFrames == 32);
    };
    // Model each write in writeSizes in order, interrupting after every byte.
    for (const auto [offset, count] : {std::pair{20, 28}, {12, 4}, {4, 4}, {76, 4}, {0, 4}}) {
        for (int n = 0; n <= count; ++n) {
            INFO("offset " << offset << ", written " << n);
            auto bytes = state;
            std::copy_n(after.begin() + offset, n, bytes.begin() + offset);
            verify(bytes);
        }
        std::copy_n(after.begin() + offset, count, state.begin() + offset);
    }
    // Also cover non-prefix mixtures if individual persisted tag bytes reorder.
    for (unsigned chunk = 0; chunk < 16; ++chunk)
        for (unsigned container = 0; container < 16; ++container) {
            INFO("chunk mask " << chunk << ", container mask " << container);
            auto bytes = after;
            for (unsigned i = 0; i < 4; ++i) {
                bytes[12 + i] = (chunk & (1u << i)) ? after[12 + i] : before[12 + i];
                bytes[i] = (container & (1u << i)) ? after[i] : before[i];
            }
            verify(bytes);
        }
    for (const int offset : {0, 8, 12, 16, 48, 52, 56, 58, 60, 64, 68, 70, 72}) {
        auto damaged = after;
        damaged[static_cast<std::size_t>(offset)] = '!';
        REQUIRE(supple::writeFileAtomic(tornFile, damaged));
        CHECK_FALSE(inspectWavStream(tornFile));
        CHECK_FALSE(repairWavStream(tornFile));
        CHECK(*supple::readFile(tornFile) == damaged);  // no unrelated repair guesses
    }
}

TEST_CASE("readAudioHead reads a file's start as readAudio decodes it, and no further") {
    const fs::path dir =
        fs::temp_directory_path() /
        ("supple-head-" +
         std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    fs::create_directories(dir);
    struct Cleanup {
        fs::path dir;
        ~Cleanup() { fs::remove_all(dir); }
    } cleanup{dir};
    const auto wide = tone(50000, 48000, 4);  // more than one 16384-frame chunk
    REQUIRE(writeWav(dir / "wide.wav", wide));
    REQUIRE(writeFlac(dir / "wide.flac", wide));
    const std::array<fs::path, 4> files = {dir / "wide.wav", dir / "wide.flac",
                                           kData / "sine440.flac", kData / "sine440.mp3"};
    for (const auto& file : files) {
        CAPTURE(file.string());
        const auto whole = requireValue(readAudio(file));
        const auto frames = static_cast<std::int64_t>(whole.frames());
        // The whole file: the same audio, nothing cut.
        bool cut = true;
        auto all = requireValue(readAudioHead(file, {}, &cut));
        CHECK(all.sampleRate == whole.sampleRate);
        CHECK(all.channels == whole.channels);
        CHECK_FALSE(cut);
        // Its start, two channels at most: exactly readAudio's first frames.
        for (const std::int64_t limit : {std::int64_t{1}, frames / 2, frames - 1}) {
            CAPTURE(limit);
            auto head =
                requireValue(readAudioHead(file, {.maxFrames = limit, .maxChannels = 2}, &cut));
            REQUIRE(head.frames() == static_cast<std::size_t>(limit));
            CHECK(head.channelCount() == std::min<std::size_t>(2, whole.channelCount()));
            CHECK(cut);
            for (std::size_t c = 0; c < head.channelCount(); ++c)
                CHECK(std::equal(head.channels[c].begin(), head.channels[c].end(),
                                 whole.channels[c].begin()));
        }
        // Exactly as long as the file: nothing cut.
        auto exact = requireValue(readAudioHead(file, {.maxFrames = frames}, &cut));
        CHECK(exact.frames() == whole.frames());
        CHECK_FALSE(cut);
    }
    // Cancelled between chunks.
    int asked = 0;
    auto cancelled =
        requireError(readAudioHead(dir / "wide.wav", {.stop = [&] { return ++asked == 2; }}));
    CHECK(cancelled.code == "audio.cancelled");
    CHECK(asked == 2);
    // Not audio, and not there.
    {
        std::ofstream text(dir / "notes.txt");
        text << "not audio at all";
    }
    auto notAudio = requireError(readAudioHead(dir / "notes.txt", {}));
    CHECK(notAudio.code == "audio.format");
    auto missing = requireError(readAudioHead(dir / "missing.wav", {}));
    CHECK(missing.code == "audio.open");
}

namespace {}  // namespace

TEST_CASE("inspect counts the frames of a compressed WAV as decoding it does") {
    const fs::path dir = fs::temp_directory_path() /
                         ("supple-audio-coded-" + std::to_string(supple::test::processId()));
    fs::create_directories(dir);
    std::vector<std::uint8_t> data(72 * 50, 0);  // silence: every ADPCM block header is valid
    struct Coded {
        std::uint32_t format, align, bits, fact, channels;
        std::int64_t frames;
    };
    for (const Coded& c : {Coded{0x11, 36, 4, 0, 1, 100 * 65},   // IMA, mono
                           Coded{0x11, 72, 4, 0, 2, 50 * 65},    // stereo
                           Coded{0x11, 36, 4, 10, 1, 100 * 65},  // its fact chunk is not read
                           Coded{2, 36, 4, 0, 1, 100 * 60},      // Microsoft, mono
                           Coded{2, 72, 4, 0, 2, 50 * 60},       // stereo
                           Coded{2, 36, 4, 5950, 1, 100 * 60},   // its fact chunk is not read
                           Coded{6, 1, 8, 20, 1, 72 * 50}}) {    // A-law
        CAPTURE(c.format);
        CAPTURE(c.channels);
        CAPTURE(c.fact);
        const auto path = dir / "coded.wav";
        writeCodedWav(path, c.format, c.align, c.bits, c.fact, data, c.channels);
        CHECK(requireValue(inspect(path)).frames == c.frames);
        CHECK(requireValue(readAudio(path)).frames() == static_cast<std::size_t>(c.frames));
    }
    fs::remove_all(dir);
}

namespace {
// Files of every kind the reader takes, each longer than a chunk of 16384 frames
// but for the two fixtures.
struct EveryKind {
    static constexpr std::int64_t kLong = 50000;
    fs::path dir = fs::temp_directory_path() /
                   ("supple-kinds-" +
                    std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    std::vector<fs::path> seekable, sequential;
    EveryKind() {
        fs::create_directories(dir);
        const auto wide = tone(kLong, 48000, 3);
        REQUIRE(writeWav(dir / "wide.wav", wide));
        REQUIRE(writeWav(dir / "pcm24.wav", wide, {.format = SampleFormat::Pcm24}));
        REQUIRE(writeWav(dir / "pcm16.wav", wide, {.format = SampleFormat::Pcm16}));
        REQUIRE(supple::writeFileAtomic(dir / "wide.aiff", requireValue(encodeAiff(wide))));
        REQUIRE(writeFlac(dir / "wide.flac", wide));
        // A FLAC with a damaged frame, which readAudio drops, closing the gap.
        auto damaged = requireValue(supple::readFile(dir / "wide.flac"));
        damaged[damaged.size() / 3] ^= 0x55;
        REQUIRE(supple::writeFileAtomic(dir / "damaged.flac", damaged));
        REQUIRE(requireValue(readAudio(dir / "damaged.flac")).frames() < wide.frames());
        // A-law with a "fact" frame count below what the data holds, and IMA ADPCM
        // (mono, 36-byte blocks: a 4-byte header and 64 nibbles, 65 frames).
        std::vector<std::uint8_t> coded(36 * 600);
        for (std::size_t i = 0; i < coded.size(); ++i)
            coded[i] = i % 36 < 4 ? 0 : static_cast<std::uint8_t>(i * 37 + i / 36);
        writeCodedWav(dir / "alaw.wav", 6, 1, 8, 20000, coded);
        writeCodedWav(dir / "ima.wav", 0x11, 36, 4, 65 * 600, coded);
        // An MP3 of several chunks: the fixture's frames repeated, without the
        // first (417 bytes), whose LAME tag would end the decode at one copy.
        auto once = requireValue(supple::readFile(kData / "sine440.mp3"));
        once.erase(once.begin(), once.begin() + 417);
        std::vector<std::uint8_t> repeated;
        for (int i = 0; i < 5; ++i) repeated.insert(repeated.end(), once.begin(), once.end());
        REQUIRE(supple::writeFileAtomic(dir / "repeated.mp3", repeated));
        REQUIRE(requireValue(readAudio(dir / "repeated.mp3")).frames() > 40000);
        seekable = {dir / "wide.wav", dir / "pcm24.wav", dir / "pcm16.wav", dir / "alaw.wav",
                    dir / "wide.aiff"};
        sequential = {dir / "ima.wav",        dir / "wide.flac",     dir / "damaged.flac",
                      kData / "sine440.flac", kData / "sine440.mp3", dir / "repeated.mp3"};
    }
    ~EveryKind() { fs::remove_all(dir); }
    std::vector<fs::path> all() const {
        auto files = seekable;
        files.insert(files.end(), sequential.begin(), sequential.end());
        return files;
    }
};
}  // namespace

TEST_CASE("readAudioHead reads a window from firstFrame exactly as readAudio decodes it") {
    const EveryKind kinds;
    const auto& dir = kinds.dir;
    constexpr std::int64_t kLong = EveryKind::kLong;

    for (const auto& file : kinds.all()) {
        CAPTURE(file.string());
        const auto whole = requireValue(readAudio(file));
        const auto frames = static_cast<std::int64_t>(whole.frames());
        REQUIRE(frames > 5000);
        auto check = [&](std::int64_t first, std::int64_t limit, int channels) {
            CAPTURE(first);
            CAPTURE(limit);
            bool cut = false;
            const auto window = requireValue(readAudioHead(
                file, {.maxFrames = limit, .maxChannels = channels, .firstFrame = first}, &cut));
            const auto left = std::max<std::int64_t>(0, frames - first);
            const auto expected = std::min(left, limit);
            CHECK(window.sampleRate == whole.sampleRate);
            REQUIRE(window.channelCount() ==
                    std::min(static_cast<std::size_t>(channels), whole.channelCount()));
            REQUIRE(window.frames() == static_cast<std::size_t>(expected));
            CHECK(cut == (left > limit));
            for (std::size_t c = 0; c < window.channelCount(); ++c) {
                CHECK(window.channels[c].size() == window.frames());
                CHECK(std::equal(window.channels[c].begin(), window.channels[c].end(),
                                 whole.channels[c].begin() + std::min(first, frames)));
            }
        };
        constexpr auto kAll = std::numeric_limits<std::int64_t>::max();
        for (const std::int64_t first :
             {std::int64_t{0}, std::int64_t{1}, std::int64_t{4095}, std::int64_t{4096},
              std::int64_t{4097}, frames / 2, frames * 3 / 4, frames - 1}) {
            check(first, 1, 2);
            check(first, 1000, 2);
            check(first, frames - first, 64);  // up to the end exactly: not cut
            check(first, kAll, 64);
            check(first, 0, 2);  // nothing asked for, but the file goes on
        }
        check(frames - 10, 9, 2);
        for (const std::int64_t first : {frames, frames + 1, frames + 100000, kAll}) {
            check(first, 1000, 2);
            check(first, 0, 2);
            check(first, kAll, 2);
        }
    }

    // Cancelled while the frames before the window are being dropped.
    for (const auto& file : {dir / "wide.flac", dir / "repeated.mp3", dir / "ima.wav"}) {
        CAPTURE(file.string());
        int asked = 0;
        const auto cancelled = requireError(readAudioHead(
            file, {.maxFrames = 10, .stop = [&] { return ++asked == 2; }, .firstFrame = 35000}));
        CHECK(cancelled.code == "audio.cancelled");
        CHECK(asked == 2);
    }
    // A WAV seeks there, so its first chunk is the window's.
    int asked = 0;
    auto count = [&] { return ++asked > 1; };
    CHECK(requireValue(readAudioHead(dir / "wide.wav",
                                     {.maxFrames = 10, .stop = count, .firstFrame = kLong - 10}))
              .frames() == 10);
    CHECK(asked == 1);

    for (const std::int64_t first : {std::int64_t{-1}, std::numeric_limits<std::int64_t>::min()})
        CHECK(requireError(readAudioHead(dir / "wide.wav", {.firstFrame = first})).code ==
              "audio.range");
}

TEST_CASE("decodeAudio hands a whole file over as readAudio decodes its bytes") {
    const EveryKind kinds;
    for (const auto& file : kinds.all()) {
        CAPTURE(file.string());
        const auto whole = requireValue(readAudio(requireValue(supple::readFile(file))));
        AudioData got;
        std::size_t largest = 0;
        const auto decoded = requireValue(
            decodeAudio(file, {.begin =
                                   [&](double rate, int channels, std::int64_t) {
                                       got.sampleRate = rate;
                                       got.channels.resize(static_cast<std::size_t>(channels));
                                       return supple::okStatus();
                                   },
                               .frames =
                                   [&](std::span<const float> run) {
                                       largest = std::max(largest, run.size());
                                       for (std::size_t i = 0; i < run.size(); ++i)
                                           got.channels[i % got.channels.size()].push_back(run[i]);
                                       return supple::okStatus();
                                   }}));
        CHECK(got.sampleRate == whole.sampleRate);
        CHECK(got.channels == whole.channels);
        CHECK(decoded.frames == static_cast<std::int64_t>(whole.frames()));
        CHECK(decoded.channels == static_cast<int>(whole.channelCount()));
        CHECK(decoded.truncated == whole.truncated);
        CHECK(largest <= 16384 * whole.channelCount());
        const auto path = requireValue(readAudio(file));
        CHECK(path.channels == whole.channels);
        CHECK(path.truncated == whole.truncated);
    }
    // Cut short: the audio that is there, and it says so.
    auto cut = requireValue(supple::readFile(kinds.dir / "pcm16.wav"));
    cut.resize(cut.size() / 2);
    REQUIRE(supple::writeFileAtomic(kinds.dir / "cut.wav", cut));
    const auto whole = requireValue(readAudio(cut));
    REQUIRE(whole.truncated);
    const auto path = requireValue(readAudio(kinds.dir / "cut.wav"));
    CHECK(path.channels == whole.channels);
    CHECK(path.truncated);
    // Ended by the sink, by its error or by stop.
    int runs = 0;
    const auto refuse = [&](std::span<const float>) -> supple::Status {
        if (++runs == 2) return supple::Error("test.full", "no room");
        return supple::okStatus();
    };
    CHECK(requireError(decodeAudio(kinds.dir / "wide.wav", {.frames = refuse})).code ==
          "test.full");
    CHECK(runs == 2);
    const auto take = [](std::span<const float>) { return supple::okStatus(); };
    CHECK(requireError(
              decodeAudio(kinds.dir / "wide.wav", {.frames = take, .stop = [] { return true; }}))
              .code == "audio.cancelled");
}

TEST_CASE("FrameReader reads any frames of a file with frames of one size") {
    const EveryKind kinds;
    for (const auto& file : kinds.seekable) {
        CAPTURE(file.string());
        const auto whole = requireValue(readAudio(file));
        auto reader = requireValue(FrameReader::open(file));
        const auto frames = reader.frames();
        REQUIRE(frames == static_cast<std::int64_t>(whole.frames()));
        CHECK(reader.sampleRate() == whole.sampleRate);
        REQUIRE(reader.channels() == static_cast<int>(whole.channelCount()));
        CHECK(reader.truncated() == whole.truncated);
        const auto check = [&](std::int64_t first, std::int64_t count) {
            CAPTURE(first);
            CAPTURE(count);
            std::vector<std::vector<float>> got(
                whole.channelCount(), std::vector<float>(static_cast<std::size_t>(count)));
            std::vector<float*> into;
            for (auto& channel : got) into.push_back(channel.data());
            REQUIRE(reader.read(first, static_cast<std::size_t>(count), into.data()));
            for (std::size_t c = 0; c < got.size(); ++c)
                CHECK(std::equal(got[c].begin(), got[c].end(), whole.channels[c].begin() + first));
        };
        // Backwards and forwards, across chunks, up to the end exactly.
        check(frames - 1, 1);
        check(0, 1);
        check(frames / 2, frames - frames / 2);
        check(1, frames - 1);
        check(4095, 3);
        check(0, frames);
        check(frames, 0);
        std::vector<float*> none(whole.channelCount(), nullptr);
        CHECK(reader.read(-1, 1, none.data()).error().code == "audio.range");
        CHECK(reader.read(frames - 1, 2, none.data()).error().code == "audio.range");
        CHECK(reader.read(frames + 1, 0, none.data()).error().code == "audio.range");
    }
    for (const auto& file : kinds.sequential) {
        CAPTURE(file.string());
        CHECK(requireError(FrameReader::open(file)).code == "audio.sequential");
    }
    CHECK(requireError(FrameReader::open(kinds.dir / "missing.wav")).code == "audio.open");

    // It holds the file, not the name: a file renamed or deleted reads on, and
    // one cut short is an error, not silence.
    const auto file = kinds.dir / "wide.wav";
    const auto whole = requireValue(readAudio(file));
    auto reader = requireValue(FrameReader::open(file));
    fs::rename(file, kinds.dir / "renamed.wav");
    std::vector<std::vector<float>> got(3, std::vector<float>(100));
    float* into[] = {got[0].data(), got[1].data(), got[2].data()};
    REQUIRE(reader.read(20000, 100, into));
    CHECK(std::equal(got[2].begin(), got[2].end(), whole.channels[2].begin() + 20000));
    fs::resize_file(kinds.dir / "renamed.wav", 100000);
    CHECK(reader.read(40000, 100, into).error().code == "audio.read");
}

TEST_CASE("SeekReader finds any frames of a file of any format, near and far") {
    const EveryKind kinds;
    for (const auto& file : kinds.all()) {
        CAPTURE(file.string());
        const auto whole = requireValue(readAudio(file));
        const auto frames = static_cast<std::int64_t>(whole.frames());
        auto reader = requireValue(SeekReader::open(file, 2));
        CHECK(reader.sampleRate() == whole.sampleRate);
        const auto channels = std::min<std::size_t>(2, whole.channelCount());
        REQUIRE(reader.channels() == static_cast<int>(channels));
        const auto check = [&](std::int64_t first, std::int64_t count) {
            CAPTURE(first);
            CAPTURE(count);
            std::vector<std::vector<float>> got(
                channels, std::vector<float>(static_cast<std::size_t>(count), 9.f));
            std::vector<float*> into;
            for (auto& channel : got) into.push_back(channel.data());
            REQUIRE(reader.read(first, static_cast<std::size_t>(count), into.data()));
            for (std::size_t c = 0; c < channels; ++c) {
                std::int64_t wrong = -1;
                for (std::int64_t i = 0; i < count && wrong < 0; ++i) {
                    const std::int64_t at = first + i;
                    const float want =
                        at < frames ? whole.channels[c][static_cast<std::size_t>(at)] : 0.f;
                    if (got[c][static_cast<std::size_t>(i)] != want) wrong = at;
                }
                CHECK(wrong == -1);  // the first frame that differs
            }
        };
        check(frames / 2, 100);
        for (std::int64_t at = 0; at < frames; at += 3000)
            check(std::max<std::int64_t>(0, at - 200), 3300);
        check(1, 1);
        check(frames - 1, 10);  // silence from the end on
        check(frames + 100000, 10);
        check(frames * 3 / 4, 1000);
        check(0, frames);
        float* none[] = {nullptr, nullptr};
        CHECK(reader.read(-1, 1, none).error().code == "audio.range");
    }
    CHECK(requireError(SeekReader::open(kinds.dir / "missing.wav")).code == "audio.open");
}

TEST_CASE("SeekReader knows where the audio ended, and stops when it is told to") {
    const EveryKind kinds;
    for (const auto& file : kinds.all()) {
        CAPTURE(file.string());
        const auto whole = requireValue(readAudio(file));
        const auto frames = static_cast<std::int64_t>(whole.frames());
        std::atomic<bool> stop{false};
        auto reader = requireValue(SeekReader::open(file, 1, &stop));
        float got[10];
        float* into[] = {got};
        REQUIRE(reader.read(0, 10, into));
        CHECK_FALSE(reader.end());
        REQUIRE(reader.read(frames - 5, 10, into));
        CHECK(reader.end() == frames);
        stop = true;
        CHECK(reader.read(0, 10, into).error().code == "audio.cancelled");
    }
}

TEST_CASE("SeekReader finds its way back from a place that a file cut off half way doesn't have") {
    const fs::path dir = supple::test::uniqueTempDir("supple-audio-cut-");
    fs::create_directories(dir);
    const auto sound = tone(300000, 48000, 2);
    REQUIRE(writeWav(dir / "cut.wav", sound));
    REQUIRE(writeFlac(dir / "cut.flac", sound));
    auto once = requireValue(supple::readFile(kData / "sine440.mp3"));
    once.erase(once.begin(), once.begin() + 417);  // its LAME tag
    std::vector<std::uint8_t> repeated;
    for (int i = 0; i < 40; ++i) repeated.insert(repeated.end(), once.begin(), once.end());
    REQUIRE(supple::writeFileAtomic(dir / "cut.mp3", repeated));
    for (const char* name : {"cut.wav", "cut.flac", "cut.mp3"}) {
        const auto file = dir / name;
        CAPTURE(file.string());
        const auto whole = requireValue(readAudio(file));
        const auto frames = static_cast<std::int64_t>(whole.frames());
        REQUIRE(frames >= 300000);
        fs::resize_file(file, fs::file_size(file) / 2);
        for (std::int64_t beyond = frames - 1; beyond > frames * 3 / 5; beyond -= frames / 20) {
            CAPTURE(beyond);
            auto reader = requireValue(SeekReader::open(file, 1));
            std::vector<float> got(1000);
            float* into[] = {got.data()};
            for (const std::int64_t back : {std::int64_t{0}, frames / 4, std::int64_t{0}}) {
                CAPTURE(back);
                REQUIRE(reader.read(beyond, 1, into));
                CHECK(got[0] == 0.f);
                REQUIRE(reader.read(back, got.size(), into));
                CHECK(std::equal(got.begin(), got.end(), whole.channels[0].begin() + back));
            }
        }
    }
    fs::remove_all(dir);
}

TEST_CASE("a WAV written to a pipe runs to the end of its file") {
    const fs::path dir = supple::test::uniqueTempDir("supple-audio-endless-");
    fs::remove_all(dir);
    fs::create_directories(dir);
    const auto file = dir / "endless.wav";
    const auto wide = tone(20000, 48000, 2);
    auto bytes = requireValue(encodeWav(wide, {.format = SampleFormat::Pcm16, .dither = false}));
    for (const std::size_t at : {std::size_t{4}, std::size_t{40}})
        for (std::size_t i = 0; i < 4; ++i) bytes[at + i] = 0xff;
    REQUIRE(supple::writeFileAtomic(file, bytes));
    const auto info = requireValue(inspect(file));
    CHECK(info.frames == 20000);
    CHECK_FALSE(info.truncated);
    CHECK(requireValue(readAudio(file)).frames() == 20000);
    CHECK_FALSE(requireValue(readAudio(file)).truncated);
    CHECK(requireValue(FrameReader::open(file)).frames() == 20000);
    // Past 4 GiB, where the size field could not have held the answer.
    if (!makeSparse(file)) {
        MESSAGE("filesystem cannot create a sparse test file");
        fs::remove_all(dir);
        return;
    }
    const std::int64_t frames = (std::int64_t{5} << 30) / 4;
    fs::resize_file(file, 44 + static_cast<std::uintmax_t>(frames) * 4);
    CHECK(requireValue(inspect(file)).frames == frames);
    auto reader = requireValue(FrameReader::open(file));
    REQUIRE(reader.frames() == frames);
    std::vector<float> left(10), right(10);
    float* into[] = {left.data(), right.data()};
    REQUIRE(reader.read(19995, 10, into));
    CHECK(left[4] != 0);
    CHECK(left[5] == 0);
    REQUIRE(reader.read(frames - 10, 10, into));
    CHECK(right[9] == 0);
    fs::remove_all(dir);
}
