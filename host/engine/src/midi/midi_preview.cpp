// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// One selection, heard on its own channel. A private copy keeps the take,
// lanes, controllers, tempo, routing and other layers of the player's track.
// Its new MIDI source never enters the session, the pool or project history.
#include "midi/midi_preview.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include "commands/command_helpers.h"
#include "commands/owner_args.h"
#include "music/music_voice_file.h"
#include "plugins/fx_presets.h"
#include "render/preview_file.h"
#include "render/render_host.h"
#include "supple/cmd/inline_audio.h"
#include "supple/engine/music.h"
#include "supple/model/clip_window.h"
#include "supple/model/env_curve.h"
#include "supple/model/follow.h"
#include "supple/model/source_mapping.h"
#include "supple/time/timeline.h"

namespace supple::engine::detail {
namespace {
using json::Value;
using Args = MidiPreviewArgs;

struct Work {
    model::Session snapshot;
    RenderTarget target;
    std::vector<host::PluginInfo> catalogue;
    host::HostIdentity identity;
    LoadOverrides overrides;
    OfflineSettings settings;
    double deviceRate = 0;
    std::int64_t auditionFrames = 0;
    std::uint64_t ticket = 0, overridesVersion = 0;
    fs::path previews;
    Value report;
};
struct ResultAudio {
    Value report;
    std::optional<PreparedAudition> playback;
};

struct Passage {
    double first = std::numeric_limits<double>::infinity(), last = 0;
    double next = std::numeric_limits<double>::infinity();
    int pass = 0;
    std::size_t count = 0;
    void add(double from, double to) {
        first = std::min(first, from);
        last = std::max(last, to);
        ++count;
    }
};
Error outside() {
    return Error("midi.preview", "the selection does not sound together in this pass", "/notes",
                 "select notes within the item or clip window, or try another pass");
}

// The requested pass is the one shown in the roll. Otherwise use the
// first normal pass containing the selection. The opening tail is useful
// for a short item, but it can be a tiny fraction of the intended strike.
Result<Passage> itemPass(const model::Session& song, Id id, std::size_t count,
                         std::optional<int> pass) {
    const auto span = model::itemSpan(song, *song.items.find(id));
    constexpr std::size_t limit = 65536;
    const auto heard = model::soundingNotes(song, id, span.startBeat,
                                            song.timeMap->beatAt(span.endSec), limit + 1);
    std::map<int, Passage> passes;
    for (const auto& n : heard) {
        auto& period = passes[n.pass];
        period.pass = n.pass;
        period.add(std::max(span.startBeat, n.songBeat), n.endBeat);
    }
    std::optional<Passage> edge;
    for (auto it = passes.begin(); it != passes.end(); ++it) {
        auto& p = it->second;
        if ((pass && *pass != p.pass) || p.count != count) continue;
        if (auto after = std::next(it); after != passes.end())
            p.next = after->second.first;
        else if (heard.size() > limit)
            break;
        // Two or more notes may already be sounding at the cut. If
        // another pass begins there too, it leaves no isolated window.
        if (p.next <= p.first) continue;
        if (pass || p.pass >= 0) return p;
        edge = p;
    }
    if (heard.size() > limit)
        return Error("midi.preview", "too many repetitions to find this pass", "/pass",
                     "choose an earlier pass or shorten the item");
    if (edge) return *edge;
    return outside();
}

// A clip has no absolute position, so it is launched at project beat 0. The selection is heard
// where each of its notes first begins; one that only sounds held into a pass, in the first pass
// that has them all.
Result<Passage> clipPass(const model::Session& s, const model::Clip& clip, const model::Take& take,
                         const midi::Sequence& seq) {
    const model::ClipWindow window = model::clipWindow(s, clip, take);
    const double lasts = std::min(window.length, clip.length);
    const model::SourceBeatMapping mapping{take.startOffset, take.playrate > 0 ? take.playrate : 1.,
                                           0};
    const auto beat = [&](std::int64_t tick) {
        return mapping.itemBeat(static_cast<double>(tick) / seq.ppq);
    };
    Passage p;
    for (const auto& n : seq.notes) {
        const auto at = window.first(beat(n.start));
        const double end = at ? std::min(*at + beat(n.start + n.length) - beat(n.start), lasts) : 0;
        if (at && end - *at > 1e-9) p.add(*at, end);
    }
    if (p.count == seq.notes.size()) {
        if (lasts + p.first < clip.length) p.next = lasts + p.first;
        return p;
    }
    std::map<int, Passage> passes;
    for (const auto& n : seq.notes)
        window.eachNote(beat(n.start), beat(n.start + n.length),
                        [&](int pass, double from, double to, double) {
                            if (to - from > 1e-9) passes[pass].add(from, to);
                        });
    std::erase_if(passes, [&](const auto& pass) { return pass.second.count != seq.notes.size(); });
    // What the content's end left ringing into the clip only if nothing else has them.
    auto heard = passes.lower_bound(0);
    if (heard == passes.end()) heard = passes.begin();
    if (heard == passes.end()) return outside();
    if (const auto after = std::next(heard); after != passes.end())
        heard->second.next = after->second.first;
    return heard->second;
}

Status captureChain(EngineApp& app, const model::Session& song, model::EditTxn& local,
                    const std::vector<Id>& chain) {
    for (auto id : chain) {
        const auto& original = *song.fx.find(id);
        if (original.offline || model::staysBypassed(song, id)) continue;
        auto effect = original;
        std::shared_ptr<const model::Blob> blob;
        SUPPLE_TRY(captureLiveState(app, id, effect, blob));
        if (blob) local.putBlob(*effect.state, std::move(blob));
        // An old or orphaned automation key may no longer occur in the
        // patch. In that case use the complete stored patch, as offline
        // playback does, and let the renderer warn about the lane.
        if (effect.patch && effect.patch != original.patch &&
            !music_code::restoreKnobBases(app, song, id, original, *effect.patch))
            continue;
        local.put<model::FxInstance>(id, std::move(effect));
    }
    return {};
}

Error windowError(const std::string& field) {
    return Error("midi.preview", "that window contains no part of the preview", "/" + field,
                 "use a range from midi.notes in item or clip beats, with to later than from");
}

// The passage is in song beats. The musician marks beats in the frame
// of midi.notes and the pressure points, even for a later loop pass.
// Intersect with the original preview, including its tail. Only the
// returned audio moves to the new start, never the render itself.
Status window(const model::Session& song, const Args& a, double origin, Passage& span,
              OfflineSettings& settings) {
    auto& end = settings.endSeconds;
    end = song.timeMap->secondsAt(span.last) + a.tail;
    if (std::isfinite(span.next)) end = std::min(end, song.timeMap->secondsAt(span.next));
    if (a.from && a.to && *a.to <= *a.from) return windowError("to");
    if (a.from) {
        const double beat = origin + *a.from;
        if (beat >= song.timeMap->beatAt(end)) return windowError("from");
        span.first = std::max(span.first, beat);
    }
    if (a.to) {
        const double beat = origin + *a.to;
        if (beat <= span.first) return windowError("to");
        if (beat < song.timeMap->beatAt(end)) end = song.timeMap->secondsAt(beat);
    }
    const auto onset = song.timeMap->secondsAt(span.first);
    settings.cueSeconds = onset;
    if (a.from || a.to) {
        const double rate = song.project->sampleRate;
        if (time::samplesAt(end, rate) <= time::samplesAt(onset, rate))
            return windowError(a.to ? "to" : "from");
    }
    if (!(end > onset)) return outside();
    return {};
}

Result<Work> prepare(EngineApp& app, const Args& a) {
    const auto s = app.view();
    auto selection = midiSelection(app, s, a);
    if (!selection) return selection.error();
    auto& picked = *selection;
    const auto track = picked.track;
    const auto& channel = *s.tracks.find(track);
    const auto& take = *s.takes.find(picked.take);
    const auto* clip = s.clips.find(picked.item);
    if (clip && a.pass)
        return Error("midi.preview", "pass is for a looped timeline item", "/pass",
                     "omit pass to launch this clip from its beginning");
    Work w;
    w.target = renderTarget(app);
    auto& cfg = w.settings;
    cfg.track = track;
    cfg.auditionNotes = true;
    cfg.projectDir = app.projectDir();
    cfg.modules = app.modules();
    cfg.threads = 1;
    model::EditTxn local(s, s.version);
    const auto count = picked.sequence.notes.size();
    const auto source = local.create(model::MidiSource{std::move(picked.sequence), false});
    local.modify<model::Take>(picked.take, [&](auto& t) {
        t.source = source;
        t.music.reset();
        t.rackCapture.reset();
    });
    local.modify<model::Track>(track, [](auto& t) { t.mute = false; });
    for (const auto& item : s.items) {
        if (item.value->track == track && item.value->mute != (item.id != picked.item))
            local.modify<model::Item>(item.id, [&](auto& i) { i.mute = item.id != picked.item; });
    }
    if (clip) {
        local.modify<model::Clip>(picked.item, [](auto& c) {
            c.mute = false;
            c.mode = model::ClipMode::Once;
        });
        LaunchLogEntry start;
        start.track = track;
        start.clip = picked.item;
        cfg.launches.push_back(start);
        cfg.launchesInSong = true;
    } else {
        cfg.startSeconds = model::itemSpan(s, *s.items.find(picked.item)).startSec;
    }
    SUPPLE_TRY(captureChain(app, s, local, take.chain));
    SUPPLE_TRY(captureChain(app, s, local, channel.chain));
    auto snapshot = local.commit();
    if (!snapshot) return snapshot.error();
    w.snapshot = std::move(*snapshot);
    auto span = clip ? clipPass(w.snapshot, *clip, take, w.snapshot.midi.find(source)->sequence)
                     : itemPass(w.snapshot, picked.item, count, a.pass);
    if (!span) return span.error();
    SUPPLE_TRY(window(s, a, picked.origin + span->pass * picked.period, *span, cfg));
    // Start at the take's beginning to reproduce earlier controllers,
    // sustain and automation, then discard this lead-in from the result.
    SUPPLE_TRY(checkRenderRange(w.snapshot, cfg));
    double speed = s.project->playrate.rate;
    if (const auto rate = model::activePlayrateEnvelope(s)) {
        speed = model::kMaxPlayrate;
        for (const auto& p : model::effectivePoints(s, *rate)) speed = std::min(speed, p.value);
    }
    if ((cfg.endSeconds - cfg.startSeconds) * s.project->sampleRate / speed > 12000000.)
        return Error("midi.preview",
                     "the preview including earlier controls exceeds 12000000 frames", "/notes",
                     "choose a shorter passage nearer the start of the item");
    auto plugins = app.plugins().catalogue();
    if (!plugins) return plugins.error();
    w.catalogue.assign(plugins->begin(), plugins->end());
    w.identity = app.options().identity;
    w.overrides = app.plugins().overrides();
    w.overridesVersion = app.plugins().overridesVersion();
    w.report = Value::object({{"item", a.item},
                              {"track", track.str()},
                              {"start_beat", span->first},
                              {"notes", static_cast<std::int64_t>(count)},
                              {"changed", static_cast<std::int64_t>(picked.changed)}});
    if (!clip) w.report["pass"] = span->pass;
    if (a.word) w.report["word"] = *a.word;
    if (a.play) {
        if (!app.engine())
            return Error("engine.stopped", "the engine is not running", "/play",
                         "start the audio engine or omit play to render a file");
        w.deviceRate = app.engine()->config().sampleRate;
        w.auditionFrames = app.options().auditionMaxFrames;
        w.ticket = app.audition().reserve();
    } else
        w.previews = app.rendersDir() / "auditions";
    return w;
}

Result<ResultAudio> evaluate(const Work& w, const Args& args,
                             const std::function<bool()>& cancelled = {}) {
    auto rendered = renderSnapshot(w.snapshot, w.settings, w.catalogue, w.identity, w.overrides);
    if (!rendered) return std::move(rendered).error();
    auto& audio = rendered->audio;
    const auto start = rendered->cueFrame;
    if (start < 0 || static_cast<std::uint64_t>(start) >= audio.frames()) {
        if (args.from || args.to) return windowError(args.to ? "to" : "from");
        return outside();
    }
    double peak = 0;
    for (auto& channel : audio.channels) {
        channel.erase(channel.begin(), channel.begin() + start);
        for (const auto v : channel) {
            if (!std::isfinite(v))
                return Error("midi.preview", "non-finite output on this track", "/item",
                             "check the instrument and effects");
            peak = std::max(peak, std::abs(static_cast<double>(v)));
        }
    }
    auto report = w.report;
    report["frames"] = static_cast<std::int64_t>(audio.frames());
    report["seconds"] = audio.seconds();
    report["peak"] = peak;
    report["sample_rate"] = audio.sampleRate;
    if (!rendered->warnings.empty()) {
        report["warnings"] = Value::array();
        for (auto& warning : rendered->warnings) report["warnings"].push_back(std::move(warning));
    }
    if (args.play) {
        auto ready = prepareAudition(std::move(audio), w.deviceRate, w.auditionFrames);
        if (!ready) return ready.error();
        return ResultAudio{std::move(report), std::move(*ready)};
    }
    auto file = writePreviewFile(w.previews, std::move(report), audio, args.preview, cancelled);
    if (!file) return std::move(file).error();
    return ResultAudio{std::move(*file), {}};
}

Result<Value> deliver(EngineApp& app, const Work& w, ResultAudio&& result) {
    if (result.playback) {
        if (w.target.generation != app.projectGeneration() ||
            w.overridesVersion != app.plugins().overridesVersion() ||
            w.target.branch != app.versions().branch() || w.snapshot.version != app.view().version)
            return Error("midi.stale", "the song changed during the audition", "/item",
                         "read the notes again before listening");
        if (!app.audition().current(w.ticket))
            return Error("midi.superseded", "a later audition or Stop took this preview's place",
                         "/play", "play the notes again when ready");
        auto info = app.audition().play(*result.playback, "midi:" + std::to_string(w.ticket));
        if (!info) return info.error();
        result.report["audition"] = info->path;
        result.report["truncated"] = info->truncated;
    }
    return std::move(result.report);
}

Result<Value> preview(const Args& args, Context& ctx) {
    auto& app = ctx.service<EngineApp>();
    if ((args.job || args.play) && args.includeAudio.value_or(false))
        return Error("midi.preview", "only a synchronous file preview has inline audio",
                     "/include_audio", "omit include_audio or omit play and job");
    auto work = prepare(app, args);
    if (!work) return work.error();
    const auto finish = [attach = !args.play && args.includeAudio.value_or(true)](Value& report,
                                                                                  Context& notes) {
        if (!attach) return;
        const fs::path path = report.find("path")->asString();
        cmd::addInlineAudio(report, {&path, 1}, notes);
    };
    if (!args.job && !ctx.canAnswerLater()) {
        auto result = evaluate(*work, args);
        if (!result) return result.error();
        auto report = deliver(app, *work, std::move(*result));
        if (report) finish(*report, ctx);
        return report;
    }
    auto& jobs = ctx.service<cmd::JobManager>();
    auto& bus = ctx.service<cmd::Dispatcher>();
    const bool local = ctx.origin().type == cmd::Origin::Type::Ui && ctx.origin().client == "midi";
    const auto id = jobs.create(local ? cmd::JobManager::Retention::Transient
                                      : cmd::JobManager::Retention::Public);
    auto cancel = jobs.cancellationFlag(id);
    app.startJob([&app, &bus, &jobs, id, args, w = std::move(*work),
                  cancel](StopToken stop) mutable {
        w.settings.cancelFlag = cancel;
        w.settings.stopToken = stop;
        auto result = evaluate(w, args, [&] { return cancel->load() || stop.stop_requested(); });
        if (cancel->load() || stop.stop_requested()) return;
        if (!result) {
            (void)jobs.fail(id, result.error());
            return;
        }
        bus.post(
            "midi.preview.complete",
            [&app, &jobs, id, w = std::move(w), result = std::move(*result)]() mutable -> Status {
                if (jobs.cancelled(id)) return {};
                auto done = deliver(app, w, std::move(result));
                if (!done) return jobs.fail(id, done.error());
                return jobs.complete(id, *done);
            },
            cmd::Dispatcher::PostKind::Edit);
    });
    if (!args.job) return ctx.answerLater({.job = id, .finish = finish});
    return Value::object({{"job", id}});
}
}  // namespace

void registerMidiPreview(cmd::Registry& registry) {
    Command<Args, Value> c("midi.preview", Kind::Action);
    c.summary = "Hear selected notes on their own track, optionally trying a word.";
    c.tags = {"midi", "music"};
    c.description =
        "Hear selected notes through their take and track, with layers, controllers, faders "
        "and automation. Ignores mute gates on that track and incoming MIDI sends. "
        "Omits downstream sends and master processing. A clip "
        "launches once at beat zero. Without pass, tries passes from zero in order, then notes "
        "held over the opening edge if no pass contains the selection. "
        "Limit what you hear with from and to in midi.notes beats. The earlier notes in "
        "the selection and their controllers still play into this window. "
        "Give a word as in midi.edit to try it, or omit word to hear the current turns. "
        "play true uses the running device, otherwise returns a preview file. job true renders "
        "in the background. Returns peak, seconds, frames, changed note count and any warnings.";
    c.args =
        schema::object<Args>("midi_preview_args")
            .field("item", &Args::item, ownerIdArg())
            .field("notes", &Args::notes,
                   schema::arrayOf(schema::integer().min(0))
                       .minItems(1)
                       .maxItems(16384)
                       .doc("Indices from midi.notes, starting at zero."))
            .field("word", &Args::word,
                   schema::string().minLength(1).maxLength(32).doc(
                       "Try a word from midi.words on the selection."))
            .field("fx", &Args::fx,
                   idArg("fx", "Layer defining the word. All matching layers hear the turns."))
            .field("keep_others", &Args::keepOthers,
                   schema::boolean().doc("Keep offsets on vocabulary knobs omitted by this word."))
            .defaultValue(false)
            .field("pass", &Args::pass,
                   schema::integerOf<int>().min(-1).doc(
                       "Loop pass from zero, or -1 for notes held across the opening edge."))
            .field("from", &Args::from,
                   schema::number().doc("Listen from this item or clip beat, as in midi.notes."))
            .field("to", &Args::to,
                   schema::number().doc("Stop before this beat, even during the release."))
            .field("tail_seconds", &Args::tail,
                   schema::number().range(0., 4.).doc(
                       "Release in song seconds, stopping before the next repetition."))
            .defaultValue(.6)
            .field("play", &Args::play)
            .defaultValue(false)
            .field("preview", &Args::preview,
                   schema::boolean().doc("MP3 by default. False returns project-rate float WAV."))
            .defaultValue(true)
            .field("job", &Args::job)
            .defaultValue(false)
            .field("include_audio", &Args::includeAudio,
                   schema::boolean().doc(
                       "Return inline audio. Defaults to true only for synchronous file previews."))
            .build();
    c.errors = {{"midi.preview", "the selected passage cannot be played",
                 "choose a shorter selection inside the item or clip"},
                {"midi.word_merge", "the trial would merge two notes",
                 "keep a different touch or gate on each note"},
                {"midi.stale", "song changed before playback", "reread the notes and try again"}};
    c.examples = {
        {"Hear the first note through the channel and its automation",
         j(R"({"item":"it_1","notes":[0],"preview":false,"include_audio":false})"),
         j(R"({"item":"it_1","track":"tr_1","start_beat":0.0,"pass":0,"notes":1,"changed":0,"frames":"<any>","seconds":"<any>","peak":"<any>","sample_rate":"<any>","path":"<any>","format":"wav","file_sample_rate":"<any>"})"),
         "song_with_env"}};
    c.run = preview;
    addChecked(registry, std::move(c));
}
}  // namespace supple::engine::detail
