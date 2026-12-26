// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// Audio files a command makes for the project: freezes, mixes, printed
// effects, captures, copies of imports.
#pragma once

#include <cstdint>
#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <type_traits>
#include <vector>

#include "supple/audio/audio_file.h"
#include "supple/base/frames.h"
#include "supple/engine/known_hashes.h"
#include "supple/model/session.h"

namespace supple::engine {
class EngineApp;

// The files of one command. A worker writes, syncs and hashes them in a
// PendingFolder; the model thread only renames them into place, so publishing
// costs no more for a long file. A file goes away with this object unless the
// project took it: a job that fails, is cancelled or comes too late leaves
// nothing behind.
class NewMedia {
  public:
    explicit NewMedia(const EngineApp& app);

    // Any thread. The audio that `make` writes, of any length, as a float WAV, to
    // be called "<name>.wav", or "<name>-2.wav"… where that is taken. Refuses a
    // non-finite sample.
    Status add(const std::string& name, const std::function<Status(FrameSink&)>& make,
               const std::function<bool()>& cancelled = {});
    Status add(const audio::AudioData& audio, const std::string& name);
    // Any thread. A file whose name says what is in it (it holds a hash): one
    // already there under source.path is the same file, and is used as it is.
    // It is read here, so that the model thread knows its hash without that.
    Status addNamed(std::span<const std::uint8_t> bytes, model::MediaSource source);
    // Any thread. A copy of `from`, to be called exactly source.path and to hold
    // source.hash: "media.changed" when `from` no longer does. A file that is
    // there already with both is used as it is.
    Status addCopy(const std::filesystem::path& from, model::MediaSource source,
                   const std::function<bool()>& cancelled = {});
    // Any thread. A copy of `from` for `source`, called `name` or by the next number that is free,
    // and its hash, which the source gets.
    Result<std::string> addBeside(const std::filesystem::path& from, std::string name,
                                  model::MediaSource source,
                                  const std::function<bool()>& cancelled = {});
    // Any thread. A copy of `from` under the name detail::copyIntoFolder would give
    // it, and its hash; a file there that is the same is used instead. `hash`: of
    // `from`, if it is known already. attach() leaves the copy out where the project
    // has a source with these bytes by then. `step` as for detail::copyBytes.
    Result<std::string> addImport(const std::filesystem::path& from, std::string hash,
                                  const std::function<bool(std::uint64_t bytes)>& step);

    // Model thread. Puts the files into the media folder and runs `edit` with
    // their sources, in the order they were added; addImport's have none. When it
    // succeeds the files stay, unless the batch or script the edit is part of rolls back.
    // "media.moved" when the media folder is no longer the one they were made for,
    // "media.changed" when a file that was to be used as it is went meanwhile, or
    // when another file has a name that must be exact.
    template <class Edit>
    auto attach(EngineApp& app, Edit edit)
        -> std::invoke_result_t<Edit, std::vector<model::MediaSource>> {
        auto sources = publish(app);
        if (!sources) return std::move(sources).error();
        auto done = edit(std::move(*sources));
        if (done) keep(app);
        return done;
    }
    // How many of the attached files are new; the others were there.
    std::int64_t created() const;

  private:
    struct Files;
    Result<std::vector<model::MediaSource>> publish(EngineApp& app);
    void keep(EngineApp& app);
    std::shared_ptr<Files> files_;
};

// The file of a source that a recorded edit names, if it is there and still
// the audio the edit was made with. "media.missing", "media.changed".
Result<std::filesystem::path> checkedMedia(EngineApp& app, const model::MediaSource& source);

// What tells what a file was rendered from: the project's `objects` and all that they sound with.
using Description =
    std::function<std::string(const model::Session&, const std::vector<model::Id>& objects)>;
// Whether the project still is what the file of a recorded edit was rendered from, which was
// `expected` then. On a merge the edit's own branch is asked too: another build may have
// described the same otherwise.
bool stillAsRendered(EngineApp& app, const std::string& expected,
                     const std::vector<model::Id>& objects, const Description& describe);

// The audio files a job reads, hashed on its worker. The model thread then
// tells by size and time whether they are still the same.
class InputFiles {
  public:
    // The files `takes` play in `s`, and those they are stretched with, if these are
    // there. "media.changed" when one is not what the project says it is.
    static Result<InputFiles> read(const model::Session& s, const std::set<model::Id>& takes,
                                   const std::filesystem::path& projectDir,
                                   const std::function<bool()>& cancelled = {});
    bool unchanged() const;

  private:
    std::map<std::filesystem::path, FileStamp> files_;
};

}  // namespace supple::engine
