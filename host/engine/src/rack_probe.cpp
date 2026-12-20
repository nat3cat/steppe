// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// rack.probe (rack.md §7): an agent's ears on a patch. An offline render of
// a copy of the session with a listener cabled to each port asked for; each
// recording is described as its signal kind suggests: level and pitch for
// audio, rate and duty for gates, the notes a pitch visits, the range and
// speed of a CV.
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <functional>
#include <set>

#include "command_validation.h"
#include "rack_capture.h"
#include "rack_runtime.h"
#include "song_clock.h"
#include "supple/audio/audio_file.h"
#include "supple/base/sha256.h"
#include "supple/engine/app.h"
#include "supple/engine/offline.h"
#include "supple/harmony/harmony.h"
#include "supple/model/follow.h"
#include "supple/model/schemas.h"
#include "supple/music/music.h"
#include "supple/time/timeline.h"

namespace supple::engine {

Result<std::pair<model::MidiSource, double>> notationSource(const model::Session& s,
                                                            const std::string& text, double atBeat);

namespace {

using cmd::Command;
using cmd::Context;
using cmd::Kind;
using model::Id;
namespace sd = script::detail;

json::Value j(std::string_view text) { return json::parse(text).value(); }

struct CaptureArgs {
    std::string rack, track;
    // Notes from pitch and gate (with velocity), or the samples of one port (rack-capture.md).
    std::optional<std::string> pitch, gate, port;
    std::optional<std::string> velocity, notes, name;
    std::optional<double> beats, fromBeat, at, quantize;
    bool async = false, link = false;
};

// Store rendered notes in the edit log so branch replay never renders them again.
struct CaptureCommitArgs {
    Id track;
    model::MidiSource source;
    std::string name;
    double at = 0, beats = 0;
    std::int64_t voices = 0;
    std::vector<std::string> warnings;
    // With link: true (ADR-0156), what the take keeps to render again. Its output_hash is
    // the source's, its fingerprints the snapshot's.
    std::optional<model::RackCapture> link;
};
auto captureCommitSchema() {
    return schema::object<CaptureCommitArgs>("rack_capture_commit_args")
        .field("track", &CaptureCommitArgs::track, model::idSchema())
        .field("source", &CaptureCommitArgs::source, model::schemaOf<model::MidiSource>())
        .field("name", &CaptureCommitArgs::name)
        .field("at", &CaptureCommitArgs::at, schema::number().min(0))
        .field("beats", &CaptureCommitArgs::beats, schema::number().range(.25, 1024))
        .field("voices", &CaptureCommitArgs::voices, schema::integer().range(0, 16))
        .field("warnings", &CaptureCommitArgs::warnings)
        .field("link", &CaptureCommitArgs::link, model::schemaOf<model::RackCapture>())
        .build();
}

// rack.capture with `port` (rack-capture.md): the port's samples as a mono float WAV in the
// project's media folder. The commit stores the written file's reference, so branch replay and
// redo attach the same file and never render again.
struct SignalCommitArgs {
    Id track;
    model::MediaSource media;
    std::string name, signal;
    double at = 0;
    double peak = 0;
    std::vector<std::string> warnings;
    // With link: true (ADR-0156, kind audio), what the take keeps to render again. Its
    // output_hash is the media's file hash, its fingerprints the snapshot's.
    std::optional<model::RackCapture> link;
};
auto signalCommitSchema() {
    return schema::object<SignalCommitArgs>("rack_capture_signal_commit_args")
        .field("track", &SignalCommitArgs::track, model::idSchema())
        .field("media", &SignalCommitArgs::media, model::schemaOf<model::MediaSource>())
        .field("name", &SignalCommitArgs::name)
        .field("signal", &SignalCommitArgs::signal)
        .field("at", &SignalCommitArgs::at, schema::number().min(0))
        .field("peak", &SignalCommitArgs::peak, schema::number().min(0))
        .field("warnings", &SignalCommitArgs::warnings)
        .field("link", &SignalCommitArgs::link, model::schemaOf<model::RackCapture>())
        .build();
}

// The most frames one signal capture writes: what buffer.input reads at once
// (music::kMaterialFrames), which also bounds the render's memory.
constexpr std::int64_t kSignalFrames = music::kMaterialFrames;

const char* signalName(sd::PortModel::Signal signal) {
    static const char* const kinds[] = {"audio", "pitch", "gate", "cv", "unipolar", "phase"};
    return kinds[static_cast<int>(signal)];
}

// Whether an async capture's target changed between its snapshot `s` and now (rack.md §7.3):
// the project or branch, the rack's modules, FX, cables and their automation, the timing map,
// the destination's existence, type and frozen state, and items (with their takes and
// sources) on the destination overlapping [first, last) seconds.
bool captureTargetChanged(EngineApp& e, const model::Session& s, std::uint64_t generation,
                          const std::string& branch, Id rack, Id track, double first, double last) {
    const auto now = e.view();
    bool stale = e.projectGeneration() != generation || e.versions().branch() != branch ||
                 now.racks.find(rack) != s.racks.find(rack) || !now.tracks.find(track) ||
                 now.tracks.find(track)->type != s.tracks.find(track)->type ||
                 now.tracks.find(track)->freeze != s.tracks.find(track)->freeze ||
                 now.project->sampleRate != s.project->sampleRate;
    if (stale) return true;
    // Immutable object identities catch removals, replacements and additions.
    auto same = [](const auto& before, const auto& after, auto selected) {
        for (const auto& entry : before)
            if (selected(entry) && after.find(entry.id) != entry.value.get()) return false;
        for (const auto& entry : after)
            if (selected(entry) && before.find(entry.id) != entry.value.get()) return false;
        return true;
    };
    stale |= !same(s.tempo, now.tempo, [](const auto&) { return true; }) ||
             !same(s.meters, now.meters, [](const auto&) { return true; });
    auto module = [&](Id moduleId) {
        const auto* m = s.modules.find(moduleId);
        if (!m) m = now.modules.find(moduleId);
        return m && m->rack == rack;
    };
    stale |=
        !same(s.modules, now.modules, [&](const auto& entry) { return entry.value->rack == rack; });
    stale |= !same(s.fx, now.fx, [&](const auto& entry) {
        const auto owner = model::moduleOfFx(s, entry.id);
        const auto next = model::moduleOfFx(now, entry.id);
        return (owner && module(*owner)) || (next && module(*next));
    });
    stale |= !same(s.cables, now.cables,
                   [&](const auto& entry) { return module(entry.value->from.object); });
    auto automated = [&](Id envelopeId) {
        for (const auto* state : {&s, &now}) {
            const auto* env = state->envelopes.find(envelopeId);
            if (!env) continue;
            if (module(env->target.object)) return true;
            const auto owner = model::moduleOfFx(*state, env->target.object);
            if (owner && module(*owner)) return true;
        }
        return false;
    };
    stale |=
        !same(s.envelopes, now.envelopes, [&](const auto& entry) { return automated(entry.id); });
    stale |= !same(s.autoItems, now.autoItems,
                   [&](const auto& entry) { return automated(entry.value->envelope); });
    std::set<Id> items, takes, sources;
    auto collect = [&](const model::Session& state) {
        for (const auto& entry : state.items) {
            if (entry.value->track != track) continue;
            const auto span = model::itemSpan(state, *entry.value);
            if (span.startSec >= last || span.endSec <= first) continue;
            items.insert(entry.id);
            for (Id take : entry.value->takes) {
                takes.insert(take);
                if (const auto* value = state.takes.find(take); value && value->source)
                    sources.insert(*value->source);
            }
        }
    };
    collect(s);
    collect(now);
    stale |= !same(s.items, now.items, [&](const auto& entry) { return items.contains(entry.id); });
    stale |= !same(s.takes, now.takes, [&](const auto& entry) { return takes.contains(entry.id); });
    stale |= !same(s.midi, now.midi, [&](const auto& entry) { return sources.contains(entry.id); });
    stale |=
        !same(s.media, now.media, [&](const auto& entry) { return sources.contains(entry.id); });
    return stale;
}

Error captureStale() {
    return Error("rack.capture_stale", "capture target changed during rendering", "/rack",
                 "submit rack.capture again for the current rack, track and position");
}

struct ProbeArgs {
    std::string rack;
    std::vector<std::string> ports;
    std::optional<double> seconds, fromBeat;
    std::optional<std::string> notes;
};

double rounded(double x, double step = 1e-4) { return std::round(x / step) * step; }

// The key and chord that hold at a running frame of the probe's render (from_beat's window), as
// the session's context track has them (ADR-0100). Everything it reads is the project's: the
// context points, the tempo map, the master playrate and from_beat, so the same project and
// arguments name the same notes.
using PlaceAt = std::function<harmony::Place(double frame)>;

// The lowest master playrate the probe's render plays at, never above 1 (above it the render is
// shorter): the project's rate, or the lowest point of the active rate envelope, as
// checkRenderRange reads it. A window of `seconds` song seconds lasts `seconds` over this in
// device time, which is what the listener must be able to hold.
double lowestPlayrate(const model::Session& s) {
    double lowest = s.project->playrate.rate;
    if (const auto envelope = model::activePlayrateEnvelope(s)) {
        lowest = model::kMaxPlayrate;
        for (const auto& point : model::effectivePoints(s, *envelope))
            lowest = std::min(lowest, point.value);
    }
    return std::clamp(lowest, model::kMinPlayrate, 1.0);
}

std::string noteName(int midi, const harmony::Place& place) { return harmony::spell(midi, place); }

std::string fixed(double x, int digits) {
    char buf[48];
    std::snprintf(buf, sizeof buf, "%.*f", digits, x);
    return buf;
}

std::string decibels(double x) {
    return x <= 1e-9 ? "-inf dB" : fixed(20 * std::log10(x), 1) + " dB";
}

// The fundamental of a periodic stretch (YIN's cumulative mean normalised
// difference), 20 Hz .. 5 kHz; none when the signal is not periodic. `centre` gets the
// middle sample of the stretch it read.
std::optional<double> fundamental(const std::vector<double>& x, double rate, std::size_t& centre) {
    const auto maxLag = static_cast<std::size_t>(rate / 20.0);
    const auto minLag = static_cast<std::size_t>(std::max(2.0, rate / 5000.0));
    const std::size_t window = 2048;
    if (x.size() < window + maxLag + 1) return std::nullopt;
    const std::size_t from = (x.size() - window - maxLag) / 2;  // the middle
    centre = from + window / 2;
    std::vector<double> d(maxLag + 1, 0.0);
    for (std::size_t lag = 1; lag <= maxLag; ++lag) {
        double sum = 0;
        for (std::size_t i = 0; i < window; ++i) {
            const double diff = x[from + i] - x[from + i + lag];
            sum += diff * diff;
        }
        d[lag] = sum;
    }
    double running = 0;
    std::vector<double> cmnd(maxLag + 1, 1.0);
    for (std::size_t lag = 1; lag <= maxLag; ++lag) {
        running += d[lag];
        cmnd[lag] = running > 0 ? d[lag] * static_cast<double>(lag) / running : 1.0;
    }
    std::size_t best = 0;
    for (std::size_t lag = minLag; lag < maxLag; ++lag)
        if (cmnd[lag] < 0.15) {
            while (lag + 1 < maxLag && cmnd[lag + 1] < cmnd[lag]) ++lag;
            best = lag;
            break;
        }
    if (best == 0) return std::nullopt;
    // Parabolic interpolation around the dip.
    const double a = cmnd[best - 1], b = cmnd[best], c = cmnd[best + 1];
    const double den = a - 2 * b + c;
    const double shift = std::fabs(den) > 1e-12 ? 0.5 * (a - c) / den : 0.0;
    return rate / (static_cast<double>(best) + shift);
}

// What the port carried. `voices`: its first channels (at least one).
json::Value describe(const std::vector<std::vector<double>>& voices, int width,
                     const sd::PortModel& port, const std::string& end, double rate, double seconds,
                     double bpm, const PlaceAt& placeAt) {
    auto out = json::Value::object({{"port", end}});
    const std::string kind = signalName(port.signal);
    out["signal"] = kind;
    out["channels"] = static_cast<std::int64_t>(std::max(width, 1));
    const std::size_t frames = voices[0].size();
    const double n = std::max<double>(1, static_cast<double>(frames));
    // Audio is heard as the voices' sum; the rest is read per voice.
    std::vector<double> mix(frames, 0.0);
    for (const auto& v : voices)
        for (std::size_t i = 0; i < frames && i < v.size(); ++i) mix[i] += v[i];
    const std::vector<double>& x = port.signal == sd::PortModel::Signal::Audio ? mix : voices[0];
    double peak = 0, sum = 0, squares = 0, lo = 0, hi = 0;
    for (std::size_t i = 0; i < x.size(); ++i) {
        const double v = x[i];
        peak = std::max(peak, std::fabs(v));
        sum += v;
        squares += v * v;
        lo = i ? std::min(lo, v) : v;
        hi = i ? std::max(hi, v) : v;
    }
    const double dc = sum / n, rms = std::sqrt(squares / n);
    out["peak"] = rounded(peak);
    out["rms"] = rounded(rms);
    out["dc"] = rounded(dc);
    out["min"] = rounded(lo);
    out["max"] = rounded(hi);
    const int heard = static_cast<int>(voices.size());
    const std::string poly =
        width <= 1 ? std::string()
        : port.signal == sd::PortModel::Signal::Audio ||
                port.signal == sd::PortModel::Signal::Gate ||
                port.signal == sd::PortModel::Signal::Pitch
            ? " (" +
                  (width > heard ? "the first " + std::to_string(heard) + " of " : std::string()) +
                  std::to_string(width) + " voices)"
            : " (voice 1 of " + std::to_string(width) + ")";
    std::string text;
    if (port.signal == sd::PortModel::Signal::Gate) {
        // Rises (Schmitt 0.5 / 0.25) of every voice; high while any voice is.
        int rises = 0;
        std::vector<bool> on(voices.size(), false);
        std::size_t high = 0;
        for (std::size_t i = 0; i < frames; ++i) {
            bool any = false;
            for (std::size_t c = 0; c < voices.size(); ++c) {
                const double v = voices[c][i];
                if (!on[c] && v >= 0.5) {
                    on[c] = true;
                    ++rises;
                } else if (on[c] && v < 0.25) {
                    on[c] = false;
                }
                any = any || on[c];
            }
            high += any;
        }
        const double duty = static_cast<double>(high) / n, beats = seconds * bpm / 60.0;
        auto g = json::Value::object({{"count", static_cast<std::int64_t>(rises)},
                                      {"per_second", rounded(rises / seconds, 0.01)},
                                      {"per_beat", rounded(rises / beats, 0.01)},
                                      {"duty", rounded(duty, 0.01)}});
        out["gates"] = std::move(g);
        text = rises == 0 ? "gate, never high"
                          : "gate, " + std::to_string(rises) + " in " + fixed(seconds, 2) + " s (" +
                                fixed(rises / beats, 2) + " per beat), high " +
                                fixed(100 * duty, 0) + " % of the time";
    } else if (port.signal == sd::PortModel::Signal::Pitch) {
        // The notes the voices move to, in time order (1 = an octave, 0 = C4).
        std::vector<int> seen;
        std::vector<std::size_t> seenAt;  // the frame each entry of `seen` was added at
        std::set<int> distinct;
        std::vector<int> last(voices.size(), INT32_MIN);
        for (std::size_t i = 0; i < frames; ++i)
            for (std::size_t c = 0; c < voices.size(); ++c) {
                const int note = static_cast<int>(std::lround(60 + 12 * voices[c][i]));
                if (note == last[c]) continue;
                last[c] = note;
                if (!distinct.count(note) || (!seen.empty() && seen.back() != note))
                    if (seen.size() < 64) {
                        seen.push_back(note);
                        seenAt.push_back(i);
                    }
                distinct.insert(note);
            }
        json::Value notes = json::Value::array();
        std::string list;
        for (std::size_t k = 0; k < seen.size(); ++k) {
            // Each entry is named by the key and chord holding when it was reached.
            const std::string name = noteName(seen[k], placeAt(static_cast<double>(seenAt[k])));
            notes.push_back(name);
            if (k < 16) list += (list.empty() ? "" : " ") + name;
        }
        out["notes"] = std::move(notes);
        text = "pitch, " + std::to_string(distinct.size()) + " distinct note" +
               (distinct.size() == 1 ? "" : "s") + ": " + list + (seen.size() > 16 ? " …" : "");
    } else if (peak < 1e-9) {
        text = kind + ", silent";
    } else if (port.signal == sd::PortModel::Signal::Audio) {
        out["peak_db"] = rounded(20 * std::log10(peak), 0.1);
        out["rms_db"] = rounded(rms > 1e-9 ? 20 * std::log10(rms) : -200, 0.1);
        text = "audio, peak " + decibels(peak) + ", rms " + decibels(rms);
        std::size_t centre = 0;
        if (auto f = fundamental(x, rate, centre)) {
            // Named where it was measured: the middle of the stretch the pitch was read from.
            const auto place = placeAt(static_cast<double>(centre));
            const double midi = 69 + 12 * std::log2(*f / 440.0);
            const int note = static_cast<int>(std::lround(midi));
            auto p = json::Value::object({{"hz", rounded(*f, 0.01)},
                                          {"note", noteName(note, place)},
                                          {"cents", rounded(100 * (midi - note), 1)}});
            out["pitch"] = std::move(p);
            text += ", " + fixed(*f, 1) + " Hz (" + noteName(note, place) + " " +
                    (midi >= note ? "+" : "") + fixed(100 * (midi - note), 0) + " ct)";
        } else {
            text += ", not periodic";
        }
        if (std::fabs(dc) > 0.01) text += ", DC " + fixed(dc, 3);
    } else {
        // CV, unipolar, phase: range and how fast it moves.
        const double mid = 0.5 * (lo + hi), span = hi - lo;
        int cycles = 0;
        bool up = false;
        for (double v : x)
            if (span <= 1e-6) {
                break;
            } else if (!up && v >= mid + 0.1 * span) {
                up = true;
                ++cycles;
            } else if (up && v < mid - 0.1 * span) {
                up = false;
            }
        out["rate_hz"] = rounded(cycles / seconds, 0.01);
        text = kind + ", " + fixed(lo, 3) + " to " + fixed(hi, 3) + ", mean " + fixed(dc, 3) +
               (cycles > 1    ? ", about " + fixed(cycles / seconds, 2) + " cycles a second"
                : span > 1e-6 ? ", one sweep"
                              : ", steady");
    }
    out["description"] = text + poly;
    return out;
}

// `text` as an output of a module in `rack`: the end and its port.
Result<std::pair<model::CableEnd, const sd::PortModel*>> outputEnd(EngineApp& e,
                                                                   const model::Session& s, Id rack,
                                                                   const std::string& text,
                                                                   const std::string& path,
                                                                   const char* code) {
    const auto end = model::CableEnd::parse(text);
    const model::RackModule* m = end ? s.modules.find(end->object) : nullptr;
    if (!m || m->rack != rack)
        return Error(code, text + " is not a module of " + rack.str(), path,
                     "rack.get lists its modules");
    const auto* type = e.modules()->find(m->type);
    const int output = type ? type->type->output(end->key) : -1;
    if (output < 0) {
        std::string keys;
        if (type)
            for (int o : type->type->outputs())
                keys += (keys.empty() ? "" : ", ") +
                        type->type->ports()[static_cast<std::size_t>(o)].key;
        return Error(code, text + " is not an output", path,
                     keys.empty() ? "module.describe lists outputs"
                                  : end->object.str() + " has outputs " + keys);
    }
    return std::pair{*end, &type->type->output(output)};
}

// Items on the tracks the rack's Notes modules play, holding `notes`
// (notation) from `fromBeat`: what rack.probe and rack.capture play.
Status addNotes(model::EditTxn& t, const model::Session& s, Id rack, const std::string& notes,
                double fromBeat) {
    auto midi = notationSource(s, notes, fromBeat);
    if (!midi) {
        Error err = std::move(midi).error();
        err.path = "/notes";
        return err;
    }
    std::set<Id> tracks;
    for (const auto& m : s.modules)
        if (m.value->rack == rack && m.value->type == model::kNotesModule)
            tracks.insert(m.value->source.value_or(s.racks.find(rack)->track));
    for (Id track : tracks) {
        const Id source = t.create(midi->first);
        model::Take take;
        take.source = source;
        const Id tk = t.create(take);
        model::Item item;
        item.track = track;
        item.position = fromBeat;
        item.length = std::max(midi->second, 1e-3);
        item.takes = {tk};
        item.activeTake = tk;
        t.create(item);
    }
    return {};
}

// rack.capture with `port` (rack-capture.md): rack_capture::prepareSignal renders the port
// into a pending WAV; the commit attaches it as an item at `at`, linked when asked.
Result<json::Value> captureSignal(const CaptureArgs& a, Context& ctx, const model::Session& s,
                                  Id rack, Id track, double fromBeat, double at, double beats) {
    EngineApp& e = ctx.service<EngineApp>();
    if (a.pitch || a.gate || a.velocity || a.quantize)
        return Error("rack.capture_ports", "port records samples, not notes",
                     a.pitch      ? "/pitch"
                     : a.gate     ? "/gate"
                     : a.velocity ? "/velocity"
                                  : "/quantize",
                     "give port alone for audio or CV, or pitch and gate (no port) for notes");
    rack_capture::SignalSpec spec;
    spec.rack = rack;
    spec.port = *a.port;
    spec.notes = a.notes;
    spec.fromBeat = fromBeat;
    spec.beats = beats;
    OfflineSettings settings;
    auto prepared = rack_capture::prepareSignal(e, s, spec, a.async, settings);
    if (!prepared) return prepared.error();
    auto render = std::move(*prepared);
    // The item's span on the destination, in seconds on the project's sample grid.
    const double rate = s.project->sampleRate;
    const std::int64_t frames =
        time::samplesAt(settings.endSeconds, rate) - time::samplesAt(settings.startSeconds, rate);
    const double placed = static_cast<double>(time::samplesAt(s.timeMap->secondsAt(at), rate));
    const double itemFirst = placed / rate,
                 itemLast = (placed + static_cast<double>(frames)) / rate;
    SUPPLE_TRY(model::checkedBeat(s, s.timeMap->beatAt(itemLast), "/beats"));
    const std::filesystem::path mediaDir = e.mediaDir();
    // On the main thread: the file into the media folder, then one undoable edit.
    auto publish = [&e, modules = settings.modules, s, spec, track, at, link = a.link,
                    name = a.name.value_or(model::rackLabel(s, rack)), mediaDir,
                    &dispatcher = ctx.service<cmd::Dispatcher>(),
                    origin = ctx.origin()](rack_capture::Signal result) -> Result<json::Value> {
        SUPPLE_TRY(rack_capture::publishSignal(result, mediaDir));
        SignalCommitArgs args;
        args.track = track;
        args.media = result.media;
        args.name = name;
        args.signal = result.signal;
        args.at = at;
        args.peak = result.peak;
        args.warnings = result.warnings;
        // A link is fingerprinted against the snapshot the samples were rendered from.
        if (link)
            args.link =
                rack_capture::signalLink(*modules, s, spec, result.media.hash, std::nullopt);
        auto done = dispatcher.transact("rack.capture", origin, [&]() {
            return dispatcher.execute(
                {"rack.capture.signal.commit", signalCommitSchema().encode(args), origin});
        });
        if (done) rack_capture::keepSignal(e, result.file);
        return done;
    };
    if (!a.async) {
        auto rendered = render(settings);
        if (!rendered) return rendered.error();
        return publish(std::move(*rendered));
    }
    auto& jobs = ctx.service<cmd::JobManager>();
    auto& dispatcher = ctx.service<cmd::Dispatcher>();
    const auto job = jobs.create();
    const auto generation = e.projectGeneration();
    const auto branch = e.versions().branch();
    settings.cancelFlag = jobs.cancellationFlag(job);
    settings.progressFlag = jobs.progressFlag(job);
    e.startJob([&e, &jobs, &dispatcher, job, generation, branch, s, rack, track, itemFirst,
                itemLast, mediaDir, settings, render = std::move(render),
                publish = std::move(publish)](StopToken stop) mutable {
        settings.stopToken = stop;
        auto rendered = render(settings);
        if (!rendered) {
            if (!jobs.cancelled(job)) (void)jobs.fail(job, rendered.error());
            return;
        }
        dispatcher.post(
            "rack.capture.complete",
            [&e, &jobs, job, generation, branch, s, rack, track, itemFirst, itemLast, mediaDir,
             rendered = std::move(*rendered), publish = std::move(publish)]() mutable -> Status {
                if (jobs.cancelled(job)) return {};
                if (e.mediaDir() != mediaDir || captureTargetChanged(e, s, generation, branch, rack,
                                                                     track, itemFirst, itemLast))
                    return jobs.fail(job, captureStale());
                auto done = publish(std::move(rendered));
                if (!done) return jobs.fail(job, done.error());
                return jobs.complete(job, std::move(*done));
            },
            cmd::Dispatcher::PostKind::Edit);
    });
    return json::Value::object({{"job", job}});
}

}  // namespace

void registerRackCapture(cmd::Registry& registry);

void registerRackProbe(cmd::Registry& registry) {
    registerRackCapture(registry);
    Command<ProbeArgs, json::Value> c("rack.probe", Kind::Query, cmd::Exposure::McpTool);
    c.summary = "Measure rack audio, pitch, gates, notes and control signals offline.";
    c.mcpHint = "Probe up to eight outputs (e.g. mo_2.pitch) for up to ten seconds.";
    c.description =
        "Renders the project offline from from_beat (default 0) for seconds (default 2, at "
        "most 10) with a listener on each port (\"mo_N.<output key>\", at most 8) and "
        "describes what each carried: audio's peak and rms (dB) and its pitch when periodic "
        "(a poly cable's first 4 voices summed); gates counted over the voices, per beat, "
        "and how long any is high; the notes the voices' pitches visit; a CV's range and "
        "speed (voice 1). notes: notation (as midi.write takes it) the rack's "
        "Notes modules play from from_beat, besides what their tracks hold. A low master "
        "playrate lengthens what the listeners hold (seconds over the rate), and one that "
        "would need more than 512 MiB in all is refused: rack.probe_size. Note names "
        "follow the key and chord of the context track at the beat each note is heard "
        "(G# or Ab), the default names with none. Nothing is changed; playback is not "
        "disturbed.";
    c.tags = {"rack", "modular", "analysis"};
    c.args = schema::object<ProbeArgs>("rack_probe_args")
                 .field("rack", &ProbeArgs::rack,
                        schema::string().pattern("^rk_[0-9]+$", "Rack id").doc("Rack id"))
                 .field("ports", &ProbeArgs::ports,
                        schema::arrayOf(schema::string().pattern("^mo_[0-9]+\\.[a-z][a-z0-9_]*$",
                                                                 "an output port"))
                            .minItems(1)
                            .maxItems(8))
                 .field("seconds", &ProbeArgs::seconds, schema::number().range(0.05, 10))
                 .field("from_beat", &ProbeArgs::fromBeat, schema::number().min(0))
                 .field("notes", &ProbeArgs::notes, schema::string().minLength(1))
                 .build();
    c.errors = {{"rack.unknown", "no such rack", "rack.list"},
                {"rack.port", "not an output of a module in the rack", "rack.get lists them"},
                {"rack.probe_size", "the listeners would hold more than 512 MiB",
                 "shorten seconds or probe fewer ports"}};
    c.examples = {{"Listen to Notes' gate and the VCA while a chord plays",
                   j(R"({"rack": "rk_1", "ports": ["mo_2.gate", "mo_3.out"], "seconds": 1,
               "notes": "voice v; 1: [C4 E4 G4]:h r:h"})"),
                   j(R"({"seconds": 1.0, "from_beat": 0.0, "ports": "<any>"})"), "song_with_rack"}};
    c.run = [](const ProbeArgs& a, Context& ctx) -> Result<json::Value> {
        EngineApp& e = ctx.service<EngineApp>();
        const model::Session s = e.view();
        const auto rack = Id::parse(a.rack);
        if (!rack || !s.racks.contains(*rack))
            return Error("rack.unknown", "no rack " + a.rack, "/rack", "rack.list");
        const double seconds = a.seconds.value_or(2.0), fromBeat = a.fromBeat.value_or(0.0);
        // The listeners hold the render in device time: seconds over the lowest rate.
        const double deviceSeconds = seconds / lowestPlayrate(s) + 0.01;
        const std::size_t bytes =
            detail::probeListenerBytes(a.ports.size(), deviceSeconds, s.project->sampleRate);
        if (bytes > detail::kProbeBudgetBytes)
            return Error("rack.probe_size",
                         "this probe's listeners would hold " + std::to_string(bytes >> 20) +
                             " MiB (" + std::to_string(a.ports.size()) + " ports, " +
                             fixed(deviceSeconds, 1) + " s of device time at " +
                             fixed(s.project->sampleRate, 0) + " Hz); the limit is " +
                             std::to_string(detail::kProbeBudgetBytes >> 20) + " MiB",
                         "/seconds",
                         "shorten seconds or probe fewer ports; a low master playrate "
                         "lengthens what the listeners hold (seconds over the rate)");
        model::EditTxn t(s, s.version + 1);
        std::vector<std::pair<Id, const sd::PortModel*>> probes;
        for (std::size_t k = 0; k < a.ports.size(); ++k) {
            auto end =
                outputEnd(e, s, *rack, a.ports[k], "/ports/" + std::to_string(k), "rack.port");
            if (!end) return std::move(end).error();
            model::RackModule probe;
            probe.rack = *rack;
            probe.type = std::string(detail::kProbeModule);
            probe.version = "1.0.0";
            probe.params = json::Value::object();
            probe.params["seconds"] = deviceSeconds;
            const Id id = t.create(probe);
            t.create(model::Cable{end->first, {id, "in"}, std::nullopt, ""});
            probes.emplace_back(id, end->second);
        }
        if (a.notes) SUPPLE_TRY(addNotes(t, s, *rack, *a.notes, fromBeat));
        auto copy = t.commit();
        if (!copy) return std::move(copy).error();
        InstancePool pool([&e](const model::PluginRef& ref) { return e.findPlugin(ref.id); },
                          e.options().identity);
        pool.setOverrides(e.loadOverrides());
        auto catalog = std::make_shared<rack::Catalog>(*e.modules());
        catalog->add(detail::probeModuleType());
        OfflineSettings settings;
        settings.startSeconds = copy->timeMap->secondsAt(fromBeat);
        settings.endSeconds = settings.startSeconds + seconds;
        settings.projectDir = e.projectDir();
        settings.modules = std::move(catalog);
        std::vector<std::pair<std::int64_t, double>> clock;  // frame -> song seconds
        settings.songClock = &clock;
        auto rendered = renderOffline(*copy, pool, settings);
        if (!rendered) return std::move(rendered).error();
        const double rate = copy->project->sampleRate;
        const double bpm = copy->timeMap->bpmAt(fromBeat);
        // Note names follow the context track at the beat each note is heard at, in the copy
        // (a probe adds modules, cables and notes items, never context points).
        const PlaceAt placeAt = [&copy, &clock, start = settings.startSeconds,
                                 rate = copy->project->sampleRate](double frame) {
            return model::songNamePlace(
                *copy, copy->timeMap->beatAt(songSecondsAt(clock, frame, start, rate)));
        };
        auto out = json::Value::object({{"seconds", seconds}, {"from_beat", fromBeat}});
        json::Value ports = json::Value::array();
        for (std::size_t k = 0; k < probes.size(); ++k) {
            const rack::Instance* in = pool.racks().find(probes[k].first);
            const auto* probe = in ? dynamic_cast<const detail::ProbeModule*>(in->host()) : nullptr;
            if (!probe) return Error("rack.probe", "the probe did not run", "/ports", "");
            std::vector<std::vector<double>> voices;
            const int heard = std::clamp(probe->width, 1, detail::kProbeChannels);
            for (int ch = 0; ch < heard; ++ch) {
                const auto& v = probe->recorded[static_cast<std::size_t>(ch)];
                voices.emplace_back(v.begin(), v.end());
            }
            ports.push_back(describe(voices, probe->width, *probes[k].second, a.ports[k], rate,
                                     seconds, bpm, placeAt));
        }
        out["ports"] = std::move(ports);
        if (!rendered->warnings.empty()) {
            json::Value warnings = json::Value::array();
            for (const auto& w : rendered->warnings) warnings.push_back(w);
            out["warnings"] = std::move(warnings);
        }
        return out;
    };
    registry.add(std::move(c));
}

namespace rack_capture {

Result<Render> prepare(EngineApp& e, const model::Session& s, const Spec& spec, bool snapshot,
                       OfflineSettings& settings) {
    const Id rack = spec.rack;
    if (!s.racks.contains(rack))
        return Error("rack.unknown", "no rack " + rack.str(), "/rack", "rack.list");
    const double start = s.timeMap->secondsAt(spec.fromBeat);
    const double seconds = s.timeMap->secondsAt(spec.fromBeat + spec.beats) - start;
    if (seconds > 600)
        return Error("rack.capture",
                     "the capture lasts " + std::to_string(static_cast<int>(seconds)) + " seconds",
                     "/beats", "capture at most 600 seconds at a time");
    // A copy with the listener cabled in.
    model::EditTxn copyTxn(s, s.version + 1);
    auto pitch = outputEnd(e, s, rack, spec.pitch, "/pitch", "rack.port");
    if (!pitch) return std::move(pitch).error();
    auto gate = outputEnd(e, s, rack, spec.gate, "/gate", "rack.port");
    if (!gate) return std::move(gate).error();
    model::RackModule listener;
    listener.rack = rack;
    listener.type = std::string(detail::kCaptureModule);
    listener.version = "1.0.0";
    listener.params = json::Value::object();
    listener.params["use_velocity"] = spec.velocity ? 1.0 : 0.0;
    const Id id = copyTxn.create(listener);
    copyTxn.create(model::Cable{pitch->first, {id, "pitch"}, std::nullopt, ""});
    copyTxn.create(model::Cable{gate->first, {id, "gate"}, std::nullopt, ""});
    if (spec.velocity) {
        auto velocity = outputEnd(e, s, rack, *spec.velocity, "/velocity", "rack.port");
        if (!velocity) return std::move(velocity).error();
        copyTxn.create(model::Cable{velocity->first, {id, "velocity"}, std::nullopt, ""});
    }
    if (spec.notes) SUPPLE_TRY(addNotes(copyTxn, s, rack, *spec.notes, spec.fromBeat));
    if (spec.silence && s.items.contains(*spec.silence))
        copyTxn.modify<model::Item>(*spec.silence, [](model::Item& item) { item.mute = true; });
    auto copy = copyTxn.commit();
    if (!copy) return std::move(copy).error();
    InstancePool::Resolver resolver;
    if (!snapshot)
        resolver = [&e](const model::PluginRef& ref) { return e.findPlugin(ref.id); };
    else {
        std::vector<host::PluginInfo> catalogue;
        if (!copy->fx.empty()) {
            auto plugins = e.plugins();
            if (!plugins) return plugins.error();
            catalogue.assign(plugins->begin(), plugins->end());
        }
        resolver = [catalogue = std::move(catalogue)](const model::PluginRef& ref) {
            return EngineApp::findPlugin(catalogue, ref.id);
        };
    }
    auto catalog = std::make_shared<rack::Catalog>(*e.modules());
    catalog->add(detail::captureModuleType());
    settings.startSeconds = start;
    settings.endSeconds = start + seconds;
    settings.projectDir = e.projectDir();
    settings.modules = std::move(catalog);
    return Render([copy = std::move(*copy), resolver = std::move(resolver),
                   identity = e.options().identity, overrides = e.loadOverrides(), id, spec,
                   start](const OfflineSettings& renderSettings) -> Result<Notes> {
        const double fromBeat = spec.fromBeat, beats = spec.beats;
        InstancePool pool(resolver, identity);
        pool.setOverrides(overrides);
        // The listener's frames are running frames: under a master playrate they are not
        // song time, so the render says what song position each block plays.
        OfflineSettings withClock = renderSettings;
        std::vector<std::pair<std::int64_t, double>> clock;
        withClock.songClock = &clock;
        auto rendered = renderOffline(copy, pool, withClock);
        if (!rendered) return std::move(rendered).error();
        const rack::Instance* in = pool.racks().find(id);
        const auto* capture = in ? dynamic_cast<const detail::CaptureModule*>(in->host()) : nullptr;
        if (!capture) return Error("rack.capture", "the listener did not run", "/rack", "");
        // Events to notes, in beats from the capture's start.
        const double rate = copy.project->sampleRate;
        midi::Sequence seq;
        const double ppq = seq.ppq;
        auto beatOf = [&](std::int64_t frame) {
            return copy.timeMap->beatAt(
                       songSecondsAt(clock, static_cast<double>(frame), start, rate)) -
                   fromBeat;
        };
        auto snap = [&](double beat) {
            return spec.quantize ? std::round(beat / *spec.quantize) * *spec.quantize : beat;
        };
        struct Open {
            bool on = false;
            double beat = 0;
            int pitch = 60, velocity = 96;
        };
        std::array<Open, detail::kCaptureVoices> open{};
        std::set<int> voices;
        auto close = [&](Open& o, double endBeat) {
            o.on = false;
            const double from = std::max(0.0, snap(o.beat));
            double until = std::min(beats, snap(endBeat));
            if (spec.quantize) until = std::max(until, from + *spec.quantize);
            if (from >= beats || until <= from) return;
            until = std::min(until, beats);
            midi::Note n;
            n.start = std::llround(from * ppq);
            n.length = std::max<std::int64_t>(1, std::llround(until * ppq) - n.start);
            n.pitch = static_cast<std::uint8_t>(o.pitch);
            n.velocity = static_cast<std::uint8_t>(o.velocity);
            seq.notes.push_back(n);
        };
        for (const auto& ev : capture->events) {
            Open& o = open[static_cast<std::size_t>(ev.voice)];
            const double beat = beatOf(ev.frame);
            if (o.on) close(o, beat);
            if (!ev.on) continue;
            o.on = true;
            o.beat = beat;
            o.pitch = rack::host::noteKey(ev.pitch);
            o.velocity = rack::host::noteVelocity(ev.velocity, ev.hasVelocity);
            voices.insert(ev.voice);
        }
        for (Open& o : open)
            if (o.on) close(o, beats);
        seq.length = std::llround(beats * ppq);
        seq.canonicalize();
        Notes result;
        result.sequence = std::move(seq);
        result.voices = static_cast<std::int64_t>(voices.size());
        if (capture->full)
            result.warnings.push_back("more than " + std::to_string(detail::kCaptureEvents) +
                                      " gate changes: the later ones are left out");
        for (const auto& warning : rendered->warnings) result.warnings.push_back(warning);
        return result;
    });
}

void SignalFile::drop() {
    std::error_code ec;
    if (!published.empty()) std::filesystem::remove(published, ec);
    if (!pending.empty()) {
        std::filesystem::remove(pending, ec);
        std::filesystem::remove(pending.parent_path(), ec);  // only when empty
    }
}

Status publishSignal(Signal& signal, const std::filesystem::path& mediaDir) {
    std::error_code ec;
    const auto output = mediaDir / signal.file->pending.filename();
    if (std::filesystem::exists(output, ec))
        return Error("rack.capture_media", "the capture's file name is already in use", "/track",
                     "capture again to reserve a new name");
    std::filesystem::rename(signal.file->pending, output, ec);
    if (ec)
        return Error("rack.capture_media", ec.message(), "/track",
                     "check the media folder's permissions and free space");
    signal.file->published = output;
    return {};
}

void keepSignal(EngineApp& e, const std::shared_ptr<SignalFile>& file) {
    file->kept = true;
    // Joined an outer batch or script: the file goes if that does not commit.
    if (e.inTransaction()) e.onRollback([file] { file->drop(); });
}

Status checkSignalMedia(EngineApp& e, const model::Session& s, const model::MediaSource& media,
                        const std::string& path) {
    const double rate = s.project->sampleRate;
    if (media.sampleRate != rate || media.channels != 1 || media.frames < 1)
        return Error("rack.capture_stale", "the capture's rate no longer matches", path,
                     "submit rack.capture again at the project's rate");
    // The file must be the one the capture wrote (undo/redo and branch replay read it).
    std::filesystem::path file = media.path;
    if (file.is_relative()) file = e.mediaDir() / file;
    auto hash = sha256File(file);
    auto info = hash ? audio::inspect(file) : Result<audio::FileInfo>(hash.error());
    if (!hash || !info || *hash != media.hash || info->truncated || info->frames != media.frames ||
        info->sampleRate != media.sampleRate || info->channels != media.channels)
        return Error("rack.capture_media", "the capture's file is missing or changed", path,
                     "restore " + file.string() + " or capture again");
    return {};
}

// A copy of the project in which a new Out module carries the port into a new channel, whose
// pre-fader output is rendered at unity playrate with the plan's delay compensation, so frame k
// of the file is the port at project frame samplesAt(start) + k. The new channel and Out are
// the copy's alone; the project is not changed until a commit attaches the file.
Result<SignalRender> prepareSignal(EngineApp& e, const model::Session& s, const SignalSpec& spec,
                                   bool snapshot, OfflineSettings& settings) {
    const Id rack = spec.rack;
    if (!s.racks.contains(rack))
        return Error("rack.unknown", "no rack " + rack.str(), "/rack", "rack.list");
    auto port = outputEnd(e, s, rack, spec.port, "/port", "rack.port");
    if (!port) return std::move(port).error();
    const double rate = s.project->sampleRate;
    const double start = s.timeMap->secondsAt(spec.fromBeat);
    const double end = s.timeMap->secondsAt(spec.fromBeat + spec.beats);
    if (end - start > 600)
        return Error(
            "rack.capture",
            "the capture lasts " + std::to_string(static_cast<int>(end - start)) + " seconds",
            "/beats", "capture at most 600 seconds at a time");
    const std::int64_t first = time::samplesAt(start, rate);
    const std::int64_t frames = time::samplesAt(end, rate) - first;
    if (frames < 1)
        return Error("rack.capture", "the capture holds no frames", "/beats",
                     "capture a longer span");
    if (frames > kSignalFrames)
        return Error("rack.capture_size",
                     "the capture would hold " + std::to_string(frames) + " frames at " +
                         fixed(rate, 0) + " Hz; the limit is " + std::to_string(kSignalFrames),
                     "/beats",
                     "capture fewer beats (what buffer.input reads at once), in several parts");

    model::EditTxn copyTxn(s, s.version + 1);
    model::RackModule out;
    out.rack = rack;
    out.type = std::string(model::kOutModule);
    out.version = "1.0.0";
    out.params = json::Value::object();
    const Id outId = copyTxn.create(out);
    copyTxn.create(model::Cable{port->first, {outId, "l"}, std::nullopt, ""});
    model::Track listen;
    listen.name = "capture";
    listen.parent = model::kMaster;
    const Id listenId = copyTxn.create(listen);
    copyTxn.modify<model::Track>(model::kMaster,
                                 [&](model::Track& m) { m.children.push_back(listenId); });
    model::Route route;
    route.from.module = outId;
    route.to.track = listenId;
    const Id routeId = copyTxn.create(route);
    copyTxn.modify<model::Track>(listenId, [&](model::Track& x) { x.record.input = routeId; });
    // Linear summing: the channel's strip adds no console curve to the port's values.
    auto project = copyTxn.project();
    project.consoleEncode = project.consoleDecode = model::ConsoleAlgorithm::None;
    copyTxn.setProject(std::move(project));
    if (spec.notes) SUPPLE_TRY(addNotes(copyTxn, s, rack, *spec.notes, spec.fromBeat));
    // A refresh's own item never plays into the render (ADR-0156).
    if (spec.silence && s.items.contains(*spec.silence))
        copyTxn.modify<model::Item>(*spec.silence, [](model::Item& item) { item.mute = true; });
    auto copy = copyTxn.commit();
    if (!copy) return std::move(copy).error();

    InstancePool::Resolver resolver;
    if (!snapshot)
        resolver = [&e](const model::PluginRef& ref) { return e.findPlugin(ref.id); };
    else {
        std::vector<host::PluginInfo> catalogue;
        if (!copy->fx.empty()) {
            auto plugins = e.plugins();
            if (!plugins) return plugins.error();
            catalogue.assign(plugins->begin(), plugins->end());
        }
        resolver = [catalogue = std::move(catalogue)](const model::PluginRef& ref) {
            return EngineApp::findPlugin(catalogue, ref.id);
        };
    }
    settings.applyMasterPlayrate = false;  // song time: frame k is project frame first + k
    settings.track = listenId;
    settings.tap = model::Tap::PreFader;
    settings.startSeconds = start;
    settings.endSeconds = end;
    settings.projectDir = e.projectDir();
    settings.modules = e.modules();

    static std::atomic<std::uint64_t> serial{0};
    const std::string stem =
        "rack-capture-" +
        std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()) + "-" +
        std::to_string(serial.fetch_add(1));
    const std::filesystem::path mediaDir = e.mediaDir();
    const bool relative = !e.projectDir().empty();  // a first save moves scratch media
    return SignalRender([copy = std::move(*copy), resolver = std::move(resolver),
                         identity = e.options().identity, overrides = e.loadOverrides(), frames,
                         rate, mediaDir, relative, stem, signal = signalName(port->second->signal)](
                            const OfflineSettings& renderSettings) -> Result<Signal> {
        InstancePool pool(resolver, identity);
        pool.setOverrides(overrides);
        auto rendered = renderOffline(copy, pool, renderSettings);
        if (!rendered) return std::move(rendered).error();
        // One channel: the Out's right input is normalled to its left.
        audio::AudioData data;
        data.sampleRate = rate;
        data.channels.assign(1, std::vector<float>(static_cast<std::size_t>(frames), 0.f));
        if (!rendered->audio.channels.empty()) {
            const auto& left = rendered->audio.channels.front();
            std::copy_n(left.begin(), std::min(left.size(), data.channels[0].size()),
                        data.channels[0].begin());
        }
        double peak = 0;
        for (float x : data.channels[0]) {
            if (!std::isfinite(x))
                return Error("rack.capture_signal", "the port carried a non-finite value", "/port",
                             "repair the patch feeding the port, then capture again");
            peak = std::max(peak, static_cast<double>(std::fabs(x)));
        }
        Signal result;
        result.signal = signal;
        result.peak = rounded(peak);
        for (const auto& warning : rendered->warnings) result.warnings.push_back(warning);
        result.file = std::make_shared<SignalFile>();
        const std::string name = stem + ".wav";
        result.file->pending = mediaDir / ".rack-capture-pending" / name;
        std::error_code ec;
        std::filesystem::create_directories(result.file->pending.parent_path(), ec);
        if (ec)
            return Error("rack.capture_media", ec.message(), "/track",
                         "choose a writable project media folder");
        audio::WavOptions wav;
        wav.format = audio::SampleFormat::Float32;
        SUPPLE_TRY(audio::writeWav(result.file->pending, data, wav));
        auto hash = sha256File(result.file->pending);
        if (!hash) return hash.error();
        result.media = {
            relative ? name : (mediaDir / name).string(), *hash, "wav", rate, 1, frames};
        return result;
    });
}

}  // namespace rack_capture

// rack.capture (rack.md §7.3): a rack's notes, printed as a MIDI item.
void registerRackCapture(cmd::Registry& registry) {
    {
        Command<CaptureCommitArgs, json::Value> commit("rack.capture.commit", Kind::Edit,
                                                       cmd::Exposure::Internal);
        commit.summary = "Attach a rack capture's rendered MIDI notes.";
        commit.args = captureCommitSchema();
        commit.run = [](const CaptureCommitArgs& a, Context& ctx) -> Result<json::Value> {
            auto& e = ctx.service<EngineApp>();
            const auto s = e.view();
            const auto* track = s.tracks.find(a.track);
            if (!track || track->type != model::StripType::Channel)
                return Error("rack.capture_stale", "capture destination is unavailable", "/track",
                             "submit rack.capture again onto an existing channel");
            SUPPLE_TRY(model::checkedBeat(s, a.at + a.beats, "/at"));
            model::EditTxn& t = e.txn();
            model::MidiSource src;
            src = a.source;
            src.musicBase.reset();  // a rack capture has no music recipe
            const Id mi = t.create(std::move(src));
            model::Take take;
            take.name = a.name;
            take.source = mi;
            take.rackCapture = a.link;
            const Id tk = t.create(std::move(take));
            model::Item item;
            item.track = a.track;
            model::placeItem(s, item, a.at, a.beats);
            item.takes = {tk};
            item.activeTake = tk;
            const Id it = t.create(std::move(item));
            auto out = json::Value::object(
                {{"item", it.str()},
                 {"take", tk.str()},
                 {"source", mi.str()},
                 {"position", a.at},
                 {"length", a.beats},
                 {"notes", static_cast<std::int64_t>(a.source.sequence.notes.size())},
                 {"voices", a.voices}});
            if (a.link) out["linked"] = true;
            if (!a.warnings.empty()) {
                out["warnings"] = json::Value::array();
                for (const auto& warning : a.warnings) out["warnings"].push_back(warning);
            }
            return out;
        };
        addChecked(registry, std::move(commit));
    }
    {
        Command<SignalCommitArgs, json::Value> commit("rack.capture.signal.commit", Kind::Edit,
                                                      cmd::Exposure::Internal);
        commit.summary = "Attach a rack capture's rendered port samples as an audio item.";
        commit.args = signalCommitSchema();
        commit.run = [](const SignalCommitArgs& a, Context& ctx) -> Result<json::Value> {
            auto& e = ctx.service<EngineApp>();
            const auto s = e.view();
            const auto* track = s.tracks.find(a.track);
            if (!track)
                return Error("rack.capture_stale", "capture destination is unavailable", "/track",
                             "submit rack.capture again onto an existing track");
            SUPPLE_TRY(checkItemTrack(s, a.track, {}, "/track"));
            SUPPLE_TRY(rack_capture::checkSignalMedia(e, s, a.media, "/media"));
            const double rate = s.project->sampleRate;
            const double placed =
                static_cast<double>(time::samplesAt(s.timeMap->secondsAt(a.at), rate));
            const double first = placed / rate;
            const double last = (placed + static_cast<double>(a.media.frames)) / rate;
            SUPPLE_TRY(model::checkedBeat(s, s.timeMap->beatAt(last), "/at"));
            model::EditTxn& t = e.txn();
            const Id src = t.create(a.media);
            model::Take take;
            take.name = a.name;
            take.source = src;
            take.rackCapture = a.link;
            const Id tk = t.create(std::move(take));
            model::Item item;
            item.track = a.track;
            model::placeItemSeconds(s, item, first, last);
            item.takes = {tk};
            item.activeTake = tk;
            const Id it = t.create(std::move(item));
            auto out = json::Value::object({{"item", it.str()},
                                            {"take", tk.str()},
                                            {"source", src.str()},
                                            {"position", a.at},
                                            {"length", s.timeMap->beatAt(last) - a.at},
                                            {"signal", a.signal},
                                            {"frames", a.media.frames},
                                            {"sample_rate", rate},
                                            {"channels", static_cast<std::int64_t>(1)},
                                            {"peak", a.peak}});
            if (a.link) out["linked"] = true;
            if (!a.warnings.empty()) {
                out["warnings"] = json::Value::array();
                for (const auto& warning : a.warnings) out["warnings"].push_back(warning);
            }
            return out;
        };
        addChecked(registry, std::move(commit));
    }

    Command<CaptureArgs, json::Value> c("rack.capture", Kind::Action);
    c.summary = "Record a rack's notes as a MIDI item, or a port's samples as an audio item.";
    c.description =
        "Renders the project offline from from_beat (default 0) for beats (default 16, at most "
        "1024) and writes the notes that the pitch and gate outputs (\"mo_N.<output>\", poly: "
        "a note per voice) play as a MIDI item on track at at (default from_beat): a gate's "
        "rise starts a note at the pitch then (round(60 + 12 x pitch)), its fall ends it. "
        "velocity: an output (0..1) read at each rise; default 96. quantize: a grid in beats "
        "(0.25 = sixteenths) for starts and lengths. Or port (instead of pitch and gate): any "
        "output, audio or CV, recorded sample for sample at the project rate, as heard at "
        "unity playrate (a poly cable's voices summed) into a mono 32-bit float WAV and an "
        "audio item placed on the sample grid, ready for music input and buffer.input; at most "
        "12000000 frames. notes: notation the rack's Notes modules "
        "play, as rack.probe takes it. The rack is not changed; edit the notes with midi.edit, "
        "or play them through any instrument. async:true returns {job}; rendering uses a snapshot, "
        "cancellation leaves the project unchanged, and completion adds one undo step. A changed "
        "rack graph or automation, destination type/frozen state or overlapping items, timing, "
        "or project fails with rack.capture_stale; submit again. Destination fader moves and "
        "unrelated item edits are allowed. Notes MIDI and incoming In routes are snapshotted. "
        "link:true (notes or port) keeps the take linked to the rack: rack.capture.links says "
        "when the rack or what it hears changed (stale) or the notes or samples were edited, "
        "rack.capture.refresh renders it again into the same take in one undo step, and "
        "rack.capture.detach keeps the take and drops the link.";
    c.tags = {"rack", "modular", "midi"};
    c.args = schema::object<CaptureArgs>("rack_capture_args")
                 .field("async", &CaptureArgs::async)
                 .defaultValue(false)
                 .field("link", &CaptureArgs::link,
                        schema::boolean().doc(
                            "Keep the take, MIDI or audio, linked to the rack (ADR-0156)."))
                 .defaultValue(false)
                 .field("rack", &CaptureArgs::rack,
                        schema::string().pattern("^rk_[0-9]+$", "Rack id").doc("Rack id"))
                 .field("pitch", &CaptureArgs::pitch,
                        schema::string().pattern("^mo_[0-9]+\\.[a-z][a-z0-9_]*$", "an output port"))
                 .field("gate", &CaptureArgs::gate,
                        schema::string().pattern("^mo_[0-9]+\\.[a-z][a-z0-9_]*$", "an output port"))
                 .field("port", &CaptureArgs::port,
                        schema::string().pattern("^mo_[0-9]+\\.[a-z][a-z0-9_]*$", "an output port"))
                 .field("velocity", &CaptureArgs::velocity,
                        schema::string().pattern("^mo_[0-9]+\\.[a-z][a-z0-9_]*$", "an output port"))
                 .field("track", &CaptureArgs::track,
                        schema::string().pattern("^tr_[0-9]+$", "Track id").doc("Track id"))
                 .field("beats", &CaptureArgs::beats, schema::number().range(0.25, 1024))
                 .field("from_beat", &CaptureArgs::fromBeat, schema::number().min(0))
                 .field("at", &CaptureArgs::at, schema::number().min(0))
                 .field("quantize", &CaptureArgs::quantize, schema::number().range(1.0 / 64, 4))
                 .field("notes", &CaptureArgs::notes, schema::string().minLength(1))
                 .field("name", &CaptureArgs::name)
                 .build();
    c.errors = {{"rack.unknown", "no such rack", "rack.list"},
                {"rack.port", "not an output of a module in the rack", "rack.get lists them"},
                {"rack.capture", "the render is too long", "capture at most 600 seconds"},
                {"rack.capture_ports", "neither port nor pitch and gate, or both",
                 "give port alone, or pitch and gate"},
                {"rack.capture_size", "a port capture over 12000000 frames",
                 "capture fewer beats, in several parts"},
                {"rack.capture_signal", "the port carried a non-finite value",
                 "repair the patch feeding the port"},
                {"rack.capture_media", "the capture's file could not be written or has changed",
                 "check the media folder, or capture again"},
                {"rack.capture_stale", "capture target changed during rendering",
                 "submit rack.capture again for the current rack, track and position"}};
    c.examples = {{"Print a chord the rack plays to a MIDI item on the second track",
                   j(R"({"rack": "rk_1", "pitch": "mo_2.pitch", "gate": "mo_2.gate",
               "track": "tr_2", "beats": 4, "notes": "voice v; 1: [C4 E4 G4]:h r:h"})"),
                   j(R"({"item": "<any>", "take": "<any>", "source": "<any>", "position": 0.0,
               "length": 4.0, "notes": 3, "voices": 3})"),
                   "song_with_rack_preset"},
                  {"Record the rack's Out signal as an audio item for buffer.input",
                   j(R"({"rack": "rk_1", "port": "mo_2.gate", "track": "tr_2", "beats": 4,
               "notes": "voice v; 1: C4:h r:h"})"),
                   j(R"({"item": "<any>", "take": "<any>", "source": "<any>", "position": 0.0,
               "length": "<any>", "signal": "gate", "frames": "<any>", "sample_rate": "<any>",
               "channels": 1, "peak": 1.0})"),
                   "song_with_rack_preset"}};
    c.run = [](const CaptureArgs& a, Context& ctx) -> Result<json::Value> {
        EngineApp& e = ctx.service<EngineApp>();
        if (a.async && e.inTransaction())
            return Error(
                "batch.not_transactional", "async capture cannot start inside a transaction",
                "/async",
                "run rack.capture with async:true outside the batch or script transaction");
        const model::Session s = e.view();
        const auto rack = Id::parse(a.rack);
        if (!rack || !s.racks.contains(*rack))
            return Error("rack.unknown", "no rack " + a.rack, "/rack", "rack.list");
        const auto track = Id::parse(a.track);
        const model::Track* to = track ? s.tracks.find(*track) : nullptr;
        if (!to) return Error("tr.unknown", "no track " + a.track, "/track", "see track.list");
        SUPPLE_TRY(checkItemTrack(s, *track, {}, "/track"));
        if (!a.port && (!a.pitch || !a.gate))
            return Error("rack.capture_ports", "give port, or pitch and gate",
                         a.pitch ? "/gate" : "/pitch",
                         "pitch and gate write notes; port alone writes an output's samples");
        if (!a.port && to->type == model::StripType::Master)
            return Error("track.strip_type", "a master holds audio items only", "/track",
                         "capture onto a channel");
        const double fromBeat = a.fromBeat.value_or(0.0), at = a.at.value_or(fromBeat);
        const double beats = a.beats.value_or(16.0);
        SUPPLE_TRY(model::checkedBeat(s, at + beats, "/beats"));
        if (a.port) {
            const double start = s.timeMap->secondsAt(fromBeat);
            const double seconds = s.timeMap->secondsAt(fromBeat + beats) - start;
            if (seconds > 600)
                return Error(
                    "rack.capture",
                    "the capture lasts " + std::to_string(static_cast<int>(seconds)) + " seconds",
                    "/beats", "capture at most 600 seconds at a time");
            return captureSignal(a, ctx, s, *rack, *track, fromBeat, at, beats);
        }
        rack_capture::Spec spec;
        spec.rack = *rack;
        spec.pitch = *a.pitch;
        spec.gate = *a.gate;
        spec.velocity = a.velocity;
        spec.notes = a.notes;
        spec.fromBeat = fromBeat;
        spec.beats = beats;
        spec.quantize = a.quantize;
        OfflineSettings settings;
        auto prepared = rack_capture::prepare(e, s, spec, a.async, settings);
        if (!prepared) return prepared.error();
        auto render = std::move(*prepared);
        auto publish = [modules = settings.modules, s, a, spec, rack = *rack, track = *track, at,
                        beats, &dispatcher = ctx.service<cmd::Dispatcher>(),
                        origin = ctx.origin()](rack_capture::Notes result) -> Result<json::Value> {
            CaptureCommitArgs args;
            args.track = track;
            // A link is fingerprinted against the snapshot the notes were rendered from.
            if (a.link)
                args.link = rack_capture::link(*modules, s, spec, result.sequence, std::nullopt);
            args.source.sequence = std::move(result.sequence);
            args.name = a.name.value_or(model::rackLabel(s, rack));
            args.at = at;
            args.beats = beats;
            args.voices = result.voices;
            args.warnings = std::move(result.warnings);
            return dispatcher.transact("rack.capture", origin, [&]() {
                return dispatcher.execute(
                    {"rack.capture.commit", captureCommitSchema().encode(args), origin});
            });
        };
        if (!a.async) {
            auto rendered = render(settings);
            if (!rendered) return rendered.error();
            return publish(std::move(*rendered));
        }
        auto& jobs = ctx.service<cmd::JobManager>();
        auto& dispatcher = ctx.service<cmd::Dispatcher>();
        const auto job = jobs.create();
        const auto generation = e.projectGeneration();
        const auto branch = e.versions().branch();
        settings.cancelFlag = jobs.cancellationFlag(job);
        settings.progressFlag = jobs.progressFlag(job);
        e.startJob([&e, &jobs, &dispatcher, job, generation, branch, s, rack = *rack,
                    track = *track, at, beats, origin = ctx.origin(), settings,
                    render = std::move(render),
                    publish = std::move(publish)](StopToken stop) mutable {
            settings.stopToken = stop;
            auto rendered = render(settings);
            if (!rendered) {
                if (!jobs.cancelled(job)) (void)jobs.fail(job, rendered.error());
                return;
            }
            dispatcher.post(
                "rack.capture.complete",
                [&e, &jobs, job, generation, branch, s, rack, track, at, beats, origin,
                 rendered = std::move(*rendered),
                 publish = std::move(publish)]() mutable -> Status {
                    if (jobs.cancelled(job)) return {};
                    if (captureTargetChanged(e, s, generation, branch, rack, track,
                                             s.timeMap->secondsAt(at),
                                             s.timeMap->secondsAt(at + beats)) ||
                        !model::checkedBeat(e.view(), at + beats, "/at"))
                        return jobs.fail(job, captureStale());
                    auto done = publish(std::move(rendered));
                    if (!done) return jobs.fail(job, done.error());
                    return jobs.complete(job, std::move(*done));
                },
                cmd::Dispatcher::PostKind::Edit);
        });
        return json::Value::object({{"job", job}});
    };
    addChecked(registry, std::move(c));
}

}  // namespace supple::engine
