// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "supple/audio/audio_store.h"

#include <algorithm>
#include <cerrno>
#include <optional>
#include <span>
#include <system_error>
#include <utility>

#include "supple/base/files.h"

namespace supple::audio {

namespace {
void copyOut(const AudioData& from, std::int64_t first, std::size_t count, float* const* out) {
    for (std::size_t c = 0; c < from.channels.size(); ++c)
        std::copy_n(from.channels[c].begin() + first, count, out[c]);
}
void appendTo(AudioData& to, const float* const* in, std::size_t count) {
    for (std::size_t c = 0; c < to.channels.size(); ++c)
        to.channels[c].insert(to.channels[c].end(), in[c], in[c] + count);
}
}  // namespace

Status HeldAudio::read(std::int64_t first, std::size_t count, float* const* out) {
    copyOut(data_, first, count, out);
    return {};
}

Status AudioDataSink::begin(double sampleRate, std::size_t channels, std::int64_t atMost) {
    data_.sampleRate = sampleRate;
    data_.channels.assign(channels, {});
    for (auto& channel : data_.channels) channel.reserve(static_cast<std::size_t>(atMost));
    return {};
}
Status AudioDataSink::write(const float* const* in, std::size_t count) {
    appendTo(data_, in, count);
    return {};
}

AudioStore::AudioStore(std::filesystem::path folder, std::int64_t held)
    : folder_(std::move(folder)), most_(held) {}

Status AudioStore::begin(double sampleRate, std::size_t channels, std::int64_t) {
    file_.reset();
    frames_ = 0;
    at_ = -1;
    held_ = {};
    held_.sampleRate = sampleRate;
    held_.channels.resize(channels);
    return {};
}

Status AudioStore::failed(std::error_code why) const {
    return Error("file.write",
                 "cannot keep long audio in " + pathToUtf8(folder_) + ": " + why.message(), {},
                 "free some disk space, or check that the folder is writable");
}

Status AudioStore::put(const float* const* in, std::size_t count) {
    const std::size_t channels = held_.channels.size();
    const auto refused = [&] {
        at_ = -1;
        return failed(std::error_code(errno ? errno : EIO, std::generic_category()));
    };
    errno = 0;
    if (at_ != frames_ &&
        !seekStream(file_.get(), frames_ * static_cast<std::int64_t>(channels * sizeof(float)),
                    SEEK_SET))
        return refused();
    for (std::size_t done = 0; done < count;) {
        const std::size_t n = std::min(FrameBlock::kRun, count - done);
        run_.resize(std::max(run_.size(), n * channels));
        for (std::size_t c = 0; c < channels; ++c)
            for (std::size_t i = 0; i < n; ++i) run_[i * channels + c] = in[c][done + i];
        if (std::fwrite(run_.data(), channels * sizeof(float), n, file_.get()) != n)
            return refused();
        done += n;
    }
    frames_ += static_cast<std::int64_t>(count);
    at_ = frames_;
    return {};
}

Status AudioStore::spill() {
    std::error_code error;
    std::filesystem::create_directories(folder_, error);
    file_.reset(openScratch(folder_, error));
    if (!file_) return failed(error);
    std::vector<const float*> in;
    for (const auto& channel : held_.channels) in.push_back(channel.data());
    const auto count = static_cast<std::size_t>(std::exchange(frames_, 0));
    SUPPLE_TRY(put(in.data(), count));
    for (auto& channel : held_.channels) channel = {};
    return {};
}

Status AudioStore::write(const float* const* in, std::size_t count) {
    if (count == 0) return {};
    const auto channels = static_cast<std::int64_t>(held_.channels.size());
    if (!file_ && (frames_ + static_cast<std::int64_t>(count)) * channels > most_)
        SUPPLE_TRY(spill());
    if (file_) return put(in, count);
    appendTo(held_, in, count);
    frames_ += static_cast<std::int64_t>(count);
    return {};
}

Status AudioStore::read(std::int64_t first, std::size_t count, float* const* out) {
    if (!file_) {
        copyOut(held_, first, count, out);
        return {};
    }
    const std::size_t channels = held_.channels.size();
    const auto lost = [] {
        return Error("file.read", "long audio that is being made cannot be read back", {},
                     "check the disk of the cache folder");
    };
    // A stream must be positioned between a write and a read.
    const bool written = at_ == frames_;
    if (at_ != first || written) {
        at_ = -1;
        if (!seekStream(file_.get(), first * static_cast<std::int64_t>(channels * sizeof(float)),
                        SEEK_SET))
            return lost();
    }
    for (std::size_t done = 0; done < count;) {
        const std::size_t n = std::min(FrameBlock::kRun, count - done);
        run_.resize(std::max(run_.size(), n * channels));
        if (std::fread(run_.data(), channels * sizeof(float), n, file_.get()) != n) {
            at_ = -1;
            return lost();
        }
        for (std::size_t c = 0; c < channels; ++c)
            for (std::size_t i = 0; i < n; ++i) out[c][done + i] = run_[i * channels + c];
        done += n;
    }
    // At the end it stands where a write would, which needs its own seek first.
    at_ = first + static_cast<std::int64_t>(count);
    if (at_ == frames_) at_ = -1;
    return {};
}

Status AudioStore::append(FrameSource& more) {
    return forEachRun(more, [&](float* const* in, std::size_t count) { return write(in, count); });
}

Result<DecodedAudio> decodeTo(FrameSink& to, const std::filesystem::path& path,
                              std::function<bool()> stop) {
    std::optional<FrameBlock> run;
    return decodeAudio(path,
                       {.begin = [&](double rate, int channels, std::int64_t frames) -> Status {
                            run.emplace(static_cast<std::size_t>(channels));
                            return to.begin(rate, run->channels(), frames);
                        },
                        .frames = [&](std::span<const float> interleaved) -> Status {
                            const std::size_t channels = run->channels();
                            while (!interleaved.empty()) {
                                const std::size_t count =
                                    std::min(FrameBlock::kRun, interleaved.size() / channels);
                                for (std::size_t c = 0; c < channels; ++c)
                                    for (std::size_t i = 0; i < count; ++i)
                                        run->channel(c)[i] = interleaved[i * channels + c];
                                if (auto put = to.write(run->data(), count); !put) return put;
                                interleaved = interleaved.subspan(count * channels);
                            }
                            return {};
                        },
                        .stop = std::move(stop)});
}

namespace {
class FileSource final : public FrameSource {
  public:
    explicit FileSource(FrameReader file) : file_(std::move(file)) {}
    double sampleRate() const override { return file_.sampleRate(); }
    std::size_t channels() const override { return static_cast<std::size_t>(file_.channels()); }
    std::int64_t frames() const override { return file_.frames(); }
    Status read(std::int64_t first, std::size_t count, float* const* out) override {
        return file_.read(first, count, out);
    }

  private:
    FrameReader file_;
};
}  // namespace

Result<std::unique_ptr<FrameSource>> openAudio(const std::filesystem::path& path, AudioStore room,
                                               std::function<bool()> stop) {
    if (auto file = FrameReader::open(path))
        return std::unique_ptr<FrameSource>(std::make_unique<FileSource>(std::move(*file)));
    else if (file.error().code != "audio.sequential")
        return std::move(file).error();
    auto held = std::make_unique<AudioStore>(std::move(room));
    if (auto decoded = decodeTo(*held, path, std::move(stop)); !decoded)
        return std::move(decoded).error();
    return std::unique_ptr<FrameSource>(std::move(held));
}

Result<AudioData> readAll(FrameSource& source) {
    AudioData out;
    out.sampleRate = source.sampleRate();
    out.channels.assign(source.channels(),
                        std::vector<float>(static_cast<std::size_t>(source.frames())));
    std::vector<float*> to;
    for (auto& channel : out.channels) to.push_back(channel.data());
    if (auto got = source.read(0, static_cast<std::size_t>(source.frames()), to.data()); !got)
        return std::move(got).error();
    return out;
}

}  // namespace supple::audio
