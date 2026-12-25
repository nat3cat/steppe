// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "app/recording_check.h"
#include <algorithm>
#include <cmath>
#include "project/media_files.h"
#include "supple/model/numeric.h"

namespace supple::engine {
namespace fs = std::filesystem;

Status recordingBounds(const model::Session& s, const detail::RecordingInfo& side,
                       std::uint64_t frames, double fileRate) {
    auto invalid = [](std::string path) {
        return Error("record.sidecar", "recording positions exceed the finite timeline range",
                     std::move(path), "restore valid recording positions or skip this file");
    };
    if (side.punch) {
        const auto& punch = *side.punch;
        if (punch.start < 0 || punch.end < 0 || punch.start > detail::kRecordingClockLimit ||
            punch.end > detail::kRecordingClockLimit || (punch.enabled && punch.end <= punch.start))
            return invalid("/punch");
    }
    if (!std::isfinite(side.sampleRate) || side.sampleRate < 8000 || side.sampleRate > 384000 ||
        (fileRate > 0 && side.sampleRate != fileRate) || frames > INT64_MAX)
        return invalid("/sample_rate");
    auto run = [&](long double start, long double end, const std::string& path) -> Status {
        if (std::abs(end) > model::kSampleLimit ||
            !model::checkedSamples(start / static_cast<long double>(side.sampleRate),
                                   side.sampleRate, path))
            return invalid(path);
        // A negative start is valid latency preroll; only its positive end enters the session.
        if (end > 0 && !model::checkedSeconds(
                           s, static_cast<double>(end / static_cast<long double>(side.sampleRate)),
                           path, side.sampleRate))
            return invalid(path);
        return {};
    };
    if (side.segments.empty()) {
        const auto start = static_cast<long double>(side.startSample);
        return run(start, start + static_cast<long double>(frames), "/start_sample");
    }
    if (!model::checkedSeconds(s, static_cast<double>(side.loopStart) / side.sampleRate, "/loop/0",
                               side.sampleRate) ||
        !model::checkedSeconds(s, static_cast<double>(side.loopEnd) / side.sampleRate, "/loop/1",
                               side.sampleRate))
        return invalid("/loop");
    for (std::size_t i = 0; i < side.segments.size(); ++i) {
        const auto& seg = side.segments[i];
        if (seg.loop)
            for (const std::int64_t at : {seg.loop->start, seg.loop->end})
                if (!model::checkedSeconds(s, static_cast<double>(at) / side.sampleRate, "/loop",
                                           side.sampleRate))
                    return invalid("/segments/" + std::to_string(i) + "/loop");
        const auto from = static_cast<std::uint64_t>(seg.fileFrame);
        const auto to =
            i + 1 < side.segments.size()
                ? std::min(frames, static_cast<std::uint64_t>(side.segments[i + 1].fileFrame))
                : frames;
        if (from >= to) continue;
        const auto map = detail::songMap(side.segments, side.anchors, i, side.sampleRate);
        SUPPLE_TRY(run(static_cast<long double>(map.songAt(static_cast<double>(from))),
                       static_cast<long double>(map.songAt(static_cast<double>(to))),
                       "/segments/" + std::to_string(i)));
    }
    return {};
}

RecordingCheck checkRecording(const model::Session& s, const fs::path& rec, const fs::path& f,
                              const fs::path& root) {
    RecordingCheck out;
    std::error_code ec;
    if (!fs::is_directory(fs::symlink_status(rec, ec)) ||
        !fs::is_regular_file(fs::symlink_status(f, ec)) ||
        !fs::equivalent(f.parent_path(), rec, ec) || ec || !detail::recoveryFileInside(root, f))
        return out;
    if (detail::isMidiJournal(f)) {
        auto capture = detail::readMidiJournal(f, rec);
        if (!capture) {
            Error e = std::move(capture).error();
            e.code = "record.journal";
            if (e.path.empty()) e.path = "/";
            if (e.hint.empty()) e.hint = "skip this file; it is not a readable MIDI journal";
            out.problem = std::move(e);
            return out;
        }
        RecordedTake take = detail::placeMidi(*capture);
        out.side = detail::recordingInfo(take);
        if (take.midi.empty() || take.frames <= 0) return out;  // nothing was played
        if (auto valid = recordingBounds(s, *out.side, static_cast<std::uint64_t>(take.frames));
            !valid) {
            out.problem = valid.error();
            return out;
        }
        take.file = f;
        out.midi = std::move(take);
        return out;
    }
    // The sidecar is opened only inside the WAV's own folder (itself inside
    // `root`): a link to placement metadata elsewhere is not followed.
    const auto journal = detail::audioJournalPath(f);
    const bool journalPresent = fs::symlink_status(journal, ec).type() != fs::file_type::not_found;
    auto side = detail::readPlacement(f, rec);
    if (!side) {
        if (journalPresent || fs::exists(detail::sidecarPath(f), ec)) {
            Error e = std::move(side).error();
            e.code = journalPresent ? "record.journal" : "record.sidecar";
            if (e.path.empty()) e.path = "/";
            if (e.hint.empty()) e.hint = "restore a valid recording sidecar or skip this file";
            out.problem = std::move(e);
        }
        return out;
    }
    out.side = *side;
    auto wav = audio::inspectWavStream(f);
    if (!wav) {
        Error e = std::move(wav).error();
        if (e.path.empty()) e.path = "/file";
        if (e.hint.empty()) e.hint = "restore the recording audio or skip this file";
        out.problem = std::move(e);
        return out;
    }
    if (side->frames)
        wav->fileFrames = std::min(wav->fileFrames, static_cast<std::uint64_t>(*side->frames));
    if (wav->fileFrames == 0) return out;
    if (auto valid = recordingBounds(s, *side, wav->fileFrames, wav->sampleRate); !valid) {
        out.problem = valid.error();
        return out;
    }
    out.wav = *wav;
    return out;
}

std::int64_t usableRecordings(const model::Session& s, const fs::path& rec, const fs::path& root) {
    std::int64_t n = 0;
    std::error_code ec;
    if (!detail::resolvedInside(root, rec)) return 0;
    for (fs::directory_iterator it(rec, ec), end; !ec && it != end; it.increment(ec))
        if ((it->path().extension() == ".wav" || detail::isMidiJournal(it->path())) &&
            checkRecording(s, rec, it->path(), root).usable())
            ++n;
    return n;
}

std::int64_t leftoverRecordings(const fs::path& folder, const fs::path& rec,
                                const std::set<std::string>& used) {
    std::int64_t n = 0;
    std::error_code ec;
    if (!detail::resolvedInside(folder, rec)) return 0;  // not the session's: never looked at
    for (fs::directory_iterator it(rec, ec), end; !ec && it != end; it.increment(ec)) {
        const fs::path& f = it->path();
        if (detail::isMidiJournal(f)) {  // ADR-0014: no sidecar; the journal says it all
            if (!fs::is_regular_file(fs::symlink_status(f, ec))) continue;
            // Counted as recovery would place it: only with something played.
            if (auto c = detail::readMidiJournal(f, rec); c && !c->events.empty()) ++n;
            continue;
        }
        if (f.extension() != ".wav" || !it->is_regular_file(ec)) continue;
        if (used.count(("rec" / f.filename()).generic_string())) continue;
        const auto journal = detail::audioJournalPath(f);
        if (fs::symlink_status(journal, ec).type() != fs::file_type::not_found) {
            auto side = detail::readPlacement(f, rec);
            auto wav = audio::inspectWavStream(f);
            if (side && side->frames && *side->frames > 0 && wav && wav->fileFrames > 0) ++n;
            continue;
        }
        std::error_code sideError;  // a sidecar recovery would read: regular, inside
        if (detail::recoveryFileInside(rec, f) &&
            detail::recoveryFileInside(rec, detail::sidecarPath(f)) &&
            fs::is_regular_file(fs::status(detail::sidecarPath(f), sideError)))
            ++n;
    }
    return n;
}
}  // namespace supple::engine
