// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "new_media.h"

#include <algorithm>
#include <cmath>

#include "media_files.h"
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
    fs::path mediaDir, folder;
    bool relative = false;  // the project is saved: sources are relative to its media folder
    std::vector<File> files;
    bool kept = false;

    void drop() {
        std::error_code ec;
        for (const File& file : files)
            if (!file.published.empty()) fs::remove(file.published, ec);
        kept = true;
    }
    void clearPending() {
        std::error_code ec;
        for (const File& file : files)
            if (!file.pending.empty()) fs::remove(file.pending, ec);
        fs::remove(folder, ec);
        fs::remove(folder.parent_path(), ec);  // when no other command's files wait there
    }
    ~Files() {
        if (!kept) drop();
        clearPending();
    }

    Result<File> write(const std::function<Status(const fs::path&)>& to) {
        std::error_code ec;
        fs::create_directories(folder, ec);
        if (ec)
            return Error("media.write", "cannot make " + folder.string() + ": " + ec.message(), {},
                         "make the project's media folder writable");
        File file;
        file.pending = folder / std::to_string(files.size() + 1);
        SUPPLE_TRY(to(file.pending));
        const auto stamp = FileStamp::of(file.pending);
        if (!stamp)
            return Error("media.write", "cannot read back " + file.pending.string(), {},
                         "check the project's media folder");
        file.stamp = *stamp;
        return file;
    }
};

NewMedia::NewMedia(const EngineApp& app) : files_(std::make_shared<Files>()) {
    files_->mediaDir = app.mediaDir();
    files_->relative = !app.projectDir().empty();
    files_->folder = files_->mediaDir / detail::kPendingFolder / uniqueFileTag();
}

Status NewMedia::add(const audio::AudioData& audio, const std::string& name) {
    for (const auto& channel : audio.channels)
        for (const float sample : channel)
            if (!std::isfinite(sample))
                return Error("render.nonfinite", "the render has a sample that is not a number", {},
                             "repair or replace the plug-in or audio source that makes it");
    auto file = files_->write([&](const fs::path& to) { return audio::writeWav(to, audio); });
    if (!file) return std::move(file).error();
    auto hash = sha256File(file->pending);
    if (!hash) return std::move(hash).error();
    file->name = paths::portableName(name);
    file->source.hash = std::move(*hash);
    file->source.format = "wav";
    file->source.sampleRate = audio.sampleRate;
    file->source.channels = static_cast<int>(audio.channelCount());
    file->source.frames = static_cast<std::int64_t>(audio.frames());
    files_->files.push_back(std::move(*file));
    return {};
}

Status NewMedia::addNamed(std::span<const std::uint8_t> bytes, model::MediaSource source) {
    const auto there = [&]() -> std::optional<Files::File> {
        const fs::path target = files_->mediaDir / source.path;
        const auto stamp = FileStamp::of(target);
        if (!stamp || stamp->size != bytes.size()) return {};
        const auto hash = sha256File(target);
        if (!hash || *hash != source.hash) return {};
        Files::File found;
        found.stamp = *stamp;
        return found;
    }();
    auto file = there
                    ? Result<Files::File>(*there)
                    : files_->write([&](const fs::path& to) { return writeFileAtomic(to, bytes); });
    if (!file) return std::move(file).error();
    file->name = source.path;
    file->fixed = true;
    file->source = std::move(source);
    files_->files.push_back(std::move(*file));
    return {};
}

Result<std::vector<model::MediaSource>> NewMedia::publish(EngineApp& app) {
    if (app.mediaDir() != files_->mediaDir)
        return Error("media.moved", "the project was saved elsewhere meanwhile", {},
                     "run the command again");
    std::vector<model::MediaSource> sources;
    for (Files::File& file : files_->files) {
        fs::path target = files_->mediaDir / file.name;
        if (file.pending.empty()) app.knownHashes().remember(target, file.stamp, file.source.hash);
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
                break;
            }
        }
        file.source.path = files_->relative ? target.filename().string() : target.string();
        sources.push_back(file.source);
    }
    files_->clearPending();
    return sources;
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
