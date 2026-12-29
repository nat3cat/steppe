// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// The tempo map: tempo.set and timesig.*.
#include "commands/command_helpers.h"
#include "timeline/audio_at_tempo.h"

namespace supple::engine {

namespace {

// --- tempo ------------------------------------------------------------------------------

struct TempoPointArg {
    double beat = 0, bpm = 120;
    bool ramp = false;
};

struct TempoSetArgs {
    std::vector<TempoPointArg> points;
    AudioAtTempo audio = AudioAtTempo::Keep;
};

struct TimesigSetArgs {
    int bar = 1;
    std::string meter;
};

struct TimesigRemoveArgs {
    int bar = 2;
};

struct CountResult {
    std::int64_t count = 0;
};

Result<CountResult> tempoSet(const TempoSetArgs& a, Context& ctx) {
    model::EditTxn& t = app(ctx).txn();
    if (a.points.empty() || a.points.front().beat != 0.0)
        return Error("tempo.first", "the first tempo point must be at beat 0", "/points/0/beat",
                     "set the first point beat to 0");
    for (std::size_t i = 1; i < a.points.size(); ++i)
        if (!(a.points[i].beat > a.points[i - 1].beat))
            return Error("tempo.order", "tempo points must increase in beat",
                         "/points/" + std::to_string(i) + "/beat",
                         "sort points by increasing beat and remove duplicate beat positions");
    std::vector<Id> old;
    std::vector<model::TempoPointObj> points, now;
    for (const auto& p : a.points) points.push_back({p.beat, p.bpm, p.ramp});
    const auto current = app(ctx).view();
    for (const auto& e : current.tempo) {
        old.push_back(e.id);
        now.push_back(*e.value);
    }
    std::ranges::sort(now, {}, &model::TempoPointObj::beat);
    // The tempo is what it was, and keeps its points: a merge would otherwise take this for a
    // change. An older build made them anew, which a merge of its step has to do too.
    const model::RecordedTxn* merged = app(ctx).history().merged();
    const bool anew = merged && merged->makes(t.created(), model::Kind::TempoPoint)
                                    .value_or(!model::valuesAsNow(merged->minor));
    if (now == points && !anew) return CountResult{static_cast<std::int64_t>(points.size())};
    for (Id id : old) t.remove<model::TempoPointObj>(id);
    for (const auto& p : points) t.create(p);
    followNewTempo(ctx, current, a.audio);
    return CountResult{static_cast<std::int64_t>(a.points.size())};
}

void addTempoSet(cmd::Registry& registry) {
    Command<TempoSetArgs, CountResult> c("tempo.set", Kind::Edit, cmd::Exposure::McpTool);
    c.summary = "Replace the tempo map: points {beat, bpm, ramp?}, the first at beat 0.";
    c.description =
        "ramp: true changes the tempo linearly (in beats) to the next point; otherwise it "
        "steps. Items in beats keep their beats and last as long as those do. audio: \"stretch\" "
        "keeps their audio, and clips of whole beats, in time with them, pitch kept; \"keep\" "
        "(default) keeps its speed, so its end is cut or silence follows (warning tempo.audio).";
    c.tags = {"tempo"};
    auto point = schema::object<TempoPointArg>("tempo_point")
                     .field("beat", &TempoPointArg::beat, schema::number().min(0))
                     .field("bpm", &TempoPointArg::bpm,
                            schema::number().range(1, 1000).unit(units::Unit::bpm))
                     .field("ramp", &TempoPointArg::ramp)
                     .defaultValue(false)
                     .build();
    c.args = schema::object<TempoSetArgs>("tempo_set_args")
                 .field("points", &TempoSetArgs::points, schema::arrayOf(point))
                 .field("audio", &TempoSetArgs::audio, audioAtTempoSchema())
                 .defaultValue(AudioAtTempo::Keep)
                 .build();
    c.result = schema::object<CountResult>("count").field("count", &CountResult::count).build();
    c.examples = {
        {"Slow down after 8 bars",
         j(R"({"points": [{"beat": 0, "bpm": 120}, {"beat": 32, "bpm": 100, "ramp": false}]})"),
         j(R"({"count": 2})"), "empty"},
        {"A new tempo, with the audio in time",
         j(R"({"points": [{"beat": 0, "bpm": 126}], "audio": "stretch"})"), j(R"({"count": 1})"),
         "song_with_audio"}};
    c.sets = cmd::Sets::Together;
    c.run = tempoSet;
    addChecked(registry, std::move(c));
}

Result<Empty> timesigSet(const TimesigSetArgs& a, Context& ctx) {
    model::EditTxn& t = app(ctx).txn();
    const auto slash = a.meter.find('/');
    const int n = std::stoi(a.meter.substr(0, slash)), d = std::stoi(a.meter.substr(slash + 1));
    if (n < 1 || n > 64 || d < 1 || d > 64 || (d & (d - 1)))
        return Error("timesig.invalid", "invalid meter " + a.meter, "/meter",
                     "N 1..64, D a power of 2");
    std::optional<Id> at;
    const auto current = app(ctx).view();
    for (const auto& e : current.meters)
        if (e.value->bar == a.bar) at = e.id;
    if (at)
        t.put(*at, model::MeterObj{a.bar, n, d});
    else
        t.create(model::MeterObj{a.bar, n, d});
    return Empty{};
}

void addTimesigSet(cmd::Registry& registry) {
    Command<TimesigSetArgs, Empty> c("timesig.set", Kind::Edit);
    c.summary = "Set the meter from a bar on, e.g. {\"bar\": 9, \"meter\": \"3/4\"}.";
    c.tags = {"tempo"};
    c.args = schema::object<TimesigSetArgs>("timesig_set_args")
                 .field("bar", &TimesigSetArgs::bar, schema::integerOf<int>().min(1))
                 .field("meter", &TimesigSetArgs::meter,
                        schema::string().pattern("^[0-9]{1,2}/[0-9]{1,2}$", "N/D"))
                 .build();
    c.examples = {{"Waltz from bar 9", j(R"({"bar": 9, "meter": "3/4"})"), j("{}"), "empty"}};
    c.sets = cmd::Sets::Together;
    c.run = timesigSet;
    addChecked(registry, std::move(c));
}

Result<Empty> timesigRemove(const TimesigRemoveArgs& a, Context& ctx) {
    model::EditTxn& t = app(ctx).txn();
    std::optional<Id> at;
    const auto current = app(ctx).view();
    for (const auto& e : current.meters)
        if (e.value->bar == a.bar) at = e.id;
    if (!at)
        return Error("timesig.unknown", "no meter change at bar " + std::to_string(a.bar), "/bar",
                     "timesig changes are listed by session.describe");
    t.remove<model::MeterObj>(*at);
    return Empty{};
}

void addTimesigRemove(cmd::Registry& registry) {
    Command<TimesigRemoveArgs, Empty> c("timesig.remove", Kind::Edit);
    c.summary = "Remove the meter change at a bar: the meter before it continues.";
    c.description = "Bar 1's meter cannot be removed (change it with timesig.set).";
    c.tags = {"tempo"};
    c.args = schema::object<TimesigRemoveArgs>("timesig_remove_args")
                 .field("bar", &TimesigRemoveArgs::bar, schema::integerOf<int>().min(2))
                 .build();
    c.examples = {{"Back to 4/4 at bar 9", j(R"({"bar": 9})"), j("{}"), "meter_change"}};
    c.run = timesigRemove;
    addChecked(registry, std::move(c));
}

}  // namespace

void registerTempoCommands(cmd::Registry& registry) {
    addTempoSet(registry);
    addTimesigSet(registry);
    addTimesigRemove(registry);
}

}  // namespace supple::engine
