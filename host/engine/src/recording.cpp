// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "recording.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <future>
#include <map>
#include <tuple>
#include <utility>

#include "media_files.h"
#include "supple/base/files.h"
#include "supple/base/main_thread_wake.h"
#include "supple/base/thread.h"
#include "supple/diagctx/table.h"
#include "supple/json/json.h"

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
Error segmentOverflowError() {
    return Error("recording.loop_runs_full",
                 "recording stopped adding input because its segment transition ring overflowed",
                 "/recording", "commit the retained passes and start a new recording");
}
}  // namespace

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

Status writeSidecar(const std::filesystem::path& wav, const RecordingInfo& info) {
    json::Value v = json::Value::object();
    v["schema"] = info.punch    ? "supple.recording/1.2"
                  : info.frames ? "supple.recording/1.1"
                                : "supple.recording/1.0";
    if (info.punch) v["punch"] = punchJson(*info.punch);
    if (info.frames) v["frames"] = static_cast<long long>(*info.frames);
    v["track"] = info.track.str();
    v["start_sample"] = static_cast<long long>(info.startSample);
    v["sample_rate"] = info.sampleRate;
    if (!info.hash.empty()) v["hash"] = info.hash;
    if (info.segments.size() > 1) {
        json::Value segs = json::Value::array();
        for (const RecordedSegment& sg : info.segments) {
            json::Value row = json::Value::array();
            row.push_back(static_cast<long long>(sg.fileFrame));
            row.push_back(static_cast<long long>(sg.timeline));
            segs.push_back(std::move(row));
        }
        v["segments"] = std::move(segs);
        json::Value loop = json::Value::array();
        loop.push_back(static_cast<long long>(info.loopStart));
        loop.push_back(static_cast<long long>(info.loopEnd));
        v["loop"] = std::move(loop);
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
    if (!v->isObject() || !schema || !schema->isString() ||
        (schema->asString() != "supple.recording/1.0" &&
         schema->asString() != "supple.recording/1.1" &&
         schema->asString() != "supple.recording/1.2"))
        return invalid("/schema", "unsupported recording schema/version");
    const auto* track = v->find("track");
    const auto* start = v->find("start_sample");
    const auto* rate = v->find("sample_rate");
    const auto id = track && track->isString() ? model::Id::parse(track->asString()) : std::nullopt;
    if (!id || id->kind != model::Kind::Track) return invalid("/track", "expected a tr_ track id");
    if (!start || !start->isInt()) return invalid("/start_sample", "expected an integer sample");
    if (!rate || !rate->isNumber() || !std::isfinite(rate->asDouble()) || rate->asDouble() <= 0)
        return invalid("/sample_rate", "expected a positive finite rate");
    RecordingInfo info{*id, start->asInt(), rate->asDouble(), {}, 0, 0};
    if (schema->asString() == "supple.recording/1.2") {
        info.punch = parsePunch(v->find("punch"));
        if (!info.punch) return invalid("/punch", "expected a bounded punch range");
    }
    if (schema->asString() == "supple.recording/1.1" ||
        (schema->asString() == "supple.recording/1.2" && v->find("frames"))) {
        const auto* frames = v->find("frames");
        if (!frames || !frames->isInt() || frames->asInt() < 0 ||
            frames->asInt() > kRecordingClockLimit)
            return invalid("/frames", "expected a bounded nonnegative frame count");
        info.frames = frames->asInt();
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
        for (std::size_t i = 0; i < segs->size(); ++i) {
            const auto& row = segs->at(i);
            if (!row.isArray() || row.size() != 2 || !row.at(0).isInt() || !row.at(1).isInt() ||
                row.at(0).asInt() < 0 || (i && row.at(0).asInt() <= info.segments.back().fileFrame))
                return invalid("/segments/" + std::to_string(i),
                               "expected increasing nonnegative file frames");
            info.segments.push_back({row.at(0).asInt(), row.at(1).asInt()});
        }
        if (info.segments.front().fileFrame != 0 ||
            info.segments.front().timeline != info.startSample)
            return invalid("/segments/0",
                           "the first run must begin at file frame 0 and start_sample");
    }
    return info;
}

std::int64_t midiClock(const RecordTarget::Midi& midi, std::int64_t latency) SUPPLE_RT {
    if (!midi.routed) return latency;
    return midi.ports ? std::max(latency, midi.shift) : midi.shift;
}

RecordedTake placeMidi(const MidiCapture& c) {
    RecordedTake r;
    r.track = c.track;
    r.isMidi = true;
    r.punch = c.punch;
    r.startSample = c.start;
    r.sampleRate = c.rate;
    r.frames = c.captured;
    const auto& midi = c.midi;
    const auto clock = midiClock(midi, c.latency);
    // MIDI (ADR-0016): each event was played `latency` frames before it was
    // captured; the run holding that moment gives its timeline position.
    r.startSample += c.latency - clock;
    if (midi.routed)
        r.frames += clock - (midi.ports ? std::min(c.latency, midi.shift) : midi.shift);
    if (r.frames > 0) r.segments.push_back({0, r.startSample});
    for (const RecordedSegment& run : c.runs) {
        const auto boundary = run.fileFrame + clock;
        if (boundary < r.frames) r.segments.push_back({boundary, run.timeline});
    }
    if (c.loop.active()) r.loop = {c.loop.start, c.loop.end};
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
        const RecordedSegment sg =
            r.segments.empty() ? RecordedSegment{0, r.startSample} : r.segments[k];
        RecordedMidiEvent e;
        e.timeline = sg.timeline + (ev.at - sg.fileFrame);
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
constexpr std::string_view kJournalSchema = "supple.midi-recording/1.1";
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
constexpr std::string_view kAudioJournalSchema = "supple.audio-recording/1.1";

Error journalError(const std::filesystem::path& file, std::string path, std::string message) {
    return Error("record.journal", file.string() + ": " + message, std::move(path),
                 "skip this file; it is not a readable recording journal");
}

struct JournalFormat {
    bool audio = false;
    bool punch = false;  // 1.1: the header and progress lines carry the punch
};

// The first line. The error is what `file` lacks.
Status readHeader(const std::filesystem::path& file, const json::Value& v, JournalFormat& format,
                  MidiCapture& c) {
    const auto* schema = v.isObject() ? v.find("schema") : nullptr;
    const std::string name = schema && schema->isString() ? schema->asString() : std::string();
    format.punch = name == (format.audio ? kAudioJournalSchema : kJournalSchema);
    if (!format.punch &&
        name != (format.audio ? "supple.audio-recording/1.0" : "supple.midi-recording/1.0"))
        return journalError(file, "/0/schema", "unsupported recording journal schema/version");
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
    const auto from = loop->at(0).asInt(), to = loop->at(1).asInt();
    if (to <= from && (from != 0 || to != 0))
        return journalError(file, "/0/loop", "expected [0, 0] or an increasing loop range");
    c.track = *id;
    c.rate = rate->asDouble();
    c.midi.ports = device ? 1 : 0;
    c.loop = {from, to, to > from};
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
    return okStatus();
}

// [at, status, data1, data2] (, route, voice): a channel message as captured,
// from a device only if the take hears one, routed only if routed.
bool readEvent(const json::Value& v, MidiCapture& c) {
    const auto n = v.size();
    if (!((n == 4 && c.midi.ports) || (n == 6 && c.midi.routed)) || !clock(v.at(0), 0))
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

bool readRun(const json::Value& run, MidiCapture& c) {
    if (!run.isArray() || run.size() != 2 || !clock(run.at(0), 0) || !clock(run.at(1)) ||
        (!c.runs.empty() && run.at(0).asInt() < c.runs.back().fileFrame))
        return false;
    c.runs.push_back({run.at(0).asInt(), run.at(1).asInt()});
    return true;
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
    c.captured = std::max(c.captured, captured.asInt());
    if (format.audio) c.audioFrames = frames->asInt();
    return true;
}

bool readLine(const json::Value& v, const JournalFormat& format, MidiCapture& c) {
    if (v.isArray()) return !format.audio && readEvent(v, c);
    if (!v.isObject()) return false;
    if (const auto* run = v.find("run")) return readRun(*run, c);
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
    if (torn) *torn = false;
    MidiCapture c;
    JournalFormat format{.audio = audio};
    const auto first = next();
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
    info.frames = c.audioFrames;
    info.punch = c.punch;
    if (c.audioFrames > 0) info.segments.push_back({0, c.start});
    for (const auto& run : c.runs) {
        const auto frame = run.fileFrame + c.latency;
        if (frame < c.audioFrames) info.segments.push_back({frame, run.timeline});
    }
    return info;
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
            {{"schema", std::string(audio ? kAudioJournalSchema : kJournalSchema)},
             {"punch", punchJson(take.punch)},
             {"track", target.track.str()},
             {"sample_rate", take.rate},
             {"start_sample", static_cast<long long>(take.start)},
             {"latency", static_cast<long long>(take.latency)}});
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
    for (; runs_ < now.runs.size(); ++runs_)
        out += journalLine(json::Value::object(
            {{"run", pair(now.runs[runs_].fileFrame, now.runs[runs_].timeline)}}));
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
    if (now.captured != captured_ || (audio && now.frames != frames_) || punch_ != now.punch) {
        auto line = json::Value::object({{"captured", static_cast<long long>(now.captured)}});
        if (audio) line["frames"] = static_cast<long long>(now.frames);
        if (punch_ != now.punch) line["punch"] = punchJson(now.punch);
        out += journalLine(line);
        captured_ = now.captured;
        frames_ = now.frames;
        punch_ = now.punch;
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

void FrameRing::init(std::uint32_t channels, std::size_t frames) {
    channels_ = channels;
    capacity_ = frames;
    buf_.assign(frames * channels, 0.0f);
    positions_.assign(frames, 0);
    write_ = 0;
    read_ = 0;
}

std::size_t FrameRing::write(const float* const* in, std::uint32_t inChannels,
                             std::span<const int> select, std::uint32_t frames,
                             std::int64_t firstFrame) SUPPLE_RT {
    const std::size_t w = write_.load(std::memory_order_relaxed);
    const std::size_t room = capacity_ - (w - read_.load(std::memory_order_acquire));
    const std::size_t n = std::min<std::size_t>(frames, room);
    for (std::size_t i = 0; i < n; ++i) {
        float* dst = buf_.data() + ((w + i) % capacity_) * channels_;
        positions_[(w + i) % capacity_] = firstFrame + static_cast<std::int64_t>(i);
        for (std::uint32_t c = 0; c < channels_; ++c) {
            const int src = c < select.size() ? select[c] : -1;
            dst[c] = in && src >= 0 && static_cast<std::uint32_t>(src) < inChannels && in[src]
                         ? in[src][i]
                         : 0.0f;
        }
    }
    write_.store(w + n, std::memory_order_release);
    return n;
}

std::size_t FrameRing::read(float* out, std::size_t maxFrames, std::int64_t* firstFrame) {
    const std::size_t r = read_.load(std::memory_order_relaxed);
    const std::size_t available = std::min(maxFrames, write_.load(std::memory_order_acquire) - r);
    if (available && firstFrame) *firstFrame = positions_[r % capacity_];
    std::size_t n = 0;
    for (; n < available; ++n) {
        if (firstFrame &&
            positions_[(r + n) % capacity_] != *firstFrame + static_cast<std::int64_t>(n))
            break;
        std::copy_n(buf_.data() + ((r + n) % capacity_) * channels_, channels_,
                    out + n * channels_);
    }
    read_.store(r + n, std::memory_order_release);
    return n;
}

Recorder::Recorder(std::vector<RecordTarget> targets, double rate, std::int64_t latency,
                   LoopRange loop, RecordedPunch punch)
    : rate_(rate),
      latency_(latency),
      startPunch_(punch),
      punch_(punch),
      loop_(loop.active() ? loop : LoopRange{}) {
    for (RecordTarget& t : targets) {
        if (t.midi) {
            auto track = std::make_unique<MidiTrack>();
            track->target = std::move(t);
            midiTracks_.push_back(std::move(track));
            continue;
        }
        auto track = std::make_unique<Track>();
        track->target = std::move(t);
        track->ring.init(recordedChannels(track->target),
                         static_cast<std::size_t>(rate * 10.0));  // ten seconds
        // A rendered signal (a master's output or a rack input) at P belongs to
        // the timeline at P - outputShift, device input at P - latency: its
        // frames go that much later in its file (earlier when negative, the
        // first ones dropped), so every file starts at the same position.
        if (track->target.output || track->target.rackInput) {
            track->shift = track->target.outputShift - latency_;
            track->skip = std::max<std::int64_t>(0, track->shift);
        }
        tracks_.push_back(std::move(track));
    }
}

Status Recorder::setPunch(RecordedPunch punch) {
    SUPPLE_TRY(validateRecordingPunch(punch));
    std::lock_guard lock(punchMutex_);
    punch_ = punch;
    return okStatus();
}
RecordedPunch Recorder::getPunch() {
    std::lock_guard lock(punchMutex_);
    return punch_;
}

Recorder::~Recorder() {
    stop_ = true;
    if (writer_.joinable()) writer_.join();
}

Status Recorder::open() {
    SUPPLE_TRY(validateRecordingPunch(startPunch_));
    std::promise<Status> opened;
    auto ready = opened.get_future();
    try {
        writer_ = std::thread([this, opened = std::move(opened)]() mutable {
            auto status = openFiles();
            if (!status) discardFiles();
            const bool run = status.ok();
            opened.set_value(std::move(status));
            if (run) {
                writerLoop();
                closeFiles();
            }
        });
    } catch (const std::system_error& error) {
        return Error("record.thread",
                     std::string("the recording writer could not start: ") + error.what(),
                     "/recording", "close other programs or projects and record again");
    }
    return ready.get();
}

Status Recorder::openFiles() {
    for (auto& t : tracks_) {
        std::error_code ec;
        std::filesystem::create_directories(t->target.file.parent_path(), ec);
        SUPPLE_TRY(t->writer.open(t->target.file, rate_, t->ring.channels()));
    }
    for (auto& t : tracks_) {
        t->journal.open(audioJournalPath(t->target.file));
        rememberError(*t, t->journal.status());
    }
    // MIDI keeps its warning/in-memory fallback if the journal cannot open.
    for (auto& t : midiTracks_) {
        if (t->target.file.empty()) continue;
        std::error_code ec;
        std::filesystem::create_directories(t->target.file.parent_path(), ec);
        t->journal.open(t->target.file);
    }
    updateHeaders();  // establish the initial audio file and namespace checkpoint
    return okStatus();
}

// After a failed start, whose files hold nothing: their names stay free.
void Recorder::discardFiles() {
    for (auto& t : tracks_) {
        if (!t->writer.isOpen()) continue;
        t->writer.abandon();
        std::error_code ignored;
        std::filesystem::remove(t->target.file, ignored);
    }
}

void Recorder::closeFiles() {
    for (auto& t : tracks_) {
        const bool opened = t->writer.isOpen();
        rememberError(*t, t->writer.close());
        if (opened) rememberError(*t, syncParentDirectories(t->target.file));
    }
    for (auto& t : tracks_) {
        t->journal.close();
        rememberError(*t, t->journal.status());
    }
    for (auto& t : midiTracks_) t->journal.close();
}

std::vector<RecordingError> Recorder::takeErrors() {
    std::vector<RecordingError> errors;
    for (auto& t : tracks_)
        if (t->errorPending.exchange(false, std::memory_order_acquire))
            errors.push_back({t->target.track, t->target.file, t->firstError.error()});
    if (segmentOverflowPending_.exchange(false, std::memory_order_acquire)) {
        const Error err = segmentOverflowError();
        for (auto& t : tracks_) errors.push_back({t->target.track, t->target.file, err});
        for (auto& t : midiTracks_) errors.push_back({t->target.track, t->target.file, err});
        if (tracks_.empty() && midiTracks_.empty()) errors.push_back({{}, {}, err});
    }
    return errors;
}

void Recorder::capture(const float* const* in, std::uint32_t inChannels, std::uint32_t frames,
                       std::int64_t pos, std::span<const ProcessedInput> processed) SUPPLE_RT {
    if (frames == 0 || runsFull_.load(std::memory_order_relaxed)) return;
    if (!started_.load(std::memory_order_relaxed)) {
        // What the performer heard at `pos` reaches us a round trip later.
        start_.store(pos - latency_, std::memory_order_relaxed);
        started_.store(true, std::memory_order_release);
    } else if (pos != expected_ &&  // a loop wrap: a new run on the timeline
               !(driftTolerant_ && std::abs(pos - expected_) < static_cast<std::int64_t>(frames))) {
        if (!segmentRing_.push({captured_, pos})) {
            runsFull_.store(true, std::memory_order_release);
            segmentOverflowPending_.store(true, std::memory_order_release);
            if (mainWake_) mainWake_->notify();
            return;
        }
    }
    expected_ = pos + frames;
    static constexpr int kPair[2] = {0, 1};
    for (auto& t : tracks_) {
        const ProcessedInput* own = nullptr;
        if (!processed.empty()) {
            if (t->processedHint < processed.size() &&
                processed[t->processedHint].track == t->target.track) {
                own = &processed[t->processedHint];
            } else {
                for (std::size_t i = 0; i < processed.size(); ++i)
                    if (processed[i].track == t->target.track) {
                        t->processedHint = i;
                        own = &processed[i];
                        break;
                    }
            }
        }
        if (t->target.output ||
            t->target.rackInput) {  // rendered signal; none this part: pad silence
            const auto from = static_cast<std::uint32_t>(std::min<std::int64_t>(frames, t->skip));
            t->skip -= from;
            if (!own || from == frames) continue;
            const float* channels[2] = {own->channels[0] + from, own->channels[1] + from};
            const std::uint32_t count = frames - from;
            const std::size_t n =
                t->ring.write(channels, 2, kPair, count, captured_ + from - t->shift);
            if (n < count) t->overflow.fetch_add(count - n, std::memory_order_relaxed);
            continue;
        }
        if (!own) {
            const std::size_t n =
                t->ring.write(in, inChannels, t->target.inputs, frames, captured_);
            if (n < frames) t->overflow.fetch_add(frames - n, std::memory_order_relaxed);
            continue;
        }
        if (captured_ == 0) t->skip = t->shift = own->latency;
        const auto from = static_cast<std::uint32_t>(std::min<std::int64_t>(frames, t->skip));
        t->skip -= from;
        if (from == frames) continue;
        const float* channels[2] = {own->channels[0] + from, own->channels[1] + from};
        const std::span<const int> select(kPair, std::min<std::uint32_t>(t->ring.channels(), 2));
        const std::uint32_t count = frames - from;
        const std::size_t n =
            t->ring.write(channels, 2, select, count, captured_ + from - t->shift);
        if (n < count) t->overflow.fetch_add(count - n, std::memory_order_relaxed);
    }
    captured_ += frames;
    published_.store(captured_, std::memory_order_release);
}

void Recorder::captureMidi(std::span<const MidiInputEvent> events, std::uint32_t offset,
                           std::uint32_t frames) SUPPLE_RT {
    if (runsFull_.load(std::memory_order_relaxed) || midiTracks_.empty() || events.empty() ||
        !started_.load(std::memory_order_relaxed))
        return;
    // capture() has counted this part: it began at captured_ - frames.
    const std::int64_t base = captured_ - frames;
    for (const MidiInputEvent& ev : events) {
        if (ev.frame < offset) continue;
        if (ev.frame >= offset + frames) break;
        for (auto& t : midiTracks_) {
            std::uint8_t m[3];
            if (!routeMidi(ev, t->target.midi->ports, t->target.midi->fromChannel,
                           t->target.midi->toChannel, m))
                continue;
            MidiEvent slot;
            slot.at = base + (ev.frame - offset) + midiClock(*t->target.midi, latency_) - latency_;
            std::copy_n(m, 3, slot.bytes);
            pushMidi(*t, slot);
        }
    }
}

void Recorder::writeJournals(bool sync) {
    if (!started_.load(std::memory_order_acquire)) return;
    const auto captured = published_.load(std::memory_order_acquire);
    drainSegments();
    const auto punch = getPunch();
    const std::int64_t start = start_.load(std::memory_order_relaxed);
    const auto write = [&](auto& t, std::span<const MidiEvent> events, std::uint64_t frames) {
        t.journal.append({t.target, rate_, start, latency_, loop_, startPunch_},
                         {segments_, events, captured, static_cast<std::int64_t>(frames), punch},
                         sync);
    };
    for (auto& t : tracks_) {
        // Never publish progress whose complete audio bytes have not reached the OS.
        // A failed data checkpoint must not advance the trusted placement prefix.
        if (!t->writeError) continue;
        auto flushed = t->writer.flush();
        rememberError(*t, flushed);
        if (!flushed) continue;
        write(*t, {}, t->writer.frames());
        rememberError(*t, t->journal.status());
    }
    for (auto& t : midiTracks_) write(*t, t->drained, 0);
}

void Recorder::pushMidi(MidiTrack& track, const MidiEvent& event) SUPPLE_RT {
    if (!track.ring.push(event)) track.overflow.fetch_add(1, std::memory_order_relaxed);
}

void Recorder::captureRoutedMidi(model::Id track, std::span<const RoutedMidiEvent> events,
                                 std::uint32_t frames) SUPPLE_RT {
    if (runsFull_.load(std::memory_order_relaxed) || !started_.load(std::memory_order_relaxed))
        return;
    for (auto& t : midiTracks_) {
        if (t->target.track != track || !t->target.midi->routed) continue;
        for (const auto& event : events) {
            MidiEvent slot;
            slot.at = captured_ - frames + event.frame + midiClock(*t->target.midi, latency_) -
                      t->target.midi->shift;
            slot.route = event.route;
            slot.voice = event.voice;
            std::copy_n(event.bytes, 3, slot.bytes);
            pushMidi(*t, slot);
        }
    }
}

namespace {
// What the ring holds now: what arrives meanwhile waits for the next pass.
template <class T, std::size_t N>
void drainInto(std::vector<T>& out, SpscRing<T, N>& ring) {
    T item;
    for (std::size_t left = ring.size(); left && ring.pop(item); --left) out.push_back(item);
}
}  // namespace

void Recorder::drainMidi() {
    for (auto& t : midiTracks_) drainInto(t->drained, t->ring);
}

void Recorder::drainSegments() { drainInto(segments_, segmentRing_); }

void Recorder::lose(std::uint32_t frames) SUPPLE_RT {
    if (runsFull_.load(std::memory_order_relaxed)) return;
    if (frames == 0 || !started_.load(std::memory_order_relaxed)) return;
    for (auto& t : tracks_) t->overflow.fetch_add(frames, std::memory_order_relaxed);
}

void Recorder::padTo(Track& t, std::int64_t frame) {
    const std::array<float, 4096> silence{};
    while (t.writeError && t.writer.frames() < static_cast<std::uint64_t>(frame)) {
        const auto n =
            std::min<std::uint64_t>(silence.size() / t.ring.channels(),
                                    static_cast<std::uint64_t>(frame) - t.writer.frames());
        auto st = t.writer.append(silence.data(), static_cast<std::size_t>(n));
        rememberError(t, std::move(st));
    }
}

void Recorder::drain(Track& t, std::vector<float>& scratch) {
    const std::size_t chunk = scratch.size() / t.ring.channels();
    for (;;) {
        std::int64_t first = 0;
        const std::size_t n = t.ring.read(scratch.data(), chunk, &first);
        if (n == 0) break;
        padTo(t, first);
        const auto before = t.writer.frames();
        if (t.writeError) {
            auto st = t.writer.append(scratch.data(), n);
            rememberError(t, std::move(st));
        }
        if (!t.writeError) {
            const auto expected = before + n;
            const auto retained = t.writer.frames();
            if (expected > retained)
                t.overflow.fetch_add(expected - retained, std::memory_order_relaxed);
        }
    }
    if (t.writeError) {
        const auto before = t.writer.frames();
        auto st = t.writer.flush();  // a crash of the process keeps what the OS has
        rememberError(t, std::move(st));
        if (before > t.writer.frames())
            t.overflow.fetch_add(before - t.writer.frames(), std::memory_order_relaxed);
    }
}

void Recorder::writeSidecars() {
    if (sidecars_ || !started_.load(std::memory_order_acquire)) return;
    sidecars_ = true;
    const std::int64_t start = start_.load(std::memory_order_relaxed);
    for (auto& t : tracks_) {
        // Without one the take is fine but a crash would leave it unplaced.
        RecordingInfo info{t->target.track, start, rate_, {}, 0, 0};
        info.punch = startPunch_;
        auto st = writeSidecar(t->target.file, info);
        rememberError(*t, std::move(st), true);
    }
}

void Recorder::rememberError(Track& track, Status status, bool sidecar) {
    if (status) return;
    if (track.firstError) {
        track.firstError = status.error();
        track.errorPending.store(true, std::memory_order_release);
        track.errorPending.notify_all();
        if (mainWake_) mainWake_->notify();
    }
    Status& target = sidecar ? track.sidecarError : track.writeError;
    if (target) target = std::move(status);
    if (sidecar && track.writeError) track.writeError = track.sidecarError.error();
}

void Recorder::updateHeaders() {
    for (auto& t : tracks_)
        if (t->writeError) {
            rememberError(*t, t->writer.sync());
            if (t->writeError) rememberError(*t, syncParentDirectories(t->target.file));
        }
}

void Recorder::writerLoop() {
    nameThread("audio-recorder");
    (void)diagctx::registerThread(diagctx::ThreadRole::Recorder);
    std::vector<float> scratch(8192 * 16);
    auto now = [&] {
        return nowForTests_ ? nowForTests_(clockContext_) : std::chrono::steady_clock::now();
    };
    auto checkpoint = now() + std::chrono::seconds(5);
    while (!stop_.load(std::memory_order_acquire)) {
        if (writerStalled_.load(std::memory_order_acquire)) {
            writerStallAck_.store(true, std::memory_order_release);
            writerStallAck_.notify_all();
            while (writerStalled_.load(std::memory_order_acquire) && !stop_.load())
                std::this_thread::sleep_for(std::chrono::milliseconds(1));
            writerStallAck_.store(false, std::memory_order_release);
        }
        writeSidecars();
        for (auto& t : tracks_) drain(*t, scratch);
        drainMidi();  // the MIDI rings too (bounded: a long performance must not overflow)
        drainSegments();
        const auto at = now();
        const bool due = at >= checkpoint;
        if (due) {
            updateHeaders();  // data/header before the journals that describe them
            checkpoint = at + std::chrono::seconds(5);
        }
        writeJournals(due);
        writerPasses_.fetch_add(1, std::memory_order_release);
        writerPasses_.notify_all();
        std::this_thread::sleep_for(std::min(
            checkpoint - now(), std::chrono::duration_cast<std::chrono::steady_clock::duration>(
                                    std::chrono::milliseconds(20))));
    }
    writeSidecars();
    drainMidi();
    for (auto& t : tracks_) drain(*t, scratch);  // what arrived before the stop
    drainSegments();
    for (auto& t : tracks_) padTo(*t, captured_);  // a final dropped tail has no next timestamp
    updateHeaders();
    writeJournals(true);
    // Persist complete placement before finish returns, so recovery of a
    // stopped-but-unhashed loop take still has every pass. No main-thread I/O.
    if (started_.load(std::memory_order_acquire)) {
        const auto start = start_.load(std::memory_order_relaxed);
        for (auto& t : tracks_) {
            RecordingInfo info{t->target.track, start, rate_, {{0, start}}, loop_.start, loop_.end};
            info.segments.reserve(segments_.size() + 1);
            for (const RecordedSegment& sg : segments_) {
                const auto frame = sg.fileFrame + latency_;
                if (frame < static_cast<std::int64_t>(t->writer.frames()))
                    info.segments.push_back({frame, sg.timeline});
            }
            info.frames = static_cast<std::int64_t>(t->writer.frames());
            info.punch = getPunch();
            rememberError(*t, writeSidecar(t->target.file, info), true);
        }
    }
}

std::vector<RecordedTake> Recorder::finish() {
    stop_.store(true, std::memory_order_release);
    if (writer_.joinable()) writer_.join();
    drainMidi();
    drainSegments();
    std::vector<RecordedTake> out;
    const std::int64_t start =
        started_.load(std::memory_order_acquire) ? start_.load(std::memory_order_relaxed) : 0;
    const bool runsFull = runsFull_.load(std::memory_order_acquire);
    // A run captured at output position P from file frame F was heard a
    // round trip earlier: its first frame on the timeline is F + latency.
    std::vector<RecordedSegment> segments = {{0, start}};
    segments.reserve(segments_.size() + 1);
    for (const RecordedSegment& sg : segments_)
        segments.push_back({sg.fileFrame + latency_, sg.timeline});
    const auto punch = getPunch();
    // MIDI (ADR-0016): placed by the rule a journal's recovery uses too.
    for (auto& t : midiTracks_) {
        MidiCapture c;
        c.track = t->target.track;
        c.rate = rate_;
        c.start = start;
        c.latency = latency_;
        c.midi = *t->target.midi;
        c.runs = segments_;
        c.captured = captured_;
        c.loop = loop_;
        c.events = t->drained;
        c.overflow = t->overflow.load();
        c.runsFull = runsFull;
        c.punch = punch;
        RecordedTake r = placeMidi(c);
        // The journal, only if this recording created it: a file already at
        // its name (refused by the exclusive creation) is someone else's,
        // and the app deletes a take's journal once a save holds the take.
        if (t->journal.created()) r.file = t->target.file;
        if (!t->journal.status()) r.warnings.push_back(t->journal.status().error());
        out.push_back(std::move(r));
    }
    for (auto& t : tracks_) {
        RecordedTake r;
        r.track = t->target.track;
        r.file = t->target.file;
        r.punch = punch;
        if (t->journal.created()) r.journal = t->journal.file();
        r.startSample = start;
        r.sampleRate = rate_;
        r.frames = static_cast<std::int64_t>(t->writer.frames());
        for (const RecordedSegment& sg : segments)
            if (sg.fileFrame < r.frames) r.segments.push_back(sg);
        r.loop = {loop_.start, loop_.end};
        r.overflowFrames = t->overflow.load();
        if (!t->firstError) {
            r.failure = t->firstError.error();
            r.error = r.failure->toString();
        }
        if (runsFull) {
            const Error err = segmentOverflowError();
            if (!r.failure) {
                r.failure = err;
                r.error = err.toString();
            }
            r.warnings.push_back(err);
        }
        out.push_back(std::move(r));
    }
    return out;
}

}  // namespace supple::engine::detail
