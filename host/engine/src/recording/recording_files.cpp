// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "recording/recording_files.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <map>
#include <set>
#include <tuple>
#include <utility>

#include "project/media_files.h"
#include "recording/held_midi.h"
#include "supple/base/files.h"

namespace supple::engine::detail {

namespace {
json::Value punchJson(RecordedPunch punch) {
    return json::Value::object({{"enabled", punch.enabled},
                                {"start", static_cast<long long>(punch.start)},
                                {"end", static_cast<long long>(punch.end)}});
}
std::optional<RecordedPunch> parsePunch(const json::Value* value) {
    if (!value || !value->isObject()) return {};
    const auto* enabled = value->find("enabled");
    const auto* start = value->find("start");
    const auto* end = value->find("end");
    auto bounded = [](const json::Value* v) {
        return v && v->isInt() && v->asInt() >= 0 && v->asInt() <= kRecordingClockLimit;
    };
    if (!enabled || !enabled->isBool() || !bounded(start) || !bounded(end) ||
        (enabled->asBool() && end->asInt() <= start->asInt()))
        return {};
    return RecordedPunch{enabled->asBool(), start->asInt(), end->asInt()};
}
// [0, 0], or a range from the timeline's start on; absent when it is neither.
std::optional<RecordedLoop> parseLoop(const json::Value& start, const json::Value& end) {
    const auto bounded = [](const json::Value& v) {
        return v.isInt() && v.asInt() >= 0 && v.asInt() <= kRecordingClockLimit;
    };
    if (!bounded(start) || !bounded(end)) return {};
    const RecordedLoop loop{start.asInt(), end.asInt()};
    if (!loop.active() && loop != RecordedLoop{}) return {};
    return loop;
}

// [frame, timeline], further on in the recording than the last.
json::Value anchorJson(const RecordedAnchor& a) {
    json::Value row = json::Value::array();
    row.push_back(static_cast<long long>(a.fileFrame));
    row.push_back(a.timeline);
    return row;
}
bool readAnchor(const json::Value& row, std::vector<RecordedAnchor>& anchors) {
    if (!row.isArray() || row.size() != 2 || !row.at(0).isInt() || !row.at(1).isNumber() ||
        row.at(0).asInt() < 0 || row.at(0).asInt() > kRecordingClockLimit ||
        !(std::abs(row.at(1).asDouble()) <= static_cast<double>(kRecordingClockLimit)) ||
        (!anchors.empty() && row.at(0).asInt() <= anchors.back().fileFrame))
        return false;
    anchors.push_back({row.at(0).asInt(), row.at(1).asDouble()});
    return true;
}

// Files older than the runs' loops name only the loop at the start: a run from its start on is a
// pass of it. Whether another came from a seek or from a loop moved meanwhile, they don't say.
void nameLoops(std::vector<RecordedSegment>& runs, RecordedLoop loop) {
    for (auto& run : runs) {
        const bool pass = &run != &runs.front() && loop.active() && run.timeline == loop.start;
        run.loop = pass ? loop : RecordedLoop{};
    }
}
}  // namespace

Error alreadyRecording() {
    return Error("record.running", "already recording", {},
                 "end the current recording with transport.record.stop, while the song plays on, "
                 "or with transport.stop before starting another");
}

Error notRecording() {
    return Error(
        "record.stopped", "not recording", {},
        "start recording with transport.record after arming a track and assigning its input");
}

Error nothingArmed() {
    return Error("record.nothing_armed", "no track is armed with an input", {},
                 "use track.list for a channel id, then track.set {track, armed: true, "
                 "record_input: [1, 2]}, or arm a master to record its output");
}

Error segmentOverflowError() {
    return Error("recording.loop_runs_full",
                 "recording stopped adding input because its segment transition ring overflowed",
                 "/recording", "commit the retained passes and start a new recording");
}

Status validateRecordingPunch(RecordedPunch punch) {
    if (punch.enabled && punch.end <= punch.start)
        return Error(
            "record.punch", "the enabled punch contains no recording sample", "/punch/end",
            "set the end at least one recording sample after the start, or clear the punch");
    if (punch.start < 0 || punch.end < 0 || punch.start > kRecordingClockLimit ||
        punch.end > kRecordingClockLimit)
        return Error("record.punch", "the punch is outside the recording clock range", "/punch",
                     "clear the punch or use a nonnegative range within 2^48 recording frames");
    return okStatus();
}

std::filesystem::path sidecarPath(const std::filesystem::path& wav) {
    std::filesystem::path p = wav;
    p.replace_extension(".rec.json");
    return p;
}

RecordingInfo recordingInfo(const RecordedTake& take) {
    RecordingInfo info{take.track,    take.startSample, take.sampleRate,
                       take.segments, take.loop.start,  take.loop.end};
    info.hash = take.hash;
    info.frames = take.frames;
    info.punch = take.punch;
    info.anchors = take.anchors;
    info.begins = take.begins;
    info.atPlayrate = take.atPlayrate;
    info.in = take.in;
    return info;
}

namespace {
void writeVersion(json::Value& v, const ProjectVersion& in) {
    if (in.branch.empty()) return;
    v["branch"] = in.branch;
    v["version"] = static_cast<long long>(in.version);
}
// Without one, or with one that nobody can have written, the track's id is all there is to go by.
ProjectVersion readVersion(const json::Value& v) {
    const auto *branch = v.find("branch"), *version = v.find("version");
    if (!branch || !branch->isString() || !version || !version->isInt() || version->asInt() < 0)
        return {};
    return {branch->asString(), static_cast<std::uint64_t>(version->asInt())};
}
}  // namespace

Status writeSidecar(const std::filesystem::path& wav, const RecordingInfo& info) {
    json::Value v = json::Value::object();
    const bool loops =
        info.begins || !info.anchors.empty() ||
        (info.segments.size() > 1 && std::any_of(info.segments.begin(), info.segments.end(),
                                                 [](const auto& run) { return run.loop; }));
    v["schema"] = loops         ? "supple.recording/1.3"
                  : info.punch  ? "supple.recording/1.2"
                  : info.frames ? "supple.recording/1.1"
                                : "supple.recording/1.0";
    if (info.punch || loops) v["punch"] = punchJson(info.punch.value_or(RecordedPunch{}));
    if (info.frames) v["frames"] = static_cast<long long>(*info.frames);
    v["track"] = info.track.str();
    writeVersion(v, info.in);
    v["start_sample"] = static_cast<long long>(info.startSample);
    if (info.begins) v["begins"] = static_cast<long long>(*info.begins);
    v["sample_rate"] = info.sampleRate;
    if (!info.hash.empty()) v["hash"] = info.hash;
    if (info.segments.size() > 1) {
        json::Value segs = json::Value::array();
        for (const RecordedSegment& sg : info.segments) {
            json::Value row = json::Value::array();
            row.push_back(static_cast<long long>(sg.fileFrame));
            row.push_back(static_cast<long long>(sg.timeline));
            if (loops) {
                const auto loop = sg.loop.value_or(RecordedLoop{});
                row.push_back(static_cast<long long>(loop.start));
                row.push_back(static_cast<long long>(loop.end));
            }
            segs.push_back(std::move(row));
        }
        v["segments"] = std::move(segs);
        json::Value loop = json::Value::array();
        loop.push_back(static_cast<long long>(info.loopStart));
        loop.push_back(static_cast<long long>(info.loopEnd));
        v["loop"] = std::move(loop);
    }
    if (!info.anchors.empty()) {
        json::Value anchors = json::Value::array();
        for (const RecordedAnchor& a : info.anchors) anchors.push_back(anchorJson(a));
        v["anchors"] = std::move(anchors);
        if (info.atPlayrate) v["at_playrate"] = true;
    }
    return writeFileAtomic(sidecarPath(wav), json::writeCanonical(v) + "\n");
}

Result<RecordingInfo> readSidecar(const std::filesystem::path& wav,
                                  const std::filesystem::path& root) {
    auto text = readRecoveryText(root, sidecarPath(wav), std::size_t(256) << 20);
    if (!text) return std::move(text).error();
    auto v = json::parse(*text);
    if (!v) return std::move(v).error();
    auto invalid = [&](std::string path, std::string message) {
        return Error("record.sidecar", sidecarPath(wav).string() + ": " + message, std::move(path),
                     "restore a valid recording sidecar or skip this file");
    };
    const auto* schema = v->find("schema");
    constexpr std::array<std::string_view, 4> kVersions = {
        "supple.recording/1.0", "supple.recording/1.1", "supple.recording/1.2",
        "supple.recording/1.3"};
    const auto known = v->isObject() && schema && schema->isString()
                           ? std::find(kVersions.begin(), kVersions.end(), schema->asString())
                           : kVersions.end();
    if (known == kVersions.end()) return invalid("/schema", "unsupported recording schema/version");
    const auto version = known - kVersions.begin();
    const auto* track = v->find("track");
    const auto* start = v->find("start_sample");
    const auto* rate = v->find("sample_rate");
    const auto id = track && track->isString() ? model::Id::parse(track->asString()) : std::nullopt;
    if (!id || id->kind != model::Kind::Track) return invalid("/track", "expected a tr_ track id");
    if (!start || !start->isInt()) return invalid("/start_sample", "expected an integer sample");
    if (!rate || !rate->isNumber() || !std::isfinite(rate->asDouble()) || rate->asDouble() <= 0)
        return invalid("/sample_rate", "expected a positive finite rate");
    RecordingInfo info{*id, start->asInt(), rate->asDouble(), {}, 0, 0};
    info.in = readVersion(*v);
    if (version >= 2) {
        info.punch = parsePunch(v->find("punch"));
        if (!info.punch) return invalid("/punch", "expected a bounded punch range");
    }
    if (version == 1 || (version >= 2 && v->find("frames"))) {
        const auto* frames = v->find("frames");
        if (!frames || !frames->isInt() || frames->asInt() < 0 ||
            frames->asInt() > kRecordingClockLimit)
            return invalid("/frames", "expected a bounded nonnegative frame count");
        info.frames = frames->asInt();
    }
    if (const auto* begins = v->find("begins"); begins && version >= 3) {
        if (!begins->isInt() || std::abs(begins->asDouble()) > double(kRecordingClockLimit))
            return invalid("/begins", "expected a bounded song position");
        info.begins = begins->asInt();
    }
    const auto* segs = v->find("segments");
    const auto* loop = v->find("loop");
    if (segs || loop) {
        if (!segs || !segs->isArray() || segs->size() == 0 || !loop || !loop->isArray() ||
            loop->size() != 2 || !loop->at(0).isInt() || !loop->at(1).isInt())
            return invalid("/segments", "loop and nonempty segments must be supplied together");
        info.loopStart = loop->at(0).asInt();
        info.loopEnd = loop->at(1).asInt();
        const bool noLoop = info.loopStart == 0 && info.loopEnd == 0;  // runs split by seeks
        if (!noLoop && (info.loopStart < 0 || info.loopEnd <= info.loopStart))
            return invalid("/loop", "expected [0, 0] or a nonnegative, increasing loop range");
        const bool loops = version >= 3;
        for (std::size_t i = 0; i < segs->size(); ++i) {
            const auto& row = segs->at(i);
            const std::string at = "/segments/" + std::to_string(i);
            if (!row.isArray() || row.size() != (loops ? 4u : 2u) || !row.at(0).isInt() ||
                !row.at(1).isInt() || row.at(0).asInt() < 0 ||
                (i && row.at(0).asInt() <= info.segments.back().fileFrame))
                return invalid(at, "expected increasing nonnegative file frames");
            RecordedSegment run{row.at(0).asInt(), row.at(1).asInt()};
            if (loops && !(run.loop = parseLoop(row.at(2), row.at(3))))
                return invalid(at, "expected [0, 0] or an increasing range as the run's loop");
            info.segments.push_back(run);
        }
        if (!loops) nameLoops(info.segments, {info.loopStart, info.loopEnd});
        if (info.segments.front().fileFrame != 0 ||
            info.segments.front().timeline != info.startSample)
            return invalid("/segments/0",
                           "the first run must begin at file frame 0 and start_sample");
    }
    if (const auto* anchors = v->find("anchors"); anchors && version >= 3) {
        if (!anchors->isArray()) return invalid("/anchors", "expected [file frame, song frame]s");
        for (std::size_t i = 0; i < anchors->size(); ++i)
            if (!readAnchor(anchors->at(i), info.anchors))
                return invalid("/anchors/" + std::to_string(i),
                               "expected increasing nonnegative file frames");
        if (const auto* own = v->find("at_playrate")) {
            if (!own->isBool()) return invalid("/at_playrate", "expected true or false");
            info.atPlayrate = own->asBool();
        }
    }
    return info;
}

std::int64_t midiClock(const RecordTarget::Midi& midi, std::int64_t latency) SUPPLE_RT {
    if (!midi.routed) return latency;
    return midi.ports ? std::max(latency, midi.shift) : midi.shift;
}

namespace {
void dropSounding(RecordedTake& r) {
    std::map<std::tuple<model::Id, int, int, int>, std::size_t> sounding;
    const std::size_t last = r.segments.empty() ? 0 : r.segments.size() - 1;
    for (std::size_t i = 0; i < r.midi.size(); ++i) {
        const RecordedMidiEvent& e = r.midi[i];
        const int kind = e.bytes[0] & 0xf0;
        if (e.run != last || (kind != 0x80 && kind != 0x90)) continue;
        const std::tuple key{e.route, e.voice, e.bytes[0] & 15, int(e.bytes[1])};
        if (kind == 0x90 && e.bytes[2] != 0)
            sounding[key] = i;
        else
            sounding.erase(key);
    }
    std::vector<std::size_t> gone;
    for (const auto& [key, at] : sounding) gone.push_back(at);
    std::sort(gone.rbegin(), gone.rend());
    for (const std::size_t at : gone)
        r.midi.erase(r.midi.begin() + static_cast<std::ptrdiff_t>(at));
}
}  // namespace

namespace {
// Gives a take what was played into its start. A key that sounds as it begins is struck there, and
// so is one struck a little early that was let go again by then: it is meant for the beat. What
// ended longer ago was only tried out. Controllers stay where they are, before the start, and a
// take in which nothing else was played has none.
// `early`: where in the song the earliest of those was struck.
void beginNotes(RecordedTake& r, std::int64_t early) {
    const std::int64_t begins = *r.begins;
    if (r.midi.empty() || r.midi.front().timeline >= begins) return;
    struct Note {
        std::size_t on;
        std::optional<std::size_t> off;
    };
    std::map<std::tuple<model::Id, int, int, int>, std::vector<Note>> keys;
    for (std::size_t i = 0; i < r.midi.size() && r.midi[i].run == 0; ++i) {
        const RecordedMidiEvent& e = r.midi[i];
        const int kind = e.bytes[0] & 0xf0;
        if (kind != 0x80 && kind != 0x90) continue;
        auto& notes = keys[{e.route, e.voice, e.bytes[0] & 15, int(e.bytes[1])}];
        if (kind == 0x90 && e.bytes[2] != 0)
            notes.push_back({i, {}});
        else if (!notes.empty() && !notes.back().off)
            notes.back().off = i;
    }
    std::set<std::size_t> gone;
    for (auto& [key, notes] : keys)
        for (std::size_t n = 0; n < notes.size(); ++n) {
            std::int64_t& on = r.midi[notes[n].on].timeline;
            if (on >= begins) break;
            std::int64_t* off = notes[n].off ? &r.midi[*notes[n].off].timeline : nullptr;
            // A key struck again ends its note.
            const std::int64_t next =
                n + 1 < notes.size() ? r.midi[notes[n + 1].on].timeline : INT64_MAX;
            if (std::min(off ? *off : INT64_MAX, next) <= begins) {
                if (on < early || next <= begins) {
                    gone.insert(notes[n].on);
                    if (off) gone.insert(*notes[n].off);
                    continue;
                }
                *off = std::min(begins + *off - on, next);
            }
            on = begins;
        }
    std::size_t at = 0;
    bool played = false;
    std::erase_if(r.midi, [&](const RecordedMidiEvent& e) {
        if (gone.contains(at++)) return true;
        const int kind = e.bytes[0] & 0xf0;
        played = played || e.run != 0 || e.timeline >= begins || kind == 0x90;
        return false;
    });
    if (!played) r.midi.clear();
    std::stable_sort(r.midi.begin(), r.midi.end(), [](const auto& a, const auto& b) {
        return std::tuple{a.run, a.timeline} < std::tuple{b.run, b.timeline};
    });
}
}  // namespace

RecordedTake placeMidi(const MidiCapture& c) {
    RecordedTake r;
    r.track = c.track;
    r.in = c.in;
    r.isMidi = true;
    r.punch = c.punch;
    r.startSample = c.start;
    r.sampleRate = c.rate;
    r.frames = c.captured;
    const auto& midi = c.midi;
    const auto clock = midiClock(midi, c.latency);
    // MIDI (ADR-0068): each event was played `latency` frames before it was
    // captured; the run holding that moment gives its timeline position.
    r.startSample += c.latency - clock;
    if (midi.routed)
        r.frames += clock - (midi.ports ? std::min(c.latency, midi.shift) : midi.shift);
    auto runs = fileRuns(r.startSample, clock, r.frames, c.rate, c.runs, c.anchors, c.atPlayrate);
    r.segments = std::move(runs.segments);
    r.anchors = std::move(runs.anchors);
    r.atPlayrate = c.atPlayrate;
    std::vector<SongMap> maps;
    for (std::size_t k = 0; k < r.segments.size(); ++k)
        maps.push_back(songMap(r.segments, r.anchors, k, c.rate));
    if (maps.empty()) maps.emplace_back(RecordedAnchor{0, static_cast<double>(r.startSample)});
    r.loop = c.loop;
    r.overflowFrames = c.overflow;
    auto append = [&](const CapturedMidiEvent& ev) {
        // ev.at counts captured frames like an audio file's frames; the
        // runs are in those units, already shifted by the latency.
        std::size_t k = 0;
        if (!r.segments.empty()) {
            const auto it = std::upper_bound(
                r.segments.begin(), r.segments.end(), ev.at,
                [](std::int64_t at, const RecordedSegment& seg) { return at < seg.fileFrame; });
            k = it == r.segments.begin() ? 0
                                         : static_cast<std::size_t>(it - r.segments.begin() - 1);
        }
        RecordedMidiEvent e;
        e.timeline = std::llround(maps[k].songAt(static_cast<double>(ev.at)));
        e.run = static_cast<std::uint32_t>(k);
        std::copy_n(ev.bytes, 3, e.bytes);
        e.route = ev.route;
        e.voice = ev.voice;
        r.midi.push_back(e);
    };
    std::map<std::tuple<model::Id, int, int, int>, CapturedMidiEvent> held;
    for (const CapturedMidiEvent& ev : c.events) {
        append(ev);
        if (midi.routed && ev.bytes[1] < 128) {
            const int kind = ev.bytes[0] & 0xf0;
            const auto key = std::tuple{ev.route, ev.voice, ev.bytes[0] & 15, int(ev.bytes[1])};
            if (kind == 0x90 && ev.bytes[2] != 0)
                held[key] = ev;
            else if (kind == 0x80 || kind == 0x90)
                held.erase(key);
        }
    }
    if (midi.routed) {
        if (c.goesOn) held.clear();
        // Each source ends on its own clock, even when the take spans
        // both endpoints (device latency and rendered input shift).
        for (auto& [key, off] : held) {
            (void)key;
            off.at = c.captured + clock - (off.voice < 0 ? c.latency : midi.shift);
            off.bytes[0] = static_cast<std::uint8_t>(0x80 | (off.bytes[0] & 15));
            off.bytes[2] = 0;
            append(off);
        }
        std::stable_sort(r.midi.begin(), r.midi.end(), [](const auto& a, const auto& b) {
            const auto rank = [](const auto& e) {
                const int kind = e.bytes[0] & 0xf0;
                return kind == 0x80 || (kind == 0x90 && e.bytes[2] == 0) ? 0 : 1;
            };
            return std::tuple{a.run, a.timeline, rank(a)} < std::tuple{b.run, b.timeline, rank(b)};
        });
    }
    if (c.stood) {
        const auto song = [&](std::int64_t frame) {
            return std::llround(maps.front().songAt(static_cast<double>(frame)));
        };
        const std::int64_t frame = *c.stood ? clock : 0;
        r.begins = song(frame);
        beginNotes(r, song(frame - std::llround(HeldMidi::kEarly * c.rate)));
    }
    if (c.goesOn) dropSounding(r);
    if (c.runsFull) {
        const Error err = segmentOverflowError();
        r.failure = err;
        r.error = err.toString();
        r.warnings.push_back(err);
    }
    return r;
}

namespace {
constexpr std::string_view kJournalSuffix = ".midi.jsonl";
// 1.0, 1.1 with the punch, and 1.2 with each run's loop and the anchors.
constexpr std::array<std::string_view, 3> kJournalSchemas = {
    "supple.midi-recording/1.0", "supple.midi-recording/1.1", "supple.midi-recording/1.2"};
constexpr std::array<std::string_view, 3> kAudioJournalSchemas = {
    "supple.audio-recording/1.0", "supple.audio-recording/1.1", "supple.audio-recording/1.2"};
constexpr std::int64_t kJournalClockLimit = kRecordingClockLimit;
bool clock(const json::Value& v, std::int64_t low = -kJournalClockLimit) {
    return v.isInt() && v.asInt() >= low && v.asInt() <= kJournalClockLimit;
}

// One value per line: compact (keys in a fixed order), never a newline inside.
std::string journalLine(const json::Value& v) { return json::writeCompact(v) + "\n"; }
}  // namespace

bool isMidiJournal(const std::filesystem::path& file) {
    return file.filename().string().ends_with(kJournalSuffix);
}

std::filesystem::path audioJournalPath(const std::filesystem::path& wav) {
    auto path = wav;
    path.replace_extension(".audio.jsonl");
    return path;
}
bool isAudioJournal(const std::filesystem::path& file) {
    return file.filename().string().ends_with(".audio.jsonl");
}

namespace {
Error journalError(const std::filesystem::path& file, std::string path, std::string message) {
    return Error("record.journal", file.string() + ": " + message, std::move(path),
                 "skip this file; it is not a readable recording journal");
}

struct JournalFormat {
    bool audio = false;
    bool punch = false;  // the header and progress lines carry it
    bool loops = false;  // the runs' lines carry theirs, and there may be anchors
};

// The first line. The error is what `file` lacks.
Status readHeader(const std::filesystem::path& file, const json::Value& v, JournalFormat& format,
                  MidiCapture& c) {
    const auto* schema = v.isObject() ? v.find("schema") : nullptr;
    const std::string name = schema && schema->isString() ? schema->asString() : std::string();
    const auto& versions = format.audio ? kAudioJournalSchemas : kJournalSchemas;
    const auto version = std::find(versions.begin(), versions.end(), name) - versions.begin();
    if (version == std::ssize(versions))
        return journalError(file, "/0/schema", "unsupported recording journal schema/version");
    format.punch = version >= 1;
    format.loops = version >= 2;
    const auto* track = v.find("track");
    const auto id = track && track->isString() ? model::Id::parse(track->asString()) : std::nullopt;
    if (!id || id->kind != model::Kind::Track)
        return journalError(file, "/0/track", "expected a tr_ track id");
    const auto integer = [&](const char* key, std::int64_t& out,
                             std::int64_t low = -kJournalClockLimit) {
        const auto* f = v.find(key);
        if (!f || !clock(*f, low)) return false;
        out = f->asInt();
        return true;
    };
    const auto flag = [&](const char* key, bool& out) {
        const auto* f = v.find(key);
        if (!f || !f->isBool()) return false;
        out = f->asBool();
        return true;
    };
    const auto* rate = v.find("sample_rate");
    const auto* loop = v.find("loop");
    bool device = false;
    const bool timing = rate && rate->isNumber() && std::isfinite(rate->asDouble()) &&
                        rate->asDouble() > 0 && integer("start_sample", c.start) &&
                        integer("latency", c.latency, 0);
    const bool source =
        format.audio || (integer("shift", c.midi.shift) && flag("device", device) &&
                         flag("routed", c.midi.routed) && (device || c.midi.routed));
    if (!timing || !source || !loop || !loop->isArray() || loop->size() != 2 ||
        !clock(loop->at(0), 0) || !clock(loop->at(1), 0))
        return journalError(file, "/0",
                            "expected sample_rate, start_sample, latency, shift, device, "
                            "routed and loop, within the range a recording can have");
    const auto range = parseLoop(loop->at(0), loop->at(1));
    if (!range) return journalError(file, "/0/loop", "expected [0, 0] or an increasing loop range");
    c.track = *id;
    c.in = readVersion(v);
    c.rate = rate->asDouble();
    c.midi.ports = device ? 1 : 0;
    c.loop = *range;
    if (format.audio) {
        const auto* channels = v.find("channels");
        if (!channels || !channels->isInt() || channels->asInt() < 1 || channels->asInt() > 64)
            return journalError(file, "/0/channels", "expected 1..64 audio channels");
        c.channels = static_cast<std::uint32_t>(channels->asInt());
    }
    if (format.punch) {
        const auto punch = parsePunch(v.find("punch"));
        if (!punch) return journalError(file, "/0/punch", "expected a bounded punch range");
        c.punch = *punch;
    }
    if (bool stood = false; format.loops && flag("stood", stood)) c.stood = stood;
    return okStatus();
}

// [at, status, data1, data2] (, route, voice): a channel message as captured,
// from a device only if the take hears one, routed only if routed.
bool readEvent(const json::Value& v, MidiCapture& c) {
    const auto n = v.size();
    if (!((n == 4 && c.midi.ports) || (n == 6 && c.midi.routed)) ||
        !clock(v.at(0), c.stood ? -kJournalClockLimit : 0))
        return false;
    CapturedMidiEvent e;
    e.at = v.at(0).asInt();
    for (std::size_t b = 0; b < 3; ++b) {
        const auto& byte = v.at(b + 1);
        if (!byte.isInt() || byte.asInt() < (b ? 0 : 0x80) || byte.asInt() > (b ? 0x7f : 0xef))
            return false;
        e.bytes[b] = static_cast<std::uint8_t>(byte.asInt());
    }
    if (n == 6) {
        const auto& voice = v.at(5);
        const auto route = v.at(4).isString() ? model::Id::parse(v.at(4).asString()) : std::nullopt;
        if (!route || route->kind != model::Kind::Route || !voice.isInt() || voice.asInt() < 0 ||
            voice.asInt() > INT32_MAX)
            return false;
        e.route = *route;
        e.voice = static_cast<int>(voice.asInt());
    }
    c.events.push_back(e);
    return true;
}

bool readRun(const json::Value& line, const JournalFormat& format, MidiCapture& c) {
    const auto& run = *line.find("run");
    if (!run.isArray() || run.size() != 2 || !clock(run.at(0), 0) || !clock(run.at(1)) ||
        (!c.runs.empty() && run.at(0).asInt() < c.runs.back().fileFrame))
        return false;
    RecordedSegment read{run.at(0).asInt(), run.at(1).asInt()};
    if (format.loops) {
        const auto* loop = line.find("loop");
        if (!loop || !loop->isArray() || loop->size() != 2 ||
            !(read.loop = parseLoop(loop->at(0), loop->at(1))))
            return false;
    }
    c.runs.push_back(read);
    return true;
}

bool readAnchorLine(const json::Value& line, const JournalFormat& format, MidiCapture& c) {
    return format.loops && readAnchor(*line.find("at"), c.anchors);
}

// How far capture got. It only ever grows.
bool readProgress(const json::Value& v, const JournalFormat& format, MidiCapture& c) {
    const auto &captured = *v.find("captured"), *frames = v.find("frames");
    if (!clock(captured, 0) || ((format.punch || format.audio) && captured.asInt() < c.captured) ||
        (format.audio && (!frames || !clock(*frames, 0) || frames->asInt() < c.audioFrames)))
        return false;
    if (const auto* value = v.find("punch"); format.punch && value) {
        const auto punch = parsePunch(value);
        if (!punch) return false;
        c.punch = *punch;
    }
    if (const auto* own = v.find("at_playrate"); format.loops && own) {
        if (!own->isBool()) return false;
        c.atPlayrate = own->asBool();
    }
    c.captured = std::max(c.captured, captured.asInt());
    if (format.audio) c.audioFrames = frames->asInt();
    return true;
}

bool readLine(const json::Value& v, const JournalFormat& format, MidiCapture& c) {
    if (v.isArray()) return !format.audio && readEvent(v, c);
    if (!v.isObject()) return false;
    if (v.find("run")) return readRun(v, format, c);
    if (v.find("at")) return readAnchorLine(v, format, c);
    return v.find("captured") && readProgress(v, format, c);
}

Result<MidiCapture> readJournal(const std::filesystem::path& file,
                                const std::filesystem::path& root, bool* torn, bool audio) {
    const auto text = readRecoveryText(root, file, std::size_t(1) << 30);
    if (!text) return text.error();
    std::size_t at = 0;
    // None at the end, or at the write a crash interrupted.
    const auto next = [&]() -> std::optional<std::string_view> {
        const std::size_t end = text->find('\n', at);
        if (end == std::string::npos) return std::nullopt;
        const auto line = std::string_view(*text).substr(at, end - at);
        at = end + 1;
        return line;
    };
    MidiCapture c;
    JournalFormat format{.audio = audio};
    const auto first = next();
    if (torn) *torn = !first;
    if (!first) return journalError(file, "/0", "the journal has no header");
    const auto header = json::parse(*first);
    SUPPLE_TRY(readHeader(file, header ? *header : json::Value(), format, c));
    // A line that does not read ends what can be trusted.
    bool whole = true;
    while (whole) {
        const auto line = next();
        if (!line) break;
        const auto v = json::parse(*line);
        whole = v && readLine(*v, format, c);
    }
    if (torn) *torn = !whole || at < text->size();
    if (!format.loops) {
        std::vector<RecordedSegment> runs = {{0, c.start + c.latency}};
        runs.insert(runs.end(), c.runs.begin(), c.runs.end());
        nameLoops(runs, c.loop);
        c.runs.assign(runs.begin() + 1, runs.end());
    }
    std::stable_sort(c.events.begin(), c.events.end(),
                     [](const auto& a, const auto& b) { return a.at < b.at; });
    return c;
}
}  // namespace

Result<MidiCapture> readMidiJournal(const std::filesystem::path& file,
                                    const std::filesystem::path& root, bool* torn) {
    return readJournal(file, root, torn, false);
}
Result<RecordingInfo> readAudioJournal(const std::filesystem::path& wav,
                                       const std::filesystem::path& root, bool* torn) {
    auto capture = readJournal(audioJournalPath(wav), root, torn, true);
    if (!capture) return std::move(capture).error();
    const auto& c = *capture;
    RecordingInfo info{c.track, c.start, c.rate, {}, c.loop.start, c.loop.end};
    info.in = c.in;
    info.frames = c.audioFrames;
    info.punch = c.punch;
    auto runs =
        fileRuns(c.start, c.latency, c.audioFrames, c.rate, c.runs, c.anchors, c.atPlayrate);
    info.segments = std::move(runs.segments);
    info.anchors = std::move(runs.anchors);
    info.atPlayrate = c.atPlayrate;
    if (c.stood.value_or(false) && c.latency != 0) info.begins = c.start + c.latency;
    return info;
}

Result<RecordingInfo> readPlacement(const std::filesystem::path& wav,
                                    const std::filesystem::path& root) {
    std::error_code ec;
    const auto there = std::filesystem::symlink_status(audioJournalPath(wav), ec).type();
    if (there == std::filesystem::file_type::not_found) return readSidecar(wav, root);
    bool torn = false;
    auto journal = readAudioJournal(wav, root, &torn);
    if (journal || !torn) return journal;
    auto side = readSidecar(wav, root);
    return side && side->frames ? std::move(side) : std::move(journal);
}

std::uint32_t recordedChannels(const RecordTarget& target) {
    if (target.output || target.rackInput) return 2;
    return static_cast<std::uint32_t>(std::max<std::size_t>(1, target.inputs.size()));
}

void RecordingJournal::fail(std::string message, std::string hint) {
    status_ = Error("record.journal", std::move(message), "/recording", std::move(hint));
}

void RecordingJournal::open(const std::filesystem::path& file) {
    file_ = file;
    status_ = okStatus();
    std::error_code why;
    stream_ = openRegular(file, FileOpen::Append, why);
    created_ = stream_ != nullptr;
    if (!stream_)
        fail("cannot create " + file.string() + ": " + why.message(),
             "make the recordings folder writable; retained audio is kept");
}

std::string RecordingJournal::lines(const Take& take, const Progress& now) {
    const auto pair = [](std::int64_t a, std::int64_t b) {
        json::Value row = json::Value::array();
        row.push_back(static_cast<long long>(a));
        row.push_back(static_cast<long long>(b));
        return row;
    };
    const RecordTarget& target = take.target;
    const bool audio = !target.midi;
    std::string out;
    if (!header_) {
        auto h = json::Value::object(
            {{"schema", std::string((audio ? kAudioJournalSchemas : kJournalSchemas).back())},
             {"punch", punchJson(take.punch)},
             {"track", target.track.str()},
             {"sample_rate", take.rate},
             {"start_sample", static_cast<long long>(take.start)},
             {"latency", static_cast<long long>(take.latency)},
             {"stood", take.stood}});
        writeVersion(h, target.in);
        if (audio)
            h["channels"] = static_cast<int>(recordedChannels(target));
        else {
            h["device"] = target.midi->ports != 0;
            h["routed"] = target.midi->routed;
            h["shift"] = static_cast<long long>(target.midi->shift);
        }
        h["loop"] = pair(take.loop.start, take.loop.end);
        out += journalLine(h);
        header_ = true;
    }
    for (; runs_ < now.runs.size(); ++runs_) {
        const auto& run = now.runs[runs_];
        const auto loop = run.loop.value_or(RecordedLoop{});
        out += journalLine(json::Value::object(
            {{"run", pair(run.fileFrame, run.timeline)}, {"loop", pair(loop.start, loop.end)}}));
    }
    for (; anchors_ < now.anchors.size(); ++anchors_)
        out += journalLine(json::Value::object({{"at", anchorJson(now.anchors[anchors_])}}));
    for (; events_ < now.events.size(); ++events_) {
        const auto& e = now.events[events_];
        json::Value row = json::Value::array();
        row.push_back(static_cast<long long>(e.at));
        for (auto byte : e.bytes) row.push_back(static_cast<long long>(byte));
        if (e.route != model::Id{}) {
            row.push_back(e.route.str());
            row.push_back(static_cast<long long>(e.voice));
        }
        out += journalLine(row);
    }
    if (now.captured != captured_ || (audio && now.frames != frames_) || punch_ != now.punch ||
        atPlayrate_ != now.atPlayrate) {
        auto line = json::Value::object({{"captured", static_cast<long long>(now.captured)}});
        if (audio) line["frames"] = static_cast<long long>(now.frames);
        if (punch_ != now.punch) line["punch"] = punchJson(now.punch);
        if (atPlayrate_ != now.atPlayrate) line["at_playrate"] = now.atPlayrate;
        out += journalLine(line);
        captured_ = now.captured;
        frames_ = now.frames;
        punch_ = now.punch;
        atPlayrate_ = now.atPlayrate;
    }
    return out;
}

void RecordingJournal::append(const Take& take, const Progress& progress, bool sync) {
    if (!stream_ || !status_) return;
    const std::string out = lines(take, progress);
    if (!out.empty() && std::fwrite(out.data(), 1, out.size(), stream_) != out.size())
        return fail("cannot write " + file_.string(), "free disk space; retained audio is kept");
    if (sync ? !syncFileStream(stream_) : std::fflush(stream_) != 0)
        return fail("cannot flush " + file_.string(),
                    "check storage; this take has no new crash checkpoint");
    if (sync)
        if (const auto directory = syncParentDirectories(file_); !directory)
            fail(directory.error().message,
                 "check storage; this take has no new durable crash checkpoint");
}

void RecordingJournal::close() {
    if (!stream_) return;
    const bool failed = std::fclose(std::exchange(stream_, nullptr)) != 0;
    if (failed && status_)
        fail("cannot close " + file_.string(), "check storage; retained audio is kept");
}

}  // namespace supple::engine::detail
