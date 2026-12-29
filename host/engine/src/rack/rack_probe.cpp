// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// rack.probe (rack.md#listening): an agent's ears on a patch. An offline render of
// a copy of the session with a listener cabled to each port asked for; each
// recording is described as its signal kind suggests: level and pitch for
// audio, rate and duty for gates, the notes a pitch visits, the range and
// speed of a CV.
#include <algorithm>
#include <cmath>
#include <functional>
#include <set>

#include "app/background_job.h"
#include "commands/command_helpers.h"
#include "playrate/song_clock.h"
#include "rack/rack_align.h"
#include "rack/rack_capture.h"
#include "rack/rack_listeners.h"
#include "rack/rack_pool.h"
#include "render/render_host.h"
#include "supple/engine/app.h"
#include "supple/engine/offline.h"
#include "supple/harmony/harmony.h"
#include "supple/model/follow.h"
#include "supple/model/schemas.h"

namespace supple::engine {

namespace {

using rack_capture::addNotes;
using rack_capture::outputEnd;
using rack_capture::signalName;
namespace sd = script::detail;

struct ProbeArgs {
    std::string rack;
    std::vector<std::string> ports;
    std::optional<double> seconds, fromBeat;
    std::optional<std::string> notes;
};

double rounded(double x, double step = 1e-4) { return std::round(x / step) * step; }

// The key and chord that hold at a running frame of the probe's render (from_beat's window), as
// the session's context track has them. Everything it reads is the project's: the context
// points, the tempo map, the master playrate and from_beat, so the same project and arguments
// name the same notes.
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

// Renders the copy and describes what its listeners heard.
Result<json::Value> listen(const RenderHost& host, const model::Session& copy, Id rack,
                           const std::vector<std::pair<Id, const sd::PortModel*>>& probes,
                           const std::vector<std::string>& names, double seconds, double fromBeat,
                           const JobRun& job) {
    InstancePool pool(
        [&host](const model::PluginRef& ref) {
            return host::requirePlugin(host.catalogue, ref.id, "plugin.unknown");
        },
        host.identity);
    pool.setOverrides(host.overrides);
    OfflineSettings settings;
    settings.startSeconds = copy.timeMap->secondsAt(fromBeat);
    settings.endSeconds = settings.startSeconds + seconds;
    settings.projectDir = host.projectDir;
    settings.modules = host.modules;
    std::vector<std::pair<std::int64_t, double>> clock;  // frame -> song seconds
    settings.songClock = &clock;
    job.follow(settings, "Listening");
    auto rendered = renderOffline(copy, pool, settings);
    if (!rendered) return std::move(rendered).error();
    const double rate = copy.project->sampleRate;
    const double bpm = copy.timeMap->bpmAt(fromBeat);
    // Note names follow the context track at the beat each note is heard at, in the copy
    // (a probe adds modules, cables and notes items, never context points).
    const PlaceAt placeAt = [&copy, &clock, start = settings.startSeconds,
                             rate = copy.project->sampleRate](double frame) {
        return model::songNamePlace(copy,
                                    copy.timeMap->beatAt(songSecondsAt(clock, frame, start, rate)));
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
        ports.push_back(describe(voices, probe->width, *probes[k].second, names[k], rate, seconds,
                                 bpm, placeAt));
    }
    out["ports"] = std::move(ports);
    // As the render has found the plug-ins; one that it could not load was silent.
    std::vector<std::string> warnings;
    const auto costs =
        rackCosts(copy, rack, *host.modules, pool, rate,
                  [](Id, const model::FxInstance&) -> Result<std::optional<std::int64_t>> {
                      return std::optional<std::int64_t>();
                  });
    for (const auto& apart :
         detail::rackLatencies(copy, rack, costs.latencies, host.modules.get(), nullptr, rate)
             .apart)
        warnings.push_back(describeApart(*host.modules, copy, apart, rate));
    warnings.insert(warnings.end(), rendered->warnings.begin(), rendered->warnings.end());
    if (!warnings.empty()) {
        out["warnings"] = json::Value::array();
        for (auto& w : warnings) out["warnings"].push_back(std::move(w));
    }
    return out;
}

}  // namespace

void registerRackProbe(cmd::Registry& registry) {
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
        "(G# or Ab), the default names with none. warnings names where signals that set out "
        "together meet at different times (rack.get's apart). Nothing is changed; playback is not "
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
        auto host = RenderHost::of(e, !copy->fx.empty());
        if (!host) return std::move(host).error();
        auto catalog = std::make_shared<rack::Catalog>(*host->modules);
        catalog->add(detail::probeModuleType());
        host->modules = std::move(catalog);
        return workedOut(ctx, schema::any(),
                         [rack = *rack, host = std::move(*host), copy = std::move(*copy),
                          probes = std::move(probes), ports = a.ports, seconds,
                          fromBeat](const JobRun& job, Context&) {
                             return listen(host, copy, rack, probes, ports, seconds, fromBeat, job);
                         });
    };
    registry.add(std::move(c));
}

}  // namespace supple::engine
