// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "project/media_import.h"

#include <algorithm>
#include <cmath>

#include "project/media_files.h"
#include "supple/audio/audio_file.h"
#include "supple/base/files.h"
#include "supple/base/sha256.h"
#include "supple/engine/app.h"
#include "supple/midi/midi.h"

namespace supple::engine {
namespace fs = std::filesystem;
namespace {

// The model's name for what the file holds, whatever its extension says.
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

// The source without a hash (a project saved before sources had one) that was
// made from `file`: the same path and the same header.
std::optional<model::Id> unhashedSourceFor(const model::Session& s, const fs::path& file,
                                           const audio::FileInfo& info,
                                           const fs::path& projectDir) {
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

}  // namespace

Result<AudioImport> importAudioFile(EngineApp& app, model::EditTxn& t, const model::Session& s,
                                    const std::string& file) {
    const fs::path path = app.resolve(file);
    // The header is enough for the model, and adding one file to many items must
    // not decode it many times.
    auto info = audio::inspect(path);
    if (!info) return std::move(info).error();
    auto hash = sha256File(path);
    if (!hash) return std::move(hash).error();
    AudioImport out;
    if (info->sampleRate > 0) out.seconds = static_cast<double>(info->frames) / info->sampleRate;
    // The same bytes are one source.
    if (const auto known = model::mediaSourceWithHash(s, *hash)) {
        out.source = *known;
        return out;
    }
    if (const auto known = unhashedSourceFor(s, path, *info, app.projectDir())) {
        t.modify<model::MediaSource>(*known, [&](model::MediaSource& md) { md.hash = *hash; });
        out.source = *known;
        return out;
    }
    model::MediaSource md;
    md.path = fs::absolute(path).string();
    if (app.copyImportedMedia() && !app.projectDir().empty()) {
        // A replay finds the same bytes under the same name and reuses them.
        bool created = false;
        auto name = detail::copyIntoFolder(path, app.mediaDir(), &created);
        if (!name) return std::move(name).error();
        if (created) app.history().noteCreated(app.mediaDir() / *name);
        md.path = *name;
    }
    md.hash = *hash;
    md.format = formatName(info->container);
    md.sampleRate = info->sampleRate;
    md.channels = info->channels;
    md.frames = info->frames;
    out.source = t.create(std::move(md));
    return out;
}

Result<MidiFileImport> readMidiFile(EngineApp& app, const model::Session& s,
                                    const std::string& path, double atBeat) {
    auto bytes = readFile(app.resolve(path), midi::kMaxSmfBytes);
    if (!bytes) return std::move(bytes).error();
    midi::SmfInfo info;
    auto seq = midi::readSmf(*bytes, &info);
    if (!seq) return std::move(seq).error();
    MidiFileImport out;
    // The file's own end, else where its last event ends.
    std::int64_t end = seq->length;
    for (const auto& n : seq->notes) end = std::max(end, n.start + n.length);
    for (const auto& cc : seq->controls) end = std::max(end, cc.tick);
    seq->length = end;
    seq->canonicalize();
    if (end > 0) out.beats = static_cast<double>(end) / seq->ppq;
    const double bpm = s.timeMap->bpmAt(atBeat);
    for (const auto& [tick, tempo] : info.tempos)
        if (std::abs(tempo - bpm) > 1e-6) {
            out.warnings.push_back("the file's tempo (" + json::formatDouble(tempo) +
                                   " BPM) is not applied: its notes follow the project's tempo");
            break;
        }
    if (info.skippedEvents > 0)
        out.warnings.push_back(std::to_string(info.skippedEvents) +
                               " unsupported events in the file were skipped");
    out.source.sequence = std::move(*seq);
    return out;
}

}  // namespace supple::engine
