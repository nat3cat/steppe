// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// Files a command brings into the project as sources (item.add, clip.add).
#pragma once

#include <filesystem>
#include <functional>
#include <string>
#include <type_traits>
#include <utility>
#include <vector>

#include "project/new_media.h"
#include "supple/audio/audio_file.h"
#include "supple/base/result.h"
#include "supple/cmd/bus.h"
#include "supple/engine/known_hashes.h"
#include "supple/model/session.h"

namespace supple::engine {
class EngineApp;

// The model's name for what a file holds, whatever its extension says.
const char* formatName(audio::Container container);

// What history keeps of a file that a command brought in, for a merge to take instead of what lies
// at that path by then. The commands have it among their arguments.
struct ImportedFile {
    std::optional<model::MediaSource> media;  // of an audio file
    std::optional<std::string> midi;          // the hash of a MIDI file's bytes, a blob
};
schema::Schema<model::MediaSource> importedMediaArg();
schema::Schema<std::string> importedMidiArg();

// An audio file as a media source: the source that already holds the same
// bytes, else a new one (copied into the media folder when the app copies
// imports). `seconds` is the file's length. Errors carry no path; the
// caller adds its field's. It is read unless `kept`, which it fills, says what it held.
struct AudioImport {
    model::Id source;
    double seconds = 0;
};
Result<AudioImport> importAudioFile(EngineApp& app, model::EditTxn& t, const model::Session& s,
                                    const std::string& path, ImportedFile& kept);

// What importAudioFile() needs of long files, done before it by a worker: they
// are read, and copied where the app copies imports. Commands that then name them
// inside attach() neither read nor copy anything on the model thread.
class MediaImport {
  public:
    explicit MediaImport(const EngineApp& app);
    // Any thread. `step` hears how far this file is, 0 to 1, and stops it by
    // returning false. "media.changed" for a file that is still written to.
    Status add(const std::filesystem::path& file, const std::function<bool(double)>& step);
    bool has(const std::filesystem::path& file) const;  // it was added
    // The hashes of files that hold the same sound, two by two: of those that were added, and one
    // of these with one of the project's (filesOfOneSound, with its `step`).
    Result<std::vector<std::pair<std::string, std::string>>> ofOneSound(
        const std::function<bool(double)>& step) const;

    // Model thread. Whether imports still go where they did: a save may have moved
    // the media folder, and then the files have to be added again.
    bool current(const EngineApp& app) const;
    // Runs `edit`. What it did not use, or all if it fails, leaves no file behind.
    template <class Edit>
    auto attach(EngineApp& app, Edit edit) -> std::invoke_result_t<Edit> {
        SUPPLE_TRY(remember(app));
        return copies_.attach(app, [&](const std::vector<model::MediaSource>&) { return edit(); });
    }

  private:
    struct File {
        std::filesystem::path path;
        FileStamp stamp;
        audio::FileInfo info;
        std::string hash;
        bool known;  // the project has it
    };
    Status remember(EngineApp& app) const;

    model::Session session_;
    std::filesystem::path projectDir_, mediaDir_;
    bool copying_;
    std::vector<File> files_;
    NewMedia copies_;
};

// A Standard MIDI File as a MIDI source, its notes in beats; `beats` is the
// file's length (its own end, else its last event's). The warnings name a tempo and a metre that
// the project doesn't have where the file has them, with its start at `atBeat`; without it, as a
// clip may start anywhere, that the project doesn't begin with. `kept` as for an audio file.
struct MidiFileImport {
    model::MidiSource source;
    double beats = 0;
    std::vector<std::string> warnings;
};
Result<MidiFileImport> readMidiFile(EngineApp& app, const model::Session& s,
                                    const std::string& path, std::optional<double> atBeat,
                                    const midi::SmfReadOptions& part, ImportedFile& kept);
// item.add's and clip.add's midi_track (0-based) and midi_channel (1 to 16) as that part.
midi::SmfReadOptions midiPart(std::optional<int> track, std::optional<int> channel);
schema::Schema<int> midiTrackArg();
schema::Schema<int> midiChannelArg();

// What a MIDI file holds, read on any thread. `parts` as midi::smfParts(), each with a name in
// UTF-8: the file's, else the channel's.
struct MidiFileParts {
    midi::SmfInfo info;
    double beats = 0;
    std::vector<midi::SmfPart> parts;
};
Result<MidiFileParts> midiFileParts(const std::filesystem::path& file);

// `own`, a command's errors, and what reading an audio or a MIDI file into the project answers.
std::vector<cmd::ErrorSpec> withImportErrors(std::vector<cmd::ErrorSpec> own);

}  // namespace supple::engine
