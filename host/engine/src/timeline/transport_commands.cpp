// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// Transport commands: play, stop, record, seek, metronome, loop and punch.
#include "commands/command_helpers.h"
#include "supple/model/numeric.h"

namespace supple::engine {
namespace {

schema::Schema<TransportRange> rangeSchema(const char* name) {
    return schema::object<TransportRange>(name)
        .field("enabled", &TransportRange::enabled)
        .field("start_seconds", &TransportRange::start)
        .field("end_seconds", &TransportRange::end)
        .build();
}

schema::Schema<TransportInfo> transportSchema() {
    auto recorded = recordedSchema();
    return schema::object<TransportInfo>("transport")
        .field("playing", &TransportInfo::playing, schema::boolean().doc("also during a count-in"))
        .field("recording", &TransportInfo::recording)
        .field("counting_in", &TransportInfo::countingIn,
               schema::boolean().doc("the position holds until the count ends"))
        .field("waiting_for_sync", &TransportInfo::waitingForSync,
               schema::boolean().doc("a recording is armed and begins as the machine that is "
                                     "followed (sync.set) starts"))
        .field("waiting_for_audio", &TransportInfo::waitingForAudio,
               schema::boolean().doc("a recording is asked for and begins once the audio of the "
                                     "new tempo is prepared (engine.status preparing_audio)"))
        .field("seconds", &TransportInfo::seconds)
        .field("beat", &TransportInfo::beat)
        .field("sample", &TransportInfo::sample)
        .field("loop", &TransportInfo::loop, rangeSchema("loop"))
        .field("punch", &TransportInfo::punch, rangeSchema("punch"))
        .field("recorded", &TransportInfo::recorded, schema::arrayOf(recorded))
        .build();
}

// --- play, pause, stop, record -----------------------------------------------------------

using Perform = Result<TransportInfo> (TransportControl::*)();

// A command that starts or ends playback. Its example runs on `fixture` and shows the state after.
Command<NoArgs, TransportInfo> playback(const char* name, const char* summary,
                                        cmd::Exposure exposure, Perform perform, const char* after,
                                        const char* fixture = "engine_running") {
    Command<NoArgs, TransportInfo> c(name, Kind::Action, exposure);
    c.summary = summary;
    c.tags = {"transport"};
    c.result = transportSchema();
    c.errors = {{"engine.stopped", "the engine is not running", "engine.start first"},
                {"record.nothing_armed", "no armed track has an input",
                 "track.set {armed: true, record_input: [1, 2]}, or arm a master"},
                {"record.busy", "the audio callback did not return for 2 s (still recording)",
                 "stop again, or engine.stop (the files stay recoverable)"}};
    c.examples = {{"While the engine runs", j("{}"),
                   j(std::string("{") + after +
                     R"(, "seconds": "<any>", "beat": "<any>", "sample": "<any>",)"
                     R"( "loop": "<any>", "punch": "<any>", "counting_in": false,)"
                     R"( "waiting_for_sync": false, "waiting_for_audio": false})"),
                   fixture}};
    c.run = [perform](const NoArgs&, Context& ctx) -> Result<TransportInfo> {
        return (app(ctx).transport().*perform)();
    };
    return c;
}

void addPlayStop(cmd::Registry& registry) {
    constexpr const char* kPlaying = R"("playing": true, "recording": false)";
    constexpr const char* kStopped = R"("playing": false, "recording": false)";
    addChecked(registry, playback("transport.play", "Start playback from the current position.",
                                  cmd::Exposure::McpTool, &TransportControl::play, kPlaying));
    addChecked(registry,
               playback("transport.pause", "Pause playback where it is (ends a recording).",
                        cmd::Exposure::McpExec, &TransportControl::pause, kStopped));
    auto stop = playback("transport.stop",
                         "Stop playback and return to where it started (ends a recording).",
                         cmd::Exposure::McpTool, &TransportControl::stop, kStopped);
    stop.description =
        "On monitored tracks played notes and effect tails go on; a second stop ends them.";
    addChecked(registry, std::move(stop));
}

void addRecord(cmd::Registry& registry) {
    auto c = playback("transport.record",
                      "Play and record every armed track's input or master's output.",
                      cmd::Exposure::McpExec, &TransportControl::record,
                      R"("playing": true, "recording": true)", "engine_armed");
    c.description =
        "What was played over a beat lies at that beat, at every master playrate, also where "
        "it changes: a take then plays as fast as that takes, at its own pitch if the playrate "
        "preserves pitch and as a tape would otherwise. An armed master records its "
        "output (after its fader, before its own items) as an item on the master. What the "
        "take will be heard instead of (record.set), and a master's items, are silent while it "
        "records, in the punch range or everywhere without punch. "
        "Armed channels in midi_overdub or midi_replace also record every incoming "
        "Note Out route, alongside an optional MIDI device input; no instrument is "
        "required. Rack Out audio inputs record stereo after input FX, before items "
        "and track inserts. While the transport plays, the recording begins at once, without the "
        "metronome's count-in, and transport.record.stop ends it with the song playing on. "
        "While sync.set follows a machine that stands still, the recording "
        "waits for it (waiting_for_sync) and begins with the song as that machine starts, "
        "with the tracks armed then: transport.play begins it at once, transport.stop gives it "
        "up and leaves nothing. After a change of tempo whose stretched audio is still being "
        "prepared it waits for that (waiting_for_audio) and then begins by itself, where the song "
        "stands or plays, so that the take lies on its beats in the new tempo.";
    c.errors.push_back({"record.running", "a recording runs, or waits to begin",
                        "transport.record.stop or transport.stop ends it"});
    c.errors.push_back({"record.tempo", "the audio of the new tempo can't be prepared",
                        "put right what engine.status names, or undo the change of tempo"});
    c.errors.push_back({"record.rack_input",
                        "the loaded plan has no armed rack input for the target",
                        "select an Out with track.set {record_rack, armed: true} and load "
                        "it before recording"});
    c.errors.push_back({"record.midi_route",
                        "a Note Out recording target is not armed in the loaded plan",
                        "arm the destination in a MIDI record mode and load it before recording"});
    addChecked(registry, std::move(c));

    auto stop =
        playback("transport.record.stop",
                 "End the recording while the transport plays on: a punch-out by hand.",
                 cmd::Exposure::McpExec, &TransportControl::punchOut,
                 R"("playing": true, "recording": false, "recorded": "<any>")", "engine_recording");
    stop.description =
        "The takes are committed as transport.stop does it, and transport.record begins the next "
        "recording. During the count-in before a recording it stops the transport, and a recording "
        "that waits to begin is given up.";
    stop.errors.push_back(
        {"record.stopped", "nothing is being recorded", "transport.record begins a recording"});
    addChecked(registry, std::move(stop));
}

// --- positions ---------------------------------------------------------------------------

// A position given in one of three ways.
struct Position {
    std::optional<double> seconds, beat;
    std::optional<std::int64_t> bar;

    int count() const { return seconds.has_value() + beat.has_value() + bar.has_value(); }
    // The argument that gave it: `prefix` is "/", "/start_" or "/end_".
    std::string path(const char* prefix) const {
        return std::string(prefix) + (seconds ? "seconds" : bar ? "bar" : "beat");
    }
    // In seconds, refused where the engine or a file could not count its frames.
    Result<double> at(EngineApp& app, const model::Session& s, const char* prefix) const {
        const double t = seconds ? *seconds : s.timeMap->secondsAt(beatsOf(s, beat, bar));
        SUPPLE_TRY(model::checkedSeconds(
            s, t, path(prefix),
            app.engine() ? app.engine()->config().sampleRate : s.project->sampleRate));
        return t;
    }
};

Result<TransportInfo> seek(const Position& a, Context& ctx) {
    EngineApp& app = engine::app(ctx);
    if (a.count() != 1)
        return Error("transport.position", "give exactly one position", "", "seconds, beat or bar");
    const auto seconds = a.at(app, app.view(), "/");
    if (!seconds) return seconds.error();
    return app.transport().seek(*seconds);
}

void addSeek(cmd::Registry& registry) {
    Command<Position, TransportInfo> c("transport.seek", Kind::Action, cmd::Exposure::McpTool);
    c.summary = "Move the play position (one of seconds, beat or bar).";
    c.description =
        "With master playrate enabled, prepare file-source converters off-thread "
        "before publishing the audible seek. Existing playback and live monitoring "
        "continue until ready; preparation errors leave the old seek epoch intact. "
        "Without an engine the position moves too, and the next engine starts there.";
    c.tags = {"transport"};
    c.args = schema::object<Position>("seek_args")
                 .field("seconds", &Position::seconds, schema::number().min(0))
                 .field("beat", &Position::beat, schema::number().min(0))
                 .field("bar", &Position::bar,
                        schema::integer().range(1, std::numeric_limits<int>::max()))
                 .build();
    c.result = transportSchema();
    c.errors = {{"transport.position", "not exactly one position", "give seconds, beat or bar"}};
    c.examples = {
        {"To bar 2 (120 BPM, 4/4)", j(R"({"bar": 2})"),
         j(R"({"playing": false, "recording": false, "seconds": 2.0, "beat": 4.0, "sample": 96000,
                "loop": "<any>", "punch": "<any>", "counting_in": false, "waiting_for_sync": false,
                "waiting_for_audio": false})"),
         "engine_running"}};
    c.run = seek;
    addChecked(registry, std::move(c));
}

void addGet(cmd::Registry& registry) {
    Command<NoArgs, TransportInfo> c("transport.get", Kind::Query);
    c.summary = "The play position and whether it is playing.";
    c.description = "Without an engine: where the next one starts.";
    c.tags = {"transport"};
    c.result = transportSchema();
    c.examples = {
        {"Stopped at the start", j("{}"),
         j(R"({"playing": false, "recording": false, "seconds": 0.0, "beat": 0.0, "sample": 0,
                "loop": {"enabled": false, "start_seconds": 0.0, "end_seconds": 0.0},
                "punch": {"enabled": false, "start_seconds": 0.0, "end_seconds": 0.0},
                "counting_in": false, "waiting_for_sync": false, "waiting_for_audio": false})"),
         "engine_running"}};
    c.run = [](const NoArgs&, Context& ctx) -> Result<TransportInfo> {
        return app(ctx).transport().state();
    };
    addChecked(registry, std::move(c));
}

struct MetronomeArgs {
    std::optional<bool> enabled;
    std::optional<double> volumeDb;
    std::optional<int> countInBars;
    std::optional<bool> countInPlayback;
};

void addMetronome(cmd::Registry& registry) {
    Command<MetronomeArgs, MetronomeSettings> c("transport.metronome", Kind::Action);
    c.summary = "Turn the metronome on or off and set its level; returns the settings.";
    c.description =
        "A click on every beat of the meter while the transport plays (the bar's first "
        "accented), on the main master's outputs, or on 1 and 2 if it plays to none. Renders and "
        "recordings never contain it. "
        "count_in_bars: that many bars of clicks (at the meter and tempo where playback "
        "starts) before transport.record begins — the position holds, and recording "
        "begins when the count ends, with the notes held into it; count_in_playback counts "
        "in before transport.play too. The count clicks even with the metronome off. "
        "Transport state: not an undo step, not saved in the project. No arguments: the "
        "current settings.";
    c.tags = {"transport", "recording"};
    c.args = schema::object<MetronomeArgs>("metronome_args")
                 .field("enabled", &MetronomeArgs::enabled)
                 .field("volume_db", &MetronomeArgs::volumeDb,
                        schema::number().range(-60, 6).unit(units::Unit::dB))
                 .field("count_in_bars", &MetronomeArgs::countInBars,
                        schema::integerOf<int>().range(0, 8))
                 .field("count_in_playback", &MetronomeArgs::countInPlayback)
                 .build();
    c.result = schema::object<MetronomeSettings>("metronome")
                   .field("enabled", &MetronomeSettings::enabled)
                   .field("volume_db", &MetronomeSettings::volumeDb)
                   .field("count_in_bars", &MetronomeSettings::countInBars)
                   .field("count_in_playback", &MetronomeSettings::countInPlayback)
                   .build();
    c.examples = {{"On", j(R"({"enabled": true})"),
                   j(R"({"enabled": true, "volume_db": -6.0, "count_in_bars": 0,
                           "count_in_playback": false})"),
                   "empty"},
                  {"Two bars of count-in before recording", j(R"({"count_in_bars": 2})"),
                   j(R"({"enabled": false, "volume_db": -6.0, "count_in_bars": 2,
                           "count_in_playback": false})"),
                   "empty"}};
    c.run = [](const MetronomeArgs& a, Context& ctx) -> Result<MetronomeSettings> {
        EngineApp& app = engine::app(ctx);
        MetronomeSettings m = app.transport().metronome();
        if (a.enabled) m.enabled = *a.enabled;
        if (a.volumeDb) m.volumeDb = *a.volumeDb;
        if (a.countInBars) m.countInBars = *a.countInBars;
        if (a.countInPlayback) m.countInPlayback = *a.countInPlayback;
        app.transport().setMetronome(m);
        return m;
    };
    addChecked(registry, std::move(c));
}

// --- loop and punch ----------------------------------------------------------------------

struct RangeArgs {
    std::optional<bool> enabled, clear;
    std::optional<double> startSeconds, startBeat, endSeconds, endBeat;
    std::optional<std::int64_t> startBar, endBar;

    Position start() const { return {startSeconds, startBeat, startBar}; }
    Position end() const { return {endSeconds, endBeat, endBar}; }
};

// `range` as the arguments change it.
Result<TransportRange> changed(EngineApp& app, TransportRange range, const RangeArgs& a) {
    const Position from = a.start(), to = a.end();
    if (from.count() > 1 || to.count() > 1 || from.count() != to.count())
        return Error("transport.range", "give one start and one end (or neither)", "",
                     "provide exactly one start_seconds/start_beat/start_bar and one "
                     "end_seconds/end_beat/end_bar, or omit all six");
    const bool given = from.count() == 1;
    if (a.clear.value_or(false)) {
        if (given || a.enabled.value_or(false))
            return Error("transport.range", "clear removes the range", "/clear",
                         "send clear alone, or a start and end without clear");
        return TransportRange{};
    }
    if (given) {
        const model::Session s = app.view();
        const auto start = from.at(app, s, "/start_");
        if (!start) return start.error();
        const auto end = to.at(app, s, "/end_");
        if (!end) return end.error();
        if (!(*end > *start))
            return Error("transport.range", "the end must come after the start", to.path("/end_"),
                         "set the supplied end_seconds/end_beat/end_bar later than the "
                         "supplied start_seconds/start_beat/start_bar");
        range.start = *start;
        range.end = *end;
        range.enabled = a.enabled.value_or(true);
    } else if (a.enabled) {
        if (*a.enabled && !(range.end > range.start))
            return Error("transport.range", "there is no range to turn on", "",
                         "provide one start_seconds/start_beat/start_bar and one "
                         "end_seconds/end_beat/end_bar with end later than start");
        range.enabled = *a.enabled;
    }
    return range;
}

Result<TransportRange> setLoop(const RangeArgs& a, Context& ctx) {
    EngineApp& app = engine::app(ctx);
    const auto range = changed(app, app.transport().loop(), a);
    if (range) app.transport().setLoop(*range);
    return range;
}

Result<TransportRange> setPunch(const RangeArgs& a, Context& ctx) {
    EngineApp& app = engine::app(ctx);
    const auto range = changed(app, app.transport().punch(), a);
    if (!range) return range;
    if (auto set = app.transport().setPunch(*range); !set)
        return std::move(set).error().at(a.end().count() ? a.end().path("/end_") : "/enabled");
    return range;
}

void addRange(cmd::Registry& registry, bool loop) {
    Command<RangeArgs, TransportRange> c(loop ? "transport.loop" : "transport.punch", Kind::Action);
    c.summary = loop ? "Set or toggle the loop range: playback reaching its end repeats it."
                     : "Set or toggle the punch range: recordings keep only that range.";
    c.description =
        loop ? "start and end as seconds, beat or bar (start_bar 5, end_bar 9 = bars 5-8); "
               "a range turns the loop on unless enabled says otherwise; enabled alone "
               "toggles the current range; clear removes the range and turns the loop off. "
               "Recording while looping makes one take per pass on one item. Transport "
               "state: not an undo step, not saved in the project."
             : "start and end as seconds, beat or bar; a range turns punch on unless enabled "
               "says otherwise; clear removes the range and turns punch off. The recording "
               "keeps running; the committed items cover only the punch range (the file "
               "keeps everything). Not an undo step.";
    c.tags = {"transport", "recording"};
    c.args = schema::object<RangeArgs>("range_args")
                 .field("enabled", &RangeArgs::enabled)
                 .field("clear", &RangeArgs::clear)
                 .field("start_seconds", &RangeArgs::startSeconds, schema::number().min(0))
                 .field("start_beat", &RangeArgs::startBeat, schema::number().min(0))
                 .field("start_bar", &RangeArgs::startBar,
                        schema::integer().range(1, std::numeric_limits<int>::max()))
                 .field("end_seconds", &RangeArgs::endSeconds, schema::number().min(0))
                 .field("end_beat", &RangeArgs::endBeat, schema::number().min(0))
                 .field("end_bar", &RangeArgs::endBar,
                        schema::integer().range(1, std::numeric_limits<int>::max()))
                 .build();
    c.result = rangeSchema(loop ? "loop" : "punch");
    c.errors = {{"transport.range",
                 "not one start and one end, end not after start, or clear with a range",
                 "e.g. start_bar 5, end_bar 9"}};
    if (!loop)
        c.errors.push_back({"record.punch", "the active recording cannot represent this punch",
                            "clear the punch or use a range within 2^48 recording frames"});
    c.examples = {{"Bars 2-3 (120 BPM, 4/4)", j(R"({"start_bar": 2, "end_bar": 4})"),
                   j(R"({"enabled": true, "start_seconds": 2.0, "end_seconds": 6.0})"), "empty"},
                  {"Remove the range", j(R"({"clear": true})"),
                   j(R"({"enabled": false, "start_seconds": 0, "end_seconds": 0})"), "empty"}};
    c.run = loop ? setLoop : setPunch;
    addChecked(registry, std::move(c));
}

}  // namespace

void registerTransportCommands(cmd::Registry& registry) {
    addPlayStop(registry);
    addRecord(registry);
    addSeek(registry);
    addGet(registry);
    addMetronome(registry);
    addRange(registry, true);
    addRange(registry, false);
}

}  // namespace supple::engine
