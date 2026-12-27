// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "project/media_import.h"

#include <algorithm>
#include <cmath>
#include <cstdio>

#include "plugins/fx_presets.h"
#include "project/media_files.h"
#include "project/same_sound.h"
#include "supple/audio/audio_file.h"
#include "supple/base/files.h"
#include "supple/base/sha256.h"
#include "supple/engine/app.h"
#include "supple/json/utf8.h"
#include "supple/midi/midi.h"
#include "supple/model/schemas.h"

namespace supple::engine {
namespace fs = std::filesystem;

const char* formatName(audio::Container container) {
    switch (container) {
        case audio::Container::Wav:
            return "wav";
        case audio::Container::Aiff:
            return "aiff";
        case audio::Container::Flac:
            return "flac";
        case audio::Container::Mp3:
            return "mp3";
        case audio::Container::Vorbis:
            return "vorbis";
        case audio::Container::Unknown:
            return "";
    }
    return "";
}

namespace {

// The source without a hash (a project saved before sources had one) that was
// made from `file`: the same path and the same header, as `info` has it.
std::optional<model::Id> unhashedSourceFor(const model::Session& s, const fs::path& file,
                                           const auto& info, const fs::path& projectDir) {
    const auto same = [](const fs::path& a, const fs::path& b) {
        std::error_code ea, eb;
        const fs::path ca = fs::weakly_canonical(a, ea);
        const fs::path cb = fs::weakly_canonical(b, eb);
        return (ea ? a.lexically_normal() : ca) == (eb ? b.lexically_normal() : cb);
    };
    for (const auto& e : s.media) {
        const model::MediaSource& md = *e.value;
        if (md.hash.empty() && md.sampleRate == info.sampleRate && md.channels == info.channels &&
            md.frames == info.frames && same(detail::mediaFile(s, md, projectDir), file))
            return e.id;
    }
    return std::nullopt;
}

// Whether a file imported now is copied into the media folder.
bool copiesImports(const EngineApp& app) {
    return app.copyImportedMedia() && !app.projectDir().empty();
}

}  // namespace

MediaImport::MediaImport(const EngineApp& app)
    : session_(app.view()),
      projectDir_(app.projectDir()),
      mediaDir_(app.mediaDir()),
      copying_(copiesImports(app)),
      copies_(app) {}

Status MediaImport::add(const fs::path& file, const std::function<bool(double)>& step) {
    const auto before = FileStamp::of(file);
    auto info = audio::inspect(file);
    if (!info) return std::move(info).error();
    const bool unhashed = unhashedSourceFor(session_, file, *info, projectDir_).has_value();
    // One the project may have already is read first, and copied only if it is another.
    const bool readFirst =
        !copying_ || unhashed ||
        std::any_of(session_.media.begin(), session_.media.end(), [&](const auto& entry) {
            const model::MediaSource& md = *entry.value;
            return md.sampleRate == info->sampleRate && md.channels == info->channels &&
                   md.frames == info->frames;
        });
    const double bytes =
        before ? static_cast<double>(before->size) * (copying_ && readFirst ? 2 : 1) : 0;
    std::uint64_t done = 0;
    const auto run = [&](std::uint64_t count) {
        done += count;
        return step(bytes > 0 ? std::min(1.0, static_cast<double>(done) / bytes) : 1.0);
    };
    std::string hash;
    if (readFirst) {
        Sha256 content;
        SUPPLE_TRY(detail::copyBytes(file, nullptr, &content, run));
        hash = "sha256:" + sha256Hex(content.finish());
    }
    const bool there =
        readFirst && (unhashed || model::mediaSourceWithHash(session_, hash).has_value());
    if (copying_ && !there) {
        auto copied = copies_.addImport(file, std::move(hash), run);
        if (!copied) return std::move(copied).error();
        hash = std::move(*copied);
    }
    if (!before || FileStamp::of(file) != before)
        return Error("media.changed", file.string() + " changed while it was read", {},
                     "import it again when it is finished");
    files_.push_back({file, *before, *info, std::move(hash), there});
    return {};
}

Result<std::vector<std::pair<std::string, std::string>>> MediaImport::ofOneSound(
    const std::function<bool(double)>& step) const {
    std::vector<SoundFile> files;
    std::vector<std::string> hashes;
    const auto add = [&](const fs::path& path, const audio::FileInfo& info, const std::string& hash,
                         bool known) {
        if (std::find(hashes.begin(), hashes.end(), hash) != hashes.end()) return;
        files.push_back({path, info.sampleRate, info.frames, info.timeReference, known});
        hashes.push_back(hash);
    };
    for (const File& file : files_) add(file.path, file.info, file.hash, file.known);
    const std::vector<SoundFile> added = files;
    for (const auto& e : session_.media) {
        const model::MediaSource& md = *e.value;
        const auto alike = [&](const SoundFile& file) {
            return !file.known && file.sampleRate == md.sampleRate &&
                   (file.frames == md.frames || file.timeReference);
        };
        // Its hash is its name in the answer.
        if (md.hash.empty() || std::none_of(added.begin(), added.end(), alike)) continue;
        const fs::path path = detail::mediaFile(session_, md, projectDir_);
        if (const auto info = audio::inspect(path)) add(path, *info, md.hash, true);
    }
    auto pairs = filesOfOneSound(files, step);
    if (!pairs) return std::move(pairs).error();
    std::vector<std::pair<std::string, std::string>> out;
    for (const auto& [a, b] : *pairs) out.emplace_back(hashes[a], hashes[b]);
    return out;
}

bool MediaImport::has(const fs::path& file) const {
    return std::any_of(files_.begin(), files_.end(),
                       [&](const File& added) { return added.path == file; });
}

bool MediaImport::current(const EngineApp& app) const {
    return copiesImports(app) == copying_ && app.mediaDir() == mediaDir_;
}

Status MediaImport::remember(EngineApp& app) const {
    for (const File& file : files_) {
        if (FileStamp::of(file.path) != file.stamp)
            return Error("media.changed", file.path.string() + " changed while it was imported", {},
                         "import it again when it is finished");
        app.knownHashes().remember(file.path, file.stamp, file.hash, file.info);
    }
    return {};
}

schema::Schema<model::MediaSource> importedMediaArg() {
    return model::schemaOf<model::MediaSource>().doc(
        "Recorded in history: the audio file as it was imported, which a merge takes instead of "
        "what is at the path then.");
}

schema::Schema<std::string> importedMidiArg() {
    return schema::string()
        .pattern("^sha256:[0-9a-f]{64}$", "sha256 hash")
        .doc(
            "Recorded in history: the hash of the MIDI file, whose bytes the project keeps for a "
            "merge.");
}

namespace {
// The file that a step of an older build imported, which recorded only its path: as the branch has
// it.
std::optional<model::MediaSource> mediaOnBranch(const model::RecordedTxn& step,
                                                const std::vector<model::Id>& created) {
    const std::vector<model::Id> made = step.made(created);
    if (made.empty()) return std::nullopt;
    model::Id source = made.front();
    if (source.kind == model::Kind::Take) {  // the project had the file already
        const model::Take* take = step.to->takes.find(source);
        if (!take || !take->source || step.namedLater(source)) return std::nullopt;
        source = *take->source;
    }
    const model::MediaSource* there =
        source.kind == model::Kind::Media ? step.to->media.find(source) : nullptr;
    if (!there || there->hash.empty()) return std::nullopt;
    model::MediaSource out = *there;
    if (source == made.front()) out.recording.clear();  // what a later command gave it
    return out;
}

// The notes of a MIDI file as the branch has them, if nothing has changed them in the same step.
std::optional<midi::Sequence> notesOnBranch(const model::RecordedTxn& step,
                                            const std::vector<model::Id>& created) {
    const std::vector<model::Id> made = step.made(created);
    if (made.empty()) return std::nullopt;
    const model::MidiSource* there = step.to->midi.find(made.front());
    if (!there) return std::nullopt;
    // Notes are edited by their source, its take, or what holds that.
    for (std::size_t i = 0; i < std::min<std::size_t>(3, made.size()); ++i)
        if (step.namedLater(made[i])) return std::nullopt;
    return there->sequence;
}

const model::RecordedTxn* mergedStep(const EngineApp& app) {
    const model::RecordedTxn* step = app.history().replayed();
    return step && step->to ? step : nullptr;
}

Result<AudioImport> importKept(EngineApp& app, model::EditTxn& t, const model::Session& s,
                               const model::MediaSource& kept) {
    const model::RecordedTxn* step = mergedStep(app);
    if (!step) SUPPLE_TRY(checkedMedia(app, kept));
    AudioImport out;
    if (kept.sampleRate > 0) out.seconds = static_cast<double>(kept.frames) / kept.sampleRate;
    if (const auto known = model::mediaSourceWithHash(s, kept.hash)) {
        out.source = *known;
    } else if (const auto unhashed = unhashedSourceFor(
                   s, detail::mediaFile(s, kept, app.projectDir()), kept, app.projectDir())) {
        t.modify<model::MediaSource>(*unhashed,
                                     [&](model::MediaSource& md) { md.hash = kept.hash; });
        out.source = *unhashed;
    } else {
        out.source = t.create(kept);
        return out;
    }
    if (step)
        if (const auto made = step->made(t.created());
            !made.empty() && made.front().kind == model::Kind::Media)
            step->found(t.created(), out.source);
    return out;
}
}  // namespace

Result<AudioImport> importAudioFile(EngineApp& app, model::EditTxn& t, const model::Session& s,
                                    const std::string& file, ImportedFile& kept) {
    if (const model::RecordedTxn* step = mergedStep(app); step && !kept.media)
        kept.media = mediaOnBranch(*step, t.created());
    if (kept.media) return importKept(app, t, s, *kept.media);
    const fs::path path = app.resolve(file);
    // The header is enough for the model, and adding one file to many items must
    // not decode it many times.
    auto info = app.knownHashes().inspect(path);
    if (!info) return std::move(info).error();
    auto hash = app.knownHashes().of(path);
    if (!hash) return std::move(hash).error();
    AudioImport out;
    if (info->sampleRate > 0) out.seconds = static_cast<double>(info->frames) / info->sampleRate;
    // The same bytes are one source.
    if (const auto known = model::mediaSourceWithHash(s, *hash)) {
        kept.media = *s.media.find(*known);
        out.source = *known;
        return out;
    }
    if (const auto known = unhashedSourceFor(s, path, *info, app.projectDir())) {
        t.modify<model::MediaSource>(*known, [&](model::MediaSource& md) { md.hash = *hash; });
        kept.media = *s.media.find(*known);
        kept.media->hash = *hash;
        out.source = *known;
        return out;
    }
    model::MediaSource md;
    md.path = fs::absolute(path).string();
    if (copiesImports(app)) {
        // A replay finds the same bytes under the same name and reuses them.
        bool created = false;
        auto name = detail::copyIntoFolder(path, app.mediaDir(), &created, &app.knownHashes());
        if (!name) return std::move(name).error();
        if (created) app.history().noteCreated(app.mediaDir() / *name);
        md.path = *name;
    }
    md.hash = *hash;
    md.format = formatName(info->container);
    md.sampleRate = info->sampleRate;
    md.channels = info->channels;
    md.frames = info->frames;
    kept.media = md;
    out.source = t.create(std::move(md));
    return out;
}

namespace {
// To a hundredth: a file holds microseconds per beat, so 93 BPM comes as 93.00004.
std::string bpmText(double bpm) {
    char text[32];
    std::snprintf(text, sizeof text, "%g", std::round(bpm * 100) / 100);
    return text;
}

std::string meterText(int numerator, int denominator) {
    return std::to_string(numerator) + "/" + std::to_string(denominator);
}

// A name of a file from before UTF-8 was usual, whose bytes are Latin-1.
std::string utf8Name(const std::string& name) {
    if (json::firstInvalidUtf8(name) == std::string::npos) return name;
    std::string out;
    for (const char ch : name) {
        const auto c = static_cast<unsigned char>(ch);
        if (c < 0x80) {
            out += ch;
        } else {
            out += static_cast<char>(0xc0 | (c >> 6));
            out += static_cast<char>(0x80 | (c & 0x3f));
        }
    }
    return out;
}
}  // namespace

midi::SmfReadOptions midiPart(std::optional<int> track, std::optional<int> channel) {
    if (channel) --*channel;
    return {.track = track, .channel = channel};
}

schema::Schema<int> midiTrackArg() {
    return schema::integerOf<int>().min(0).doc(
        "One track of midi_file (midi.file numbers them), not all merged, with the controllers "
        "that tracks without notes send to its channels");
}

schema::Schema<int> midiChannelArg() {
    return schema::integerOf<int>().range(1, 16).doc("One channel of midi_file");
}

Result<MidiFileParts> midiFileParts(const fs::path& file) {
    auto bytes = readFile(file, midi::kMaxSmfBytes);
    if (!bytes) return std::move(bytes).error();
    MidiFileParts out;
    auto seq = midi::readSmf(*bytes, &out.info);
    if (!seq) return std::move(seq).error();
    out.beats = static_cast<double>(seq->length) / seq->ppq;
    for (auto& track : out.info.tracks) track.name = utf8Name(track.name);
    out.parts = midi::smfParts(out.info);
    for (midi::SmfPart& part : out.parts)
        if (part.name.empty())
            part.name = part.where.channel ? "Channel " + std::to_string(*part.where.channel + 1)
                                           : "Track " + std::to_string(*part.where.track + 1);
    return out;
}

namespace {
// A MIDI file's bytes: those that `kept` names, else what is at the path, which it then names.
Result<std::shared_ptr<const model::Blob>> midiBytes(EngineApp& app, const std::string& path,
                                                     ImportedFile& kept) {
    auto blob = kept.midi ? detail::keptState(app, *kept.midi) : nullptr;
    if (!blob) {
        auto bytes = readFile(app.resolve(path), midi::kMaxSmfBytes);
        if (!bytes) return std::move(bytes).error();
        const std::string hash = detail::stateHash(*bytes);
        if (kept.midi && *kept.midi != hash)
            return Error("media.changed", path + " is not the file this edit was made with", {},
                         "restore it, or import it again");
        kept.midi = hash;
        blob = std::make_shared<const model::Blob>(model::Blob{std::move(*bytes)});
    }
    app.txn().putBlob(*kept.midi, blob);
    return blob;
}
}  // namespace

Result<MidiFileImport> readMidiFile(EngineApp& app, const model::Session& s,
                                    const std::string& path, std::optional<double> atBeat,
                                    const midi::SmfReadOptions& part, ImportedFile& kept) {
    MidiFileImport out;
    if (const model::RecordedTxn* step = mergedStep(app); step && !kept.midi)
        if (auto notes = notesOnBranch(*step, app.txn().created())) {
            out.beats = static_cast<double>(notes->length) / notes->ppq;
            out.source.sequence = std::move(*notes);
            return out;
        }
    auto file = midiBytes(app, path, kept);
    if (!file) return std::move(file).error();
    midi::SmfInfo info;
    auto seq = midi::readSmf((*file)->data, &info, part);
    if (!seq) return std::move(seq).error();
    // The file's own end, else where its last event ends.
    std::int64_t end = seq->length;
    for (const auto& n : seq->notes) end = std::max(end, n.start + n.length);
    for (const auto& cc : seq->controls) end = std::max(end, cc.tick);
    seq->length = end;
    seq->canonicalize();
    if (end > 0) out.beats = static_cast<double>(end) / seq->ppq;
    const auto beatOf = [&](std::int64_t tick) {
        return atBeat ? *atBeat + static_cast<double>(tick) / info.ppq : 0;
    };
    for (const auto& [tick, tempo] : info.tempos)
        if (std::abs(tempo - s.timeMap->bpmAt(beatOf(tick))) > 0.005) {
            out.warnings.push_back("the file's tempo (" + bpmText(tempo) +
                                   " BPM) is not applied: its notes follow the project's tempo");
            break;
        }
    for (const auto& [tick, meter] : info.meters) {
        const auto here = s.timeMap->meterAt(s.timeMap->barBeat(beatOf(tick)).bar);
        if (meter.numerator != here.numerator || meter.denominator != here.denominator) {
            out.warnings.push_back("the file's metre (" +
                                   meterText(meter.numerator, meter.denominator) +
                                   ") is not applied: the bars stay the project's");
            break;
        }
    }
    if (info.skippedEvents > 0)
        out.warnings.push_back(std::to_string(info.skippedEvents) +
                               " unsupported events in the file were skipped");
    out.source.sequence = std::move(*seq);
    return out;
}

std::vector<cmd::ErrorSpec> withImportErrors(std::vector<cmd::ErrorSpec> own) {
    const std::vector<cmd::ErrorSpec> shared = {
        {"audio.open", "an audio file cannot be opened", "check the path"},
        {"audio.read", "an audio file cannot be read", "check that the file is readable"},
        {"audio.decode", "an audio file is damaged", "export it again where it was made"},
        {"audio.format", "a file is in no audio format that can be read",
         "convert it to WAV, AIFF, FLAC, MP3 or Ogg Vorbis"},
        {"media.missing", "a file is not there", "check the path"},
        {"media.copy", "a file cannot be copied into the project's media folder",
         "check that the folder is writable, with free space"},
        {"midi.smf_invalid", "a MIDI file is damaged, or of format 2 or SMPTE time",
         "export it as format 0 or 1 with PPQ timing"},
        {"midi.track_range", "the MIDI file has no such track", "see midi.file for its tracks"},
        {"file.*", "a file cannot be read, or the project's copy of it written",
         "check the path, the permissions and the free space"}};
    own.insert(own.end(), shared.begin(), shared.end());
    return own;
}

}  // namespace supple::engine
