// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "project/new_media.h"

#include <algorithm>
#include <cmath>

#include "project/media_files.h"
#include "project/pending_folder.h"
#include "supple/audio/audio_store.h"
#include "supple/base/files.h"
#include "supple/base/paths.h"
#include "supple/base/sha256.h"
#include "supple/engine/app.h"

namespace supple::engine {
namespace fs = std::filesystem;

// Shared with the rollback of the edit that took them.
struct NewMedia::Files {
    struct File {
        fs::path pending;    // written, not yet in place; empty: it was there
        fs::path published;  // in place, and ours to remove
        std::string name;    // without its extension, unless it is `fixed`
        bool fixed = false;
        FileStamp stamp;
        model::MediaSource source;
    };
    explicit Files(fs::path media) : mediaDir(std::move(media)), waiting(mediaDir) {}
    fs::path mediaDir;
    PendingFolder waiting;
    bool relative = false;  // the project is saved: sources are relative to its media folder
    std::vector<File> files;
    bool kept = false;

    void drop() {
        std::error_code ec;
        for (const File& file : files)
            if (!file.published.empty()) fs::remove(file.published, ec);
        kept = true;
    }
    ~Files() {
        if (!kept) drop();
    }

    Result<File> write(const std::function<Status(const fs::path&)>& to) {
        auto place = waiting.add();
        if (!place) return std::move(place).error();
        File file;
        file.pending = std::move(*place);
        SUPPLE_TRY(to(file.pending));
        const auto stamp = FileStamp::of(file.pending);
        if (!stamp)
            return Error("media.write", "cannot read back " + file.pending.string(), {},
                         "check the project's media folder");
        file.stamp = *stamp;
        return file;
    }

    // The file that is there already under source.path with source.hash. Whoever
    // put it there may not have waited for the disk.
    Result<std::optional<File>> there(const model::MediaSource& source, std::uintmax_t size,
                                      const std::function<bool()>& cancelled = {}) const {
        const fs::path target = mediaDir / source.path;
        const auto stamp = FileStamp::of(target);
        if (!stamp || stamp->size != size || !detail::hasEntryNamed(mediaDir, source.path))
            return std::optional<File>{};
        const auto hash = sha256File(target, cancelled);
        if (!hash || *hash != source.hash) return std::optional<File>{};
        SUPPLE_TRY(syncFile(target));
        SUPPLE_TRY(syncParentDirectories(target));
        File found;
        found.stamp = *stamp;
        return std::optional(std::move(found));
    }

    void addExact(File file, model::MediaSource source) {
        file.name = source.path;
        file.fixed = true;
        file.source = std::move(source);
        files.push_back(std::move(file));
    }
};

NewMedia::NewMedia(const EngineApp& app) : files_(std::make_shared<Files>(app.mediaDir())) {
    files_->relative = !app.projectDir().empty();
}

namespace {
// A project's float WAV, checked and described as it is written.
class FloatWav final : public FrameSink {
  public:
    explicit FloatWav(ByteSink& to) : wav_(to) {}
    Status begin(double sampleRate, std::size_t channels, std::int64_t atMost) override {
        source.format = "wav";
        source.sampleRate = sampleRate;
        source.channels = static_cast<int>(channels);
        return wav_.begin(sampleRate, channels, atMost);
    }
    Status write(const float* const* in, std::size_t count) override {
        for (int c = 0; c < source.channels; ++c)
            if (!std::all_of(in[c], in[c] + count, [](float v) { return std::isfinite(v); }))
                return Error("render.nonfinite", "the render has a sample that is not a number", {},
                             "repair or replace the plug-in or audio source that makes it");
        source.frames += static_cast<std::int64_t>(count);
        return wav_.write(in, count);
    }
    Status finish() { return wav_.finish(); }
    model::MediaSource source;

  private:
    audio::WavEncoder wav_;
};
}  // namespace

Status NewMedia::add(const std::string& name, const std::function<Status(FrameSink&)>& make,
                     const std::function<bool()>& cancelled) {
    model::MediaSource source;
    auto file = files_->write([&](const fs::path& to) -> Status {
        auto writer = FileWriter::create(to);
        if (!writer) return std::move(writer).error();
        FloatWav wav(*writer);
        SUPPLE_TRY(make(wav));
        SUPPLE_TRY(wav.finish());
        source = std::move(wav.source);
        return writer->finish();
    });
    if (!file) return std::move(file).error();
    auto hash = sha256File(file->pending, cancelled);
    if (!hash) return std::move(hash).error();
    source.hash = std::move(*hash);
    file->name = paths::portableName(name, detail::kNameInFile);
    file->source = std::move(source);
    files_->files.push_back(std::move(*file));
    return {};
}

Status NewMedia::add(const audio::AudioData& audio, const std::string& name) {
    audio::HeldAudio held(audio);
    return add(name, [&](FrameSink& to) { return copyFrames(held, to); });
}

Status NewMedia::addNamed(std::span<const std::uint8_t> bytes, model::MediaSource source) {
    auto there = files_->there(source, bytes.size());
    if (!there) return std::move(there).error();
    auto file = *there
                    ? Result<Files::File>(std::move(**there))
                    : files_->write([&](const fs::path& to) { return writeFileAtomic(to, bytes); });
    if (!file) return std::move(file).error();
    files_->addExact(std::move(*file), std::move(source));
    return {};
}

Status NewMedia::addCopy(const fs::path& from, model::MediaSource source,
                         const std::function<bool()>& cancelled) {
    std::error_code ec;
    const auto size = fs::file_size(from, ec);
    if (ec)
        return Error("media.missing", from.string() + " cannot be read: " + ec.message(), {},
                     "restore the file, or remove the items that use it");
    auto there = files_->there(source, size, cancelled);
    if (!there) return std::move(there).error();
    if (*there) {
        files_->addExact(std::move(**there), std::move(source));
        return {};
    }
    auto file = files_->write([&](const fs::path& to) { return detail::copyAsNew(from, to); });
    if (!file) return std::move(file).error();
    const auto hash = sha256File(file->pending, cancelled);
    const bool same = hash && *hash == source.hash;
    files_->addExact(std::move(*file), std::move(source));  // removed with the others
    if (!hash) return hash.error();
    if (!same)
        return Error("media.changed", from.string() + " no longer has the bytes it had", {},
                     "run the command again");
    return {};
}

Result<std::vector<model::MediaSource>> NewMedia::publish(EngineApp& app) {
    if (app.mediaDir() != files_->mediaDir)
        return Error("media.moved", "the project was saved elsewhere meanwhile", {},
                     "run the command again");
    std::vector<model::MediaSource> sources;
    for (Files::File& file : files_->files) {
        fs::path target = files_->mediaDir / file.name;
        const auto changed = [&] {
            return Error("media.changed", target.string() + " was changed or removed meanwhile", {},
                         "run the command again");
        };
        if (file.pending.empty()) {
            // An edit that was rolled back since may have taken away what the worker found.
            if (FileStamp::of(target) != file.stamp) return changed();
            app.knownHashes().remember(target, file.stamp, file.source.hash);
        }
        for (int n = 1; !file.pending.empty(); ++n) {
            const std::string name = file.fixed ? file.name
                                     : n == 1   ? file.name + ".wav"
                                                : file.name + "-" + std::to_string(n) + ".wav";
            target = files_->mediaDir / name;
            auto moved = moveFileNew(file.pending, target);
            if (moved) {
                file.published = target;
                file.pending.clear();
                app.history().noteCreated(target);
                app.knownHashes().remember(target, file.stamp, file.source.hash);
            } else if (moved.error().code != "file.exists") {
                return std::move(moved).error();
            } else if (file.fixed) {
                // Another edit put a file there since the worker looked.
                const auto hash = app.knownHashes().of(target);
                if (!hash || *hash != file.source.hash ||
                    !detail::hasEntryNamed(files_->mediaDir, name))
                    return changed();
                break;
            }
        }
        file.source.path = files_->relative ? target.filename().string() : target.string();
        sources.push_back(file.source);
    }
    files_->waiting.clear();
    return sources;
}

std::int64_t NewMedia::created() const {
    return std::count_if(files_->files.begin(), files_->files.end(),
                         [](const Files::File& file) { return !file.published.empty(); });
}

void NewMedia::keep(EngineApp& app) {
    files_->kept = true;
    if (app.history().open()) app.history().onRollback([files = files_] { files->drop(); });
}

Result<fs::path> checkedMedia(EngineApp& app, const model::MediaSource& source) {
    fs::path file = source.path;
    if (file.is_relative()) file = app.mediaDir() / file;
    const auto restore = "restore " + file.string() + ", or run the command again";
    auto hash = app.knownHashes().of(file);
    if (!hash)
        return Error("media.missing", file.string() + " cannot be read: " + hash.error().message,
                     "/media", restore);
    auto info = audio::inspect(file);
    if (*hash != source.hash || !info || info->truncated || info->frames != source.frames ||
        info->sampleRate != source.sampleRate || info->channels != source.channels)
        return Error("media.changed", file.string() + " is not the audio this edit was made with",
                     "/media", restore);
    return file;
}

Result<InputFiles> InputFiles::read(const model::Session& s, const std::set<model::Id>& takes,
                                    const fs::path& projectDir,
                                    const std::function<bool()>& cancelled) {
    InputFiles inputs;
    for (const model::Id id : takes) {
        const auto* take = s.takes.find(id);
        const auto* source = take && take->source ? s.media.find(*take->source) : nullptr;
        if (!source) continue;
        const fs::path file = detail::mediaFile(s, *source, projectDir);
        if (inputs.files_.contains(file)) continue;
        const auto stamp = FileStamp::of(file);
        auto hash = sha256File(file, cancelled);
        if (!hash) return std::move(hash).error();
        if (!stamp || (!source->hash.empty() && source->hash != *hash))
            return Error("media.changed", file.string() + " is not the audio the project knows", {},
                         "import the changed file again, then retry");
        inputs.files_.emplace(file, *stamp);
    }
    return inputs;
}

bool InputFiles::unchanged() const {
    return std::all_of(files_.begin(), files_.end(), [](const auto& entry) {
        return FileStamp::of(entry.first) == entry.second;
    });
}

}  // namespace supple::engine
