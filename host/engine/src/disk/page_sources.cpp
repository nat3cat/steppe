// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "disk/page_sources.h"

#include <algorithm>
#include <span>

#include "supple/base/chars.h"
#include "supple/base/files.h"

namespace supple::engine::detail {
namespace fs = std::filesystem;

bool follow(fs::path& path, const fs::path& from, const fs::path& to) {
    const fs::path inside = path.lexically_normal().lexically_relative(from.lexically_normal());
    if (inside.empty() || *inside.begin() == "..") return false;
    path = to / inside;
    return true;
}

Result<std::unique_ptr<FilePages>> FilePages::open(fs::path path, bool trusted) {
    std::unique_ptr<FilePages> pages(new FilePages(std::move(path), trusted));
    auto file = audio::FrameReader::open(pages->path_);
    if (!file) return std::move(file).error();
    const auto identity = fileIdentity(file->file());
    if (!identity)
        return Error("engine.media_missing", "cannot inspect media " + pages->path_.string(), {},
                     "restore the source file or import an existing audio_file");
    pages->identity_ = *identity;
    pages->sampleRate_ = file->sampleRate();
    pages->channels_ = static_cast<std::size_t>(file->channels());
    pages->frames_ = file->frames();
    pages->truncated_ = file->truncated();
    return pages;  // closed: only the files being read count towards the reader's open ones
}

Status FilePages::reopen() {
    auto file = audio::FrameReader::open(path_);
    if (!file) return std::move(file).error();
    const auto identity = fileIdentity(file->file());
    const bool same = trusted_ || identity_.empty() ||  // it was moved
                      identity == identity_;
    if (!same || file->sampleRate() != sampleRate_ ||
        static_cast<std::size_t>(file->channels()) != channels_ || file->frames() != frames_)
        return Error("engine.media_changed",
                     "media changed while it was playing: " + path_.string(), {},
                     "finish editing the source file, then reload the project or reimport "
                     "audio_file");
    if (identity) identity_ = *identity;
    file_ = std::move(*file);
    return okStatus();
}

Status FilePages::read(std::int64_t first, std::size_t count, float* const* out) {
    // One that was written to since is opened again, which says whether it is
    // still the same audio.
    if (file_ && !trusted_ && fileIdentity(file_->file()) != identity_) file_.reset();
    if (!file_) SUPPLE_TRY(reopen());
    return file_->read(first, count, out);
}

void FilePages::moved(const fs::path& from, const fs::path& to) {
    if (follow(path_, from, to)) identity_.clear();
}

Result<std::unique_ptr<ListenPages>> ListenPages::open(fs::path path) {
    std::unique_ptr<ListenPages> pages(new ListenPages(std::move(path)));
    const auto file = audio::SeekReader::open(pages->path_, kChannels);
    if (!file) return file.error();
    pages->sampleRate_ = file->sampleRate();
    pages->channels_ = static_cast<std::size_t>(file->channels());
    return pages;
}

Status ListenPages::read(std::int64_t first, std::size_t count, float* const* out) {
    if (!file_) {
        auto file = audio::SeekReader::open(path_, kChannels, &stop_);
        if (!file) return std::move(file).error();
        if (file->sampleRate() != sampleRate_ ||
            static_cast<std::size_t>(file->channels()) != channels_)
            return Error("audition.file",
                         "the file changed while it was playing: " + path_.string(), {},
                         "play it again");
        file_ = std::move(*file);
    }
    if (auto read = file_->read(first, count, out); !read) {
        if (stop_.load(std::memory_order_relaxed)) file_.reset();
        return read;
    }
    // A second of difference is how the formats count.
    const auto end = file_->end();
    const auto second = static_cast<std::int64_t>(sampleRate_);
    if (end && first >= *end && *end + second < frames_)
        return Error("audio.truncated",
                     path_.string() + " ends after " +
                         numberText(static_cast<double>(*end / second)) + " s, not after the " +
                         numberText(static_cast<double>(frames_ / second)) + " s it says it has",
                     {}, "get a whole copy of the file");
    return okStatus();
}

void ListenPages::moved(const fs::path& from, const fs::path& to) { follow(path_, from, to); }

ResampledPages::ResampledPages(std::unique_ptr<PageSource> input, std::size_t channels,
                               std::int64_t frames, double sourceRate, double targetRate)
    : input_(std::move(input)),
      resampler_(frames, sourceRate, targetRate),
      scratch_(channels),
      pointers_(channels) {}

Status ResampledPages::read(std::int64_t first, std::size_t count, float* const* out) {
    const auto window = resampler_.reads(first, static_cast<std::int64_t>(count));
    const auto size = static_cast<std::size_t>(window.count);
    for (std::size_t c = 0; c < scratch_.size(); ++c) {
        scratch_[c].resize(size);
        pointers_[c] = scratch_[c].data();
    }
    if (size > 0) SUPPLE_TRY(input_->read(window.first, size, pointers_.data()));
    for (std::size_t c = 0; c < scratch_.size(); ++c)
        resampler_.process(first, scratch_[c], std::span(out[c], count));
    return okStatus();
}

}  // namespace supple::engine::detail
