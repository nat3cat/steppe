// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// audition.play, audition.stop, audition.get (ADR-0094): hear a file on the
// device's outputs 1/2 before adding it.
#include "command_helpers.h"

namespace supple::engine {

namespace {

struct AuditionArgs {
    std::string path;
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

}  // namespace

void registerAuditionCommands(cmd::Registry& registry) {
    [&] {
        Command<AuditionArgs, AuditionInfo> c("audition.play", Kind::Action);
        c.summary = "Play an audio file once on outputs 1/2, outside the project.";
        c.description =
            "A WAV, FLAC or MP3 file plays from its start, once, on the device's outputs 1 and "
            "2 (mono on both; a wider file's first two channels), whether the transport is "
            "stopped or playing. It does not pass the project's tracks, masters or meters, and "
            "renders and recordings never contain it. The file's start, up to 28,800,000 frames "
            "at the higher of its rate and the device's (ten minutes at 48 kHz, 2.5 at 192 "
            "kHz), is read and resampled to the device's rate before it sounds (decoding: true "
            "meanwhile; truncated: true when the file is longer). path: absolute, or a name in the "
            "project's media folder. A second call replaces what plays; it ends at the file's "
            "end, with audition.stop, when the engine stops or another project is opened. Not "
            "an undo step, not saved.";
        c.tags = {"transport", "media"};
        c.args = schema::object<AuditionArgs>("audition_args")
                     .field("path", &AuditionArgs::path)
                     .build();
        c.result = schema::object<AuditionInfo>("audition")
                       .field("path", &AuditionInfo::path)
                       .field("seconds", &AuditionInfo::seconds)
                       .field("sample_rate", &AuditionInfo::sampleRate)
                       .field("channels", &AuditionInfo::channels)
                       .field("truncated", &AuditionInfo::truncated)
                       .build();
        c.errors = {{"engine.stopped", "the engine is not running", "engine.start first"},
                    {"audition.file", "the file is missing, unreadable or not WAV, FLAC or MP3",
                     "give a WAV, FLAC or MP3 file: an absolute path, or a name in the project's "
                     "media folder"}};
        c.examples = {{"A file in the project's media folder", j(R"({"path": "tone.wav"})"),
                       j(R"({"path": "<any>", "seconds": 2.0, "sample_rate": 48000.0,
                               "channels": 2, "truncated": false})"),
                       "audition_file"}};
        c.run = [](const AuditionArgs& a, Context& ctx) -> Result<AuditionInfo> {
            EngineApp& host = app(ctx);
            return host.audition().play(host.mediaDir() / a.path);
        };
        addChecked(registry, std::move(c));
    }();
    [&] {
        Command<NoArgs, AuditionStatus> c("audition.stop", Kind::Action);
        c.summary = "Stop the file audition (fading out over 5 ms); returns its state.";
        c.description = "Stopping when nothing plays is not an error. Not an undo step.";
        c.tags = {"transport", "media"};
        c.result = statusSchema();
        c.examples = {{"Nothing playing", j("{}"), silentStatus(), "engine_running"}};
        c.run = [](const NoArgs&, Context& ctx) -> Result<AuditionStatus> {
            AuditionPlayer& audition = app(ctx).audition();
            audition.stop();
            return audition.status();
        };
        addChecked(registry, std::move(c));
    }();
    [&] {
        Command<NoArgs, AuditionStatus> c("audition.get", Kind::Query);
        c.summary = "Whether an audition plays: path, length, position (seconds).";
        c.tags = {"transport", "media"};
        c.result = statusSchema();
        c.examples = {{"Nothing playing", j("{}"), silentStatus(), "empty"}};
        c.run = [](const NoArgs&, Context& ctx) -> Result<AuditionStatus> {
            return app(ctx).audition().status();
        };
        addChecked(registry, std::move(c));
    }();
}

}  // namespace supple::engine
