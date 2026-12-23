// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "dsp_test.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <complex>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <iterator>
#include <memory>
#include <set>
#include <utility>

#include "artifact_name.h"
#include "fresh_instance.h"
#include "measure.h"
#include "script_store.h"
#include "supple/dsp/dsp.h"
#include "supple/host/instance.h"
#include "supple/params/params.h"

namespace supple::dsp_commands::test {
namespace fs = std::filesystem;

namespace {
Result<std::pair<std::int64_t, std::int64_t>> timeSpan(double start, double length, double seconds,
                                                       double rate, const std::string& path,
                                                       const std::string& code) {
    if (!(start >= 0.0 && start < seconds))
        return Error(code, "start lies outside the musical render", path + "/start_s",
                     "use a start in [0, seconds)");
    if (!(length > 0.0 && start + length <= seconds))
        return Error(code, "length lies outside the musical render", path + "/length_s",
                     "use a positive length ending at or before seconds");
    const auto begin = std::llround(start * rate), end = std::llround((start + length) * rate);
    if (end <= begin)
        return Error(code, "span rounds to zero samples", path + "/length_s",
                     "use a length of at least one sample at the render rate");
    return std::pair<std::int64_t, std::int64_t>{begin, end};
}

Result<std::vector<sandbox::TimedEvent>> automationEvents(host::Instance& instance,
                                                          const TestArgs& a, double rate) {
    std::vector<sandbox::TimedEvent> out;
    if (!a.automation) return out;
    if (!instance.info().semantic)
        return Error("dsp.automation", "automation needs physical parameter definitions",
                     "/automation", "choose a plugin with the semantic-params extension");
    auto schema = instance.semanticSchema();
    if (!schema) return std::move(schema).error().at("/automation");
    const auto* entries = schema->find("params");
    const auto live = instance.params();
    for (std::size_t i = 0; i < a.automation->size(); ++i) {
        const auto& point = (*a.automation)[i];
        const std::string path = "/automation/" + std::to_string(i);
        const auto* entry = entries && entries->isObject() ? entries->find(point.param) : nullptr;
        if (!entry)
            return Error("dsp.automation", "unknown parameter " + point.param, path + "/param",
                         "choose a parameter key from the plugin's semantic schema");
        auto described = params::fromDescription(point.param, *entry);
        if (!described) return std::move(described).error().at(path + "/param");
        const auto& spec = (*described)->spec;
        const auto hostParam =
            std::find_if(live.begin(), live.end(), [&](const auto& p) { return p.id == spec.id; });
        const auto* active = entry->find("active");
        if ((active && active->isBool() && !active->asBool()) || (spec.flags & params::kReadonly) ||
            !(spec.flags & params::kAutomatable) || hostParam == live.end() ||
            (hostParam->flags & CLAP_PARAM_IS_READONLY) ||
            !(hostParam->flags & CLAP_PARAM_IS_AUTOMATABLE))
            return Error("dsp.automation", "parameter is not available for automation",
                         path + "/param", "choose an active, writable, automatable parameter");
        auto physical = params::fromJson(spec, point.value);
        if (!physical) return std::move(physical).error().at(path + "/value");
        if (!(point.atS >= 0.0 && point.atS < a.seconds) ||
            std::llround(point.atS * rate) >= std::llround(a.seconds * rate))
            return Error("dsp.automation", "event lies outside the musical render", path + "/at_s",
                         "place the event at a sample before seconds");
        sandbox::TimedEvent e;
        e.sample = std::llround(point.atS * rate);
        e.event.kind = host::Event::Kind::Param;
        e.event.paramId = spec.id;
        e.event.value = params::toClap(spec, *physical);
        if (instance.paramsNormalized()) {
            auto normalized = instance.normalizedParam(spec.id, e.event.value);
            if (!normalized) return std::move(normalized).error().at(path + "/value");
            e.event.value = *normalized;
        }
        out.push_back(e);
    }
    return out;
}

Result<std::vector<sandbox::TimedEvent>> customNoteEvents(const TestArgs& a, double rate) {
    std::vector<sandbox::TimedEvent> out;
    if (!a.notes) return out;
    for (std::size_t i = 0; i < a.notes->size(); ++i) {
        const auto& note = (*a.notes)[i];
        auto span = timeSpan(note.startS, note.lengthS, a.seconds, rate,
                             "/notes/" + std::to_string(i), "dsp.notes");
        if (!span) return std::move(span).error();
        sandbox::TimedEvent e;
        e.sample = span->first;
        e.event.kind = host::Event::Kind::NoteOn;
        e.event.key = static_cast<std::int16_t>(note.key);
        e.event.noteId = static_cast<std::int32_t>(i);
        e.event.velocity = note.velocity;
        out.push_back(e);
        e.sample = span->second;
        e.event.kind = host::Event::Kind::NoteOff;
        out.push_back(e);
    }
    return out;
}

// --- what is measured -----------------------------------------------------------------------

// Whether the sound changes on purpose while a signal plays: then no static curve describes it.
bool changing(const TestArgs& a) {
    return a.automation || a.sidechainFile ||
           (a.sidechain && a.sidechain->signal != Signal::Silence);
}

void measureLevels(const audio::AudioData& out, SignalResult& r) {
    double peak = 0.0, squares = 0.0;
    std::size_t count = 0;
    for (const auto& ch : out.channels) {
        double sum = 0.0;
        for (const float v : ch) {
            const double d = static_cast<double>(v);
            peak = std::max(peak, std::abs(d));
            squares += d * d;
            sum += d;
            if (std::abs(d) > 1.0) ++r.clipped;
            if (std::fpclassify(v) == FP_SUBNORMAL) ++r.denormals;
        }
        count += ch.size();
        if (!ch.empty()) r.dc = std::max(r.dc, std::abs(sum / static_cast<double>(ch.size())));
    }
    r.peakDbfs = rounded(toDb(peak), 2);
    r.rmsDbfs = rounded(toDb(count ? std::sqrt(squares / static_cast<double>(count)) : 0.0), 2);
    r.dc = rounded(r.dc, 6);
}

// From the last release to the last sample above -80 dBFS, in ms.
double releaseMs(const audio::AudioData& out, std::size_t released) {
    std::size_t last = 0;
    for (const auto& ch : out.channels)
        for (std::size_t i = ch.size(); i-- > 0;)
            if (std::abs(ch[i]) > 1e-4f) {
                last = std::max(last, i + 1);
                break;
            }
    return rounded(
        last > released ? 1000.0 * static_cast<double>(last - released) / out.sampleRate : 0.0, 1);
}

void measureSine(const audio::AudioData& out, std::size_t inputFrames, const TestArgs& a,
                 SignalResult& r) {
    const std::vector<float>& x = out.channels[0];
    const double rate = out.sampleRate;
    // The steady part: past the first 100 ms, within the input.
    const std::size_t end = std::min(inputFrames, x.size());
    const std::size_t begin = std::min(static_cast<std::size_t>(0.1 * rate), end / 4);
    const double fundamental = toneAmplitude(x, begin, end, a.frequencyHz, rate);
    r.gainDb = rounded(toDb(fundamental) - toDb(std::pow(10.0, a.levelDb / 20.0)), 2);
    if (fundamental <= 1e-7 || changing(a)) return;
    double harmonics = 0.0;
    for (int k = 2; k <= 10 && k * a.frequencyHz < 0.45 * rate; ++k) {
        const double h = toneAmplitude(x, begin, end, k * a.frequencyHz, rate);
        harmonics += h * h;
    }
    r.thdPercent = rounded(100.0 * std::sqrt(harmonics) / fundamental, 4);
}

// The spectrum of an impulse's output at octave centres, against the impulse.
std::optional<std::vector<ResponsePoint>> response(const audio::AudioData& out, double levelDb) {
    const std::vector<float>& x = out.channels[0];
    const double rate = out.sampleRate, amp = std::pow(10.0, levelDb / 20.0);
    std::size_t n = 1;
    while (n < x.size() && n < (std::size_t(1) << 19)) n <<= 1;
    std::vector<double> in(n, 0.0);
    for (std::size_t i = 0; i < std::min(n, x.size()); ++i) in[i] = static_cast<double>(x[i]);
    std::vector<std::complex<double>> spectrum(n / 2 + 1);
    dsp::RealFft fft;
    fft.prepare(n);
    if (!fft.forward(in, spectrum)) return std::nullopt;
    std::vector<ResponsePoint> points;
    for (double hz = 31.25; hz < 0.45 * rate && hz <= 16000.0; hz *= 2.0) {
        const auto bin = static_cast<std::size_t>(std::llround(hz * static_cast<double>(n) / rate));
        if (bin < spectrum.size())
            points.push_back({hz, rounded(toDb(std::abs(spectrum[bin]) / amp), 2)});
    }
    return points;
}

// A trace's numbers to six significant digits: what a reader needs, and short.
json::Value sixDigits(const json::Value& values) {
    json::Value out = json::Value::array();
    if (!values.isArray()) return out;
    for (const auto& v : values.asArray()) {
        if (!v.isNumber()) {
            out.push_back(json::Value());
            continue;
        }
        char text[32];
        std::snprintf(text, sizeof text, "%.6g", v.asDouble());
        out.push_back(std::strtod(text, nullptr));
    }
    return out;
}

// What the plugin traced in a render, as the result gives it; problems for
// what it could not keep.
std::vector<TraceResult> traceResults(const json::Value& doc, std::vector<std::string>& problems,
                                      const std::string& signal) {
    std::vector<TraceResult> out;
    if (const auto* traces = doc.find("traces"); traces && traces->isArray())
        for (const auto& t : traces->asArray()) {
            TraceResult r;
            if (const auto* n = t.find("name"); n && n->isString()) r.name = n->asString();
            if (const auto* v = t.find("last")) r.last = sixDigits(*v);
            if (const auto* v = t.find("low")) r.low = sixDigits(*v);
            if (const auto* v = t.find("high")) r.high = sixDigits(*v);
            if (const auto* v = t.find("non_finite"); v && v->isNumber())
                r.nonFinite = static_cast<std::int64_t>(v->asDouble());
            if (r.nonFinite > 0)
                problems.push_back("trace \"" + r.name + "\" was given NaN or infinity " +
                                   std::to_string(r.nonFinite) + " times with the " + signal +
                                   " (look for a division by zero or a log of 0 there)");
            out.push_back(std::move(r));
        }
    if (const auto* d = doc.find("dropped"); d && d->isNumber() && d->asDouble() > 0)
        problems.push_back("trace() was given more than 16 names with the " + signal +
                           "; the values under the rest were dropped");
    return out;
}

std::string fixed(double v, int digits = 1) {
    char text[32];
    std::snprintf(text, sizeof text, "%.*f", digits, v);
    return text;
}

// A semantic plug-in's meters: the parameters it only reports.
using Meters = std::vector<std::unique_ptr<params::DescribedParam>>;
Result<Meters> metersOf(host::Instance& instance) {
    Meters meters;
    if (!instance.info().semantic || instance.paramsNormalized()) return meters;
    auto schema = instance.semanticSchema();
    if (!schema) return std::move(schema).error();
    if (const auto* entries = schema->find("params"); entries && entries->isObject())
        for (const auto& m : entries->asObject()) {
            auto described = params::fromDescription(m.key, m.value);
            if (described && ((*described)->spec.flags & params::kReadonly))
                meters.push_back(std::move(*described));
        }
    return meters;
}

// At the same sample: parameters, releases, starts. The renderer keeps this order.
void sortEvents(std::vector<sandbox::TimedEvent>& events) {
    const auto rank = [](host::Event::Kind kind) {
        return kind == host::Event::Kind::Param ? 0 : kind == host::Event::Kind::NoteOff ? 1 : 2;
    };
    std::stable_sort(events.begin(), events.end(), [&](const auto& x, const auto& y) {
        return x.sample != y.sample ? x.sample < y.sample : rank(x.event.kind) < rank(y.event.kind);
    });
}

// --- the test ---------------------------------------------------------------------------------

// Everything is checked and made ready on one instance (prepare()); then each signal goes through
// fresh ones, up to three: as asked, without the automation, and with a silent key.
class DspTest {
  public:
    DspTest(const Host& host, const TestArgs& args) : host_(host), args_(args) {}
    Result<TestResult> run();

  private:
    Status prepare();
    Status chooseSignals();
    Status checkFrequencies() const;
    Status prepareKey(const host::Instance& instance);

    Status play(Signal signal);
    sandbox::RenderRequest requestOf(Signal signal, const audio::AudioData& input) const;
    // Renders on a fresh instance. With `trace`, what its trace() calls recorded in `interval_`.
    Result<sandbox::RenderResult> pass(const sandbox::RenderRequest& request,
                                       std::optional<json::Value>* trace = nullptr);
    SignalResult measure(Signal signal, const audio::AudioData& out) const;
    std::optional<json::Value> meterValues(const sandbox::RenderResult& r) const;
    Status compareUnautomated(Signal signal, const sandbox::RenderRequest& request,
                              const audio::AudioData& automated, SignalResult& m);
    Status compareSilentKey(Signal signal, const sandbox::RenderRequest& request,
                            const audio::AudioData& keyed, SignalResult& m);

    // Puts what looks wrong in words. `label` says which pass it is, if not the first.
    void diagnose(Signal signal, const sandbox::RenderResult& r, const SignalResult& m,
                  const std::string& label);
    void problem(std::string text) { out_.problems.push_back(std::move(text)); }
    void explainLog();

    const Host& host_;
    const TestArgs& args_;
    TestResult out_;

    host::PluginInfo info_;
    sandbox::RenderSettings settings_;
    bool instrument_ = false;
    Meters meters_;
    std::vector<Signal> signals_;
    audio::AudioData file_;  // what the file signal plays
    std::vector<sandbox::TimedEvent> automation_, notes_;
    std::optional<std::int64_t> releasedAt_;  // the custom notes' last end
    audio::AudioData key_, silentKey_;
    std::pair<std::int64_t, std::int64_t> keySpan_{};

    std::size_t inputFrames_ = 0;            // of the signal that plays
    std::uint32_t interval_ = 1, bins_ = 1;  // its traces': frames each, and how many
    std::set<std::string> logged_;
    double rendered_ = 0.0, spent_ = 0.0;  // seconds of audio, and of time
};

Result<TestResult> DspTest::run() {
    SUPPLE_TRY(prepare());
    for (const Signal signal : signals_) SUPPLE_TRY(play(signal));
    out_.sampleRate = settings_.sampleRate;
    out_.cpuPercent = rendered_ > 0.0 ? rounded(100.0 * spent_ / rendered_, 2) : 0.0;
    explainLog();
    return std::move(out_);
}

Status DspTest::prepare() {
    const TestArgs& a = args_;
    if (a.plugin.has_value() == a.script.has_value())
        return Error("dsp.args", "give exactly one of plugin and script", "",
                     "plugin is an id from plugin.list; script is a name from dsp.list");
    auto info = detail::resolvePlugin(
        host_, a.plugin, a.script,
        "the script player must be on the sandbox's plugin path (--plugin-path)");
    if (!info) return std::move(info).error();
    info_ = std::move(*info);
    out_.plugin = info_.id;
    settings_ = host_.settings;
    if (a.sampleRate) settings_.sampleRate = *a.sampleRate;
    bins_ = static_cast<std::uint32_t>(std::clamp(a.tracePoints, 1, 4096));

    auto created = freshInstance(host_, info_, a.patch);
    if (!created) return std::move(created).error();
    host::Instance& instance = **created;
    instrument_ = instance.audioInputChannels() == 0;
    if (instrument_ && !info_.instrument)
        return Error("dsp.not_effect", info_.name + " takes no audio and no notes",
                     a.plugin ? "/plugin" : "/script", "dsp.test measures effects and instruments");
    auto meters = metersOf(instance);
    if (!meters) return std::move(meters).error();
    meters_ = std::move(*meters);
    SUPPLE_TRY(chooseSignals());
    SUPPLE_TRY(checkFrequencies());

    auto automation = automationEvents(instance, a, settings_.sampleRate);
    if (!automation) return std::move(automation).error();
    automation_ = std::move(*automation);
    auto notes = customNoteEvents(a, settings_.sampleRate);
    if (!notes) return std::move(notes).error();
    notes_ = std::move(*notes);
    for (const auto& e : notes_)
        if (e.event.kind == host::Event::Kind::NoteOff)
            releasedAt_ = std::max(releasedAt_.value_or(0), e.sample);
    return prepareKey(instance);
}

Status DspTest::chooseSignals() {
    const TestArgs& a = args_;
    if (a.signals && !a.signals->empty())
        signals_ = *a.signals;
    else if (a.notes)
        signals_ = {Signal::Notes, Signal::Silence};
    else if (a.audioFile && !instrument_)
        signals_ = {Signal::File};
    else if (instrument_)
        signals_.assign(std::begin(kInstrumentSignals), std::end(kInstrumentSignals));
    else
        signals_.assign(std::begin(kEffectSignals), std::end(kEffectSignals));

    const auto plays = [&](Signal s) {
        return std::find(signals_.begin(), signals_.end(), s) != signals_.end();
    };
    if (a.notes && (!instrument_ || plays(Signal::Note) || !plays(Signal::Notes)))
        return Error("dsp.notes", "custom notes require an instrument's notes signal", "/notes",
                     "select notes, or notes and silence; omit the A4 note signal");
    for (std::size_t k = 0; k < signals_.size(); ++k)
        SUPPLE_TRY(checkPlayable(signals_[k], instrument_, info_.name, a.audioFile.has_value(),
                                 "/signals/" + std::to_string(k)));
    if (!plays(Signal::File)) return {};
    auto loaded = fileSignal(*a.audioFile, settings_.sampleRate, out_.log);
    if (!loaded) return std::move(loaded).error();
    file_ = std::move(*loaded);
    return {};
}

Status DspTest::checkFrequencies() const {
    const double nyquist = 0.5 * settings_.sampleRate;
    const auto check = [&](double hz, const char* what, const char* path) -> Status {
        if (hz < nyquist) return {};
        return Error("dsp.frequency",
                     "a " + fixed(hz) + " Hz " + what + " cannot be sampled at " +
                         fixed(settings_.sampleRate, 0) + " Hz",
                     path,
                     "use a frequency below " + fixed(nyquist, 0) + " Hz, or a higher sample_rate");
    };
    if (std::find(signals_.begin(), signals_.end(), Signal::Sine) != signals_.end())
        SUPPLE_TRY(check(args_.frequencyHz, "sine", "/frequency_hz"));
    if (args_.sidechain && args_.sidechain->signal == Signal::Sine)
        SUPPLE_TRY(check(args_.sidechain->frequencyHz, "key", "/sidechain/frequency_hz"));
    return {};
}

Status DspTest::prepareKey(const host::Instance& instance) {
    if (!args_.sidechain && !args_.sidechainFile) return {};
    if (args_.sidechain && args_.sidechainFile)
        return Error("dsp.sidechain", "two signals for one key input", "/sidechain_file",
                     "give either sidechain or sidechain_file");
    if (!instance.sidechainChannels())
        return Error("dsp.sidechain", "the plugin has no sidechain input",
                     args_.sidechainFile ? "/sidechain_file" : "/sidechain",
                     "choose a plugin with a key input or omit the key");
    if (args_.sidechainFile) {
        auto loaded =
            fileSignal(*args_.sidechainFile, settings_.sampleRate, out_.log, "sidechain_file");
        if (!loaded) return std::move(loaded).error();
        key_ = std::move(*loaded);
        // render() supplies zeros after the last sample of a short key.
        silentKey_ = stimulus(Signal::Silence, settings_.sampleRate, .01, 0.0, 100.0);
        return {};
    }
    const auto& sc = *args_.sidechain;
    const double seconds = args_.seconds, rate = settings_.sampleRate;
    auto span = timeSpan(sc.startS.value_or(seconds * 0.25), sc.lengthS.value_or(seconds * 0.5),
                         seconds, rate, "/sidechain", "dsp.sidechain");
    if (!span) return std::move(span).error();
    keySpan_ = *span;
    silentKey_ = stimulus(Signal::Silence, rate, seconds, 0.0, 100.0);
    key_ = silentKey_;
    const auto active =
        stimulus(sc.signal, rate, static_cast<double>(span->second - span->first) / rate,
                 sc.levelDb, sc.frequencyHz);
    for (std::size_t ch = 0; ch < key_.channels.size(); ++ch)
        std::copy(active.channels[ch].begin(), active.channels[ch].end(),
                  key_.channels[ch].begin() + span->first);
    return {};
}

Status DspTest::play(Signal signal) {
    const double rate = settings_.sampleRate;
    const audio::AudioData generated =
        instrument_ || signal == Signal::File
            ? audio::AudioData{}
            : stimulus(signal, rate, args_.seconds, args_.levelDb, args_.frequencyHz);
    const audio::AudioData& input = signal == Signal::File ? file_ : generated;
    inputFrames_ =
        instrument_ ? static_cast<std::size_t>(std::llround(args_.seconds * rate)) : input.frames();
    interval_ = static_cast<std::uint32_t>(
        std::max<std::size_t>(1, (std::max<std::size_t>(inputFrames_, 1) + bins_ - 1) / bins_));

    if (args_.sidechainFile)
        keySpan_ = {0, static_cast<std::int64_t>(std::min(inputFrames_, key_.frames()))};
    const auto request = requestOf(signal, input);
    std::optional<json::Value> traced;
    auto r = pass(request, &traced);
    if (!r) return std::move(r).error();
    out_.latency = r->latency;
    SignalResult m = measure(signal, r->audio);
    m.meters = meterValues(*r);
    if (traced) {
        auto kept = traceResults(*traced, out_.problems, m.signal);
        if (!kept.empty()) {
            m.traceIntervalS = rounded(static_cast<double>(interval_) / rate, 6);
            m.traces = std::move(kept);
        }
    }
    diagnose(signal, *r, m, "");
    if (args_.automation) SUPPLE_TRY(compareUnautomated(signal, request, r->audio, m));
    if (request.sidechain) SUPPLE_TRY(compareSilentKey(signal, request, r->audio, m));
    if (args_.save) {
        const fs::path saved =
            host_.outputDir / ("dsp-test-" + artifactId(info_.id) + "-" + m.signal + ".wav");
        SUPPLE_TRY(audio::writeWav(saved, r->audio));
        m.path = saved.string();
    }
    out_.signals.push_back(std::move(m));
    return {};
}

sandbox::RenderRequest DspTest::requestOf(Signal signal, const audio::AudioData& input) const {
    sandbox::RenderRequest request;
    if (instrument_)
        request.lengthSamples = static_cast<std::int64_t>(inputFrames_);
    else
        request.input = &input;
    request.events = automation_;
    const auto notes = args_.notes && signal == Signal::Notes
                           ? notes_
                           : noteEvents(signal, settings_.sampleRate, args_.seconds);
    request.events.insert(request.events.end(), notes.begin(), notes.end());
    sortEvents(request.events);
    if (args_.sidechain || args_.sidechainFile) request.sidechain = &key_;
    return request;
}

Result<sandbox::RenderResult> DspTest::pass(const sandbox::RenderRequest& request,
                                            std::optional<json::Value>* trace) {
    auto fresh = freshInstance(host_, info_, args_.patch);
    if (!fresh) return std::move(fresh).error();
    host::Instance& instance = **fresh;
    const bool tracing = trace && instance.traces();
    if (tracing) SUPPLE_TRY(instance.startTrace(interval_, bins_));
    host::Instance* chain[] = {&instance};
    const auto start = std::chrono::steady_clock::now();
    auto result = sandbox::render(chain, settings_, request);
    spent_ += std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
    if (!result) return result;
    rendered_ += result->audio.seconds();
    if (tracing) {
        instance.deactivate();
        auto read = instance.readTrace();
        if (!read) return std::move(read).error();
        *trace = std::move(*read);
    }
    return result;
}

SignalResult DspTest::measure(Signal signal, const audio::AudioData& out) const {
    SignalResult r;
    r.signal = signalName(signal);
    measureLevels(out, r);
    if (out.channels.empty()) return r;
    if (signal == Signal::Note) {
        // Past the attack, before any envelope has had long to fall.
        const auto begin = static_cast<std::size_t>(0.03 * out.sampleRate);
        if (auto pitch = pitchOf(out.channels[0], begin, out.sampleRate))
            r.pitchHz = rounded(pitch->first, 2);
    }
    if (forInstruments(signal))
        r.releaseMs = releaseMs(out, static_cast<std::size_t>(releasedAt_.value_or(std::llround(
                                         kReleaseAt * args_.seconds * out.sampleRate))));
    if (signal == Signal::Sine)
        measureSine(out, inputFrames_, args_, r);
    else if (signal == Signal::Impulse && !changing(args_))
        r.response = response(out, args_.levelDb);
    return r;
}

std::optional<json::Value> DspTest::meterValues(const sandbox::RenderResult& r) const {
    if (meters_.empty()) return std::nullopt;
    json::Value values = json::Value::object();
    for (const auto& reported : r.meters)
        for (const auto& m : meters_)
            if (reported.stage == 0 && m->spec.id == reported.paramId) {
                const double physical = params::fromClap(m->spec, reported.value);
                values[m->key] = m->spec.type == params::Type::Float
                                     ? json::Value(rounded(physical, 4))
                                     : params::toJson(m->spec, physical);
            }
    return values;
}

Status DspTest::compareUnautomated(Signal signal, const sandbox::RenderRequest& request,
                                   const audio::AudioData& automated, SignalResult& m) {
    auto baselineRequest = request;
    std::erase_if(baselineRequest.events,
                  [](const auto& e) { return e.event.kind == host::Event::Kind::Param; });
    auto baseline = pass(baselineRequest);
    if (!baseline) return std::move(baseline).error();
    diagnose(signal, *baseline, measure(signal, baseline->audio), " (without automation)");
    AutomationResult metric;
    metric.maxStep = maxStep(automated);
    metric.baselineMaxStep = maxStep(baseline->audio);
    metric.excessStep = std::max(0.0, metric.maxStep - metric.baselineMaxStep);
    m.automation = metric;
    if (metric.maxStep > 4.0 * metric.baselineMaxStep && metric.maxStep > 0.05)
        problem("possible clicks or zipper noise with the " + m.signal +
                ": largest sample step increased from " + fixed(metric.baselineMaxStep, 6) +
                " to " + fixed(metric.maxStep, 6) +
                " (check parameter smoothing; intended changes can also increase it)");
    return {};
}

Status DspTest::compareSilentKey(Signal signal, const sandbox::RenderRequest& request,
                                 const audio::AudioData& keyed, SignalResult& m) {
    auto referenceRequest = request;
    referenceRequest.sidechain = &silentKey_;
    auto reference = pass(referenceRequest);
    if (!reference) return std::move(reference).error();
    diagnose(signal, *reference, measure(signal, reference->audio), " (silent key)");
    // The middle half of the key.
    const auto length = keySpan_.second - keySpan_.first;
    const auto begin = static_cast<std::size_t>(keySpan_.first + length / 4);
    const auto end = static_cast<std::size_t>(keySpan_.first + (3 * length + 3) / 4);
    const double activeDb = windowRmsDb(keyed, begin, end);
    const double referenceDb = windowRmsDb(reference->audio, begin, end);
    SidechainResult metric;
    metric.rmsDbfs = rounded(activeDb, 2);
    metric.referenceRmsDbfs = rounded(referenceDb, 2);
    if (activeDb >= -120.0 && referenceDb >= -120.0)
        metric.gainChangeDb = rounded(activeDb - referenceDb, 2);
    m.sidechain = metric;
    return {};
}

void DspTest::diagnose(Signal signal, const sandbox::RenderResult& r, const SignalResult& m,
                       const std::string& label) {
    for (const auto& line : r.log) {
        const std::string labeled = label.empty() ? line : m.signal + label + ": " + line;
        if (logged_.insert(labeled).second) out_.log.push_back(labeled);
    }
    const std::string with = " with the " + m.signal + label;
    const std::string peak = fixed(m.peakDbfs) + " dBFS";
    if (m.clipped > 0)
        problem(std::to_string(m.clipped) + " samples beyond 0 dBFS" + with + " (peak " + peak +
                ")");
    if (m.dc > 0.01) problem("a DC offset of " + fixed(m.dc, 3) + with);
    if (signal == Signal::Silence && m.peakDbfs > -100.0)
        problem((instrument_
                     ? "sound with no notes: peak " + peak +
                           " (a voice that plays without a note, or a source that runs free)"
                     : "sound from silence: peak " + peak +
                           " (feedback that sustains itself, or a source that runs free)") +
                label);
    if (signal != Signal::Silence && m.peakDbfs < -120.0)
        problem(instrument_ ? "no sound" + with +
                                  " (does startVoice start the voice, and process() add each voice "
                                  "that voicePlaying(v) into io?)"
                            : "no output" + with);
    if (instrument_ && signal != Signal::Silence && r.tailCapped)
        problem("still sounding " + fixed(settings_.tailLimitSeconds) +
                " s after every note was released" + with +
                " (does releaseVoice start each voice's release, and process() call "
                "voiceFinished(v) once it has died away?)");
    if (signal == Signal::Note && m.pitchHz) {
        const double cents = 1200.0 * std::log2(*m.pitchHz / 440.0);
        if (std::abs(cents) > 50.0)
            problem("A4 (key 69) sounded at " + fixed(*m.pitchHz) + " Hz, " + fixed(cents, 0) +
                    " cents from 440 Hz (voiceHz(v, i) is the note's frequency)" + label);
    }
}

void DspTest::explainLog() {
    for (const std::string& line : out_.log) {
        if (line.find("non-finite") != std::string::npos)
            problem("it produced NaN or infinity, which the framework silenced: " + line +
                    " (look for a division by zero, log of 0 or growing feedback)");
        else if (line.find("loop budget") != std::string::npos)
            problem("a loop never ended: " + line);
        else if (line.find("outside an array") != std::string::npos)
            problem("an index went out of range: " + line);
    }
}
}  // namespace

Result<TestResult> runTest(const Host& host, const TestArgs& args) {
    return DspTest(host, args).run();
}

}  // namespace supple::dsp_commands::test
