// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// audition.play, audition.stop, audition.get (ADR-0094): hear a file on the
// main master's outputs before adding it.
#include "commands/command_helpers.h"

namespace supple::engine {

namespace {

struct AuditionArgs {
    std::string path;
    std::optional<double> start;  // seconds
};

schema::Schema<AuditionStatus> statusSchema() {
    return schema::object<AuditionStatus>("audition_status")
        .field("playing", &AuditionStatus::playing)
        .field("decoding", &AuditionStatus::decoding)
        .field("path", &AuditionStatus::path)
        .field("seconds", &AuditionStatus::seconds)
        .field("position", &AuditionStatus::position)
        .field(
            "score_beat", &AuditionStatus::scoreBeat,
            schema::number().doc(
                "Beat in the original score during a music preview, including trims and repeats."))
        .build();
}

json::Value silentStatus() {
    return j(R"({"playing": false, "decoding": false, "path": "", "seconds": 0.0,
                 "position": 0.0})");
}

void addAuditionPlay(cmd::Registry& registry) {
    Command<AuditionArgs, AuditionInfo> c("audition.play", Kind::Action);
    c.summary = "Play an audio file once where the project is heard, outside the project.";
    c.description =
        "A WAV, AIFF, FLAC, MP3 or Ogg file plays once, from its start or from start (in seconds) "
        "to its end, on the main master's outputs, or on 1 and 2 if it plays to none (a mono file "
        "on both, a wider file's first two channels), whether the transport is stopped or playing. "
        "It does not pass the project's "
        "tracks, masters or meters, and renders and recordings never contain it. A file of any "
        "length is read from the disk while it plays; its first two seconds are read before it "
        "sounds (decoding: true meanwhile). path: absolute, or a name in the project's media "
        "folder. A second call replaces what plays, also to go to another place in the same file; "
        "it ends at the file's end, with audition.stop, when the engine stops or another project "
        "is opened. A file that cannot be read any more ends it with the event audition.error. "
        "Not an undo step, not saved.";
    c.tags = {"transport", "media"};
    c.args = schema::object<AuditionArgs>("audition_args")
                 .field("path", &AuditionArgs::path)
                 .field("start", &AuditionArgs::start,
                        schema::number().min(0).doc("Seconds from the file's start (0)."))
                 .build();
    c.result = schema::object<AuditionInfo>("audition")
                   .field("path", &AuditionInfo::path)
                   .field("seconds", &AuditionInfo::seconds)
                   .field("sample_rate", &AuditionInfo::sampleRate)
                   .field("channels", &AuditionInfo::channels)
                   .build();
    c.errors = {
        {"engine.stopped", "the engine is not running", "engine.start first"},
        {"audition.file", "the file is missing, unreadable or not WAV, AIFF, FLAC, MP3 or Ogg",
         "give a WAV, AIFF, FLAC, MP3 or Ogg file: an absolute path, or a name in the project's "
         "media folder"},
        {"audition.start", "the file has no audio at the start asked for",
         "give seconds from the start of the file, less than its length"}};
    c.examples = {{"A file in the project's media folder", j(R"({"path": "tone.wav"})"),
                   j(R"({"path": "<any>", "seconds": 2.0, "sample_rate": 48000.0,
                               "channels": 2})"),
                   "audition_file"},
                  {"From its last half second", j(R"({"path": "tone.wav", "start": 1.5})"),
                   j(R"({"path": "<any>", "seconds": 2.0, "sample_rate": 48000.0,
                               "channels": 2})"),
                   "audition_file"}};
    c.run = [](const AuditionArgs& a, Context& ctx) -> Result<AuditionInfo> {
        EngineApp& host = app(ctx);
        return host.audition().play(host.mediaDir() / a.path, a.start.value_or(0));
    };
    addChecked(registry, std::move(c));
}

void addAuditionStop(cmd::Registry& registry) {
    Command<NoArgs, AuditionStatus> c("audition.stop", Kind::Action);
    c.summary = "Stop the file audition (fading out over 5 ms); returns its state.";
    c.description = "Stopping when nothing plays is not an error. Not an undo step.";
    c.tags = {"transport", "media"};
    c.result = statusSchema();
    c.examples = {{"Nothing playing", j("{}"), silentStatus(), "engine_running"}};
    c.run = [](const NoArgs&, Context& ctx) -> Result<AuditionStatus> {
        EngineApp& a = app(ctx);
        a.audition().stop();
        return a.audition().status();
    };
    addChecked(registry, std::move(c));
}

void addAuditionGet(cmd::Registry& registry) {
    Command<NoArgs, AuditionStatus> c("audition.get", Kind::Query);
    c.summary = "Whether an audition plays: path, length, position (seconds).";
    c.tags = {"transport", "media"};
    c.result = statusSchema();
    c.examples = {{"Nothing playing", j("{}"), silentStatus(), "empty"}};
    c.run = [](const NoArgs&, Context& ctx) -> Result<AuditionStatus> {
        return app(ctx).audition().status();
    };
    addChecked(registry, std::move(c));
}

}  // namespace

void registerAuditionCommands(cmd::Registry& registry) {
    addAuditionPlay(registry);
    addAuditionStop(registry);
    addAuditionGet(registry);
}

}  // namespace supple::engine
