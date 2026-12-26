// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// midi.file: what a MIDI file holds, before anything of it is brought into the project.
#include "app/background_job.h"
#include "commands/command_helpers.h"
#include "project/media_import.h"

namespace supple::engine {
namespace {

struct Args {
    std::string path;
};

struct TrackRow {
    int index = 0;
    std::string name;
    std::vector<int> channels;
    std::int64_t notes = 0;
};

struct PartRow {
    std::string name;
    int track = 0;
    std::optional<int> channel;
    std::int64_t notes = 0;
};

struct TempoRow {
    double beat = 0, bpm = 0;
};

struct MeterRow {
    double beat = 0;
    std::string meter;
};

struct Answer {
    int format = 0;
    double length = 0;
    std::vector<TrackRow> tracks;
    std::vector<PartRow> parts;
    std::vector<TempoRow> tempos;
    std::vector<MeterRow> meters;
};

Result<Answer> describe(const std::filesystem::path& file) {
    auto held = midiFileParts(file);
    if (!held) return std::move(held).error().at("/path");
    Answer out;
    out.format = held->info.format;
    out.length = held->beats;
    for (const midi::SmfTrack& track : held->info.tracks) {
        TrackRow row{static_cast<int>(out.tracks.size()), track.name, {}, track.noteCount()};
        for (std::size_t c = 0; c < track.notes.size(); ++c)
            if (track.notes[c] > 0) row.channels.push_back(static_cast<int>(c) + 1);
        out.tracks.push_back(std::move(row));
    }
    for (const midi::SmfPart& part : held->parts) {
        PartRow row{part.name, *part.where.track, {}, part.notes};
        if (part.where.channel) row.channel = *part.where.channel + 1;
        out.parts.push_back(std::move(row));
    }
    const auto beat = [&](std::int64_t tick) { return static_cast<double>(tick) / held->info.ppq; };
    for (const auto& [tick, bpm] : held->info.tempos) out.tempos.push_back({beat(tick), bpm});
    for (const auto& [tick, meter] : held->info.meters)
        out.meters.push_back({beat(tick), std::to_string(meter.numerator) + "/" +
                                              std::to_string(meter.denominator)});
    return out;
}

schema::Schema<Answer> answerSchema() {
    const auto beat = [] { return schema::number().doc("Quarter beats from the file's start."); };
    const auto channel = [] { return schema::integerOf<int>().range(1, 16); };
    auto track = schema::object<TrackRow>("midi_file_track")
                     .field("index", &TrackRow::index)
                     .field("name", &TrackRow::name)
                     .field("channels", &TrackRow::channels, schema::arrayOf(channel()))
                     .field("notes", &TrackRow::notes)
                     .build();
    auto part = schema::object<PartRow>("midi_file_part")
                    .field("name", &PartRow::name)
                    .field("track", &PartRow::track)
                    .field("channel", &PartRow::channel, channel())
                    .field("notes", &PartRow::notes)
                    .build();
    auto tempo = schema::object<TempoRow>("midi_file_tempo")
                     .field("beat", &TempoRow::beat, beat())
                     .field("bpm", &TempoRow::bpm)
                     .build();
    auto meter = schema::object<MeterRow>("midi_file_meter")
                     .field("beat", &MeterRow::beat, beat())
                     .field("meter", &MeterRow::meter)
                     .build();
    return schema::object<Answer>("midi_file")
        .field("format", &Answer::format)
        .field("length", &Answer::length, beat())
        .field("tracks", &Answer::tracks, schema::arrayOf(track))
        .field("parts", &Answer::parts, schema::arrayOf(part))
        .field("tempos", &Answer::tempos, schema::arrayOf(tempo))
        .field("meters", &Answer::meters, schema::arrayOf(meter))
        .build();
}

Result<Answer> midiFile(const Args& a, Context& ctx) {
    return workedOut(
        ctx, answerSchema(),
        [file = app(ctx).resolve(a.path)](const JobRun&, cmd::Context&) { return describe(file); });
}

}  // namespace

void registerMidiFileQuery(cmd::Registry& registry) {
    Command<Args, Answer> c("midi.file", Kind::Query);
    c.summary = "What a MIDI file holds: its tracks, parts, tempos, meters and length.";
    c.description =
        "tracks are all of the file's, with how many notes each has and on which channels; index "
        "is item.add's midi_track. parts are what one instrument each plays: the tracks that have "
        "notes, or the channels of a file whose notes are all in one track (an MPE file is one "
        "part). item.import with midi_parts makes a project track of each. Nothing is imported.";
    c.tags = {"midi", "media", "item"};
    c.args = schema::object<Args>("midi_file_args")
                 .field("path", &Args::path, schema::string().minLength(1))
                 .build();
    c.result = answerSchema();
    c.errors = {{"midi.smf_invalid", "the file is damaged, or of format 2 or SMPTE time",
                 "export it as format 0 or 1 with PPQ timing"},
                {"file.*", "the file cannot be read", "check the path"}};
    c.examples = {{"A song that comes with several instruments", j(R"({"path": "band.mid"})"),
                   j(R"({"format": 1, "length": 7, "tracks": "<any>",
                         "parts": [{"name": "Bass", "track": 1, "notes": 2},
                                   {"name": "Drums", "track": 2, "notes": 3}],
                         "tempos": "<any>", "meters": "<any>"})"),
                   "midi_file"}};
    c.run = midiFile;
    registry.add(std::move(c));
}

}  // namespace supple::engine
