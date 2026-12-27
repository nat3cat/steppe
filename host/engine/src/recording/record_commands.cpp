// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// record.*: how recordings are laid, and a recording's commit, which history
// records so that another branch can replay it (ADR-0008).
#include <cmath>
#include <cstdint>

#include "commands/command_helpers.h"
#include "recording/recording_files.h"

namespace supple::engine {
namespace {

struct RecSegmentArg {
    std::int64_t fileFrame = 0, timeline = 0;
    std::optional<std::int64_t> loopStart, loopEnd;  // absent in older histories
};
struct RecAnchorArg {
    std::int64_t fileFrame = 0;
    double timeline = 0;
};
struct RecMidiArg {
    std::int64_t timeline = 0, run = 0;
    std::vector<std::int64_t> bytes;
    std::optional<std::string> route;
    std::int64_t voice = -1;
};
struct RecTakeArg {
    std::string track, file;
    std::string hash;
    std::optional<std::string> recording;
    std::int64_t startSample = 0, frames = 0;
    std::vector<RecSegmentArg> segments;
    std::optional<std::int64_t> begins;
    std::optional<std::vector<RecAnchorArg>> anchors;
    std::optional<bool> atPlayrate, tape;
    std::int64_t loopStart = 0, loopEnd = 0;
    std::int64_t overflowFrames = 0;
    double sampleRate = 0;
    bool midi = false;
    std::vector<RecMidiArg> events;
};
struct RecPunchArg {
    bool enabled = false;
    double start = 0, end = 0;
};
struct RecordCommitArgs {
    std::vector<RecTakeArg> takes;
    RecPunchArg punch;
    // Absent in older histories, which are placed as they were then.
    bool stack = false;       // ADR-0014: else laid as items
    bool overdubAll = false;  // Placement::overdubAll
};

struct RecordSettings {
    bool stackTakes = true;
};
struct RecordSetArgs {
    std::optional<bool> stackTakes;
};
schema::Schema<RecordSettings> recordSettingsSchema() {
    return schema::object<RecordSettings>("record_settings")
        .field("stack_takes", &RecordSettings::stackTakes)
        .build();
}

schema::Schema<RecordCommitArgs> recordCommitSchema() {
    // The bounds of a MIDI journal: a replayed record.commit is read from a
    // project's history, the same file boundary.
    constexpr double limit = static_cast<double>(detail::kRecordingClockLimit);
    const auto clock = schema::integer().range(-limit, limit);
    const auto length = schema::integer().range(0, limit);
    auto segment = schema::object<RecSegmentArg>("record_commit_segment")
                       .field("file_frame", &RecSegmentArg::fileFrame, length)
                       .field("timeline", &RecSegmentArg::timeline, clock)
                       .field("loop_start", &RecSegmentArg::loopStart,
                              length.doc("The loop whose wrap began the run; 0 to 0 for none"))
                       .field("loop_end", &RecSegmentArg::loopEnd, length)
                       .build();
    auto anchor =
        schema::object<RecAnchorArg>("record_commit_anchor")
            .field("file_frame", &RecAnchorArg::fileFrame, length)
            .field("timeline", &RecAnchorArg::timeline, schema::number().range(-limit, limit))
            .build();
    auto event =
        schema::object<RecMidiArg>("record_commit_event")
            .field("timeline", &RecMidiArg::timeline, clock)
            .field("run", &RecMidiArg::run, schema::integer().range(0, UINT32_MAX))
            .field("bytes", &RecMidiArg::bytes, schema::arrayOf(schema::integer().min(0).max(255)))
            .field("route", &RecMidiArg::route, idArg("sd", "Route"))
            .field("voice", &RecMidiArg::voice)
            .build();
    auto take =
        schema::object<RecTakeArg>("record_commit_take")
            .field("track", &RecTakeArg::track, idArg("tr", "Track"))
            .field("file", &RecTakeArg::file,
                   schema::string().doc("Relative to the media folder when inside it"))
            .field("hash", &RecTakeArg::hash)
            .field("recording", &RecTakeArg::recording,
                   schema::string().doc("The same for the files recorded together"))
            .field("start_sample", &RecTakeArg::startSample, clock)
            .field("begins", &RecTakeArg::begins,
                   clock.doc("Where the take begins, if not where its file does; a MIDI "
                             "take that says it has the controllers that were held"))
            .field("frames", &RecTakeArg::frames, length)
            .field("segments", &RecTakeArg::segments, schema::arrayOf(segment))
            .field("anchors", &RecTakeArg::anchors,
                   schema::arrayOf(anchor).doc(
                       "Where the song was, if it didn't move one frame per frame"))
            .field("at_playrate", &RecTakeArg::atPlayrate,
                   schema::boolean().doc("The project's own playrate moved the song "
                                         "there, and no other machine"))
            .field("tape", &RecTakeArg::tape, schema::boolean().doc("Its pitch follows its speed"))
            .field("loop_start", &RecTakeArg::loopStart, length)
            .field("loop_end", &RecTakeArg::loopEnd, length)
            .field("overflow_frames", &RecTakeArg::overflowFrames, length)
            .field("sample_rate", &RecTakeArg::sampleRate, schema::number().exclusiveMin(0))
            .field("midi", &RecTakeArg::midi)
            .field("events", &RecTakeArg::events, schema::arrayOf(event))
            .build();
    return schema::object<RecordCommitArgs>("record_commit_args")
        .field("takes", &RecordCommitArgs::takes, schema::arrayOf(take))
        .field("punch", &RecordCommitArgs::punch,
               schema::object<RecPunchArg>("record_commit_punch")
                   .field("enabled", &RecPunchArg::enabled)
                   .field("start", &RecPunchArg::start)
                   .field("end", &RecPunchArg::end)
                   .build())
        .field("stack", &RecordCommitArgs::stack,
               schema::boolean().doc("A pass over an item becomes a take of it"))
        .defaultValue(false)
        .field("overdub_all", &RecordCommitArgs::overdubAll,
               schema::boolean().doc("midi_overdub merges into every item under a pass and "
                                     "keeps what was played beside them"))
        .defaultValue(false)
        .build();
}

Result<json::Value> recordCommit(const RecordCommitArgs& a, Context& ctx) {
    EngineApp& engine = app(ctx);
    const model::Session s = engine.view();
    std::vector<RecordedTake> takes;
    for (std::size_t i = 0; i < a.takes.size(); ++i) {
        const RecTakeArg& t = a.takes[i];
        const std::string at = "/takes/" + std::to_string(i);
        auto track = existing<model::Track>(s, t.track, at + "/track");
        if (!track) return std::move(track).error();
        RecordedTake r;
        r.track = *track;
        if (!t.midi) {
            const fs::path file(t.file);
            r.file = file.is_relative() ? engine.mediaDir() / file : file;
            std::error_code ec;
            if (!fs::is_regular_file(r.file, ec))
                return Error("record.missing", "the recorded file " + t.file + " is gone",
                             at + "/file", "restore the file, then merge again");
        }
        r.hash = t.hash;
        r.recording = t.recording.value_or("");
        r.startSample = t.startSample;
        r.begins = t.begins;
        r.frames = t.frames;
        // As a journal's: a loop ends after it starts, or is [0, 0] (none).
        const auto loopOf = [](std::int64_t from, std::int64_t to,
                               const std::string& where) -> Result<RecordedLoop> {
            const RecordedLoop loop{from, to};
            if (loop.active() || loop == RecordedLoop{}) return loop;
            return Error("record.loop", "the recorded loop ends before it starts",
                         where + "/loop_end",
                         "give loop_end after loop_start, or both 0 for no loop");
        };
        for (std::size_t k = 0; k < t.segments.size(); ++k) {
            const RecSegmentArg& g = t.segments[k];
            RecordedSegment run{g.fileFrame, g.timeline};
            if (g.loopStart || g.loopEnd) {
                auto loop = loopOf(g.loopStart.value_or(0), g.loopEnd.value_or(0),
                                   at + "/segments/" + std::to_string(k));
                if (!loop) return std::move(loop).error();
                run.loop = *loop;
            }
            r.segments.push_back(run);
        }
        if (t.anchors)
            for (std::size_t k = 0; k < t.anchors->size(); ++k) {
                const RecAnchorArg& g = (*t.anchors)[k];
                if (k && g.fileFrame <= r.anchors.back().fileFrame)
                    return Error("record.anchors", "the anchors of a recording don't rise",
                                 at + "/anchors/" + std::to_string(k) + "/file_frame",
                                 "list them in file order, each frame once");
                r.anchors.push_back({g.fileFrame, g.timeline});
            }
        r.atPlayrate = t.atPlayrate.value_or(false);
        r.tape = t.tape.value_or(false);
        auto loop = loopOf(t.loopStart, t.loopEnd, at);
        if (!loop) return std::move(loop).error();
        r.loop = *loop;
        // The punch, in this take's frames, within the same bound
        // as its clocks: placement converts and clips with it.
        const double limit = static_cast<double>(detail::kRecordingClockLimit);
        for (auto [seconds, name] :
             {std::pair{a.punch.start, "start"}, std::pair{a.punch.end, "end"}})
            if (!(std::fabs(seconds * t.sampleRate) <= limit))
                return Error("record.punch",
                             std::string("the punch ") + name + " is beyond any recording's length",
                             std::string("/punch/") + name,
                             "give a punch within the recording's range, in seconds");
        r.overflowFrames = static_cast<std::uint64_t>(t.overflowFrames);
        r.sampleRate = t.sampleRate;
        r.isMidi = t.midi;
        for (std::size_t k = 0; k < t.events.size(); ++k) {
            const RecMidiArg& e = t.events[k];
            const std::string event = at + "/events/" + std::to_string(k);
            // A channel message as captured: a status 0x80..0xEF, then two 7-bit data
            // bytes.
            if (e.bytes.size() != 3 || e.bytes[0] < 0x80 || e.bytes[0] > 0xef ||
                e.bytes[1] > 0x7f || e.bytes[2] > 0x7f)
                return Error("record.midi", "a recorded MIDI event is not a channel message",
                             event + "/bytes", "give [status 128..239, data 0..127, data 0..127]");
            if (e.voice < INT32_MIN || e.voice > INT32_MAX)
                return Error("record.midi", "a recorded MIDI voice is out of range",
                             event + "/voice", "give a voice within 32 bits");
            RecordedMidiEvent m;
            m.timeline = e.timeline;
            m.run = static_cast<std::uint32_t>(e.run);
            for (std::size_t b = 0; b < 3; ++b) m.bytes[b] = static_cast<std::uint8_t>(e.bytes[b]);
            if (e.route) {
                auto route = existing<model::Route>(s, *e.route, event + "/route");
                if (!route) return std::move(route).error();
                m.route = *route;
            }
            m.voice = static_cast<int>(e.voice);
            r.midi.push_back(m);
        }
        takes.push_back(std::move(r));
    }
    if (a.punch.enabled && a.punch.end <= a.punch.start)
        return Error("record.punch", "the punch ends before it starts", "/punch/end",
                     "give punch.end after punch.start, or disable the punch");
    TransportRange punch;
    punch.enabled = a.punch.enabled;
    punch.start = a.punch.start;
    punch.end = a.punch.end;
    SUPPLE_TRY(engine.replayRecording(takes, punch, a.stack, a.overdubAll));
    return json::Value::object();
}

void addRecordCommit(cmd::Registry& registry) {
    Command<RecordCommitArgs, json::Value> c("record.commit", Kind::Edit, cmd::Exposure::Internal);
    c.summary = "Record a recording's commit (or a recovery's) as a replayable edit.";
    c.description =
        "The takes as the device delivered them and the punch range then; placing them "
        "again builds the same items, takes and sources. Audio files must still be there.";
    c.args = recordCommitSchema();
    c.run = recordCommit;
    addChecked(registry, std::move(c));
}

void addRecordGet(cmd::Registry& registry) {
    Command<NoArgs, RecordSettings> c("record.get", Kind::Query);
    c.summary = "How a recording pass over an item is kept (stack_takes).";
    c.description =
        "stack_takes true: recording over an item makes a new take of it, heard where it was "
        "recorded (the rest of the item plays what it did; the item's extent does not "
        "change); false: every pass is laid as new items over what is there. A machine "
        "setting, not part of the project, that the engine keeps while it runs; the GUI "
        "keeps its Preferences choice between runs and sets it at start, and a headless "
        "session keeps nothing.";
    c.tags = {"transport", "take"};
    c.result = recordSettingsSchema();
    c.examples = {{"The default", j("{}"), j(R"({"stack_takes": true})"), "empty"}};
    c.run = [](const NoArgs&, Context& ctx) -> Result<RecordSettings> {
        return RecordSettings{app(ctx).stackRecordedTakes()};
    };
    addChecked(registry, std::move(c));
}

void addRecordSet(cmd::Registry& registry) {
    Command<RecordSetArgs, RecordSettings> c("record.set", Kind::Action);
    c.summary = "Choose whether recording over an item makes a take of it; returns it.";
    c.description =
        "stack_takes true (the default): a pass that starts inside an unlocked, non-looping "
        "item of the track becomes a new take of that item, heard over the stretch the pass "
        "covers while the rest of the item keeps playing what it did (a comp's pieces all "
        "get it; a pass over the whole item is heard whole); false: every pass is laid as "
        "new items, layered over what is there. Not an undo step and not saved in the "
        "project. The setting lasts for the process; a client that keeps preferences may "
        "store it and set it again at start (the GUI keeps its Preferences row's choice), "
        "and a headless session does not. It is read when a recording is committed and "
        "stored in that commit, so undo, redo and merges do not depend on it later.";
    c.tags = {"transport", "take"};
    c.args = schema::object<RecordSetArgs>("record_set_args")
                 .field("stack_takes", &RecordSetArgs::stackTakes)
                 .build();
    c.result = recordSettingsSchema();
    c.examples = {{"Layer passes as items again", j(R"({"stack_takes": false})"),
                   j(R"({"stack_takes": false})"), "empty"}};
    c.run = [](const RecordSetArgs& a, Context& ctx) -> Result<RecordSettings> {
        EngineApp& engine = app(ctx);
        if (a.stackTakes) engine.setStackRecordedTakes(*a.stackTakes);
        return RecordSettings{engine.stackRecordedTakes()};
    };
    addChecked(registry, std::move(c));
}

}  // namespace

void registerRecordCommands(cmd::Registry& registry) {
    addRecordCommit(registry);
    addRecordGet(registry);
    addRecordSet(registry);
}

namespace detail {
json::Value recordCommitArgs(const std::vector<RecordedTake>& takes, const TransportRange& punch,
                             const fs::path& media, bool stack) {
    RecordCommitArgs a;
    a.stack = stack;
    a.overdubAll = true;
    for (const RecordedTake& r : takes) {
        if (r.elsewhere) continue;  // a merge may have something else under its track's id
        RecTakeArg t;
        t.track = r.track.str();
        std::error_code ec;
        const fs::path rel = media.empty() ? fs::path() : fs::relative(r.file, media, ec);
        // A MIDI take's file is its crash-recovery journal: not part of what a
        // merge replays.
        if (!r.isMidi)
            t.file = !ec && !rel.empty() && *rel.begin() != ".." ? rel.generic_string()
                                                                 : r.file.string();
        t.hash = r.hash;
        if (!r.recording.empty()) t.recording = r.recording;
        t.startSample = r.startSample;
        t.begins = r.begins;
        t.frames = r.frames;
        for (const auto& g : r.segments) {
            RecSegmentArg run{g.fileFrame, g.timeline, {}, {}};
            if (g.loop) {
                run.loopStart = g.loop->start;
                run.loopEnd = g.loop->end;
            }
            t.segments.push_back(run);
        }
        if (!r.anchors.empty()) {
            t.anchors.emplace();
            for (const auto& g : r.anchors) t.anchors->push_back({g.fileFrame, g.timeline});
            if (r.atPlayrate) t.atPlayrate = true;
            if (r.tape) t.tape = true;
        }
        t.loopStart = r.loop.start;
        t.loopEnd = r.loop.end;
        t.overflowFrames = static_cast<std::int64_t>(r.overflowFrames);
        t.sampleRate = r.sampleRate;
        t.midi = r.isMidi;
        for (const auto& m : r.midi) {
            RecMidiArg e;
            e.timeline = m.timeline;
            e.run = m.run;
            e.bytes = {m.bytes[0], m.bytes[1], m.bytes[2]};
            if (m.route != model::Id{}) e.route = m.route.str();
            e.voice = m.voice;
            t.events.push_back(std::move(e));
        }
        a.takes.push_back(std::move(t));
    }
    a.punch = {punch.enabled, punch.start, punch.end};
    return recordCommitSchema().encode(a);
}
}  // namespace detail

}  // namespace supple::engine
