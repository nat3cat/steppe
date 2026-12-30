// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// item.export: an item's raw material to a file of the caller's choosing (the
// item menu's Export…). Audio: the active take's source samples over the span
// the item reads, unprocessed, as WAV. MIDI: what the item plays, as a
// Standard MIDI File. Reads the session; changes nothing in it.
#include <algorithm>
#include <cmath>

#include "app/background_job.h"
#include "commands/command_helpers.h"
#include "commands/owner_args.h"
#include "disk/disk_room.h"
#include "launcher/clip_conversion.h"
#include "midi/heard_midi.h"
#include "project/media_files.h"
#include "supple/audio/audio_file.h"
#include "supple/audio/audio_store.h"
#include "supple/base/ascii.h"
#include "supple/base/files.h"
#include "supple/engine/app.h"
#include "supple/engine/media_cache.h"
#include "supple/midi/midi.h"
#include "supple/model/active_take.h"
#include "supple/model/audio_warp.h"
#include "supple/model/follow.h"

namespace supple::engine {
namespace {
namespace fs = std::filesystem;
using model::Id;

struct ExportArgs {
    std::string item, path;
    bool job = false;
};
struct ExportResult {
    std::optional<std::string> job, status, path, format, sampleFormat;
    std::optional<double> sampleRate;
    std::optional<std::int64_t> channels, frames, notes, ignoredTurns;
};

// The file to write: relative paths resolve against the work directory, no
// extension gets the kind's own, another one is refused.
Result<fs::path> target(const EngineApp& app, const model::Session& s, const std::string& text,
                        bool midi) {
    if (text.empty())
        return Error("item.export_path", "no file to write", "/path",
                     std::string("give a file path ending in ") + (midi ? ".mid" : ".wav"));
    fs::path path = app.resolve(fs::path(text));
    const std::string ext = ascii::lower(path.extension().string());
    if (ext.empty())
        path += midi ? ".mid" : ".wav";
    else if (midi ? ext != ".mid" && ext != ".midi" : ext != ".wav")
        return Error("item.export_extension",
                     std::string(midi ? "a MIDI item exports a MIDI file, not "
                                      : "an audio item "
                                        "exports a WAV "
                                        "file, not ") +
                         ext,
                     "/path", midi ? "end the path in .mid" : "end the path in .wav");
    // Never over the project's own media (the item's source among them).
    std::error_code ec;
    if (fs::exists(path, ec))
        for (const auto& e : s.media)
            if (fs::equivalent(path, detail::mediaFile(s, *e.value, app.projectDir()), ec))
                return Error("item.export_path", "the file is the project's media " + e.id.str(),
                             "/path", "choose another file name");
    if (path.has_parent_path()) fs::create_directories(path.parent_path(), ec);
    return path;
}

// The part of its source an item covers, and the file it goes to.
struct AudioExport {
    fs::path source, path;
    double rate = 0;
    std::int64_t channels = 0, first = 0, frames = 0;  // of the source, at its own rate
    std::int64_t pass = 0;  // after so many of them it is back at the first (0: never)
    bool loop = false;
    audio::WavOptions options;
};

Error unreadable(const fs::path& source, const Error& e) {
    return Error("item.export_source", e.message, "/item",
                 "restore or relink the source file " + source.string());
}

// What the item plays of a source: outside it silence, or, looping, the source
// again. `from` is the source's frame that `source` starts at.
class Covered final : public FrameSource {
  public:
    using Watch = std::function<Status(std::int64_t frames)>;
    Covered(const AudioExport& plan, FrameSource& source, std::int64_t from, Watch watch)
        : plan_(plan), source_(source), from_(from), watch_(std::move(watch)) {}
    double sampleRate() const override { return plan_.rate; }
    std::size_t channels() const override { return static_cast<std::size_t>(plan_.channels); }
    std::int64_t frames() const override { return plan_.frames; }
    Status read(std::int64_t first, std::size_t count, float* const* out) override {
        SUPPLE_TRY(watch_(first));
        const std::int64_t available = source_.frames();
        std::vector<float*> to(out, out + channels());
        auto left = static_cast<std::int64_t>(count);
        std::int64_t in = plan_.pass > 0 ? first % plan_.pass : first;
        std::int64_t at = plan_.first + in - from_;
        if (plan_.loop && available > 0) at = ((at % available) + available) % available;
        while (left > 0) {
            const bool inside = at >= 0 && at < available;
            const std::int64_t run = std::min({left,
                                               inside   ? available - at
                                               : at < 0 ? -at
                                                        : left,
                                               plan_.pass > 0 ? plan_.pass - in : left});
            if (!inside)
                for (float* channel : to) std::fill_n(channel, run, 0.f);
            else if (auto got = source_.read(at, static_cast<std::size_t>(run), to.data()); !got)
                return unreadable(plan_.source, got.error());
            for (float*& channel : to) channel += run;
            left -= run;
            at += run;
            in += run;
            if (in == plan_.pass) {
                in = 0;
                at = plan_.first - from_;
            }
            if (plan_.loop && available > 0 && at == available) at = 0;
        }
        return {};
    }

  private:
    const AudioExport& plan_;
    FrameSource& source_;
    std::int64_t from_;
    Watch watch_;
};

// Frames [first, end) of what is written to it, kept.
class Window final : public FrameSink {
  public:
    Window(audio::AudioStore& to, std::int64_t first, std::int64_t end)
        : to_(to), first_(first), end_(end) {}
    bool full() const { return at_ >= end_; }
    Status begin(double sampleRate, std::size_t channels, std::int64_t) override {
        return to_.begin(sampleRate, channels, end_ - first_);
    }
    Status write(const float* const* in, std::size_t count) override {
        const std::int64_t from = std::max(first_ - at_, std::int64_t{0});
        const std::int64_t to = std::min(end_ - at_, static_cast<std::int64_t>(count));
        at_ += static_cast<std::int64_t>(count);
        if (from >= to) return {};
        std::vector<const float*> run(in, in + to_.channels());
        for (const float*& channel : run) channel += from;
        return to_.write(run.data(), static_cast<std::size_t>(to - from));
    }

  private:
    audio::AudioStore& to_;
    std::int64_t first_, end_, at_ = 0;
};

// `passes`: those of a clip that repeats a part of its content, which `take` begins with; `it` is
// as long as all of them.
Result<AudioExport> planAudio(const EngineApp& app, const model::Session& s, const model::Item& it,
                              const model::Take& take, const std::string& file,
                              const std::vector<ClipPass>& passes = {}) {
    const model::MediaSource* md = s.media.find(*take.source);
    if (!md)
        return Error("item.export_source", "the take's media is missing from the project", "/item",
                     "relink the item's source or choose another take");
    auto path = target(app, s, file, false);
    if (!path) return path.error();
    AudioExport plan;
    plan.path = std::move(*path);
    plan.source = detail::mediaFile(s, *md, app.projectDir());
    auto info = audio::inspect(plan.source);
    if (!info) return unreadable(plan.source, info.error());
    // The source span the item reads, in source seconds: a warp map's
    // positions at the item's ends (running on through the passes of a loop),
    // else the take's offset and the source time its rate (and an unpreserved
    // pitch) passes over the item's length. Raw source samples are written: the rate,
    // pitch and warp themselves are not applied.
    const model::ItemSpan span = model::itemSpan(s, it);
    const double length = span.endSec - span.startSec;
    plan.rate = info->sampleRate;
    const auto frameAt = [&](double seconds) {
        const double at =
            model::activeWarp(take)
                ? model::AudioWarpMap(take, model::loopSeconds(s, it, take)).sourceAt(seconds)
                : take.startOffset + seconds * variantOf(take).speed();
        return time::samplesAt(at, plan.rate);
    };
    plan.first = frameAt(0);
    if (passes.size() > 1) {
        plan.pass = frameAt(passes.front().length) - plan.first;
        plan.frames = static_cast<std::int64_t>(passes.size() - 1) * plan.pass +
                      frameAt(passes.back().length) - plan.first;
    } else {
        plan.frames = frameAt(length) - plan.first;
    }
    plan.channels = static_cast<std::int64_t>(info->channels);
    plan.loop = it.loop;
    if (plan.frames <= 0 || plan.channels == 0 || (passes.size() > 1 && plan.pass <= 0))
        return Error("item.export_empty", "the item covers no source audio", "/item",
                     "lengthen the item or move its source offset onto the audio");
    // A 16- or 24-bit PCM WAV stays so (exact: no dither); anything else is float.
    plan.options.dither = false;
    plan.options.format = audio::SampleFormat::Float32;
    if (info->container == audio::Container::Wav && !info->floatSamples &&
        (info->bitsPerSample == 16 || info->bitsPerSample == 24))
        plan.options.format =
            info->bitsPerSample == 16 ? audio::SampleFormat::Pcm16 : audio::SampleFormat::Pcm24;
    const int bytes = plan.options.format == audio::SampleFormat::Pcm16   ? 2
                      : plan.options.format == audio::SampleFormat::Pcm24 ? 3
                                                                          : 4;
    const double size =
        static_cast<double>(plan.frames) * static_cast<double>(plan.channels) * bytes;
    if (const auto lacks = shortOfRoom(plan.path.parent_path(), size))
        return Error("item.export_space", "the export " + *lacks, "/path",
                     "free some disk space, choose another disk or shorten the item (a long loop "
                     "repeats its source in the file)");
    return plan;
}

// Any thread. Writes the file a run at a time.
Result<ExportResult> writeAudio(const AudioExport& plan, const JobRun& run) {
    const auto cancelled = [&run] { return run.cancelled(); };
    // Where the frames of the format have one size they are read in place. Else
    // the file is decoded from its start: a looping item goes round the whole of
    // it, any other needs no more than it covers.
    audio::AudioStore decoded = MediaCache::scratch();
    std::unique_ptr<FrameSource> file;
    FrameSource* source = nullptr;
    std::int64_t from = 0;
    if (const auto reader = audio::FrameReader::open(plan.source);
        plan.loop || reader || reader.error().code != "audio.sequential") {
        auto opened = audio::openAudio(plan.source, MediaCache::scratch(), cancelled);
        if (!opened) return unreadable(plan.source, opened.error());
        file = std::move(*opened);
        source = file.get();
    } else {
        from = std::max<std::int64_t>(0, plan.first);
        const std::int64_t covers = plan.pass > 0 ? plan.pass : plan.frames;
        Window window(decoded, from, std::max(from, plan.first + covers));
        auto made =
            audio::decodeTo(window, plan.source, [&] { return window.full() || cancelled(); });
        if (!made && !(window.full() && !cancelled())) return unreadable(plan.source, made.error());
        source = &decoded;
    }
    Covered covered(plan, *source, from, [&](std::int64_t frames) -> Status {
        if (cancelled()) return Error("job.cancelled", "the export was cancelled");
        run.progress(static_cast<double>(frames) / static_cast<double>(plan.frames), "Exporting");
        return {};
    });
    if (auto written = audio::writeWav(plan.path, covered, plan.options); !written) {
        Error e = written.error();
        if (e.code == "item.export_source") return e;
        e.path = "/path";
        if (e.hint.empty()) e.hint = "choose a writable folder with free space";
        return e;
    }
    ExportResult result;
    result.path = plan.path.string();
    result.format = "wav";
    result.sampleFormat = plan.options.format == audio::SampleFormat::Pcm16   ? "pcm16"
                          : plan.options.format == audio::SampleFormat::Pcm24 ? "pcm24"
                                                                              : "float32";
    result.sampleRate = plan.rate;
    result.channels = plan.channels;
    result.frames = plan.frames;
    return result;
}

Result<ExportResult> exportMidi(const EngineApp& app, const model::Session& s,
                                const model::Item& it, const model::Take& take,
                                const std::string& file,
                                std::optional<model::Id> itemId = std::nullopt,
                                const std::vector<ClipPass>& passes = {}) {
    const model::MidiSource* src = s.midi.find(*take.source);
    if (!src)
        return Error("item.export_source", "the take's MIDI is missing from the project", "/item",
                     "choose another take");
    auto path = target(app, s, file, true);
    if (!path) return path.error();
    const midi::Sequence& seq = src->sequence;
    midi::Sequence out;
    out.ppq = seq.ppq > 0 ? seq.ppq : 960;
    if (passes.size() > 1) {
        std::vector<detail::PlayedControl> controls;
        for (const ClipPass& pass : passes) {
            model::Item part = it;
            model::placeItem(s, part, 0, pass.length);
            detail::heardMidi(s, part, take, seq, pass.at, out, nullptr, &controls);
        }
        detail::writeControls(std::move(controls), out);
    } else {
        detail::heardMidi(s, it, take, seq, 0, out);
    }
    const model::ItemSpan span = model::itemSpan(s, it);
    // What a following take sounds as, not the pitches it stores (ADR-0098): the heard notes of
    // `soundingNotes`, each at its place, so the file plays as the item does.
    if (itemId && take.follow != model::ClipFollow::None) {
        out.notes = model::soundingNoteList(s, *itemId, out.ppq);
        model::followPressures(out.controls, model::soundingNotes(s, *itemId, -1e18, 1e18),
                               span.startBeat, out.ppq);
    }
    const double beats = s.timeMap->beatAt(span.endSec) - span.startBeat;
    out.length = std::max<std::int64_t>(0, std::llround(beats * out.ppq));
    const auto ignored = out.clearTurns();
    out.canonicalize();
    const time::TimeMap& tm = *s.timeMap;
    const auto meter = tm.meterAt(tm.barBeat(span.startBeat).bar);
    auto bytes = midi::writeSmf(out, {{0, midi::Meter{meter.numerator, meter.denominator}}},
                                {{0, tm.bpmAt(span.startBeat)}});
    if (!bytes) {
        Error e = bytes.error();
        e.path = "/item";
        return e;
    }
    if (auto written = writeFileAtomic(*path, *bytes); !written) {
        Error e = written.error();
        e.path = "/path";
        if (e.hint.empty()) e.hint = "choose a writable folder";
        return e;
    }
    ExportResult result;
    result.path = path->string();
    result.format = "mid";
    if (ignored) result.ignoredTurns = static_cast<std::int64_t>(ignored);
    result.notes = static_cast<std::int64_t>(out.notes.size());
    return result;
}
schema::Schema<ExportResult> resultSchema() {
    return schema::object<ExportResult>("item_export_result")
        .field("job", &ExportResult::job)
        .field("status", &ExportResult::status)
        .field("path", &ExportResult::path)
        .field("format", &ExportResult::format)
        .field("sample_format", &ExportResult::sampleFormat)
        .field("sample_rate", &ExportResult::sampleRate)
        .field("channels", &ExportResult::channels)
        .field("frames", &ExportResult::frames)
        .field("notes", &ExportResult::notes)
        .field("ignored_turns", &ExportResult::ignoredTurns,
               schema::integer().doc("Notes with instrument knob turns that MIDI files "
                                     "cannot store. Render audio to keep their sound."))
        .build();
}

// `make(const JobRun&)`, a Result<ExportResult>: now, or on a worker.
template <class Make>
Result<ExportResult> exported(cmd::Context& ctx, bool job, Make make) {
    if (!job)
        return workedOut(ctx, resultSchema(),
                         [make = std::move(make)](const JobRun& run, auto&) { return make(run); });
    ExportResult result;
    result.job = startJob(ctx, [make = std::move(make)](const JobRun& run) -> Result<json::Value> {
        auto made = make(run);
        if (!made) return std::move(made).error();
        return resultSchema().encode(*made);
    });
    result.status = "running";
    return result;
}

Result<ExportResult> itemExport(const ExportArgs& a, cmd::Context& ctx) {
    auto& app = ctx.service<EngineApp>();
    const model::Session s = app.view();
    const auto id = Id::parse(a.item);
    const auto audio = [&](const model::Item& item, const model::Take& take,
                           const std::vector<ClipPass>& passes = {}) -> Result<ExportResult> {
        auto plan = planAudio(app, s, item, take, a.path, passes);
        if (!plan) return std::move(plan).error();
        return exported(ctx, a.job, [plan = std::move(*plan)](const JobRun& run) {
            return writeAudio(plan, run);
        });
    };
    // MIDI is written at once: its job has only the answer to give.
    const auto midi = [&](const model::Item& item, const model::Take& take,
                          std::optional<Id> itemId = {},
                          const std::vector<ClipPass>& passes = {}) -> Result<ExportResult> {
        auto made = exportMidi(app, s, item, take, a.path, itemId, passes);
        if (!made) return made;
        return exported(ctx, a.job, [made = std::move(*made)](const JobRun&) {
            return Result<ExportResult>(made);
        });
    };
    // A clip exports as the items it would make at the project's start: one period, its loop as an
    // item loops or pass by pass.
    if (const model::Clip* clip =
            id && id->kind == model::Kind::Clip ? s.clips.find(*id) : nullptr) {
        const model::Take* take = model::activeTake(s, clip);
        if (!take || !take->source)
            return Error("item.export_empty", a.item + " has no material to export", "/item",
                         "pick a take with material (take.activate) or write into the clip");
        auto shaped = itemFromClip(s, *clip, *take, clip->track, 0, "/item", {});
        if (!shaped) return std::move(shaped).error();
        const auto passes = clipPasses(model::clipWindow(s, *clip, *take));
        const double lasts = passes.back().at + passes.back().length;
        if (lasts < clip->length - 1e-9 * std::max(1.0, clip->length))
            return tooManyPasses(a.item, "/item");
        model::Take played = *take;
        playFrom(played, passes.front().from);
        return take->source->kind == model::Kind::Midi ? midi(shaped->item, played, {}, passes)
                                                       : audio(shaped->item, played, passes);
    }
    if (auto item = existing<model::Item>(s, a.item, "/item"); !item)
        return std::move(item).error();
    const model::Item* it = s.items.find(*id);
    const model::Take* take = model::activeTake(s, it);
    if (!take || !take->source)
        return Error("item.export_empty", a.item + " has no material to export", "/item",
                     "pick a take with material (take.activate) or record into the item");
    return take->source->kind == model::Kind::Midi ? midi(*it, *take, *id) : audio(*it, *take);
}

}  // namespace

void registerExportCommands(cmd::Registry& registry) {
    cmd::Command<ExportArgs, ExportResult> c("item.export", cmd::Kind::Action);
    c.summary = "Write an item's raw audio (WAV) or its MIDI (SMF) to a file.";
    c.description =
        "Exports the active take over the part the item covers (trims and splits respected). "
        "Audio: the source's own samples, rate and channels, from the source position at the "
        "item's start to the one at its end (playrate, unpreserved pitch and stretch markers "
        "decide that span but are not applied; a looping item repeats its source as heard; "
        "outside the source is silence). No gain, fades, pan, channel mode, FX "
        "or track processing. 16/24-bit PCM WAV sources keep their format; others are 32-bit "
        "float. MIDI: what the item plays (loops unrolled, notes ending by its end) from 0, at "
        "the source PPQ, with the tempo and meter at the item's start. Relative paths resolve "
        "against the work directory; a missing extension is added; existing files are replaced, "
        "the project's media never. A clip exports as the items it would make at the start: one "
        "period, with its loop as often as it repeats in that. With job:true a long file is "
        "written in the "
        "background: the answer is {job, status}, and job.get returns the rest.";
    c.tags = {"item", "export"};
    c.args = schema::object<ExportArgs>("item_export_args")
                 .field("item", &ExportArgs::item, ownerIdArg())
                 .field("path", &ExportArgs::path)
                 .field("job", &ExportArgs::job)
                 .defaultValue(false)
                 .build();
    c.result = resultSchema();
    c.errors = {
        {"item.unknown", "no such item",
         "use an item id from session.describe (items are listed under their tracks)"},
        {"item.export_empty", "an empty take, or no source audio under the item",
         "pick a take with material (take.activate) or move the item onto its audio"},
        {"item.export_source", "the source file cannot be read", "restore or relink the source"},
        {"clip.passes", "a clip repeats a part of its content more often than there may be items",
         "give it a longer loop, or a shorter length, with clip.set"},
        {"item.export_path", "no path, or it names the project's media", "choose another file"},
        {"item.export_extension", "the extension does not match the item's kind",
         "use .wav for audio items and .mid for MIDI items"},
        {"item.export_space", "the disk has no room for the file",
         "free some disk space, or shorten the item (a long loop repeats its source)"}};
    c.examples = {
        {"The right half of a split item: one second of its source",
         *json::parse(R"({"item":"it_2","path":"right-half.wav"})"),
         *json::parse(
             R"({"path":"<any>","format":"wav","sample_format":"float32","sample_rate":48000.0,"channels":2,"frames":48000})"),
         "song_split_audio"},
        {"A MIDI item as a Standard MIDI File", *json::parse(R"({"item":"it_1","path":"bass"})"),
         *json::parse(R"({"path":"<any>","format":"mid","notes":2})"), "song_with_item"}};
    c.run = itemExport;
    registry.add(std::move(c));
}
}  // namespace supple::engine
