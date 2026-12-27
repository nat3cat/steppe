// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// Test fixtures: two small, deterministic CLAP plugins built in-tree so the
// host tests are hermetic.
//
//   com.suppleaudio.test.gain  — stereo effect; params "gain" (dB, ADR-0010
//     normalized CLAP value, modulatable by param_mod) and "latency" (0/64 samples, stepped;
//     changing it while active requests a restart); versioned state; the semantic-params extension
//     on core-params. With SUPPLE_TEST_LIFECYCLE_GATE set when it
//     is made, one of its calls waits on a gate shared with the test (lifecycle_gate.h).
//   com.suppleaudio.test.sine  — instrument; 0 inputs, stereo output, CLAP and
//     MIDI note dialects; one sine voice per key at velocity * 0.25, stops at
//     note off and reports NOTE_END.
//   com.suppleaudio.test.note-echo  — note effect with output note ports: echoes
//     notes a fifth up and emits note/MIDI output of every kind (ADR-0068).
//   com.suppleaudio.test.note-gen  — a note generator: no audio ports, an output
//     note port and no input; key 50 at velocity 0.5 for 4800 frames of every
//     9600, counted from activation or reset.
//   com.suppleaudio.test.midi-state  — an instrument that sounds what it holds:
//     left the notes, right the controllers, each a constant that only its
//     state decides (see MidiState).
//   com.suppleaudio.test.edge  — stereo pass-through for host edge cases. Its
//     4-byte state is a configuration: byte 0 = refuse start_processing,
//     bytes 1..3 = reported tail in samples (little endian; all ones: endless,
//     as the least value CLAP reads so; mode 20: twice that once it has
//     processed a block). Loading state
//     calls request_flush; param 7 ("Flushes") reads back how many times
//     params.flush has been called. Byte 0 = 49: stereo delay, bytes 1..3 =
//     latency in frames. Byte 0 = 50: an underflow probe, out = (in · 2^-100) · 2^100, exact for
//     |in| >= 2^-26 and zero below it when process() runs with FTZ/DAZ (ADR-0012).
//     Byte 0 = 46: left out = an eighth of where in the song it is told to be, in seconds, going
//     on from the block's start at the tempo's rate to 120. Bytes 0 = 24 to 28: for a host that
//     lets a plug-in rest (see edgeRests).
//   com.suppleaudio.test.mono-tremolo, mono-split, mono-sum, quad-out, surround,
//     meter, remote  — the tremolo on other port widths: mono in/out, mono
//     in/stereo out, stereo in/mono out, a four-channel output, six channels
//     both ways, no output, and no audio at all (ADR-0020; see kLayouts).
//   com.suppleaudio.test.keymix, legacy-keymix, surround-keymix  — out = in + key, and twice in
//     while nothing keys it: a stereo one with more ports beside, one that cannot be told whether
//     it is keyed (it hears a silent key), and one with six channels of each (see KeyMix).
//   com.suppleaudio.test.wide  — an instrument with 300 parameters, each of which can be modulated
//     for a voice alone. Left: what modulates them, each amount times its parameter's number and
//     1e-5. Right: the same of the amounts that the held notes have themselves.
#include <clap/clap.h>

#include "shared_page.h"
#if defined(_WIN32)
#include <io.h>
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#else
#include <sys/resource.h>
#include <unistd.h>
#endif

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <exception>
#include <limits>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

#include "fixture_fault.h"
#include "gain_control.h"
#include "lifecycle_gate.h"
#include "supple/clap/editor_keys.h"
#include "supple/clap/semantic_params.h"
#include "supple/json/json.h"
#include "supple/params/params.h"

namespace {
// A test can ask to be told, from inside the plug-in, which callback is running
// (supple_fixture_set_observer): the host tests use it to look at the execution table from
// where a plug-in's own code runs. The observer must be real-time safe; it is called from
// process() too. Null by default, and then one relaxed load.
std::atomic<void (*)(const char*)> gObserver{nullptr};
void observe(const char* phase) {
    if (const auto call = gObserver.load(std::memory_order_relaxed)) call(phase);
}

void fixtureWrite(int fd, const void* bytes, unsigned count) {
#if defined(_WIN32)
    (void)::_write(fd, bytes, count);
#else
    (void)::write(fd, bytes, count);
#endif
}

using namespace supple;

// --- gain -----------------------------------------------------------------------

constexpr params::Choice kLatencyChoices[] = {{"none", "0 samples"}, {"short", "64 samples"}};
constexpr params::ParamSpec kGainTable[] = {
    {.id = 0,
     .key = "gain",
     .name = "Gain",
     .type = params::Type::Float,
     .unit = units::Unit::dB,
     .min = -60,
     .max = 12,
     .def = 0,
     .digits = 2,
     .flags = params::kAutomatable | params::kModulatable | params::kOffAtMin},
    {.id = 1,
     .key = "latency",
     .name = "Latency",
     .type = params::Type::Enum,
     .max = 1,
     .def = 0,
     .choices = kLatencyChoices,
     .flags = params::kAutomatable},
};

const params::ParamSpec* gainParam(clap_id id) {
    return id < std::size(kGainTable) ? &kGainTable[id] : nullptr;
}

// What its semantic schema says of them.
constexpr const char* kGainDescriptions = R"({
  "gain": {"id": 0, "name": "Gain", "type": "float", "unit": "dB", "min": -60.0, "max": 12.0,
           "default": 0.0, "curve": "linear", "description": "Output gain.",
           "flags": ["automatable", "modulatable", "off_at_min"]},
  "latency": {"id": 1, "name": "Latency", "type": "enum", "choices": ["none", "short"],
              "default": "none", "description": "Adds a fixed delay (restart required).",
              "flags": ["automatable"]}
})";

// Its patch: {"schema": kGainPatch, "params": {"gain": -6.0, "latency": "short"}}. A missing
// value is its default, which both parameters have at 0.
constexpr const char* kGainPatch = "supple.test-gain-patch/1.0";
using GainValues = std::array<double, std::size(kGainTable)>;

json::Value gainPatch(const GainValues& values, bool changedOnly) {
    auto patch = json::Value::object({{"schema", kGainPatch}, {"params", json::Value::object()}});
    for (std::size_t i = 0; i < values.size(); ++i)
        if (!changedOnly || values[i] != kGainTable[i].def)
            patch["params"][kGainTable[i].key] = params::toJson(kGainTable[i], values[i]);
    return patch;
}

// Refuses what it does not know, all of it at once, as the stock plug-ins do.
Result<GainValues> readGainPatch(const json::Value& patch) {
    if (json::text(patch, "schema") != kGainPatch)
        return Error("patch.wrong_type", "this is not a patch of the test gain", "/schema",
                     std::string("use ") + kGainPatch);
    GainValues values{};
    std::vector<Error> errors;
    constexpr std::array<std::string_view, 6> kMembers = {"schema", "params", "name",
                                                          "author", "tags",   "notes"};
    for (const auto& [key, value] : patch.asObject())
        if (std::find(kMembers.begin(), kMembers.end(), key) == kMembers.end())
            errors.emplace_back("patch.unknown_member", "\"" + key + "\" is not part of this patch",
                                "/" + key,
                                "a patch has \"params\" and name, author, tags and notes");
    if (const json::Value* given = patch.find("params"); given && given->isObject())
        for (const auto& [key, value] : given->asObject()) {
            const std::string path = "/params/" + key;
            const auto* p = std::find_if(std::begin(kGainTable), std::end(kGainTable),
                                         [&](const params::ParamSpec& s) { return s.key == key; });
            if (p == std::end(kGainTable)) {
                errors.emplace_back("params.unknown_key", "unknown parameter \"" + key + "\"", path,
                                    "valid keys: gain latency");
                continue;
            }
            auto read = params::fromJson(*p, value);
            if (read)
                values[static_cast<std::size_t>(p - kGainTable)] = *read;
            else
                errors.push_back(std::move(read).error().at(path));
        }
    if (errors.empty()) return values;
    if (errors.size() == 1) return std::move(errors.front());
    Error all("patch.invalid", std::to_string(errors.size()) + " problems in the patch");
    all.details = std::move(errors);
    return all;
}

// Made once: plug-ins are loaded from several threads.
clap_plugin_descriptor_t renamed(clap_plugin_descriptor_t descriptor, const char* id,
                                 const char* name) {
    descriptor.id = id;
    descriptor.name = name;
    return descriptor;
}

const clap_plugin_descriptor_t* gainDescriptor() {
    static const char* features[] = {CLAP_PLUGIN_FEATURE_AUDIO_EFFECT, CLAP_PLUGIN_FEATURE_STEREO,
                                     nullptr};
    static const clap_plugin_descriptor_t d = {CLAP_VERSION_INIT,
                                               "com.suppleaudio.test.gain",
                                               "Test Gain",
                                               "Supple Audio",
                                               "",
                                               "",
                                               "",
                                               "0.1.0",
                                               "Gain fixture",
                                               features};
    return &d;
}

// A third-party-style CLAP effect: ordinary params and state, no semantic keys.
const clap_plugin_descriptor_t* rawGainDescriptor() {
    static const auto descriptor =
        renamed(*gainDescriptor(), "com.suppleaudio.test.raw-gain", "Test Raw Gain");
    return &descriptor;
}

// The gain as an instrument that sound goes into, as a vocoder is.
const clap_plugin_descriptor_t* heardGainDescriptor() {
    static const char* features[] = {CLAP_PLUGIN_FEATURE_INSTRUMENT, CLAP_PLUGIN_FEATURE_STEREO,
                                     nullptr};
    static const auto descriptor = [] {
        auto value = *gainDescriptor();
        value.id = "com.suppleaudio.test.heard-gain";
        value.name = "Test Heard Gain";
        value.features = features;
        return value;
    }();
    return &descriptor;
}

// The raw gain with its gain automatable but not modulatable: modulation
// reaches it through its envelope.
const clap_plugin_descriptor_t* fixedGainDescriptor() {
    static const auto descriptor =
        renamed(*gainDescriptor(), "com.suppleaudio.test.fixed-gain", "Test Fixed Gain");
    return &descriptor;
}

// The raw gain with both its parameters named "Gain" (twin-gain: a name that matches two), and
// with its gain neither modulatable nor automatable (manual-gain).
const clap_plugin_descriptor_t* namingGainDescriptor(bool twin) {
    static const auto descriptors = [] {
        std::array<clap_plugin_descriptor_t, 2> value{*gainDescriptor(), *gainDescriptor()};
        value[0].id = "com.suppleaudio.test.twin-gain";
        value[0].name = "Test Twin Gain";
        value[1].id = "com.suppleaudio.test.manual-gain";
        value[1].name = "Test Manual Gain";
        return value;
    }();
    return &descriptors[twin ? 0 : 1];
}

const clap_plugin_descriptor_t* checkedGainDescriptor(bool reject) {
    static const char* features[] = {CLAP_PLUGIN_FEATURE_INSTRUMENT, CLAP_PLUGIN_FEATURE_STEREO,
                                     nullptr};
    static const clap_plugin_descriptor_t checked = {CLAP_VERSION_INIT,
                                                     "com.suppleaudio.test.threaded-gain",
                                                     "Thread Checked Gain",
                                                     "Supple Audio",
                                                     "",
                                                     "",
                                                     "",
                                                     "0.1.0",
                                                     "Thread contract fixture",
                                                     features};
    static const clap_plugin_descriptor_t refusing = {CLAP_VERSION_INIT,
                                                      "com.suppleaudio.test.reject-gain",
                                                      "Reject Gain",
                                                      "Supple Audio",
                                                      "",
                                                      "",
                                                      "",
                                                      "0.1.0",
                                                      "Patch refusal fixture",
                                                      features};
    return reject ? &refusing : &checked;
}

const clap_plugin_descriptor_t* slowGainDescriptor() {
    static const char* features[] = {CLAP_PLUGIN_FEATURE_INSTRUMENT, CLAP_PLUGIN_FEATURE_STEREO,
                                     nullptr};
    static const clap_plugin_descriptor_t d = {CLAP_VERSION_INIT,
                                               "com.suppleaudio.test.slow-gain",
                                               "Slow Gain",
                                               "Supple Audio",
                                               "",
                                               "",
                                               "",
                                               "0.1.0",
                                               "Slow patch fixture",
                                               features};
    return &d;
}

const clap_plugin_descriptor_t* badCurveDescriptor() {
    static const char* features[] = {CLAP_PLUGIN_FEATURE_INSTRUMENT, CLAP_PLUGIN_FEATURE_STEREO,
                                     nullptr};
    static const clap_plugin_descriptor_t d = {CLAP_VERSION_INIT,
                                               "com.suppleaudio.test.bad-curve",
                                               "Bad Curve",
                                               "Supple Audio",
                                               "",
                                               "",
                                               "",
                                               "0.1.0",
                                               "Invalid semantic curve fixture",
                                               features};
    return &d;
}

const clap_plugin_descriptor_t* malformedSchemaDescriptor() {
    static clap_plugin_descriptor_t descriptor = *gainDescriptor();
    descriptor.id = "com.suppleaudio.test.malformed-schema";
    descriptor.name = "Malformed Schema";
    return &descriptor;
}

const clap_plugin_descriptor_t* contractDescriptor(bool missingValue) {
    static clap_plugin_descriptor_t d[2] = {*gainDescriptor(), *gainDescriptor()};
    d[0].id = "com.suppleaudio.test.semantic-id-mismatch";
    d[0].name = "Semantic ID Mismatch";
    d[1].id = "com.suppleaudio.test.missing-value";
    d[1].name = "Missing Value";
    return &d[missingValue ? 1 : 0];
}

const clap_plugin_descriptor_t* oversizedDescriptor(bool ports) {
    static clap_plugin_descriptor_t descriptors[2] = {*gainDescriptor(), *gainDescriptor()};
    descriptors[0].id = "com.suppleaudio.test.many-ports";
    descriptors[0].name = "Too Many Ports";
    descriptors[1].id = "com.suppleaudio.test.many-channels";
    descriptors[1].name = "Too Many Channels";
    return &descriptors[ports ? 0 : 1];
}

std::atomic<int> gThreadFailures{0};
std::atomic<int> gPatchStarts{0};
std::atomic<std::uint32_t> gGainCreates{0};

struct Gain {
    Gain() { ++gGainCreates; }
    clap_plugin_t plugin{};
    const clap_host_t* host = nullptr;
    std::atomic<double> gainDb{0.0};
    std::atomic<int> latencyChoice{0};
    std::atomic<bool> editorPending{false};
    std::atomic<std::uint32_t> editorFlags{0}, hostDeliveries{0};
    std::atomic<std::uint32_t> hand{0};  // GainControl::hand, pending: 8 | its `what`
    int activeLatency = 0;               // latency in samples at activation
    double gain = 1.0;                   // audio thread
    double gainMod = 0.0;                // audio thread: CLAP param_mod on gain, in CLAP units
    float delay[2][64] = {};
    int delayPos = 0;
    bool noSemantic = false;
    bool noModulation = false;  // fixed-gain: no parameter flagged modulatable
    bool twinNames = false;     // twin-gain: both parameters named "Gain"
    bool noAutomation = false;  // manual-gain: its gain not automatable
    bool enforceThread = false;
    bool rejectPatch = false;
    bool slowPatch = false;
    std::uint32_t patchRescan = 0;  // GainControl::patchRescan
    std::uint32_t patchEffect = 0;  // GainControl::patchEffect, once
    bool failActivate = false;      // the next activate() fails
    bool mismatchedId = false, missingValue = false;
    bool malformedSchema = false;
    bool badCurve = false;

    void applyParam(clap_id id, double clapValue) {
        ++hostDeliveries;
        if (const auto* p = gainParam(id)) {
            const double v = params::fromClap(*p, clapValue);
            if (id == 0) gainDb = v;
            if (id == 1 && static_cast<int>(v) != latencyChoice.load()) {
                latencyChoice = static_cast<int>(v);
                if (host && host->request_restart) host->request_restart(host);
            }
        }
    }
    static double dbToGain(double db) { return db <= -60 ? 0.0 : std::pow(10.0, db / 20.0); }

    GainValues current() const {
        return {gainDb.load(), static_cast<double>(latencyChoice.load())};
    }
};

Gain* G(const clap_plugin_t* p) { return static_cast<Gain*>(p->plugin_data); }

bool checkGainMain(const clap_plugin_t* p) {
    if (!G(p)->enforceThread) return true;
    const auto* h = G(p)->host;
    const auto* check =
        static_cast<const clap_host_thread_check_t*>(h->get_extension(h, CLAP_EXT_THREAD_CHECK));
    const bool ok = check && check->is_main_thread(h);
    if (!ok) gThreadFailures.fetch_add(1, std::memory_order_relaxed);
    return ok;
}

uint32_t CLAP_ABI gainParamCount(const clap_plugin_t*) { return 2; }
bool CLAP_ABI gainParamInfo(const clap_plugin_t* pl, uint32_t index, clap_param_info_t* info) {
    if (index >= 2) return false;
    const auto& p = kGainTable[index];
    std::memset(info, 0, sizeof(*info));
    info->id = p.id;
    info->flags =
        CLAP_PARAM_IS_AUTOMATABLE |
        (index == 0 ? CLAP_PARAM_IS_MODULATABLE : CLAP_PARAM_IS_STEPPED | CLAP_PARAM_IS_ENUM);
    if (G(pl)->noModulation)
        info->flags &= ~static_cast<clap_param_info_flags>(CLAP_PARAM_IS_MODULATABLE);
    if (G(pl)->noAutomation && index == 0)
        info->flags &= ~static_cast<clap_param_info_flags>(CLAP_PARAM_IS_MODULATABLE |
                                                           CLAP_PARAM_IS_AUTOMATABLE);
    std::snprintf(info->name, sizeof(info->name), "%.*s", static_cast<int>(p.name.size()),
                  p.name.data());
    if (G(pl)->twinNames) std::snprintf(info->name, sizeof(info->name), "Gain");
    const auto r = params::clapRange(p);
    info->min_value = r.min;
    info->max_value = r.max;
    info->default_value = r.def;
    return true;
}
bool CLAP_ABI gainParamValue(const clap_plugin_t* pl, clap_id id, double* out) {
    observe("param_value");
    auto* g = G(pl);
    if (g->missingValue && id == 0) return false;
    if (id == 0)
        *out = params::toClap(kGainTable[0], g->gainDb);
    else if (id == 1)
        *out = g->latencyChoice;
    else
        return false;
    return true;
}
bool CLAP_ABI gainValueToText(const clap_plugin_t*, clap_id id, double v, char* out,
                              uint32_t size) {
    const auto* p = gainParam(id);
    if (!p) return false;
    std::snprintf(out, size, "%s", params::format(*p, params::fromClap(*p, v)).c_str());
    return true;
}
bool CLAP_ABI gainTextToValue(const clap_plugin_t*, clap_id id, const char* text, double* out) {
    const auto* p = gainParam(id);
    if (!p) return false;
    auto v = params::parse(*p, text);
    if (!v) return false;
    *out = params::toClap(*p, *v);
    return true;
}
void gainEditorOutput(const clap_plugin_t* pl, const clap_output_events_t* out) {
    if (const std::uint32_t hand = G(pl)->hand.exchange(0)) {
        clap_event_param_gesture_t gesture{};
        gesture.header = {sizeof(gesture), 0, CLAP_CORE_EVENT_SPACE_ID,
                          CLAP_EVENT_PARAM_GESTURE_BEGIN, CLAP_EVENT_IS_LIVE};
        gesture.param_id = 0;
        if (hand & 1) out->try_push(out, &gesture.header);
        clap_event_param_value_t value{};
        value.header = {sizeof(value), 0, CLAP_CORE_EVENT_SPACE_ID, CLAP_EVENT_PARAM_VALUE,
                        CLAP_EVENT_IS_LIVE};
        value.param_id = 0;
        value.value = params::toClap(kGainTable[0], G(pl)->gainDb);
        value.note_id = value.port_index = value.channel = value.key = -1;
        if (!(hand & 4)) out->try_push(out, &value.header);
        gesture.header.type = CLAP_EVENT_PARAM_GESTURE_END;
        if (hand & 2) out->try_push(out, &gesture.header);
    }
    if (G(pl)->editorPending.exchange(false)) {
        clap_event_param_gesture_t gesture{};
        gesture.header = {sizeof(gesture), 0, CLAP_CORE_EVENT_SPACE_ID,
                          CLAP_EVENT_PARAM_GESTURE_BEGIN, CLAP_EVENT_IS_LIVE};
        gesture.param_id = 0;
        out->try_push(out, &gesture.header);
        clap_event_param_value_t value{};
        value.header = {sizeof(value), 0, CLAP_CORE_EVENT_SPACE_ID, CLAP_EVENT_PARAM_VALUE,
                        G(pl)->editorFlags.load()};
        value.param_id = 0;
        value.value = params::toClap(kGainTable[0], G(pl)->gainDb);
        value.note_id = value.port_index = value.channel = value.key = -1;
        out->try_push(out, &value.header);
        gesture.header.type = CLAP_EVENT_PARAM_GESTURE_END;
        out->try_push(out, &gesture.header);
    }
}
// The lifecycle gate (lifecycle_gate.h): mapped when a gain is made with
// SUPPLE_TEST_LIFECYCLE_GATE set (main thread), never freed.
std::atomic<std::atomic<unsigned>*> gLifecycleGate{nullptr};
void gainGate(supple::test::GatedCall call) {
    supple::test::passGate(gLifecycleGate.load(std::memory_order_acquire), call);
}

void CLAP_ABI gainFlush(const clap_plugin_t* pl, const clap_input_events_t* in,
                        const clap_output_events_t* out) {
    gainGate(supple::test::GatedCall::Flush);
    for (uint32_t i = 0; i < in->size(in); ++i) {
        const auto* h = in->get(in, i);
        if (h->type == CLAP_EVENT_PARAM_VALUE)
            G(pl)->applyParam(reinterpret_cast<const clap_event_param_value_t*>(h)->param_id,
                              reinterpret_cast<const clap_event_param_value_t*>(h)->value);
    }
    gainEditorOutput(pl, out);
}
const clap_plugin_params_t kGainParams = {gainParamCount,  gainParamInfo,   gainParamValue,
                                          gainValueToText, gainTextToValue, gainFlush};

uint32_t CLAP_ABI gainLatency(const clap_plugin_t* pl) {
    return static_cast<uint32_t>(G(pl)->activeLatency);
}
const clap_plugin_latency_t kGainLatency = {gainLatency};

bool CLAP_ABI gainStateSave(const clap_plugin_t* pl, const clap_ostream_t* os) {
    observe("state_save");
    const std::string doc = json::writeCanonical(gainPatch(G(pl)->current(), false));
    return os->write(os, doc.data(), doc.size()) == static_cast<int64_t>(doc.size());
}
bool CLAP_ABI gainStateLoad(const clap_plugin_t* pl, const clap_istream_t* is) {
    observe("state_load");
    std::string text;
    char tmp[512];
    for (;;) {
        const int64_t n = is->read(is, tmp, sizeof(tmp));
        if (n < 0) return false;
        if (n == 0) break;
        text.append(tmp, static_cast<std::size_t>(n));
    }
    const auto doc = json::parse(text);
    const auto values = doc ? readGainPatch(*doc) : Result<GainValues>(doc.error());
    if (!values) return false;
    G(pl)->gainDb = (*values)[0];
    G(pl)->latencyChoice = static_cast<int>((*values)[1]);
    return true;
}
const clap_plugin_state_t kGainState = {gainStateSave, gainStateLoad};

bool checkedGain(const clap_plugin_t* p) {
    return !std::strcmp(p->desc->id, checkedGainDescriptor(false)->id) ||
           !std::strcmp(p->desc->id, checkedGainDescriptor(true)->id) ||
           !std::strcmp(p->desc->id, slowGainDescriptor()->id) ||
           !std::strcmp(p->desc->id, badCurveDescriptor()->id);
}
uint32_t CLAP_ABI gainPortCount(const clap_plugin_t* p, bool input) {
    if (!std::strcmp(p->desc->id, oversizedDescriptor(true)->id)) return 129;
    return input && checkedGain(p) ? 0 : 1;
}
bool CLAP_ABI gainPortGet(const clap_plugin_t* p, uint32_t index, bool isInput,
                          clap_audio_port_info_t* info) {
    if (index != 0) return false;
    std::memset(info, 0, sizeof(*info));
    info->id = 0;
    std::snprintf(info->name, sizeof(info->name), "%s", isInput ? "In" : "Out");
    info->flags = CLAP_AUDIO_PORT_IS_MAIN;
    info->channel_count = !std::strcmp(p->desc->id, oversizedDescriptor(false)->id) ? 65 : 2;
    info->port_type = CLAP_PORT_STEREO;
    info->in_place_pair = CLAP_INVALID_ID;
    return true;
}
const clap_plugin_audio_ports_t kGainPorts = {gainPortCount, gainPortGet};
extern const clap_plugin_note_ports_t kSineNotes;

// semantic extension
bool writeString(const clap_ostream_t* os, const std::string& s) {
    return os->write(os, s.data(), s.size()) == static_cast<int64_t>(s.size());
}
std::string errorsJson(const Error& e) {
    json::Value arr = json::Value::array();
    auto one = [](const Error& x) {
        return json::Value::object(
            {{"code", x.code}, {"message", x.message}, {"path", x.path}, {"hint", x.hint}});
    };
    if (e.details.empty()) arr.push_back(one(e));
    for (const auto& d : e.details) arr.push_back(one(d));
    return json::writeCompact(arr);
}
bool CLAP_ABI semSchema(const clap_plugin_t* pl, const clap_ostream_t* out) {
    json::Value doc = json::Value::object();
    doc["schema"] = "supple.semantic-schema/1.0";
    doc["plugin"]["id"] = pl->desc->id;
    doc["patch_type"] = kGainPatch;
    doc["params"] = json::parse(kGainDescriptions).value();
    if (G(pl)->mismatchedId) doc["params"]["gain"]["id"] = 42;
    if (G(pl)->malformedSchema) doc["params"]["gain"]["min"] = "bad";
    if (G(pl)->badCurve) doc["params"]["gain"]["curve"] = "pow:invalid";
    doc["patch"]["type"] = "object";
    return writeString(out, json::writeCompact(doc));
}
bool CLAP_ABI semGetPatch(const clap_plugin_t* pl, uint32_t detail, const clap_ostream_t* out) {
    if (G(pl)->missingValue) {
        auto doc = gainPatch(G(pl)->current(), false);
        doc["params"] = json::Value::object();
        return writeString(out, json::writeCompact(doc));
    }
    return writeString(out, json::writeCanonical(gainPatch(
                                G(pl)->current(), detail == CLAP_SUPPLE_PATCH_DETAIL_CHANGED)));
}
bool CLAP_ABI semSetPatch(const clap_plugin_t* pl, uint32_t mode, const char* text, uint32_t size,
                          const clap_ostream_t* errors) {
    if (!checkGainMain(pl)) return false;
    if (G(pl)->slowPatch) {
        gPatchStarts.fetch_add(1, std::memory_order_release);
        gPatchStarts.notify_all();
        std::this_thread::sleep_for(std::chrono::milliseconds(120));
    }
    if (G(pl)->rejectPatch) {
        if (errors) writeString(errors, errorsJson(Error("fixture.reject", "patch rejected")));
        return false;
    }
    auto doc = json::parse(std::string_view(text, size));
    if (!doc) {
        if (errors) writeString(errors, errorsJson(doc.error()));
        return false;
    }
    const auto result =
        readGainPatch(mode == CLAP_SUPPLE_SET_REPLACE
                          ? *doc
                          : json::mergePatch(gainPatch(G(pl)->current(), false), *doc));
    if (!result) {
        if (errors) writeString(errors, errorsJson(result.error()));
        return false;
    }
    if (mode == CLAP_SUPPLE_SET_VALIDATE_ONLY) return true;
    ++G(pl)->hostDeliveries;
    G(pl)->gainDb = (*result)[0];
    const int latency = static_cast<int>((*result)[1]);
    if (latency != G(pl)->latencyChoice.exchange(latency) && G(pl)->host->request_restart)
        G(pl)->host->request_restart(G(pl)->host);
    if (G(pl)->patchRescan) {
        const auto* hp = static_cast<const clap_host_params_t*>(
            G(pl)->host->get_extension(G(pl)->host, CLAP_EXT_PARAMS));
        if (hp) hp->rescan(G(pl)->host, G(pl)->patchRescan);
    }
    // GainControl::patchEffect: what this patch does besides its values.
    switch (std::exchange(G(pl)->patchEffect, 0u)) {
        case 1:  // a latency change, without the restart CLAP asks for
            G(pl)->activeLatency = 16;
            break;
        case 2:  // asks the host to clear the gain's automation
            if (const auto* hp = static_cast<const clap_host_params_t*>(
                    G(pl)->host->get_extension(G(pl)->host, CLAP_EXT_PARAMS)))
                hp->clear(G(pl)->host, 0, CLAP_PARAM_CLEAR_AUTOMATIONS);
            break;
        case 3:  // asks to process (an inactive instance is then activated)
            G(pl)->host->request_process(G(pl)->host);
            break;
        case 4:  // likewise, and that activation fails
            G(pl)->failActivate = true;
            G(pl)->host->request_process(G(pl)->host);
            break;
        default:
            break;
    }
    return true;
}
bool CLAP_ABI semDescribe(const clap_plugin_t* pl, uint32_t detail, const clap_ostream_t* out) {
    std::string text;
    const GainValues values = G(pl)->current();
    for (std::size_t i = 0; i < values.size(); ++i)
        if (detail != CLAP_SUPPLE_PATCH_DETAIL_CHANGED || values[i] != kGainTable[i].def)
            text += (text.empty() ? "" : "; ") + std::string(kGainTable[i].name) + " " +
                    params::format(kGainTable[i], values[i]);
    return writeString(out, "Gain: " + (text.empty() ? "default settings" : text));
}
const clap_plugin_supple_semantic_params_t kGainSemantic = {
    offsetof(clap_plugin_supple_semantic_params_t, get_factory_patches),
    semSchema,
    semGetPatch,
    semSetPatch,
    semDescribe,
    nullptr};

void gainEditorEdit(const clap_plugin_t* pl, double value, std::uint32_t flags) {
    G(pl)->gainDb = value;
    G(pl)->editorFlags = flags;
    G(pl)->editorPending = true;
    const auto* hp = static_cast<const clap_host_params_t*>(
        G(pl)->host->get_extension(G(pl)->host, CLAP_EXT_PARAMS));
    hp->request_flush(G(pl)->host);
}
std::uint32_t gainHostDeliveries(const clap_plugin_t* pl) { return G(pl)->hostDeliveries.load(); }
void gainRequestLatency(const clap_plugin_t* pl, bool delayed) {
    G(pl)->latencyChoice = delayed ? 1 : 0;
    G(pl)->host->request_restart(G(pl)->host);
}
std::uint32_t gainCreates() { return gGainCreates.load(); }
void gainPatchRescan(const clap_plugin_t* pl, std::uint32_t flags) { G(pl)->patchRescan = flags; }
void gainPatchEffect(const clap_plugin_t* pl, std::uint32_t effect) { G(pl)->patchEffect = effect; }
void gainHand(const clap_plugin_t* pl, double db, std::uint32_t what) {
    if (!(what & 4)) G(pl)->gainDb = db;
    G(pl)->hand = 8 | (what & 7);
    const auto* hp = static_cast<const clap_host_params_t*>(
        G(pl)->host->get_extension(G(pl)->host, CLAP_EXT_PARAMS));
    hp->request_flush(G(pl)->host);
}
const test::GainControl kGainControl{.edit = gainEditorEdit,
                                     .deliveries = gainHostDeliveries,
                                     .latency = gainRequestLatency,
                                     .creates = gainCreates,
                                     .patchRescan = gainPatchRescan,
                                     .patchEffect = gainPatchEffect,
                                     .hand = gainHand};
const void* CLAP_ABI gainExt(const clap_plugin_t* pl, const char* id) {
    if (!std::strcmp(id, test::kGainControlId)) return &kGainControl;
    if (!std::strcmp(id, CLAP_EXT_PARAMS)) return &kGainParams;
    if (!std::strcmp(id, CLAP_EXT_LATENCY)) return &kGainLatency;
    if (!std::strcmp(id, CLAP_EXT_STATE)) return &kGainState;
    if (!std::strcmp(id, CLAP_EXT_AUDIO_PORTS)) return &kGainPorts;
    if (checkedGain(pl) && !std::strcmp(id, CLAP_EXT_NOTE_PORTS)) return &kSineNotes;
    if (!std::strcmp(id, CLAP_EXT_SUPPLE_SEMANTIC_PARAMS))
        return G(pl)->noSemantic ? nullptr : &kGainSemantic;
    return nullptr;
}

bool CLAP_ABI gainActivate(const clap_plugin_t* pl, double, uint32_t, uint32_t) {
    observe("activate");
    if (!checkGainMain(pl)) return false;
    if (std::exchange(G(pl)->failActivate, false)) return false;
    gainGate(supple::test::GatedCall::Activate);
    // A gated params flush must happen: ask for one, as a plug-in whose
    // values changed would. While active, the host serves it on the audio
    // thread's next flush or block.
    if (auto* gate = gLifecycleGate.load(std::memory_order_acquire);
        gate && gate[3].load(std::memory_order_acquire) ==
                    static_cast<unsigned>(supple::test::GatedCall::Flush))
        if (const auto* hp = static_cast<const clap_host_params_t*>(
                G(pl)->host->get_extension(G(pl)->host, CLAP_EXT_PARAMS)))
            hp->request_flush(G(pl)->host);
    auto* g = G(pl);
    g->activeLatency = g->latencyChoice ? 64 : 0;
    std::memset(g->delay, 0, sizeof(g->delay));
    g->delayPos = 0;
    g->gain = Gain::dbToGain(g->gainDb);
    g->gainMod = 0.0;
    return true;
}

clap_process_status CLAP_ABI gainProcess(const clap_plugin_t* pl, const clap_process_t* p) {
    observe("process");
    gainGate(supple::test::GatedCall::Process);
    auto* g = G(pl);
    gainEditorOutput(pl, p->out_events);
    const uint32_t n = p->frames_count;
    const uint32_t nev = p->in_events->size(p->in_events);
    uint32_t ev = 0;
    for (uint32_t i = 0; i < n; ++i) {
        while (ev < nev) {
            const auto* h = p->in_events->get(p->in_events, ev);
            if (h->time > i) break;
            if (h->type == CLAP_EVENT_PARAM_VALUE) {
                const auto* pv = reinterpret_cast<const clap_event_param_value_t*>(h);
                g->applyParam(pv->param_id, pv->value);
            } else if (h->type == CLAP_EVENT_PARAM_MOD) {
                const auto* pm = reinterpret_cast<const clap_event_param_mod_t*>(h);
                if (pm->param_id == 0) g->gainMod = pm->amount;
            }
            ++ev;
        }
        // No smoothing: tests check sample-exact changes. Modulation adds in CLAP units.
        const double clap = params::toClap(kGainTable[0], g->gainDb) + g->gainMod;
        g->gain = Gain::dbToGain(params::fromClap(kGainTable[0], std::clamp(clap, 0.0, 1.0)));
        for (int c = 0; c < 2; ++c) {
            float x = p->audio_inputs_count > 0 ? p->audio_inputs[0].data32[c][i] : 0.0f;
            if (g->activeLatency) {
                float& slot = g->delay[c][g->delayPos];
                const float delayed = slot;
                slot = x;
                x = delayed;
            }
            p->audio_outputs[0].data32[c][i] = static_cast<float>(static_cast<double>(x) * g->gain);
        }
        if (g->activeLatency) g->delayPos = (g->delayPos + 1) % 64;
    }
    return CLAP_PROCESS_CONTINUE;
}

// --- sine -------------------------------------------------------------------------

const clap_plugin_descriptor_t* sineDescriptor() {
    static const char* features[] = {CLAP_PLUGIN_FEATURE_INSTRUMENT,
                                     CLAP_PLUGIN_FEATURE_SYNTHESIZER, nullptr};
    static const clap_plugin_descriptor_t d = {CLAP_VERSION_INIT,
                                               "com.suppleaudio.test.sine",
                                               "Test Sine",
                                               "Supple Audio",
                                               "",
                                               "",
                                               "",
                                               "0.1.0",
                                               "Sine fixture",
                                               features};
    return &d;
}

struct Voice {
    bool on = false;
    int key = 0, channel = 0;
    int32_t noteId = -1;
    double phase = 0, inc = 0, amp = 0;
};
struct Sine {
    clap_plugin_t plugin{};
    const clap_host_t* host = nullptr;
    double sampleRate = 48000;
    Voice voices[8];
};
Sine* S(const clap_plugin_t* p) { return static_cast<Sine*>(p->plugin_data); }

uint32_t CLAP_ABI sinePortCount(const clap_plugin_t*, bool isInput) { return isInput ? 0 : 1; }
bool CLAP_ABI sinePortGet(const clap_plugin_t* p, uint32_t index, bool isInput,
                          clap_audio_port_info_t* info) {
    if (isInput) return false;
    return gainPortGet(p, index, false, info);
}
const clap_plugin_audio_ports_t kSinePorts = {sinePortCount, sinePortGet};
uint32_t CLAP_ABI sineNoteCount(const clap_plugin_t*, bool isInput) { return isInput ? 1 : 0; }
bool CLAP_ABI sineNoteGet(const clap_plugin_t*, uint32_t index, bool isInput,
                          clap_note_port_info_t* info) {
    if (!isInput || index != 0) return false;
    std::memset(info, 0, sizeof(*info));
    info->supported_dialects = CLAP_NOTE_DIALECT_CLAP | CLAP_NOTE_DIALECT_MIDI;
    info->preferred_dialect = CLAP_NOTE_DIALECT_CLAP;
    std::snprintf(info->name, sizeof(info->name), "Notes");
    return true;
}
const clap_plugin_note_ports_t kSineNotes = {sineNoteCount, sineNoteGet};
bool CLAP_ABI sineSave(const clap_plugin_t*, const clap_ostream_t* out) {
    const std::uint8_t version = 1;
    return out->write(out, &version, 1) == 1;
}
bool CLAP_ABI sineLoad(const clap_plugin_t*, const clap_istream_t* in) {
    std::uint8_t version = 0;
    return in->read(in, &version, 1) == 1 && version == 1;
}
const clap_plugin_state_t kSineState = {sineSave, sineLoad};
const void* CLAP_ABI sineExt(const clap_plugin_t*, const char* id) {
    if (!std::strcmp(id, CLAP_EXT_STATE)) return &kSineState;
    if (!std::strcmp(id, CLAP_EXT_AUDIO_PORTS)) return &kSinePorts;
    if (!std::strcmp(id, CLAP_EXT_NOTE_PORTS)) return &kSineNotes;
    return nullptr;
}
bool CLAP_ABI sineActivate(const clap_plugin_t* pl, double sr, uint32_t, uint32_t) {
    S(pl)->sampleRate = sr;
    for (auto& v : S(pl)->voices) v = {};
    return true;
}
void noteOn(Sine* s, int channel, int key, int32_t id, double velocity) {
    for (auto& v : s->voices) {
        if (v.on) continue;
        v = {true,
             key,
             channel,
             id,
             0.0,
             440.0 * std::pow(2.0, (key - 69) / 12.0) / s->sampleRate,
             0.25 * velocity};
        return;
    }
}
void noteOff(Sine* s, const clap_output_events_t* out, uint32_t time, int channel, int key) {
    for (auto& v : s->voices) {
        if (!v.on || v.key != key || v.channel != channel) continue;
        v.on = false;
        clap_event_note_t end{};
        end.header = {sizeof(end), time, CLAP_CORE_EVENT_SPACE_ID, CLAP_EVENT_NOTE_END, 0};
        end.note_id = v.noteId;
        end.key = static_cast<int16_t>(key);
        end.channel = static_cast<int16_t>(channel);
        out->try_push(out, &end.header);
    }
}
clap_process_status CLAP_ABI sineProcess(const clap_plugin_t* pl, const clap_process_t* p) {
    auto* s = S(pl);
    const uint32_t n = p->frames_count;
    const uint32_t nev = p->in_events->size(p->in_events);
    uint32_t ev = 0;
    float* L = p->audio_outputs[0].data32[0];
    float* R = p->audio_outputs[0].data32[1];
    for (uint32_t i = 0; i < n; ++i) {
        while (ev < nev) {
            const auto* h = p->in_events->get(p->in_events, ev);
            if (h->time > i) break;
            if (h->type == CLAP_EVENT_NOTE_ON || h->type == CLAP_EVENT_NOTE_OFF) {
                const auto* ne = reinterpret_cast<const clap_event_note_t*>(h);
                if (h->type == CLAP_EVENT_NOTE_ON)
                    noteOn(s, ne->channel, ne->key, ne->note_id, ne->velocity);
                else
                    noteOff(s, p->out_events, i, ne->channel, ne->key);
            } else if (h->type == CLAP_EVENT_MIDI) {
                const auto* m = reinterpret_cast<const clap_event_midi_t*>(h);
                const int status = m->data[0] & 0xf0, ch = m->data[0] & 0x0f;
                if (status == 0x90 && m->data[2] > 0)
                    noteOn(s, ch, m->data[1], -1, m->data[2] / 127.0);
                else if (status == 0x80 || (status == 0x90 && m->data[2] == 0))
                    noteOff(s, p->out_events, i, ch, m->data[1]);
            }
            ++ev;
        }
        double y = 0;
        for (auto& v : s->voices) {
            if (!v.on) continue;
            y += v.amp * std::sin(2.0 * M_PI * v.phase);
            v.phase += v.inc;
            v.phase -= std::floor(v.phase);
        }
        L[i] = R[i] = static_cast<float>(y);
    }
    return CLAP_PROCESS_CONTINUE;
}

// --- edge -------------------------------------------------------------------------

const clap_plugin_descriptor_t* edgeDescriptor() {
    static const char* features[] = {CLAP_PLUGIN_FEATURE_AUDIO_EFFECT, nullptr};
    static const clap_plugin_descriptor_t d = {
        CLAP_VERSION_INIT, "com.suppleaudio.test.edge", "Test Edge", "Supple Audio", "", "", "",
        "0.1.0",           "Host edge-case fixture",    features};
    return &d;
}

const clap_host_t* gEditorHost = nullptr;

struct Edge {
    clap_plugin_t plugin{};
    const clap_host_t* host = nullptr;
#if defined(_WIN32)
    bool dpiAwareOnCreate = AreDpiAwarenessContextsEqual(
        GetThreadDpiAwarenessContext(), DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
#endif
    // Loaded on the main thread while the audio thread may flush or process
    // (both allowed by CLAP), so each byte is atomic.
    std::atomic<std::uint8_t> config[4] = {0, 0, 0, 0};
    std::atomic<int> flushes{0};
    int timerCalls = 0, activations = 0, mainCalls = 0;
    std::atomic<int> processCalls{0};
    std::atomic<bool> removed{false};
    std::atomic<bool> processing{false};
    std::atomic<int> editorPending{0}, hostDeliveries{0};
    std::atomic<double> editorValue{0};
    std::vector<std::array<float, 2>> delay;
    std::size_t delayPos = 0;
    double sampleRate = 48000;
    // Mode 21 rings on for a few hundred frames and says to call it until it is quiet, mode 22
    // echoes what it heard after its tail and says to call it for as long.
    std::array<float, 2> ring{};
    // Of the modes that edgeRests plays: the frames since it was reset, the key that is down, the
    // frames since it was struck, and those of the calls without input since the last with some.
    std::uint64_t played = 0, heldFor = 0, unheard = 0;
    int heldKey = -1;
    clap_id timers[2] = {CLAP_INVALID_ID, CLAP_INVALID_ID};
    // A display-free editor (gap log #39): it records the parent window it is
    // given (read back as parameter 8) and asks for a resize when shown.
    bool guiCreated = false, guiShown = false;
    std::uint32_t guiCreates = 0;
    std::uint64_t guiParent = 0;
    std::uint32_t guiWidth = 300, guiHeight = 200;
    // The last display scale the host set (parameter 11) and how many times
    // (12). Mode 7 rescales its own size in response, as a plug-in may.
    double guiScale = 0;
    std::uint32_t guiScaleCalls = 0;
    // Mode 37: the parameter values echoed one process call late (audio thread).
    std::array<clap_event_param_value_t, 512> late{};
    std::size_t lateCount = 0;
};
Edge* E(const clap_plugin_t* p) { return static_cast<Edge*>(p->plugin_data); }

// Modes 36 and 37 (echoes) add parameters 20 and 21, automatable like 7.
bool edgeEchoes(const clap_plugin_t* pl) {
    return E(pl)->config[0] == 36 || E(pl)->config[0] == 37;
}
uint32_t CLAP_ABI edgeParamCount(const clap_plugin_t* pl) {
    return edgeEchoes(pl) ? 4 : E(pl)->removed ? 1 : 2;
}
bool CLAP_ABI edgeParamInfo(const clap_plugin_t* pl, uint32_t index, clap_param_info_t* info) {
    if (index > (edgeEchoes(pl) ? 3u : 1u)) return false;
    std::memset(info, 0, sizeof(*info));
    if (index >= 2) {
        info->id = index == 2 ? 20 : 21;
        info->flags = CLAP_PARAM_IS_AUTOMATABLE;
        std::snprintf(info->name, sizeof(info->name), index == 2 ? "Extra A" : "Extra B");
        info->max_value = 1e9;
        return true;
    }
    info->id = index == 0 && !E(pl)->removed ? 7 : 8;
    // Mode 53: a state-dependent macro parameter, absent in the default state.
    if (E(pl)->config[0] == 53 && index == 0) info->id = 105;
    // Mode 33: an editor that emits outputs for a read-only (display) parameter.
    info->flags = E(pl)->config[0] >= 11 && E(pl)->config[0] != 33 ? CLAP_PARAM_IS_AUTOMATABLE
                                                                   : CLAP_PARAM_IS_READONLY;
    if (E(pl)->config[0] == 53 && index == 0) info->flags |= CLAP_PARAM_IS_MODULATABLE;
    std::snprintf(info->name, sizeof(info->name), index == 0 ? "Flushes" : "Editor parent");
    if (E(pl)->config[0] == 51) {
        std::memset(info->name, 'N', sizeof(info->name));
        std::memset(info->module, 'M', sizeof(info->module));
    }
    info->max_value = index == 0 ? 1e9 : 1e15;
    return true;
}
bool CLAP_ABI edgeParamValue(const clap_plugin_t* pl, clap_id id, double* out) {
#if defined(_WIN32)
    if (id == 13) {
        *out = E(pl)->dpiAwareOnCreate ? 1 : 0;
        return true;
    }
#endif
    if (id == 8) {
        *out = E(pl)->config[0] >= 30 ? E(pl)->hostDeliveries.load()
                                      : static_cast<double>(E(pl)->guiParent);
        return true;
    }
    if (id == 10) {
        *out = E(pl)->mainCalls;
        return true;
    }
    if ((id == 20 || id == 21) && edgeEchoes(pl)) {
        *out = 0;
        return true;
    }
    if (id == 11 || id == 12) {
        *out = id == 11 ? E(pl)->guiScale : E(pl)->guiScaleCalls;
        return true;
    }
    if (id == 9) {
        *out = E(pl)->timerCalls;
        return true;
    }
    if (id != 7 && !(id == 105 && E(pl)->config[0] == 53)) return false;
    *out = E(pl)->config[0] >= 30 ? E(pl)->editorValue.load() : E(pl)->flushes.load();
    return true;
}
bool CLAP_ABI edgeValueToText(const clap_plugin_t* pl, clap_id, double v, char* out,
                              uint32_t size) {
    if (E(pl)->config[0] == 51) {
        std::memset(out, 'V', size);
        return true;
    }
    std::snprintf(out, size, "%d", static_cast<int>(v));
    return true;
}
bool CLAP_ABI edgeTextToValue(const clap_plugin_t*, clap_id, const char*, double*) { return false; }
void edgeEditorOutput(const clap_plugin_t* pl, const clap_output_events_t* out, bool idle) {
    auto& edge = *E(pl);
    const int phase = edge.editorPending.load();
    if (!phase) return;
    clap_event_param_gesture_t gesture{};
    gesture.header = {sizeof(gesture), 0, CLAP_CORE_EVENT_SPACE_ID, CLAP_EVENT_PARAM_GESTURE_BEGIN,
                      CLAP_EVENT_IS_LIVE};
    gesture.param_id = 7;
    if (phase == 1) out->try_push(out, &gesture.header);
    clap_event_param_value_t value{};
    value.header = {
        sizeof(value), 0, CLAP_CORE_EVENT_SPACE_ID, CLAP_EVENT_PARAM_VALUE,
        CLAP_EVENT_IS_LIVE | (edge.config[0] == 31 ? std::uint32_t{CLAP_EVENT_DONT_RECORD} : 0U)};
    value.param_id = 7;
    value.value = idle || phase == 2 ? 10 : 5;
    value.note_id = value.port_index = value.channel = value.key = -1;
    edge.editorValue = value.value;
    const int repeats = edge.config[0] == 32 ? 2000 : 1;
    for (int i = 0; i < repeats; ++i) out->try_push(out, &value.header);
    if (idle || phase == 2) {
        gesture.header.type = CLAP_EVENT_PARAM_GESTURE_END;
        out->try_push(out, &gesture.header);
        edge.editorPending = 0;
    } else
        edge.editorPending = 2;
}
void edgeHostInput(const clap_plugin_t* pl, const clap_input_events_t* in) {
    if (E(pl)->config[0] < 30) return;
    for (uint32_t i = 0; i < in->size(in); ++i) {
        const auto* h = in->get(in, i);
        if (h->type == CLAP_EVENT_PARAM_VALUE) {
            ++E(pl)->hostDeliveries;
            if (reinterpret_cast<const clap_event_param_value_t*>(h)->param_id == 7)
                E(pl)->editorValue = reinterpret_cast<const clap_event_param_value_t*>(h)->value;
        }
    }
}
// Mode 36: each parameter value the host sends comes straight back as the plug-in's output, as
// some plug-ins echo them: the host must not take it for the plug-in's own edit. Mode 37 sends
// them back one call later (an echo a block late).
void edgeEcho(const clap_plugin_t* pl, const clap_input_events_t* in,
              const clap_output_events_t* out) {
    if (!edgeEchoes(pl) || !out) return;
    Edge& edge = *E(pl);
    if (edge.config[0] == 37) {
        for (std::size_t i = 0; i < edge.lateCount; ++i) out->try_push(out, &edge.late[i].header);
        edge.lateCount = 0;
    }
    for (uint32_t i = 0; i < in->size(in); ++i) {
        const auto* h = in->get(in, i);
        if (h->space_id != CLAP_CORE_EVENT_SPACE_ID || h->type != CLAP_EVENT_PARAM_VALUE) continue;
        clap_event_param_value_t echo = *reinterpret_cast<const clap_event_param_value_t*>(h);
        echo.header.flags = CLAP_EVENT_IS_LIVE;
        echo.header.time = 0;
        if (edge.config[0] == 36)
            out->try_push(out, &echo.header);
        else if (edge.lateCount < edge.late.size())
            edge.late[edge.lateCount++] = echo;
    }
}
void CLAP_ABI edgeFlush(const clap_plugin_t* pl, const clap_input_events_t* in,
                        const clap_output_events_t* out) {
    const auto value = ++E(pl)->flushes;
    edgeHostInput(pl, in);
    edgeEcho(pl, in, out);
    if (E(pl)->config[0] >= 30 && !E(pl)->processing) edgeEditorOutput(pl, out, true);
    if (E(pl)->config[0] != 9 && E(pl)->config[0] != 10) return;
    const int repeats = E(pl)->config[0] == 10 ? 600 : 1;
    for (int i = 0; i < repeats; ++i) {
        clap_event_param_gesture_t gesture{};
        gesture.header = {sizeof(gesture), 0, CLAP_CORE_EVENT_SPACE_ID,
                          CLAP_EVENT_PARAM_GESTURE_BEGIN, CLAP_EVENT_IS_LIVE};
        gesture.param_id = 7;
        out->try_push(out, &gesture.header);
        clap_event_param_value_t param{};
        param.header = {sizeof(param), 0, CLAP_CORE_EVENT_SPACE_ID, CLAP_EVENT_PARAM_VALUE,
                        CLAP_EVENT_IS_LIVE | CLAP_EVENT_DONT_RECORD};
        param.param_id = 7;
        param.value = value;
        param.note_id = param.port_index = param.channel = param.key = -1;
        out->try_push(out, &param.header);
        gesture.header.type = CLAP_EVENT_PARAM_GESTURE_END;
        out->try_push(out, &gesture.header);
    }
}
const clap_plugin_params_t kEdgeParams = {edgeParamCount,  edgeParamInfo,   edgeParamValue,
                                          edgeValueToText, edgeTextToValue, edgeFlush};
uint32_t CLAP_ABI edgeTail(const clap_plugin_t* pl) {
    const auto& c = E(pl)->config;
    const auto tail = static_cast<uint32_t>(c[1].load()) |
                      (static_cast<uint32_t>(c[2].load()) << 8) |
                      (static_cast<uint32_t>(c[3].load()) << 16);
    if (tail == 0xffffff) return INT32_MAX;
    // Mode 20: a tail learned while processing (a delay hearing the tempo).
    return c[0] == 49 ? 0 : c[0] == 20 && E(pl)->processCalls > 0 ? 2 * tail : tail;
}
const clap_plugin_tail_t kEdgeTail = {edgeTail};
bool CLAP_ABI edgeStateSave(const clap_plugin_t* pl, const clap_ostream_t* os) {
    std::array<std::uint8_t, 4> state;
    if (E(pl)->config[0] == 55) ++E(pl)->config[2];  // Mode 55: no two states are the same
    for (std::size_t i = 0; i < 4; ++i) state[i] = E(pl)->config[i].load();
    if (state[0] >= 30 && state[0] != 49)
        state[1] = static_cast<std::uint8_t>(E(pl)->editorValue.load());
    return state[0] != 7 && os->write(os, state.data(), 4) == 4;
}
bool CLAP_ABI edgeStateLoad(const clap_plugin_t* pl, const clap_istream_t* is) {
    if (E(pl)->config[0] == 8) return false;
    std::uint8_t buf[4];
    if (is->read(is, buf, 4) != 4) return false;
    const auto oldMode = E(pl)->config[0].load();
    for (std::size_t i = 0; i < 4; ++i) E(pl)->config[i].store(buf[i]);
    if (buf[0] >= 30) E(pl)->editorValue = buf[1];
    if (buf[0] == 2 || buf[0] == 43 || buf[0] == 47) {
        const auto* timer = static_cast<const clap_host_timer_support_t*>(
            E(pl)->host->get_extension(E(pl)->host, CLAP_EXT_TIMER_SUPPORT));
        timer->register_timer(E(pl)->host, 0, &E(pl)->timers[0]);
        timer->register_timer(E(pl)->host, 0, &E(pl)->timers[1]);
    }
    if (buf[0] == 5 || buf[0] == 49) E(pl)->host->request_restart(E(pl)->host);
    const auto* hp = static_cast<const clap_host_params_t*>(
        E(pl)->host->get_extension(E(pl)->host, CLAP_EXT_PARAMS));
    if (hp && (oldMode == 53 || buf[0] == 53)) hp->rescan(E(pl)->host, CLAP_PARAM_RESCAN_ALL);
    if (buf[0] == 20) {
        E(pl)->host->request_process(E(pl)->host);
        hp->clear(E(pl)->host, 7, CLAP_PARAM_CLEAR_AUTOMATIONS);
        hp->clear(E(pl)->host, 8, CLAP_PARAM_CLEAR_MODULATIONS);
    }
    if (buf[0] == 21) {
        hp->clear(E(pl)->host, 7, CLAP_PARAM_CLEAR_ALL);
        hp->rescan(E(pl)->host, CLAP_PARAM_RESCAN_ALL);
        hp->clear(E(pl)->host, 8, CLAP_PARAM_CLEAR_ALL);
    }
    if (hp) hp->request_flush(E(pl)->host);
    return true;
}
const clap_plugin_state_t kEdgeState = {edgeStateSave, edgeStateLoad};
bool CLAP_ABI edgeGuiApi(const clap_plugin_t*, const char* api, bool floating) {
#if defined(__APPLE__)
    return !floating && !std::strcmp(api, CLAP_WINDOW_API_COCOA);
#elif defined(_WIN32)
    return !floating && !std::strcmp(api, CLAP_WINDOW_API_WIN32);
#else
    return !floating && !std::strcmp(api, CLAP_WINDOW_API_X11);
#endif
}
bool CLAP_ABI edgeGuiPreferred(const clap_plugin_t*, const char** api, bool* floating) {
#if defined(__APPLE__)
    *api = CLAP_WINDOW_API_COCOA;
#elif defined(_WIN32)
    *api = CLAP_WINDOW_API_WIN32;
#else
    *api = CLAP_WINDOW_API_X11;
#endif
    *floating = false;
    return true;
}
bool CLAP_ABI edgeGuiCreate(const clap_plugin_t* pl, const char* api, bool floating) {
    if (!edgeGuiApi(pl, api, floating) || E(pl)->guiCreated) return false;
    E(pl)->guiCreated = true;
    ++E(pl)->guiCreates;
    return true;
}
void CLAP_ABI edgeGuiDestroy(const clap_plugin_t* pl) {
    E(pl)->guiCreated = E(pl)->guiShown = false;
    E(pl)->guiParent = 0;
}
bool CLAP_ABI edgeGuiScale(const clap_plugin_t* pl, double scale) {
    E(pl)->guiScale = scale;
    ++E(pl)->guiScaleCalls;
    if (E(pl)->config[0] == 7) {
        E(pl)->guiWidth = static_cast<std::uint32_t>(std::lround(300 * scale));
        E(pl)->guiHeight = static_cast<std::uint32_t>(std::lround(200 * scale));
    }
    return true;
}
bool CLAP_ABI edgeGuiGetSize(const clap_plugin_t* pl, uint32_t* w, uint32_t* h) {
    if (E(pl)->config[0] == 3) return false;
    *w = E(pl)->guiWidth;
    *h = E(pl)->guiHeight;
    return true;
}
bool CLAP_ABI edgeGuiCanResize(const clap_plugin_t*) { return true; }
bool CLAP_ABI edgeGuiHints(const clap_plugin_t*, clap_gui_resize_hints_t* hints) {
    *hints = {true, true, false, 0, 0};
    return true;
}
bool CLAP_ABI edgeGuiAdjust(const clap_plugin_t*, uint32_t* w, uint32_t* h) {
    *w = std::max<uint32_t>(*w, 100);
    *h = std::max<uint32_t>(*h, 100);
    return true;
}
bool CLAP_ABI edgeGuiSetSize(const clap_plugin_t* pl, uint32_t w, uint32_t h) {
    E(pl)->guiWidth = w;
    E(pl)->guiHeight = h;
    return true;
}
bool CLAP_ABI edgeGuiParent(const clap_plugin_t* pl, const clap_window_t* window) {
    if (!E(pl)->guiCreated || !edgeGuiApi(pl, window->api, false)) return false;
    E(pl)->guiParent = !std::strcmp(window->api, CLAP_WINDOW_API_X11)
                           ? window->x11
                           : reinterpret_cast<std::uintptr_t>(window->ptr);
    return true;
}
bool CLAP_ABI edgeGuiTransient(const clap_plugin_t*, const clap_window_t*) { return false; }
void CLAP_ABI edgeGuiTitle(const clap_plugin_t*, const char*) {}
bool CLAP_ABI edgeGuiShow(const clap_plugin_t* pl) {
    if (E(pl)->config[0] == 4) return false;
    E(pl)->guiShown = true;
    if (E(pl)->config[0] >= 30) E(pl)->editorPending = 1;
    // Mode 54 asks for nothing: what its editor set waits for its process().
    if (E(pl)->config[0] == 9 || E(pl)->config[0] == 10 ||
        (E(pl)->config[0] >= 30 && E(pl)->config[0] != 54)) {
        const auto* params = static_cast<const clap_host_params_t*>(
            E(pl)->host->get_extension(E(pl)->host, CLAP_EXT_PARAMS));
        params->request_flush(E(pl)->host);
    }
    gEditorHost = E(pl)->host;
    const auto* gui =
        static_cast<const clap_host_gui_t*>(E(pl)->host->get_extension(E(pl)->host, CLAP_EXT_GUI));
    if (gui) {
        gui->request_resize(E(pl)->host, 320, 240);
        if (E(pl)->config[0] == 47 && E(pl)->guiCreates == 1) gui->closed(E(pl)->host, false);
        // Mode 56: two keys its editor has no use for, a character's and one without any.
        if (E(pl)->config[0] == 56) {
            const auto* keys = static_cast<const clap_host_supple_editor_keys_t*>(
                E(pl)->host->get_extension(E(pl)->host, CLAP_EXT_SUPPLE_EDITOR_KEYS));
            if (keys) {
                keys->unused(E(pl)->host, ' ', 0);
                keys->unused(E(pl)->host, CLAP_SUPPLE_KEY_USAGE | 0x3Au,
                             CLAP_SUPPLE_KEY_CTRL | CLAP_SUPPLE_KEY_SHIFT);
            }
        }
        if (E(pl)->config[0] == 6) {
            gui->request_show(E(pl)->host);
            gui->request_hide(E(pl)->host);
        }
    }
    return true;
}
bool CLAP_ABI edgeGuiHide(const clap_plugin_t* pl) {
    E(pl)->guiShown = false;
    return true;
}
const clap_plugin_gui_t kEdgeGui = {
    edgeGuiApi,     edgeGuiPreferred, edgeGuiCreate, edgeGuiDestroy, edgeGuiScale,
    edgeGuiGetSize, edgeGuiCanResize, edgeGuiHints,  edgeGuiAdjust,  edgeGuiSetSize,
    edgeGuiParent,  edgeGuiTransient, edgeGuiTitle,  edgeGuiShow,    edgeGuiHide};
void CLAP_ABI edgeTimer(const clap_plugin_t* pl, clap_id id) {
    auto& edge = *E(pl);
    const auto* timer = static_cast<const clap_host_timer_support_t*>(
        edge.host->get_extension(edge.host, CLAP_EXT_TIMER_SUPPORT));
    ++edge.timerCalls;
    if (edge.config[0] == 47) {
        const auto* state = static_cast<const clap_host_state_t*>(
            edge.host->get_extension(edge.host, CLAP_EXT_STATE));
        state->mark_dirty(edge.host);
    }
    if (edge.config[0] == 43) {
        const char done = 't';
        (void)fixtureWrite(edge.config[1], &done, 1);  // main-thread timer receipt
    }
    timer->unregister_timer(edge.host, id);
    if (edge.timerCalls == 1) {
        timer->unregister_timer(edge.host, edge.timers[1]);
        timer->register_timer(edge.host, 0, &edge.timers[0]);
    }
}
const clap_plugin_timer_support_t kEdgeTimer = {edgeTimer};
struct EdgeControl {
    void (*requestProcess)(const clap_plugin_t*);
    void (*rescan)(const clap_plugin_t*, bool);
    void (*clear)(const clap_plugin_t*, clap_id, clap_param_clear_flags);
    void (*restart)(const clap_plugin_t*);
    // State beyond the parameters (a sampler's file): its last byte, then
    // clap.state mark_dirty, as an editor would.
    void (*markDirty)(const clap_plugin_t*, std::uint8_t);
    // clap.params rescan with these flags, the parameter list unchanged.
    void (*rescanFlags)(const clap_plugin_t*, std::uint32_t);
};
void edgeRequestProcess(const clap_plugin_t* pl) { E(pl)->host->request_process(E(pl)->host); }
void edgeRescan(const clap_plugin_t* pl, bool removed) {
    E(pl)->removed = removed;
    const auto* hp = static_cast<const clap_host_params_t*>(
        E(pl)->host->get_extension(E(pl)->host, CLAP_EXT_PARAMS));
    hp->rescan(E(pl)->host, CLAP_PARAM_RESCAN_ALL);
}
void edgeClear(const clap_plugin_t* pl, clap_id id, clap_param_clear_flags flags) {
    const auto* hp = static_cast<const clap_host_params_t*>(
        E(pl)->host->get_extension(E(pl)->host, CLAP_EXT_PARAMS));
    hp->clear(E(pl)->host, id, flags);
}
void edgeRestart(const clap_plugin_t* pl) { E(pl)->host->request_restart(E(pl)->host); }
void edgeMarkDirty(const clap_plugin_t* pl, std::uint8_t value) {
    E(pl)->config[3] = value;
    const auto* hs = static_cast<const clap_host_state_t*>(
        E(pl)->host->get_extension(E(pl)->host, CLAP_EXT_STATE));
    hs->mark_dirty(E(pl)->host);
}
void edgeRescanFlags(const clap_plugin_t* pl, std::uint32_t flags) {
    const auto* hp = static_cast<const clap_host_params_t*>(
        E(pl)->host->get_extension(E(pl)->host, CLAP_EXT_PARAMS));
    hp->rescan(E(pl)->host, flags);
}
const EdgeControl kEdgeControl = {edgeRequestProcess, edgeRescan,    edgeClear,
                                  edgeRestart,        edgeMarkDirty, edgeRescanFlags};
void CLAP_ABI edgeMain(const clap_plugin_t* pl) {
    ++E(pl)->mainCalls;
    if (E(pl)->config[0] == 44) {
        E(pl)->config[3] = 17;
        const auto* state = static_cast<const clap_host_state_t*>(
            E(pl)->host->get_extension(E(pl)->host, CLAP_EXT_STATE));
        state->mark_dirty(E(pl)->host);
        const auto* gui = static_cast<const clap_host_gui_t*>(
            E(pl)->host->get_extension(E(pl)->host, CLAP_EXT_GUI));
        gui->request_resize(E(pl)->host, 400 + E(pl)->mainCalls, 300);
        const auto* tail = static_cast<const clap_host_tail_t*>(
            E(pl)->host->get_extension(E(pl)->host, CLAP_EXT_TAIL));
        tail->changed(E(pl)->host);
        if (E(pl)->mainCalls == 1) E(pl)->host->request_callback(E(pl)->host);
    }
    if (E(pl)->config[0] == 42) {
        const char done = 'm';
        (void)fixtureWrite(E(pl)->config[1], &done, 1);  // main-thread callback receipt
    }
}
uint32_t CLAP_ABI edgeLatency(const clap_plugin_t* pl) {
    const auto& c = E(pl)->config;
    if (c[0] == 49)
        return c[1].load() | (uint32_t(c[2].load()) << 8) | (uint32_t(c[3].load()) << 16);
    return c[0] == 5 ? 64 : 0;
}
const clap_plugin_latency_t kEdgeLatency = {edgeLatency};

void CLAP_ABI edgeFd(const clap_plugin_t* pl, int, clap_posix_fd_flags_t) { ++E(pl)->mainCalls; }
const clap_plugin_posix_fd_support_t kEdgeFd = {edgeFd};

const void* CLAP_ABI edgeExt(const clap_plugin_t* pl, const char* id) {
    if (!std::strcmp(id, "supple.test.edge-host")) return E(pl)->host;
    if (!std::strcmp(id, CLAP_EXT_NOTE_PORTS)) return &kSineNotes;
    if (!std::strcmp(id, "supple.test.edge-control")) return &kEdgeControl;
    if (!std::strcmp(id, CLAP_EXT_LATENCY)) return &kEdgeLatency;
    if (!std::strcmp(id, CLAP_EXT_TIMER_SUPPORT)) return &kEdgeTimer;
    if (!std::strcmp(id, CLAP_EXT_POSIX_FD_SUPPORT)) return &kEdgeFd;
    if (!std::strcmp(id, CLAP_EXT_GUI)) return &kEdgeGui;
    if (!std::strcmp(id, CLAP_EXT_PARAMS)) return &kEdgeParams;
    if (!std::strcmp(id, CLAP_EXT_TAIL)) return &kEdgeTail;
    if (!std::strcmp(id, CLAP_EXT_STATE)) return &kEdgeState;
    if (!std::strcmp(id, CLAP_EXT_AUDIO_PORTS)) return &kGainPorts;
    return nullptr;
}
bool CLAP_ABI edgeActivate(const clap_plugin_t* pl, double rate, uint32_t, uint32_t) {
    E(pl)->sampleRate = rate;
    if (E(pl)->config[0] == 49) {
        E(pl)->delay.assign(edgeLatency(pl), {});
        E(pl)->delayPos = 0;
    }
    E(pl)->ring = {};
    if (E(pl)->config[0] == 22) {
        E(pl)->delay.assign(edgeTail(pl), {});
        E(pl)->delayPos = 0;
    }
    return ++E(pl)->activations == 1 || E(pl)->config[0] != 5;
}
bool CLAP_ABI edgeStart(const clap_plugin_t* pl) {
    E(pl)->processing = E(pl)->config[0] == 0 || E(pl)->config[0] >= 11;
    if (!E(pl)->processing)
        if (const auto* log = static_cast<const clap_host_log_t*>(
                E(pl)->host->get_extension(E(pl)->host, CLAP_EXT_LOG)))
            log->log(E(pl)->host, CLAP_LOG_ERROR, "the edge fixture refuses to start");
    return E(pl)->processing;
}
void CLAP_ABI edgeStop(const clap_plugin_t* pl) { E(pl)->processing = false; }
// What a plug-in that may rest plays where that is hard to tell, none of it by the length of the
// calls. Modes 24 and 25: nothing for kEdgeLate frames after a key goes down, then a constant until
// it is let go; 24 says to call it until it is quiet, 25 while its tail lasts. Mode 26: its input
// times a sine that runs on by itself, a cycle in 9,600 frames; byte 1 is its answer to every
// block, but that it sleeps (4) it says once it was called for more than byte 2 times 100 frames
// without input in any of the calls. Mode 27: the song's first 4,800 frames, a constant, by where
// it is told to be; it sleeps outside them. Mode 28: as 21, for longer, with every other frame 0.
constexpr std::uint64_t kEdgeLate = 60000;
bool edgeRestMode(int mode) { return mode >= 24 && mode <= 28; }
clap_process_status edgeRests(const clap_plugin_t* pl, const clap_process_t* p) {
    Edge& e = *E(pl);
    const int mode = e.config[0];
    const float* const* in = p->audio_inputs[0].data32;
    float* const* out = p->audio_outputs[0].data32;
    const double from =
        p->transport ? double(p->transport->song_pos_seconds) / double(CLAP_SECTIME_FACTOR) : 0;
    const bool playing = p->transport && (p->transport->flags & CLAP_TRANSPORT_IS_PLAYING) != 0;
    bool heard = false, sounds = false;
    uint32_t next = 0;
    for (uint32_t i = 0; i < p->frames_count; ++i, ++e.played) {
        for (; next < p->in_events->size(p->in_events); ++next) {
            const auto* h = p->in_events->get(p->in_events, next);
            if (h->time > i) break;
            if (h->space_id != CLAP_CORE_EVENT_SPACE_ID) continue;
            if (h->type == CLAP_EVENT_NOTE_ON) {
                e.heldKey = reinterpret_cast<const clap_event_note_t*>(h)->key;
                e.heldFor = 0;
            } else if (h->type == CLAP_EVENT_NOTE_OFF || h->type == CLAP_EVENT_NOTE_CHOKE) {
                e.heldKey = -1;
            }
        }
        const double at = (from + i / e.sampleRate) * e.sampleRate + .5;
        const bool first = playing && at >= 0 && at < 4800;
        sounds |= first;
        for (uint32_t c = 0; c < 2; ++c) {
            const float x = in[c][i];
            heard |= x != 0;
            float y = 0;
            if (mode <= 25)
                y = e.heldKey >= 0 && e.heldFor >= kEdgeLate ? .25f : 0.f;
            else if (mode == 26)
                y = static_cast<float>(double(x) *
                                       std::sin(2 * M_PI * double(e.played % 9600) / 9600));
            else if (mode == 27)
                y = first ? .25f : 0.f;
            else if (e.ring[c] = x + .9995f * e.ring[c]; e.played % 2)
                y = e.ring[c];
            out[c][i] = y;
        }
        ++e.heldFor;
    }
    e.unheard = heard ? 0 : e.unheard + p->frames_count;
    if (mode == 26)
        return e.config[1] == CLAP_PROCESS_SLEEP && e.unheard <= std::uint64_t{e.config[2]} * 100
                   ? CLAP_PROCESS_CONTINUE
                   : clap_process_status(e.config[1].load());
    if (mode == 27) return sounds ? CLAP_PROCESS_CONTINUE : CLAP_PROCESS_SLEEP;
    return mode == 25 ? CLAP_PROCESS_TAIL : CLAP_PROCESS_CONTINUE_IF_NOT_QUIET;
}
clap_process_status CLAP_ABI edgeProcess(const clap_plugin_t* pl, const clap_process_t* p) {
    const auto calls = ++E(pl)->processCalls;
    if (!E(pl)->delay.empty() && E(pl)->config[0] != 22) {
        auto& e = *E(pl);
        for (uint32_t i = 0; i < p->frames_count; ++i) {
            for (uint32_t c = 0; c < 2; ++c) {
                const float input = p->audio_inputs[0].data32[c][i];
                p->audio_outputs[0].data32[c][i] = e.delay[e.delayPos][c];
                e.delay[e.delayPos][c] = input;
            }
            e.delayPos = (e.delayPos + 1) % e.delay.size();
        }
        return CLAP_PROCESS_CONTINUE;
    }
    if (E(pl)->config[0] == 42 || E(pl)->config[0] == 44)
        E(pl)->host->request_callback(E(pl)->host);
    edgeHostInput(pl, p->in_events);
    edgeEcho(pl, p->in_events, p->out_events);
    if (E(pl)->config[0] >= 30) edgeEditorOutput(pl, p->out_events, false);
    clap_event_param_value_t param{};
    param.header = {sizeof(param), 0, CLAP_CORE_EVENT_SPACE_ID, CLAP_EVENT_PARAM_VALUE,
                    CLAP_EVENT_DONT_RECORD | CLAP_EVENT_IS_LIVE};
    param.param_id = 7;
    param.value = 42;
    param.note_id = param.port_index = param.channel = param.key = -1;
    if (E(pl)->config[0] == 40) {
        // Payload storage is present, but the declared event ends at its
        // header. A host must reject it before reading the payload.
        param.header.size = sizeof(clap_event_header_t);
        p->out_events->try_push(p->out_events, &param.header);
        clap_event_param_gesture_t gesture{};
        gesture.header = {sizeof(clap_event_header_t), 0, CLAP_CORE_EVENT_SPACE_ID,
                          CLAP_EVENT_PARAM_GESTURE_BEGIN, 0};
        p->out_events->try_push(p->out_events, &gesture.header);
        gesture.header.type = CLAP_EVENT_PARAM_GESTURE_END;
        p->out_events->try_push(p->out_events, &gesture.header);
        clap_event_note_t end{};
        end.header = {sizeof(clap_event_header_t), 0, CLAP_CORE_EVENT_SPACE_ID, CLAP_EVENT_NOTE_END,
                      0};
        p->out_events->try_push(p->out_events, &end.header);
        param.header.size = sizeof(param);
        p->out_events->try_push(p->out_events, &param.header);
    }
    const bool rests = E(pl)->config[0] == 11 || E(pl)->config[0] == 21 || E(pl)->config[0] == 22 ||
                       edgeRestMode(E(pl)->config[0]);
    if (rests) param.value = calls;
    if (E(pl)->config[0] == 23) param.value = double(p->steady_time);
    if (E(pl)->config[0] == 13) {
        param.note_id = 4;
        param.port_index = 1;
        param.channel = 2;
        param.key = 3;
        for (int repeat = 0; repeat < 300; ++repeat) {
            clap_event_param_gesture_t gesture{};
            gesture.header = {sizeof(gesture), 1, CLAP_CORE_EVENT_SPACE_ID,
                              CLAP_EVENT_PARAM_GESTURE_BEGIN, CLAP_EVENT_IS_LIVE};
            gesture.param_id = 7;
            p->out_events->try_push(p->out_events, &gesture.header);
            param.header.time = 1;
            p->out_events->try_push(p->out_events, &param.header);
            gesture.header.time = 1;
            gesture.header.type = CLAP_EVENT_PARAM_GESTURE_END;
            p->out_events->try_push(p->out_events, &gesture.header);
        }
    } else if (E(pl)->config[0] < 30)
        p->out_events->try_push(p->out_events, &param.header);
    for (uint32_t i = 0; i < p->in_events->size(p->in_events); ++i) {
        const auto* event = p->in_events->get(p->in_events, i);
        if (event->space_id != CLAP_CORE_EVENT_SPACE_ID ||
            (event->type != CLAP_EVENT_NOTE_OFF &&
             !(E(pl)->config[0] == 14 && event->type == CLAP_EVENT_NOTE_ON &&
               reinterpret_cast<const clap_event_note_t*>(event)->note_id == E(pl)->config[1])))
            continue;
        auto end = *reinterpret_cast<const clap_event_note_t*>(event);
        end.header.type = CLAP_EVENT_NOTE_END;
        if (E(pl)->config[0] == 14) {
            const std::uint8_t mask = E(pl)->config[2];
            if (mask & 1) end.note_id = -1;
            if (mask & 2) end.port_index = -1;
            if (mask & 4) end.channel = -1;
            if (mask & 8) end.key = -1;
        }
        p->out_events->try_push(p->out_events, &end.header);
    }
    if (edgeRestMode(E(pl)->config[0])) return edgeRests(pl, p);
    // Mode 50: the scaled-down intermediate is subnormal for |x| < 2^-26, so
    // the output shows this thread's FP environment in normal-range audio.
    const bool probe = E(pl)->config[0] == 50;
    const bool tempoProbe = E(pl)->config[0] == 48;
    const bool placeProbe = E(pl)->config[0] == 46 && p->transport;
    if (E(pl)->config[0] == 21 || E(pl)->config[0] == 22) {
        auto& e = *E(pl);
        for (uint32_t i = 0; i < p->frames_count; ++i) {
            for (uint32_t c = 0; c < 2; ++c) {
                const float x = p->audio_inputs[0].data32[c][i];
                float& y = p->audio_outputs[0].data32[c][i];
                if (e.config[0] == 21)
                    y = e.ring[c] = x + .95f * e.ring[c];
                else
                    y = x + std::exchange(e.delay[e.delayPos][c], x);
            }
            if (e.config[0] == 22) e.delayPos = (e.delayPos + 1) % e.delay.size();
        }
        return e.config[0] == 21 ? CLAP_PROCESS_CONTINUE_IF_NOT_QUIET : CLAP_PROCESS_TAIL;
    }
    for (uint32_t c = 0; c < 2; ++c)
        for (uint32_t i = 0; i < p->frames_count; ++i) {
            const float x = p->audio_inputs[0].data32[c][i];
            p->audio_outputs[0].data32[c][i] =
                tempoProbe ? static_cast<float>(p->transport ? p->transport->tempo / 1000. : 0.)
                : probe    ? x * 0x1p-100f * 0x1p100f
                           : x;
        }
    if (placeProbe)
        for (uint32_t i = 0; i < p->frames_count; ++i)
            p->audio_outputs[0].data32[0][i] = static_cast<float>(
                .125 * (double(p->transport->song_pos_seconds) / double(CLAP_SECTIME_FACTOR) +
                        i * p->transport->tempo / 120 / E(pl)->sampleRate));
    return E(pl)->config[0] == 11 ? CLAP_PROCESS_SLEEP : CLAP_PROCESS_CONTINUE;
}

// --- key mix (sidechain fixture) ------------------------------------------------------------
// Inputs: main (stereo), key (stereo), an extra mono port; outputs: main and
// an auxiliary pair. out = main + key, exactly, so a key's alignment shows in
// the output. A host that does not give every declared port a buffer gets
// CLAP_PROCESS_ERROR. A key port the host deactivated (audio-ports-activation)
// is unrouted: it keys from its main input instead, out = 2 * main.

const clap_plugin_descriptor_t* keyMixDescriptor() {
    static const char* features[] = {CLAP_PLUGIN_FEATURE_AUDIO_EFFECT, nullptr};
    static const clap_plugin_descriptor_t d = {CLAP_VERSION_INIT,
                                               "com.suppleaudio.test.keymix",
                                               "Test Key Mix",
                                               "Supple Audio",
                                               "",
                                               "",
                                               "",
                                               "0.1.0",
                                               "Main plus sidechain key (sidechain tests)",
                                               features};
    return &d;
}
const clap_plugin_descriptor_t* legacyKeyMixDescriptor() {
    static const auto descriptor =
        renamed(*keyMixDescriptor(), "com.suppleaudio.test.legacy-keymix", "Legacy Key Mix");
    return &descriptor;
}
// The same on six channels: a surround input, key and output, and no other port.
constexpr uint32_t kWideKeyMix = 6;
const clap_plugin_descriptor_t* wideKeyMixDescriptor() {
    static const auto descriptor =
        renamed(*keyMixDescriptor(), "com.suppleaudio.test.surround-keymix", "Surround Key Mix");
    return &descriptor;
}

struct KeyMix {
    clap_plugin_t plugin{};
    const clap_host_t* host = nullptr;
    bool keyActive = true;
};
KeyMix* K(const clap_plugin_t* p) { return static_cast<KeyMix*>(p->plugin_data); }
bool wideKeyMix(const clap_plugin_t* p) { return p->desc == wideKeyMixDescriptor(); }
uint32_t CLAP_ABI keyMixPortCount(const clap_plugin_t* p, bool input) {
    return (input ? 3 : 2) - (wideKeyMix(p) ? 1 : 0);
}
bool CLAP_ABI keyMixPortGet(const clap_plugin_t* p, uint32_t index, bool isInput,
                            clap_audio_port_info_t* info) {
    if (index >= keyMixPortCount(p, isInput)) return false;
    std::memset(info, 0, sizeof(*info));
    info->id = index;
    const char* names[2][3] = {{"Out", "Aux Out", ""}, {"In", "Key", "Extra"}};
    std::snprintf(info->name, sizeof(info->name), "%s", names[isInput ? 1 : 0][index]);
    info->flags = index == 0 ? CLAP_AUDIO_PORT_IS_MAIN : 0;
    info->channel_count = wideKeyMix(p) ? kWideKeyMix : isInput && index == 2 ? 1 : 2;
    info->port_type = info->channel_count == 2   ? CLAP_PORT_STEREO
                      : info->channel_count == 1 ? CLAP_PORT_MONO
                                                 : nullptr;
    info->in_place_pair = CLAP_INVALID_ID;
    return true;
}
const clap_plugin_audio_ports_t kKeyMixPorts = {keyMixPortCount, keyMixPortGet};
bool CLAP_ABI keyMixSetActive(const clap_plugin_t* p, bool isInput, uint32_t index, bool active,
                              uint32_t) {
    if (isInput && index == 1) K(p)->keyActive = active;
    return true;
}
const clap_plugin_audio_ports_activation_t kKeyMixActivation = {
    [](const clap_plugin_t*) { return false; }, keyMixSetActive};
const void* CLAP_ABI keyMixExt(const clap_plugin_t* p, const char* id) {
    if (p->desc != legacyKeyMixDescriptor() && !std::strcmp(id, CLAP_EXT_AUDIO_PORTS_ACTIVATION))
        return &kKeyMixActivation;
    return !std::strcmp(id, CLAP_EXT_AUDIO_PORTS) ? &kKeyMixPorts : nullptr;
}
bool CLAP_ABI keyMixActivate(const clap_plugin_t*, double, uint32_t, uint32_t) { return true; }
clap_process_status CLAP_ABI keyMixProcess(const clap_plugin_t* plugin, const clap_process_t* p) {
    const bool wide = wideKeyMix(plugin);
    const uint32_t channels = wide ? kWideKeyMix : 2;
    if (p->audio_inputs_count != keyMixPortCount(plugin, true) ||
        p->audio_outputs_count != keyMixPortCount(plugin, false) ||
        p->audio_inputs[0].channel_count != channels ||
        p->audio_inputs[1].channel_count != channels ||
        (!wide &&
         (p->audio_inputs[2].channel_count != 1 || p->audio_outputs[1].channel_count != 2)))
        return CLAP_PROCESS_ERROR;
    const clap_audio_buffer_t& key = p->audio_inputs[K(plugin)->keyActive ? 1 : 0];
    for (uint32_t c = 0; c < channels; ++c)
        for (uint32_t i = 0; i < p->frames_count; ++i) {
            p->audio_outputs[0].data32[c][i] = p->audio_inputs[0].data32[c][i] + key.data32[c][i];
            if (!wide) p->audio_outputs[1].data32[c][i] = 0.0f;
        }
    return CLAP_PROCESS_CONTINUE;
}

// --- memory (a sampler that keeps its samples in its state) ----------------------------------
// Its state is whatever was loaded last, of any size; it passes audio on.

const clap_plugin_descriptor_t* memoryDescriptor() {
    static const char* features[] = {CLAP_PLUGIN_FEATURE_AUDIO_EFFECT, nullptr};
    static const clap_plugin_descriptor_t d = {
        CLAP_VERSION_INIT, "com.suppleaudio.test.memory", "Test Memory", "Supple Audio", "", "", "",
        "0.1.0",           "A state of any size",         features};
    return &d;
}
struct Memory {
    clap_plugin_t plugin{};
    const clap_host_t* host = nullptr;
    std::vector<std::uint8_t> kept{1, 2, 3, 4};
};
std::vector<std::uint8_t>& kept(const clap_plugin_t* p) {
    return static_cast<Memory*>(p->plugin_data)->kept;
}
bool CLAP_ABI memorySave(const clap_plugin_t* p, const clap_ostream_t* os) {
    const auto& bytes = kept(p);
    for (std::size_t at = 0; at < bytes.size();) {
        const auto wrote = os->write(os, bytes.data() + at, bytes.size() - at);
        if (wrote <= 0) return false;
        at += static_cast<std::size_t>(wrote);
    }
    return true;
}
bool CLAP_ABI memoryLoad(const clap_plugin_t* p, const clap_istream_t* is) {
    kept(p).clear();
    std::vector<std::uint8_t> part(std::size_t{1} << 20);
    for (;;) {
        const auto got = is->read(is, part.data(), part.size());
        if (got <= 0) return got == 0;
        kept(p).insert(kept(p).end(), part.begin(), part.begin() + got);
    }
}
const clap_plugin_state_t kMemoryState = {memorySave, memoryLoad};
const clap_plugin_audio_ports_t kMemoryPorts = {[](const clap_plugin_t*, bool) { return 1u; },
                                                gainPortGet};
const void* CLAP_ABI memoryExt(const clap_plugin_t*, const char* id) {
    if (!std::strcmp(id, CLAP_EXT_AUDIO_PORTS)) return &kMemoryPorts;
    return !std::strcmp(id, CLAP_EXT_STATE) ? &kMemoryState : nullptr;
}
bool CLAP_ABI memoryActivate(const clap_plugin_t*, double, uint32_t, uint32_t) { return true; }
clap_process_status CLAP_ABI memoryProcess(const clap_plugin_t*, const clap_process_t* pr) {
    for (uint32_t c = 0; c < 2; ++c)
        std::copy_n(pr->audio_inputs[0].data32[c], pr->frames_count,
                    pr->audio_outputs[0].data32[c]);
    return CLAP_PROCESS_CONTINUE;
}

// --- quality (a better one for files) --------------------------------------------------------
// Half its input while it is played, all of it once it was told, inactive, that a file is made.
// The other one stands for hardware: it says that it can't run faster, and errors if it is told.

const clap_plugin_descriptor_t* qualityDescriptor() {
    static const char* features[] = {CLAP_PLUGIN_FEATURE_AUDIO_EFFECT, nullptr};
    static const clap_plugin_descriptor_t d = {CLAP_VERSION_INIT,
                                               "com.suppleaudio.test.quality",
                                               "Test Quality",
                                               "Supple Audio",
                                               "",
                                               "",
                                               "",
                                               "0.1.0",
                                               "Another gain for files",
                                               features};
    return &d;
}
const clap_plugin_descriptor_t* hardwareDescriptor() {
    static const auto descriptor =
        renamed(*qualityDescriptor(), "com.suppleaudio.test.hardware", "Test Hardware");
    return &descriptor;
}
struct Quality {
    clap_plugin_t plugin{};
    const clap_host_t* host = nullptr;
    bool active = false, offline = false;
};
Quality* Q(const clap_plugin_t* p) { return static_cast<Quality*>(p->plugin_data); }
const clap_plugin_render_t kQualityRender = {
    [](const clap_plugin_t* p) { return p->desc == hardwareDescriptor(); },
    [](const clap_plugin_t* p, clap_plugin_render_mode mode) {
        if (Q(p)->active) return false;
        Q(p)->offline = mode == CLAP_RENDER_OFFLINE;
        return true;
    }};
const void* CLAP_ABI qualityExt(const clap_plugin_t*, const char* id) {
    if (!std::strcmp(id, CLAP_EXT_AUDIO_PORTS)) return &kMemoryPorts;
    return !std::strcmp(id, CLAP_EXT_RENDER) ? &kQualityRender : nullptr;
}
bool CLAP_ABI qualityActivate(const clap_plugin_t* p, double, uint32_t, uint32_t) {
    Q(p)->active = true;
    return true;
}
clap_process_status CLAP_ABI qualityProcess(const clap_plugin_t* p, const clap_process_t* pr) {
    if (Q(p)->offline && p->desc == hardwareDescriptor()) return CLAP_PROCESS_ERROR;
    const float gain = Q(p)->offline ? 1.0f : 0.5f;
    for (uint32_t c = 0; c < 2; ++c)
        for (uint32_t i = 0; i < pr->frames_count; ++i)
            pr->audio_outputs[0].data32[c][i] = pr->audio_inputs[0].data32[c][i] * gain;
    return CLAP_PROCESS_CONTINUE;
}

// --- multi-out (a multi-output instrument) -------------------------------------------------
// No inputs; outputs: "Main" (stereo), "Kick" (stereo) and "Snare" (stereo),
// each a constant level (0.125, 0.25, 0.5 on both channels) so where each
// lands shows in a render. A host that does not give every declared port a
// buffer gets CLAP_PROCESS_ERROR.

const clap_plugin_descriptor_t* multiOutDescriptor() {
    static const char* features[] = {CLAP_PLUGIN_FEATURE_INSTRUMENT, nullptr};
    static const clap_plugin_descriptor_t d = {CLAP_VERSION_INIT,
                                               "com.suppleaudio.test.multiout",
                                               "Test Multi-Out",
                                               "Supple Audio",
                                               "",
                                               "",
                                               "",
                                               "0.1.0",
                                               "Three stereo outputs at fixed levels",
                                               features};
    return &d;
}
// "Test Multi-Out x48" has 48 stereo outputs past the main one ("Out 2" to
// "Out 49", 0.5 each), more ports than a 16-port host takes (LSP's x48
// DirectOut multi-sampler has 49).
const clap_plugin_descriptor_t* multiOut48Descriptor() {
    static const auto descriptor =
        renamed(*multiOutDescriptor(), "com.suppleaudio.test.multiout-x48", "Test Multi-Out x48");
    return &descriptor;
}
struct MultiOut {
    clap_plugin_t plugin{};
    const clap_host_t* host = nullptr;
};
constexpr float kMultiOutLevels[3] = {0.125f, 0.25f, 0.5f};
uint32_t multiOutPorts(const clap_plugin_t* p) {
    return !std::strcmp(p->desc->id, multiOut48Descriptor()->id) ? 49 : 3;
}
uint32_t CLAP_ABI multiOutPortCount(const clap_plugin_t* p, bool input) {
    return input ? 0 : multiOutPorts(p);
}
bool CLAP_ABI multiOutPortGet(const clap_plugin_t* p, uint32_t index, bool isInput,
                              clap_audio_port_info_t* info) {
    if (isInput || index >= multiOutPorts(p)) return false;
    std::memset(info, 0, sizeof(*info));
    info->id = index;
    const char* names[3] = {"Main", "Kick", "Snare"};
    if (multiOutPorts(p) == 3)
        std::snprintf(info->name, sizeof(info->name), "%s", names[index]);
    else
        std::snprintf(info->name, sizeof(info->name), index ? "Out %u" : "Main", index + 1);
    info->flags = index == 0 ? CLAP_AUDIO_PORT_IS_MAIN : 0;
    info->channel_count = 2;
    info->port_type = CLAP_PORT_STEREO;
    info->in_place_pair = CLAP_INVALID_ID;
    return true;
}
const clap_plugin_audio_ports_t kMultiOutPorts = {multiOutPortCount, multiOutPortGet};
const void* CLAP_ABI multiOutExt(const clap_plugin_t*, const char* id) {
    return !std::strcmp(id, CLAP_EXT_AUDIO_PORTS) ? &kMultiOutPorts : nullptr;
}
bool CLAP_ABI multiOutActivate(const clap_plugin_t*, double, uint32_t, uint32_t) { return true; }
clap_process_status CLAP_ABI multiOutProcess(const clap_plugin_t* pl, const clap_process_t* p) {
    if (p->audio_outputs_count != multiOutPorts(pl)) return CLAP_PROCESS_ERROR;
    for (uint32_t port = 0; port < p->audio_outputs_count; ++port) {
        if (p->audio_outputs[port].channel_count != 2) return CLAP_PROCESS_ERROR;
        for (uint32_t c = 0; c < 2; ++c)
            std::fill_n(p->audio_outputs[port].data32[c], p->frames_count,
                        kMultiOutLevels[std::min(port, 2u)]);
    }
    return CLAP_PROCESS_CONTINUE;
}

// --- crash (the isolation fixture) -------------------------------------------------------
// An effect that passes audio through until its Mode parameter says otherwise:
// 1 crashes the process in process() (raise(SIGSEGV): a signal on POSIX, but on Windows the C
// runtime ends the process with exit code 3 and no exception), 2 hangs it there, 3 takes
// 20 ms over each block (a plug-in that misses a live deadline), 4 writes through a bad pointer: a
// signal on POSIX and an access violation on Windows, the crash a host classifies as one on every
// platform. 5 faults when the instance is destroyed, 6 calls abort(), 7 runs the stack out, 8
// faults on a thread the plug-in made itself, 9 calls std::terminate(), 10 returns
// CLAP_PROCESS_ERROR, 11 writes non-finite audio (NaN on left, +inf on right).

const clap_plugin_descriptor_t* crashDescriptor() {
    static const char* features[] = {CLAP_PLUGIN_FEATURE_AUDIO_EFFECT, nullptr};
    static const clap_plugin_descriptor_t d = {
        CLAP_VERSION_INIT,
        "com.suppleaudio.test.crash",
        "Test Crash",
        "Supple Audio",
        "",
        "",
        "",
        "0.1.0",
        "Crashes or hangs on request (plugin isolation tests)",
        features};
    return &d;
}

// A fixture that faults on purpose leaves no core file or dump to write, so that the end the host
// reads is not held up by one (POSIX; a Windows bridge ends itself at once, bridge_main.cpp).
void noCoreDump() {
#if !defined(_WIN32)
    const rlimit none{0, 0};
    (void)setrlimit(RLIMIT_CORE, &none);
#endif
}

// Runs the stack out: each frame touches its own page-sized buffer, and the result is used so
// that nothing folds the recursion into a loop.
volatile bool gStackHasEnd = false;  // never set: the recursion has no end the compiler can see
[[gnu::noinline]] int runOutOfStack(int depth) {
    volatile char page[4096];
    if (gStackHasEnd) return depth;
    page[0] = static_cast<char>(depth);
    page[sizeof(page) - 1] = static_cast<char>(depth >> 8);
    return runOutOfStack(depth + 1) + page[0] + page[sizeof(page) - 1];
}

struct Crash {
    clap_plugin_t plugin{};
    const clap_host_t* host = nullptr;
    std::atomic<int> mode{0};
    // Mode 5: processes like mode 0 and faults when it is destroyed, which is a crash that
    // happens only once the host lets go of a bridge that still holds the instance.
    ~Crash() {
        if (mode.load() == 5) {
            noCoreDump();
            supple::test::badWrite();
        }
    }
};
// Tests (supple_fixture_hold_process): while held, an in-process crash
// instance's process() waits there, spinning, after counting its entry: a
// renderer held in the middle of a block until the test lets it go.
std::atomic<bool> gHoldProcess{false};
std::atomic<int> gHeldProcess{0};
Crash* C(const clap_plugin_t* p) { return static_cast<Crash*>(p->plugin_data); }

uint32_t CLAP_ABI crashParamCount(const clap_plugin_t*) { return 1; }
bool CLAP_ABI crashParamInfo(const clap_plugin_t*, uint32_t index, clap_param_info_t* info) {
    if (index != 0) return false;
    std::memset(info, 0, sizeof(*info));
    info->id = 1;
    info->flags = CLAP_PARAM_IS_STEPPED | CLAP_PARAM_IS_AUTOMATABLE;
    std::snprintf(info->name, sizeof(info->name), "Mode");
    info->max_value = 11;
    return true;
}
bool CLAP_ABI crashParamValue(const clap_plugin_t* pl, clap_id id, double* out) {
    if (id != 1) return false;
    *out = C(pl)->mode.load();
    return true;
}
bool CLAP_ABI crashValueToText(const clap_plugin_t*, clap_id, double v, char* out, uint32_t size) {
    static const char* kNames[] = {"pass",   "crash",     "hang",  "slow",
                                   "fault",  "teardown",  "abort", "overflow",
                                   "thread", "terminate", "error", "nonfinite"};
    std::snprintf(out, size, "%s", kNames[std::clamp(static_cast<int>(v), 0, 11)]);
    return true;
}
bool CLAP_ABI crashTextToValue(const clap_plugin_t*, clap_id, const char*, double*) {
    return false;
}
void crashEvents(const clap_plugin_t* pl, const clap_input_events_t* in) {
    for (uint32_t i = 0, n = in->size(in); i < n; ++i) {
        const clap_event_header_t* h = in->get(in, i);
        if (h->space_id == CLAP_CORE_EVENT_SPACE_ID && h->type == CLAP_EVENT_PARAM_VALUE) {
            const auto* ev = reinterpret_cast<const clap_event_param_value_t*>(h);
            if (ev->param_id == 1) C(pl)->mode = static_cast<int>(ev->value + 0.5);
        }
    }
}
void CLAP_ABI crashFlush(const clap_plugin_t* pl, const clap_input_events_t* in,
                         const clap_output_events_t*) {
    crashEvents(pl, in);
}
const clap_plugin_params_t kCrashParams = {crashParamCount,  crashParamInfo,   crashParamValue,
                                           crashValueToText, crashTextToValue, crashFlush};
const void* CLAP_ABI crashExt(const clap_plugin_t*, const char* id) {
    if (!std::strcmp(id, CLAP_EXT_PARAMS)) return &kCrashParams;
    if (!std::strcmp(id, CLAP_EXT_AUDIO_PORTS)) return &kGainPorts;
    return nullptr;
}
bool CLAP_ABI crashActivate(const clap_plugin_t*, double, uint32_t, uint32_t) { return true; }
clap_process_status CLAP_ABI crashProcess(const clap_plugin_t* pl, const clap_process_t* p) {
    crashEvents(pl, p->in_events);
    if (gHoldProcess.load(std::memory_order_acquire)) {
        gHeldProcess.fetch_add(1, std::memory_order_acq_rel);
        while (gHoldProcess.load(std::memory_order_acquire)) {  // spin, as mode 2
        }
    }
    if (C(pl)->mode.load() == 1) std::raise(SIGSEGV);
    if (C(pl)->mode.load() == 4) supple::test::badWrite();
    if (C(pl)->mode.load() == 6) std::abort();  // what the host makes of abort() differs
    if (C(pl)->mode.load() == 7) (void)runOutOfStack(0);
    if (C(pl)->mode.load() == 8)
        std::thread([] { supple::test::badWrite(); }).join();  // a thread of its own
    if (C(pl)->mode.load() == 9) std::terminate();
    while (C(pl)->mode.load() == 2) {  // spin (no system call: sanitizers see a hang, not a call)
    }
    if (C(pl)->mode.load() == 3) {  // spin on the clock: no system call either
        const auto until = std::chrono::steady_clock::now() + std::chrono::milliseconds(20);
        while (std::chrono::steady_clock::now() < until) {
        }
    }
    if (C(pl)->mode.load() == 10) return CLAP_PROCESS_ERROR;
    if (C(pl)->mode.load() == 11) {
        const float bad[2] = {std::numeric_limits<float>::quiet_NaN(),
                              std::numeric_limits<float>::infinity()};
        for (uint32_t c = 0; c < 2; ++c)
            std::fill_n(p->audio_outputs[0].data32[c], p->frames_count, bad[c]);
        return CLAP_PROCESS_CONTINUE;
    }
    for (uint32_t c = 0; c < 2; ++c)
        for (uint32_t i = 0; i < p->frames_count; ++i)
            p->audio_outputs[0].data32[c][i] = p->audio_inputs[0].data32[c][i];
    return CLAP_PROCESS_CONTINUE;
}

// --- shared lifecycle ------------------------------------------------------------------

bool CLAP_ABI checkedGainInit(const clap_plugin_t* p) { return checkGainMain(p); }
void CLAP_ABI checkedGainDeactivate(const clap_plugin_t* p) { (void)checkGainMain(p); }
void CLAP_ABI checkedGainDestroy(const clap_plugin_t* p) {
    (void)checkGainMain(p);
    delete G(p);
}

bool CLAP_ABI initOk(const clap_plugin_t*) {
    observe("init");
    return true;
}
void CLAP_ABI deactivateNop(const clap_plugin_t*) { observe("deactivate"); }
bool CLAP_ABI startOk(const clap_plugin_t*) {
    observe("start");
    return true;
}
void CLAP_ABI stopNop(const clap_plugin_t*) { observe("stop"); }
void CLAP_ABI resetNop(const clap_plugin_t*) { observe("reset"); }
void CLAP_ABI mainNop(const clap_plugin_t*) { observe("main_thread"); }

template <class T>
void CLAP_ABI destroyT(const clap_plugin_t* p) {
    observe("destroy");
    delete static_cast<T*>(p->plugin_data);
}

template <class T>
const clap_plugin_t* make(const clap_host_t* host, const clap_plugin_descriptor_t* desc,
                          bool(CLAP_ABI* activate)(const clap_plugin_t*, double, uint32_t,
                                                   uint32_t),
                          clap_process_status(CLAP_ABI* process)(const clap_plugin_t*,
                                                                 const clap_process_t*),
                          const void*(CLAP_ABI* ext)(const clap_plugin_t*, const char*)) {
    auto* self = new T();
    self->host = host;
    self->plugin = {desc,    self,    initOk,   destroyT<T>, activate, deactivateNop,
                    startOk, stopNop, resetNop, process,     ext,      mainNop};
    return &self->plugin;
}

// --- voice sine (music-racks.md#play-a-voice-note-by-note) --------------------------------------
// The sine fixture with each voice's own CLAP note expressions and one
// parameter modulatable per note id: a voice sounds key + its tuning
// (semitones), at 0.25 * velocity * (1 + its pressure) * (1 + Level's
// global modulation + its own amount). Level (id 3, -1..1) has no value of
// its own: only modulation moves it.
const clap_plugin_descriptor_t* voiceSineDescriptor() {
    static const char* features[] = {CLAP_PLUGIN_FEATURE_INSTRUMENT,
                                     CLAP_PLUGIN_FEATURE_SYNTHESIZER, nullptr};
    static const clap_plugin_descriptor_t d = {CLAP_VERSION_INIT,
                                               "com.suppleaudio.test.voice-sine",
                                               "Test Voice Sine",
                                               "Supple Audio",
                                               "",
                                               "",
                                               "",
                                               "0.1.0",
                                               "Sine fixture with note expressions",
                                               features};
    return &d;
}
struct VoiceSineVoice {
    bool on = false;
    int key = 0, channel = 0;
    int32_t noteId = -1;
    double phase = 0, velocity = 0, tuning = 0, pressure = 0, amount = 0;
};
struct VoiceSine {
    clap_plugin_t plugin{};
    const clap_host_t* host = nullptr;
    double sampleRate = 48000;
    double level = 0;  // Level's global modulation
    VoiceSineVoice voices[8];
};
VoiceSine* VS(const clap_plugin_t* p) { return static_cast<VoiceSine*>(p->plugin_data); }
constexpr clap_id kVoiceSineLevel = 3;
uint32_t CLAP_ABI voiceSineParamCount(const clap_plugin_t*) { return 1; }
bool CLAP_ABI voiceSineParamInfo(const clap_plugin_t*, uint32_t index, clap_param_info_t* info) {
    if (index != 0) return false;
    std::memset(info, 0, sizeof(*info));
    info->id = kVoiceSineLevel;
    info->flags = CLAP_PARAM_IS_AUTOMATABLE | CLAP_PARAM_IS_MODULATABLE |
                  CLAP_PARAM_IS_MODULATABLE_PER_NOTE_ID;
    std::snprintf(info->name, sizeof(info->name), "Level");
    info->min_value = -1;
    info->max_value = 1;
    info->default_value = 0;
    return true;
}
bool CLAP_ABI voiceSineParamValue(const clap_plugin_t*, clap_id id, double* out) {
    if (id != kVoiceSineLevel) return false;
    *out = 0;
    return true;
}
bool CLAP_ABI voiceSineValueToText(const clap_plugin_t*, clap_id, double v, char* out,
                                   uint32_t size) {
    std::snprintf(out, size, "%g", v);
    return true;
}
bool CLAP_ABI voiceSineTextToValue(const clap_plugin_t*, clap_id, const char* text, double* out) {
    *out = std::atof(text);
    return true;
}
void CLAP_ABI voiceSineFlush(const clap_plugin_t*, const clap_input_events_t*,
                             const clap_output_events_t*) {}
const clap_plugin_params_t kVoiceSineParams = {voiceSineParamCount,  voiceSineParamInfo,
                                               voiceSineParamValue,  voiceSineValueToText,
                                               voiceSineTextToValue, voiceSineFlush};
const void* CLAP_ABI voiceSineExt(const clap_plugin_t*, const char* id) {
    if (!std::strcmp(id, CLAP_EXT_STATE)) return &kSineState;
    if (!std::strcmp(id, CLAP_EXT_AUDIO_PORTS)) return &kSinePorts;
    if (!std::strcmp(id, CLAP_EXT_NOTE_PORTS)) return &kSineNotes;
    if (!std::strcmp(id, CLAP_EXT_PARAMS)) return &kVoiceSineParams;
    return nullptr;
}
bool CLAP_ABI voiceSineActivate(const clap_plugin_t* pl, double sr, uint32_t, uint32_t) {
    VS(pl)->sampleRate = sr;
    VS(pl)->level = 0;
    for (auto& v : VS(pl)->voices) v = {};
    return true;
}
// CLAP's addressing: -1 matches any.
bool voiceSineMatches(const VoiceSineVoice& v, int32_t noteId, int16_t channel, int16_t key) {
    return v.on && (noteId == -1 || v.noteId == noteId) &&
           (channel == -1 || v.channel == channel) && (key == -1 || v.key == key);
}
clap_process_status CLAP_ABI voiceSineProcess(const clap_plugin_t* pl, const clap_process_t* p) {
    auto* s = VS(pl);
    const uint32_t n = p->frames_count;
    const uint32_t nev = p->in_events->size(p->in_events);
    uint32_t ev = 0;
    float* L = p->audio_outputs[0].data32[0];
    float* R = p->audio_outputs[0].data32[1];
    for (uint32_t i = 0; i < n; ++i) {
        while (ev < nev) {
            const auto* h = p->in_events->get(p->in_events, ev);
            if (h->time > i) break;
            ++ev;
            if (h->space_id != CLAP_CORE_EVENT_SPACE_ID) continue;
            if (h->type == CLAP_EVENT_NOTE_ON) {
                const auto* ne = reinterpret_cast<const clap_event_note_t*>(h);
                for (auto& v : s->voices) {
                    if (v.on) continue;
                    v = {};  // a new note starts neutral
                    v.on = true;
                    v.key = ne->key;
                    v.channel = ne->channel;
                    v.noteId = ne->note_id;
                    v.velocity = ne->velocity;
                    break;
                }
            } else if (h->type == CLAP_EVENT_NOTE_OFF || h->type == CLAP_EVENT_NOTE_CHOKE) {
                const auto* ne = reinterpret_cast<const clap_event_note_t*>(h);
                for (auto& v : s->voices) {
                    if (!voiceSineMatches(v, ne->note_id, ne->channel, ne->key)) continue;
                    v.on = false;
                    clap_event_note_t end{};
                    end.header = {sizeof(end), i, CLAP_CORE_EVENT_SPACE_ID, CLAP_EVENT_NOTE_END, 0};
                    end.note_id = v.noteId;
                    end.port_index = 0;
                    end.key = static_cast<int16_t>(v.key);
                    end.channel = static_cast<int16_t>(v.channel);
                    p->out_events->try_push(p->out_events, &end.header);
                }
            } else if (h->type == CLAP_EVENT_NOTE_EXPRESSION) {
                const auto* x = reinterpret_cast<const clap_event_note_expression_t*>(h);
                for (auto& v : s->voices) {
                    if (!voiceSineMatches(v, x->note_id, x->channel, x->key)) continue;
                    if (x->expression_id == CLAP_NOTE_EXPRESSION_TUNING) v.tuning = x->value;
                    if (x->expression_id == CLAP_NOTE_EXPRESSION_PRESSURE) v.pressure = x->value;
                }
            } else if (h->type == CLAP_EVENT_PARAM_MOD) {
                const auto* m = reinterpret_cast<const clap_event_param_mod_t*>(h);
                if (m->param_id != kVoiceSineLevel) continue;
                if (m->note_id == -1 && m->key == -1 && m->channel == -1 && m->port_index == -1) {
                    s->level = m->amount;
                    continue;
                }
                for (auto& v : s->voices)
                    if (voiceSineMatches(v, m->note_id, m->channel, m->key)) v.amount = m->amount;
            }
        }
        double y = 0;
        for (auto& v : s->voices) {
            if (!v.on) continue;
            y += 0.25 * v.velocity * (1 + v.pressure) * (1 + s->level + v.amount) *
                 std::sin(2.0 * M_PI * v.phase);
            v.phase += 440.0 * std::pow(2.0, (v.key + v.tuning - 69) / 12.0) / s->sampleRate;
            v.phase -= std::floor(v.phase);
        }
        L[i] = R[i] = static_cast<float>(y);
    }
    return CLAP_PROCESS_CONTINUE;
}

// --- wide (many parameters) ---------------------------------------------------------------

const clap_plugin_descriptor_t* wideDescriptor() {
    static const char* features[] = {CLAP_PLUGIN_FEATURE_INSTRUMENT, nullptr};
    static const clap_plugin_descriptor_t d = {
        CLAP_VERSION_INIT, "com.suppleaudio.test.wide", "Test Wide", "Supple Audio", "", "", "",
        "0.1.0",           "Parameters by the hundred", features};
    return &d;
}
struct Wide {
    static constexpr uint32_t kParams = 300;
    // Not in order, and not one after another.
    static clap_id idOf(uint32_t index) { return 9000 - 7 * index; }
    struct Note {
        bool on = false;
        int32_t id = -1;
        int key = 0;
        std::array<double, kParams> amounts{};
    };
    clap_plugin_t plugin{};
    const clap_host_t* host = nullptr;
    std::array<double, kParams> amounts{};
    std::array<Note, 32> notes{};
    void hear(const clap_event_header_t* h) {
        if (h->space_id != CLAP_CORE_EVENT_SPACE_ID) return;
        if (h->type == CLAP_EVENT_NOTE_ON || h->type == CLAP_EVENT_NOTE_OFF) {
            const auto* e = reinterpret_cast<const clap_event_note_t*>(h);
            const bool on = h->type == CLAP_EVENT_NOTE_ON;
            for (auto& n : notes)
                if (on ? !n.on
                       : n.on && n.key == e->key && (e->note_id < 0 || n.id == e->note_id)) {
                    n = {};
                    n.on = on;
                    n.id = e->note_id;
                    n.key = e->key;
                    if (on) return;
                }
        } else if (h->type == CLAP_EVENT_PARAM_MOD) {
            const auto* e = reinterpret_cast<const clap_event_param_mod_t*>(h);
            const uint32_t index = (9000 - e->param_id) / 7;
            if (index >= kParams) return;
            if (e->note_id < 0) {
                amounts[index] = e->amount;
                return;
            }
            for (auto& n : notes)
                if (n.on && n.id == e->note_id) n.amounts[index] = e->amount;
        }
    }
    static double sum(const std::array<double, kParams>& of) {
        double y = 0;
        for (uint32_t k = 0; k < kParams; ++k) y += of[k] * (k + 1) * 1e-5;
        return y;
    }
};
Wide* W(const clap_plugin_t* p) { return static_cast<Wide*>(p->plugin_data); }
bool CLAP_ABI wideParamInfo(const clap_plugin_t*, uint32_t index, clap_param_info_t* info) {
    if (index >= Wide::kParams) return false;
    std::memset(info, 0, sizeof(*info));
    info->id = Wide::idOf(index);
    info->flags = CLAP_PARAM_IS_AUTOMATABLE | CLAP_PARAM_IS_MODULATABLE |
                  CLAP_PARAM_IS_MODULATABLE_PER_NOTE_ID;
    std::snprintf(info->name, sizeof(info->name), "Lane %u", index + 1);
    info->min_value = 0;
    info->max_value = 1;
    return true;
}
const clap_plugin_params_t kWideParams = {[](const clap_plugin_t*) { return Wide::kParams; },
                                          wideParamInfo,
                                          [](const clap_plugin_t*, clap_id id, double* out) {
                                              *out = 0;
                                              return (9000 - id) / 7 < Wide::kParams;
                                          },
                                          voiceSineValueToText,
                                          voiceSineTextToValue,
                                          voiceSineFlush};
const void* CLAP_ABI wideExt(const clap_plugin_t* p, const char* id) {
    return !std::strcmp(id, CLAP_EXT_PARAMS) ? &kWideParams : voiceSineExt(p, id);
}
void CLAP_ABI wideReset(const clap_plugin_t* p) {
    W(p)->amounts = {};
    W(p)->notes = {};
}
bool CLAP_ABI wideActivate(const clap_plugin_t* p, double, uint32_t, uint32_t) {
    wideReset(p);
    return true;
}
clap_process_status CLAP_ABI wideProcess(const clap_plugin_t* p, const clap_process_t* pr) {
    uint32_t next = 0;
    const uint32_t events = pr->in_events->size(pr->in_events);
    double left = 0, right = 0;
    for (uint32_t i = 0; i < pr->frames_count; ++i) {
        bool heard = i == 0;
        for (; next < events && pr->in_events->get(pr->in_events, next)->time <= i; ++next) {
            W(p)->hear(pr->in_events->get(pr->in_events, next));
            heard = true;
        }
        if (heard) {
            left = Wide::sum(W(p)->amounts);
            right = 0;
            for (const auto& n : W(p)->notes)
                if (n.on) right += Wide::sum(n.amounts);
        }
        pr->audio_outputs[0].data32[0][i] = static_cast<float>(left);
        pr->audio_outputs[0].data32[1][i] = static_cast<float>(right);
    }
    return CLAP_PROCESS_CONTINUE;
}

// --- note echo (plug-in note and MIDI output) --------------------------------------
// A note effect with one input and one output note port and no audio ports
// (its block outputs are cleared). Each input note below key 100 comes out a
// fifth up (CLAP note on/off, same channel, note id and velocity) and a note
// on also emits CC 74 = velocity (CLAP_EVENT_MIDI) at the same time, after the
// note. A MIDI 1.0 note in comes out a fifth up as MIDI. Key 120 emits a burst
// of every kind, out of time order (see noteEchoStress); key 121 emits 300
// CC 1 events, one per frame from the note's time (wrapping); key 119 takes
// 30 ms over its block (a block that misses a live deadline), or, when SUPPLE_TEST_ECHO_GATE names
// a shared page of three atomic words (SharedPage: a file on POSIX, a section on Windows), sets
// word 0, spins until the test sets word 1 and sets word 2: a block that is late for exactly as
// long as the test wants, with no system call.

std::atomic<unsigned>* echoGate() {
    // Mapped once, on the main thread (the plug-in's creation), kept for the
    // process's life.
    static const supple::test::SharedPage page = [] {
        const char* name = std::getenv("SUPPLE_TEST_ECHO_GATE");
        return name ? supple::test::SharedPage::open(name) : supple::test::SharedPage{};
    }();
    return static_cast<std::atomic<unsigned>*>(page.data());
}
// Set when a note echo is made (main thread), read by its process.
std::atomic<std::atomic<unsigned>*> gEchoGate{nullptr};

const clap_plugin_descriptor_t* noteEchoDescriptor() {
    static const char* features[] = {CLAP_PLUGIN_FEATURE_NOTE_EFFECT, nullptr};
    static const clap_plugin_descriptor_t d = {CLAP_VERSION_INIT,
                                               "com.suppleaudio.test.note-echo",
                                               "Test Note Echo",
                                               "Supple Audio",
                                               "",
                                               "",
                                               "",
                                               "0.1.0",
                                               "Echoes notes a fifth up (note output tests)",
                                               features};
    return &d;
}

struct NoteEcho {
    clap_plugin_t plugin{};
    const clap_host_t* host = nullptr;
};

uint32_t CLAP_ABI noteEchoNoteCount(const clap_plugin_t*, bool) { return 1; }
bool CLAP_ABI noteEchoNoteGet(const clap_plugin_t*, uint32_t index, bool isInput,
                              clap_note_port_info_t* info) {
    if (index != 0) return false;
    std::memset(info, 0, sizeof(*info));
    info->id = isInput ? 0 : 1;
    info->supported_dialects = CLAP_NOTE_DIALECT_CLAP | CLAP_NOTE_DIALECT_MIDI;
    info->preferred_dialect = CLAP_NOTE_DIALECT_CLAP;
    std::snprintf(info->name, sizeof(info->name), isInput ? "Notes In" : "Notes Out");
    return true;
}
const clap_plugin_note_ports_t kNoteEchoNotes = {noteEchoNoteCount, noteEchoNoteGet};
const void* CLAP_ABI noteEchoExt(const clap_plugin_t*, const char* id) {
    return !std::strcmp(id, CLAP_EXT_NOTE_PORTS) ? &kNoteEchoNotes : nullptr;
}
bool CLAP_ABI noteEchoActivate(const clap_plugin_t*, double, uint32_t, uint32_t) { return true; }

void pushNote(const clap_output_events_t* out, uint16_t type, uint32_t time, int16_t channel,
              int16_t key, int32_t id, double velocity) {
    clap_event_note_t n{};
    n.header = {sizeof(n), time, CLAP_CORE_EVENT_SPACE_ID, type, 0};
    n.note_id = id;
    n.port_index = 0;
    n.channel = channel;
    n.key = key;
    n.velocity = velocity;
    out->try_push(out, &n.header);
}
void pushMidi(const clap_output_events_t* out, uint32_t time, uint8_t status, uint8_t d1,
              uint8_t d2) {
    clap_event_midi_t m{};
    m.header = {sizeof(m), time, CLAP_CORE_EVENT_SPACE_ID, CLAP_EVENT_MIDI, 0};
    m.port_index = 0;
    m.data[0] = status;
    m.data[1] = d1;
    m.data[2] = d2;
    out->try_push(out, &m.header);
}
void pushUmp(const clap_output_events_t* out, uint32_t time, uint32_t w0, uint32_t w1) {
    clap_event_midi2_t m{};
    m.header = {sizeof(m), time, CLAP_CORE_EVENT_SPACE_ID, CLAP_EVENT_MIDI2, 0};
    m.data[0] = w0;
    m.data[1] = w1;
    out->try_push(out, &m.header);
}
void pushExpression(const clap_output_events_t* out, uint32_t time, clap_note_expression id,
                    int16_t key, double value) {
    clap_event_note_expression_t x{};
    x.header = {sizeof(x), time, CLAP_CORE_EVENT_SPACE_ID, CLAP_EVENT_NOTE_EXPRESSION, 0};
    x.expression_id = id;
    x.note_id = -1;
    x.port_index = 0;
    x.channel = 2;
    x.key = key;
    x.value = value;
    out->try_push(out, &x.header);
}

// The burst, in this push order (times relative to the block of n frames):
//   note on 64 at n-1 · CC 7=100 at 0 · MIDI2 CC 10 (top bits 0x40) at 3 ·
//   MIDI2 per-note pitch bend at 3 (unsupported) · SysEx at 3 (unsupported) ·
//   pressure expression key 64 = 0.5 at 2 (poly pressure 64) · tuning
//   expression at 2 (unsupported) · MIDI data byte 0x80 at 2 (unsupported) ·
//   choke channel -1 key -1 at 1 · MIDI2 pitch bend (top 14 bits 0x2000) at 1 ·
//   note on at frame n + 50 (placed at n-1) · MIDI clock at 1.
void noteEchoStress(const clap_output_events_t* out, uint32_t n) {
    pushNote(out, CLAP_EVENT_NOTE_ON, n - 1, 0, 64, 5, 0.75);
    pushMidi(out, 0, 0xb0, 7, 100);
    pushUmp(out, 3, 0x40b00a00u, 0x80000000u);  // group 0, channel 0, CC 10
    pushUmp(out, 3, 0x40604000u, 0x80000000u);  // per-note pitch bend, key 64
    static const uint8_t sysex[] = {0xf0, 0x7e, 0x7f, 0x06, 0x01, 0xf7};
    clap_event_midi_sysex_t x{};
    x.header = {sizeof(x), 3, CLAP_CORE_EVENT_SPACE_ID, CLAP_EVENT_MIDI_SYSEX, 0};
    x.buffer = sysex;
    x.size = sizeof(sysex);
    out->try_push(out, &x.header);
    pushExpression(out, 2, CLAP_NOTE_EXPRESSION_PRESSURE, 64, 0.5);
    pushExpression(out, 2, CLAP_NOTE_EXPRESSION_TUNING, 64, 0.5);
    pushMidi(out, 2, 0xb0, 0x80, 1);
    pushNote(out, CLAP_EVENT_NOTE_CHOKE, 1, -1, -1, -1, 0);
    pushUmp(out, 1, 0x40e30000u, 0x80000000u);  // channel 3 pitch bend, centre
    pushNote(out, CLAP_EVENT_NOTE_ON, n + 50, 1, 65, 6, 1.0);
    pushMidi(out, 1, 0xf8, 0, 0);
}

clap_process_status CLAP_ABI noteEchoProcess(const clap_plugin_t*, const clap_process_t* p) {
    for (uint32_t port = 0; port < p->audio_outputs_count; ++port)
        for (uint32_t c = 0; c < p->audio_outputs[port].channel_count; ++c)
            std::fill_n(p->audio_outputs[port].data32[c], p->frames_count, 0.0f);
    const auto* out = p->out_events;
    const uint32_t count = p->in_events->size(p->in_events);
    for (uint32_t i = 0; i < count; ++i) {
        const auto* h = p->in_events->get(p->in_events, i);
        if (h->space_id != CLAP_CORE_EVENT_SPACE_ID) continue;
        if (h->type == CLAP_EVENT_NOTE_ON || h->type == CLAP_EVENT_NOTE_OFF) {
            const auto* n = reinterpret_cast<const clap_event_note_t*>(h);
            const bool on = h->type == CLAP_EVENT_NOTE_ON;
            if (on && n->key == 120) {
                noteEchoStress(out, p->frames_count);
                continue;
            }
            if (on && n->key == 121) {
                for (uint32_t k = 0; k < 300; ++k)
                    pushMidi(out, (h->time + k) % p->frames_count, 0xb0, 1,
                             static_cast<uint8_t>(k & 0x7f));
                continue;
            }
            if (on && n->key == 119) {  // spin: no system call
                if (auto* gate = gEchoGate.load(std::memory_order_acquire)) {
                    gate[0].store(1, std::memory_order_release);
                    while (!gate[1].load(std::memory_order_acquire)) {
                    }
                    gate[2].store(1, std::memory_order_release);
                    continue;
                }
                const auto until = std::chrono::steady_clock::now() + std::chrono::milliseconds(30);
                while (std::chrono::steady_clock::now() < until) {
                }
                continue;
            }
            if (n->key < 0 || n->key >= 100) continue;
            pushNote(out, h->type, h->time, n->channel, static_cast<int16_t>(n->key + 7),
                     n->note_id, n->velocity);
            if (on)
                pushMidi(out, h->time, static_cast<uint8_t>(0xb0 | (n->channel & 15)), 74,
                         static_cast<uint8_t>(std::lround(n->velocity * 127)));
        } else if (h->type == CLAP_EVENT_MIDI) {
            const auto* m = reinterpret_cast<const clap_event_midi_t*>(h);
            const int status = m->data[0] & 0xf0;
            if ((status == 0x80 || status == 0x90) && m->data[1] < 100)
                pushMidi(out, h->time, m->data[0], static_cast<uint8_t>(m->data[1] + 7),
                         m->data[2]);
        }
    }
    return CLAP_PROCESS_CONTINUE;
}

// A note generator: it hears nothing and plays key 50 for 4800 frames of
// every 9600, counting frames from activation or reset. It has no output that
// could be quiet, and says to call it until it is.
const clap_plugin_descriptor_t* noteGenDescriptor() {
    static const char* features[] = {CLAP_PLUGIN_FEATURE_NOTE_EFFECT, nullptr};
    static const clap_plugin_descriptor_t d = {CLAP_VERSION_INIT,
                                               "com.suppleaudio.test.note-gen",
                                               "Test Note Generator",
                                               "Supple Audio",
                                               "",
                                               "",
                                               "",
                                               "0.1.0",
                                               "Plays a note it does not hear (note output tests)",
                                               features};
    return &d;
}

struct NoteGen {
    clap_plugin_t plugin{};
    const clap_host_t* host = nullptr;
    uint64_t frames = 0;
};
NoteGen* NG(const clap_plugin_t* p) { return static_cast<NoteGen*>(p->plugin_data); }

uint32_t CLAP_ABI noteGenNoteCount(const clap_plugin_t*, bool isInput) { return isInput ? 0 : 1; }
bool CLAP_ABI noteGenNoteGet(const clap_plugin_t* p, uint32_t index, bool isInput,
                             clap_note_port_info_t* info) {
    return !isInput && noteEchoNoteGet(p, index, false, info);
}
const clap_plugin_note_ports_t kNoteGenNotes = {noteGenNoteCount, noteGenNoteGet};
const void* CLAP_ABI noteGenExt(const clap_plugin_t*, const char* id) {
    return !std::strcmp(id, CLAP_EXT_NOTE_PORTS) ? &kNoteGenNotes : nullptr;
}
bool CLAP_ABI noteGenActivate(const clap_plugin_t* p, double, uint32_t, uint32_t) {
    NG(p)->frames = 0;
    return true;
}
clap_process_status CLAP_ABI noteGenProcess(const clap_plugin_t* p, const clap_process_t* pr) {
    auto& frames = NG(p)->frames;
    for (uint32_t i = 0; i < pr->frames_count; ++i, ++frames)
        if (frames % 9600 == 0 || frames % 9600 == 4800)
            pushNote(pr->out_events, frames % 9600 ? CLAP_EVENT_NOTE_OFF : CLAP_EVENT_NOTE_ON, i, 0,
                     50, 1, 0.5);
    return CLAP_PROCESS_CONTINUE_IF_NOT_QUIET;
}

// --- tremolo (state counted from reset) -------------------------------------------
// An audio effect with no parameters and no latency whose output depends on
// the frames it has processed since activation or reset: the input times
// 0.75 + 0.25 sin(2 pi frames / 9600). Unlike a memoryless gain or a
// filter, it shows whether a chain was reset at a relocation even while its
// input was silent.
const clap_plugin_descriptor_t* tremoloDescriptor() {
    static const char* features[] = {CLAP_PLUGIN_FEATURE_AUDIO_EFFECT, nullptr};
    static const clap_plugin_descriptor_t d = {
        CLAP_VERSION_INIT, "com.suppleaudio.test.tremolo", "Tremolo", "Supple Audio", "", "", "",
        "0.1.0",           "a tremolo counted from reset", features};
    return &d;
}
struct Tremolo {
    clap_plugin_t plugin{};
    const clap_host_t* host = nullptr;
    uint64_t frames = 0;
    std::array<std::atomic<double>, 3> heard{};  // see kLayouts
};
Tremolo* Tr(const clap_plugin_t* p) { return static_cast<Tremolo*>(p->plugin_data); }
uint32_t CLAP_ABI tremoloPortCount(const clap_plugin_t*, bool) { return 1; }
const clap_plugin_audio_ports_t kTremoloPorts = {tremoloPortCount, gainPortGet};
const void* CLAP_ABI tremoloExt(const clap_plugin_t*, const char* id) {
    return !std::strcmp(id, CLAP_EXT_AUDIO_PORTS) ? &kTremoloPorts : nullptr;
}
bool CLAP_ABI tremoloActivate(const clap_plugin_t* p, double, uint32_t, uint32_t) {
    Tr(p)->frames = 0;
    return true;
}
void CLAP_ABI tremoloReset(const clap_plugin_t* p) { Tr(p)->frames = 0; }
clap_process_status CLAP_ABI tremoloProcess(const clap_plugin_t* pl, const clap_process_t* pr) {
    Tremolo* t = Tr(pl);
    for (uint32_t i = 0; i < pr->frames_count; ++i, ++t->frames) {
        const double gain = 0.75 + 0.25 * std::sin(2.0 * M_PI * double(t->frames) / 9600.0);
        for (uint32_t c = 0; c < 2; ++c) {
            const float x = pr->audio_inputs_count > 0 ? pr->audio_inputs[0].data32[c][i] : 0.0f;
            pr->audio_outputs[0].data32[c][i] = static_cast<float>(double(x) * gain);
        }
    }
    return CLAP_PROCESS_CONTINUE;
}

// --- layouts ------------------------------------------------------------------------
// The tremolo on other main-port widths: mono in and out (mono-tremolo), mono
// in and stereo out (mono-split: left the tremolo, right half of it), stereo in
// and mono out (mono-sum: 0.75 left + 0.25 right, then the tremolo), a
// four-channel output (quad-out: that sum on every channel) and six channels
// each way (surround: each its own input's, those past the pair at half the
// level). A meter takes stereo and puts nothing out; it says that it has a
// latency, so that whoever passes the audio on must delay it. A remote has no
// audio ports at all. Asymmetric on purpose, so a swapped or dropped channel
// shows. Those without an output say through read-only parameters what they
// heard: the peaks of both sides, and how many blocks.
struct PortLayout {
    const char* id;
    const char* name;
    uint32_t ins, outs;
    uint32_t latency = 0;
};
constexpr PortLayout kLayouts[] = {
    {"com.suppleaudio.test.mono-tremolo", "Mono Tremolo", 1, 1},
    {"com.suppleaudio.test.mono-split", "Mono Split Tremolo", 1, 2},
    {"com.suppleaudio.test.mono-sum", "Mono Sum Tremolo", 2, 1},
    {"com.suppleaudio.test.quad-out", "Quad Out", 2, 4},
    {"com.suppleaudio.test.surround", "Surround", 6, 6},
    {"com.suppleaudio.test.meter", "Meter", 2, 0, 100},
    {"com.suppleaudio.test.remote", "Remote", 0, 0},
};
const clap_plugin_descriptor_t* layoutDescriptor(std::size_t i) {
    static const char* features[] = {CLAP_PLUGIN_FEATURE_AUDIO_EFFECT, nullptr};
    static const auto descriptors = [] {
        std::array<clap_plugin_descriptor_t, std::size(kLayouts)> value{};
        for (std::size_t k = 0; k < value.size(); ++k)
            value[k] = {CLAP_VERSION_INIT,
                        kLayouts[k].id,
                        kLayouts[k].name,
                        "Supple Audio",
                        "",
                        "",
                        "",
                        "0.1.0",
                        "a tremolo on other port widths",
                        features};
        return value;
    }();
    return &descriptors[i];
}
const PortLayout& layoutOf(const clap_plugin_t* p) {
    for (const PortLayout& layout : kLayouts)
        if (!std::strcmp(p->desc->id, layout.id)) return layout;
    return kLayouts[0];
}
uint32_t CLAP_ABI layoutPortCount(const clap_plugin_t* p, bool isInput) {
    return (isInput ? layoutOf(p).ins : layoutOf(p).outs) ? 1 : 0;
}
bool CLAP_ABI layoutPortGet(const clap_plugin_t* p, uint32_t index, bool isInput,
                            clap_audio_port_info_t* info) {
    if (index >= layoutPortCount(p, isInput)) return false;
    const PortLayout& layout = layoutOf(p);
    std::memset(info, 0, sizeof(*info));
    std::snprintf(info->name, sizeof(info->name), "%s", isInput ? "In" : "Out");
    info->flags = CLAP_AUDIO_PORT_IS_MAIN;
    info->channel_count = isInput ? layout.ins : layout.outs;
    info->port_type = info->channel_count == 1   ? CLAP_PORT_MONO
                      : info->channel_count == 2 ? CLAP_PORT_STEREO
                                                 : nullptr;
    info->in_place_pair = CLAP_INVALID_ID;
    return true;
}
const clap_plugin_audio_ports_t kLayoutPorts = {layoutPortCount, layoutPortGet};
uint32_t CLAP_ABI heardCount(const clap_plugin_t*) { return 3; }
bool CLAP_ABI heardInfo(const clap_plugin_t*, uint32_t index, clap_param_info_t* info) {
    if (index >= 3) return false;
    std::memset(info, 0, sizeof(*info));
    info->id = index;
    info->flags = CLAP_PARAM_IS_READONLY;
    std::snprintf(info->name, sizeof(info->name), "%s",
                  index == 0   ? "Left"
                  : index == 1 ? "Right"
                               : "Blocks");
    info->max_value = 1e9;
    return true;
}
bool CLAP_ABI heardValue(const clap_plugin_t* p, clap_id id, double* out) {
    if (id >= 3) return false;
    *out = Tr(p)->heard[id].load();
    return true;
}
bool CLAP_ABI heardText(const clap_plugin_t*, clap_id, double value, char* text, uint32_t size) {
    std::snprintf(text, size, "%g", value);
    return true;
}
const clap_plugin_params_t kHeardParams = {
    heardCount,
    heardInfo,
    heardValue,
    heardText,
    [](const clap_plugin_t*, clap_id, const char*, double*) { return false; },
    [](const clap_plugin_t*, const clap_input_events_t*, const clap_output_events_t*) {}};
const clap_plugin_latency_t kLayoutLatency = {
    [](const clap_plugin_t* p) { return layoutOf(p).latency; }};
const void* CLAP_ABI layoutExt(const clap_plugin_t* p, const char* id) {
    if (!std::strcmp(id, CLAP_EXT_AUDIO_PORTS)) return &kLayoutPorts;
    if (!std::strcmp(id, CLAP_EXT_LATENCY)) return &kLayoutLatency;
    return !std::strcmp(id, CLAP_EXT_PARAMS) && layoutOf(p).outs == 0 ? &kHeardParams : nullptr;
}
clap_process_status CLAP_ABI layoutProcess(const clap_plugin_t* pl, const clap_process_t* pr) {
    Tremolo* t = Tr(pl);
    const PortLayout& layout = layoutOf(pl);
    if (pr->audio_inputs_count != layoutPortCount(pl, true) ||
        pr->audio_outputs_count != layoutPortCount(pl, false) ||
        (layout.ins && pr->audio_inputs[0].channel_count != layout.ins) ||
        (layout.outs && pr->audio_outputs[0].channel_count != layout.outs))
        return CLAP_PROCESS_ERROR;
    float* const* in = layout.ins ? pr->audio_inputs[0].data32 : nullptr;
    if (!layout.outs) {
        for (uint32_t c = 0; c < layout.ins; ++c)
            for (uint32_t i = 0; i < pr->frames_count; ++i)
                t->heard[c] = std::max(t->heard[c].load(), std::fabs(double(in[c][i])));
        t->heard[2] = t->heard[2] + 1;
        return CLAP_PROCESS_CONTINUE;
    }
    float* const* out = pr->audio_outputs[0].data32;
    for (uint32_t i = 0; i < pr->frames_count; ++i, ++t->frames) {
        const double gain = 0.75 + 0.25 * std::sin(2.0 * M_PI * double(t->frames) / 9600.0);
        if (layout.ins == layout.outs) {
            for (uint32_t c = 0; c < layout.outs; ++c)
                out[c][i] = static_cast<float>(double(in[c][i]) * gain * (c < 2 ? 1.0 : 0.5));
            continue;
        }
        const double x =
            layout.ins == 1 ? double(in[0][i]) : 0.75 * double(in[0][i]) + 0.25 * double(in[1][i]);
        const auto y = static_cast<float>(x * gain);
        out[0][i] = y;
        if (layout.outs == 2) out[1][i] = y * 0.5f;
        for (uint32_t c = 1; layout.outs > 2 && c < layout.outs; ++c) out[c][i] = y;
    }
    return CLAP_PROCESS_CONTINUE;
}

// --- midi state ---------------------------------------------------------------------
// An instrument whose output is a pure function of what it was told and still
// holds, exact in float: left the sum of its held notes (key, channel, velocity,
// key pressure, whether the sostenuto pedal caught it), right the sum of its
// controllers' distances from rest, its programs with their banks, bends,
// pressures and registered and non-registered parameters. Two runs in the same
// state sound the same, whatever led there.
const clap_plugin_descriptor_t* midiStateDescriptor() {
    static const char* features[] = {CLAP_PLUGIN_FEATURE_INSTRUMENT,
                                     CLAP_PLUGIN_FEATURE_SYNTHESIZER, nullptr};
    static const clap_plugin_descriptor_t d = {CLAP_VERSION_INIT,
                                               "com.suppleaudio.test.midi-state",
                                               "Test MIDI State",
                                               "Supple Audio",
                                               "",
                                               "",
                                               "",
                                               "0.1.0",
                                               "Sounds the state its MIDI left it in",
                                               features};
    return &d;
}
struct MidiState {
    struct Note {
        bool on = false;
        int channel = 0, key = 0;
        int32_t id = -1;
        int velocity = 0, pressure = 0;
        bool sostenuto = false;
    };
    struct Channel {
        std::array<int, 128> cc{};
        int program = 0, bank = 0, bend = 0, pressure = 0;
        // The registered and the non-registered parameter selected, and which
        // of them data entry sets (-1: none); the values hashed by number.
        std::array<int, 2> number{};
        int selected = -1;
        std::array<int, 128> parameter{};
    };
    clap_plugin_t plugin{};
    const clap_host_t* host = nullptr;
    std::array<Note, 256> notes{};
    std::array<Channel, 16> channels{};
};
MidiState* MS(const clap_plugin_t* p) { return static_cast<MidiState*>(p->plugin_data); }
constexpr int ccAtRest(std::size_t number) { return number == 11 ? 127 : 0; }
void CLAP_ABI midiStateReset(const clap_plugin_t* pl) {
    MS(pl)->notes.fill({});
    MS(pl)->channels.fill({});
    for (auto& c : MS(pl)->channels) c.cc[11] = ccAtRest(11);
}
bool CLAP_ABI midiStateActivate(const clap_plugin_t* pl, double, uint32_t, uint32_t) {
    midiStateReset(pl);
    return true;
}
void midiStateNoteOff(MidiState& s, int channel, int key, int32_t id) {
    for (auto& n : s.notes)
        if (n.on && (id >= 0 ? n.id == id : n.channel == channel && n.key == key)) n = {};
}
void midiStateNoteOn(MidiState& s, int channel, int key, int32_t id, int velocity) {
    for (auto& n : s.notes)
        if (!n.on) {
            n = {true, channel, key, id, velocity, 0, false};
            return;
        }
}
void midiStateControl(MidiState& s, int channel, int number, int value) {
    auto& c = s.channels[static_cast<std::size_t>(channel)];
    const auto select = [&](std::size_t kind, bool high) {
        int& at = c.number[kind];
        at = high ? value * 128 + at % 128 : at / 128 * 128 + value;
        c.selected = at == 127 * 129 ? -1 : static_cast<int>(kind);  // the null parameter
    };
    switch (number) {
        case 6:
        case 38:
            if (c.selected >= 0) {
                const int at = c.number[static_cast<std::size_t>(c.selected)] * 2 + c.selected;
                int& p = c.parameter[static_cast<std::size_t>((at * 31 + 7) % 127)];
                p = number == 6 ? value * 128 + p % 128 : p / 128 * 128 + value;
            }
            return;
        case 98:
        case 99:
            return select(1, number == 99);
        case 100:
        case 101:
            return select(0, number == 101);
        case 120:
        case 123:
            for (auto& n : s.notes)
                if (n.channel == channel) n = {};
            return;
        case 121:
            for (const std::size_t k : {1u, 11u, 64u, 65u, 66u, 67u}) c.cc[k] = ccAtRest(k);
            c.bend = c.pressure = 0;
            c.number = {};
            c.selected = -1;
            for (auto& n : s.notes)
                if (n.channel == channel) {
                    n.pressure = 0;
                    n.sostenuto = false;
                }
            return;
        case 66:  // it catches the notes held as it goes down
            for (auto& n : s.notes)
                if (n.on && n.channel == channel)
                    n.sostenuto = value >= 64 && (c.cc[66] < 64 || n.sostenuto);
            c.cc[66] = value >= 64 ? 127 : 0;  // a switch
            return;
        default:
            break;
    }
    c.cc[static_cast<std::size_t>(number)] = value;
}
void midiStateMidi(MidiState& s, const uint8_t* m) {
    const int channel = m[0] & 15;
    auto& c = s.channels[static_cast<std::size_t>(channel)];
    switch (m[0] & 0xf0) {
        case 0x80:
            return midiStateNoteOff(s, channel, m[1], -1);
        case 0x90:
            return m[2] ? midiStateNoteOn(s, channel, m[1], -1, m[2])
                        : midiStateNoteOff(s, channel, m[1], -1);
        case 0xa0:
            for (auto& n : s.notes)
                if (n.on && n.channel == channel && n.key == m[1]) n.pressure = m[2];
            return;
        case 0xb0:
            return midiStateControl(s, channel, m[1], m[2]);
        case 0xc0:  // with the bank selected before it
            c.program = 1 + m[1];
            c.bank = c.cc[0] * 128 + c.cc[32];
            return;
        case 0xd0:
            c.pressure = m[1];
            return;
        case 0xe0:
            c.bend = m[2] * 128 + m[1] - 8192;
            return;
        default:
            return;
    }
}
clap_process_status CLAP_ABI midiStateProcess(const clap_plugin_t* pl, const clap_process_t* p) {
    auto& s = *MS(pl);
    const uint32_t events = p->in_events->size(p->in_events);
    const auto unit = std::ldexp(1.0, -26);
    float left = 0, right = 0;
    const auto sound = [&] {
        long l = 0, r = 0;
        for (const auto& n : s.notes)
            if (n.on)
                l += (n.key + 1) * (n.velocity + 2 * n.pressure + (n.sostenuto ? 300 : 0)) +
                     1000 * (n.channel + 1);
        for (std::size_t c = 0; c < s.channels.size(); ++c) {
            const auto& ch = s.channels[c];
            const auto weight = static_cast<long>(c + 1);
            for (std::size_t k = 0; k < ch.cc.size(); ++k)
                r += weight * static_cast<long>(k % 13 + 1) * (ch.cc[k] - ccAtRest(k));
            r += weight * (ch.program * 17 + ch.bank * 3 + ch.bend + ch.pressure * 19);
            for (std::size_t k = 0; k < ch.parameter.size(); ++k)
                r += weight * static_cast<long>(k % 7 + 1) * ch.parameter[k];
        }
        left = static_cast<float>(double(l) * unit);
        right = static_cast<float>(double(r) * unit);
    };
    sound();
    for (uint32_t i = 0, ev = 0; i < p->frames_count; ++i) {
        const uint32_t before = ev;
        for (; ev < events; ++ev) {
            const auto* h = p->in_events->get(p->in_events, ev);
            if (h->time > i) break;
            const auto* note = reinterpret_cast<const clap_event_note_t*>(h);
            if (h->type == CLAP_EVENT_NOTE_ON)
                midiStateNoteOn(s, note->channel, note->key, note->note_id,
                                static_cast<int>(std::lround(note->velocity * 127)));
            else if (h->type == CLAP_EVENT_NOTE_OFF || h->type == CLAP_EVENT_NOTE_CHOKE)
                midiStateNoteOff(s, note->channel, note->key, note->note_id);
            else if (h->type == CLAP_EVENT_MIDI)
                midiStateMidi(s, reinterpret_cast<const clap_event_midi_t*>(h)->data);
        }
        if (ev != before) sound();
        p->audio_outputs[0].data32[0][i] = left;
        p->audio_outputs[0].data32[1][i] = right;
    }
    return CLAP_PROCESS_CONTINUE;
}

uint32_t CLAP_ABI factoryCount(const clap_plugin_factory_t*) {
    return 32 + static_cast<uint32_t>(std::size(kLayouts));
}
const clap_plugin_descriptor_t* CLAP_ABI factoryDesc(const clap_plugin_factory_t*, uint32_t i) {
    return i == 0                                    ? gainDescriptor()
           : i == 1                                  ? sineDescriptor()
           : i == 2                                  ? edgeDescriptor()
           : i == 3                                  ? crashDescriptor()
           : i == 4                                  ? checkedGainDescriptor(false)
           : i == 5                                  ? checkedGainDescriptor(true)
           : i == 6                                  ? slowGainDescriptor()
           : i == 7                                  ? badCurveDescriptor()
           : i == 8                                  ? keyMixDescriptor()
           : i == 9                                  ? malformedSchemaDescriptor()
           : i == 10                                 ? oversizedDescriptor(true)
           : i == 11                                 ? oversizedDescriptor(false)
           : i == 12                                 ? multiOutDescriptor()
           : i == 14                                 ? contractDescriptor(false)
           : i == 15                                 ? contractDescriptor(true)
           : i == 17                                 ? rawGainDescriptor()
           : i == 16                                 ? legacyKeyMixDescriptor()
           : i == 13                                 ? multiOut48Descriptor()
           : i == 18                                 ? noteEchoDescriptor()
           : i == 19                                 ? noteGenDescriptor()
           : i == 20                                 ? fixedGainDescriptor()
           : i == 21                                 ? namingGainDescriptor(true)
           : i == 22                                 ? namingGainDescriptor(false)
           : i == 23                                 ? tremoloDescriptor()
           : i >= 24 && i < 24 + std::size(kLayouts) ? layoutDescriptor(i - 24)
           : i == 24 + std::size(kLayouts)           ? voiceSineDescriptor()
           : i == 25 + std::size(kLayouts)           ? memoryDescriptor()
           : i == 26 + std::size(kLayouts)           ? qualityDescriptor()
           : i == 27 + std::size(kLayouts)           ? hardwareDescriptor()
           : i == 28 + std::size(kLayouts)           ? midiStateDescriptor()
           : i == 29 + std::size(kLayouts)           ? wideKeyMixDescriptor()
           : i == 30 + std::size(kLayouts)           ? wideDescriptor()
           : i == 31 + std::size(kLayouts)           ? heardGainDescriptor()
                                                     : nullptr;
}
const clap_plugin_t* CLAP_ABI factoryCreate(const clap_plugin_factory_t*, const clap_host_t* host,
                                            const char* id) {
    for (std::size_t k = 0; k < std::size(kLayouts); ++k)
        if (!std::strcmp(id, kLayouts[k].id)) {
            const clap_plugin_t* plugin =
                make<Tremolo>(host, layoutDescriptor(k), tremoloActivate, layoutProcess, layoutExt);
            const_cast<clap_plugin_t*>(plugin)->reset = tremoloReset;
            return plugin;
        }
    if (!std::strcmp(id, tremoloDescriptor()->id)) {
        const clap_plugin_t* plugin =
            make<Tremolo>(host, tremoloDescriptor(), tremoloActivate, tremoloProcess, tremoloExt);
        const_cast<clap_plugin_t*>(plugin)->reset = tremoloReset;
        return plugin;
    }
    if (!std::strcmp(id, fixedGainDescriptor()->id)) {
        const auto* plugin =
            make<Gain>(host, fixedGainDescriptor(), gainActivate, gainProcess, gainExt);
        G(plugin)->noSemantic = true;
        G(plugin)->noModulation = true;
        return plugin;
    }
    for (const bool twin : {true, false})
        if (!std::strcmp(id, namingGainDescriptor(twin)->id)) {
            const auto* plugin =
                make<Gain>(host, namingGainDescriptor(twin), gainActivate, gainProcess, gainExt);
            G(plugin)->noSemantic = true;
            (twin ? G(plugin)->twinNames : G(plugin)->noAutomation) = true;
            return plugin;
        }
    if (!std::strcmp(id, heardGainDescriptor()->id))
        return make<Gain>(host, heardGainDescriptor(), gainActivate, gainProcess, gainExt);
    if (!std::strcmp(id, rawGainDescriptor()->id)) {
        const auto* plugin =
            make<Gain>(host, rawGainDescriptor(), gainActivate, gainProcess, gainExt);
        G(plugin)->noSemantic = true;
        return plugin;
    }
    if (!std::strcmp(id, gainDescriptor()->id)) {
        auto* plugin = const_cast<clap_plugin_t*>(
            make<Gain>(host, gainDescriptor(), gainActivate, gainProcess, gainExt));
        // The lifecycle gate for host tests (lifecycle_gate.h): the gated
        // call spins, with no system call, until the test lets it go on.
        if (const char* file = std::getenv(supple::test::kLifecycleGateVariable); file && *file)
            if (auto* words = supple::test::mapGateFile(file))
                gLifecycleGate.store(words, std::memory_order_release);
        plugin->reset = [](const clap_plugin_t* pl) {
            observe("reset");
            gainGate(supple::test::GatedCall::Reset);
            // A seek must clear latency history just as activation does.
            std::memset(G(pl)->delay, 0, sizeof(G(pl)->delay));
            G(pl)->delayPos = 0;
        };
        plugin->start_processing = [](const clap_plugin_t*) {
            observe("start");  // what the default start does (startNop), as the observer expects
            gainGate(supple::test::GatedCall::StartProcessing);
            return true;
        };
        plugin->stop_processing = [](const clap_plugin_t*) {
            observe("stop");
            gainGate(supple::test::GatedCall::StopProcessing);
        };
        return plugin;
    }
    if (!std::strcmp(id, checkedGainDescriptor(false)->id) ||
        !std::strcmp(id, checkedGainDescriptor(true)->id) ||
        !std::strcmp(id, slowGainDescriptor()->id) || !std::strcmp(id, badCurveDescriptor()->id)) {
        const bool reject = !std::strcmp(id, checkedGainDescriptor(true)->id);
        const bool slow = !std::strcmp(id, slowGainDescriptor()->id);
        const bool badCurve = !std::strcmp(id, badCurveDescriptor()->id);
        const clap_plugin_t* p = make<Gain>(host,
                                            badCurve ? badCurveDescriptor()
                                            : slow   ? slowGainDescriptor()
                                                     : checkedGainDescriptor(reject),
                                            gainActivate, gainProcess, gainExt);
        G(p)->enforceThread = true;
        G(p)->rejectPatch = reject;
        G(p)->slowPatch = slow;
        G(p)->badCurve = badCurve;
        auto* mutablePlugin = const_cast<clap_plugin_t*>(p);
        mutablePlugin->init = checkedGainInit;
        mutablePlugin->deactivate = checkedGainDeactivate;
        mutablePlugin->destroy = checkedGainDestroy;
        return p;
    }
    for (bool ports : {true, false})
        if (!std::strcmp(id, oversizedDescriptor(ports)->id))
            return make<Gain>(host, oversizedDescriptor(ports), gainActivate, gainProcess, gainExt);
    for (bool missing : {false, true})
        if (!std::strcmp(id, contractDescriptor(missing)->id)) {
            const auto* plugin =
                make<Gain>(host, contractDescriptor(missing), gainActivate, gainProcess, gainExt);
            G(plugin)->mismatchedId = !missing;
            G(plugin)->missingValue = missing;
            return plugin;
        }
    if (!std::strcmp(id, malformedSchemaDescriptor()->id)) {
        const auto* plugin =
            make<Gain>(host, malformedSchemaDescriptor(), gainActivate, gainProcess, gainExt);
        G(plugin)->malformedSchema = true;
        return plugin;
    }
    if (!std::strcmp(id, voiceSineDescriptor()->id)) {
        const clap_plugin_t* p = make<VoiceSine>(host, voiceSineDescriptor(), voiceSineActivate,
                                                 voiceSineProcess, voiceSineExt);
        const_cast<clap_plugin_t*>(p)->reset = [](const clap_plugin_t* pl) {
            for (auto& v : VS(pl)->voices) v = {};
        };
        return p;
    }
    if (!std::strcmp(id, wideDescriptor()->id)) {
        const clap_plugin_t* p =
            make<Wide>(host, wideDescriptor(), wideActivate, wideProcess, wideExt);
        const_cast<clap_plugin_t*>(p)->reset = wideReset;
        return p;
    }
    if (!std::strcmp(id, sineDescriptor()->id)) {
        const clap_plugin_t* p =
            make<Sine>(host, sineDescriptor(), sineActivate, sineProcess, sineExt);
        // clap_plugin.reset: silence every voice (a reused instance must not
        // carry a hanging note into the next render).
        const_cast<clap_plugin_t*>(p)->reset = [](const clap_plugin_t* pl) {
            for (auto& v : S(pl)->voices) v = {};
        };
        return p;
    }
    if (!std::strcmp(id, midiStateDescriptor()->id)) {
        const clap_plugin_t* p = make<MidiState>(host, midiStateDescriptor(), midiStateActivate,
                                                 midiStateProcess, sineExt);
        const_cast<clap_plugin_t*>(p)->reset = midiStateReset;
        return p;
    }
    if (!std::strcmp(id, edgeDescriptor()->id)) {
        const clap_plugin_t* p =
            make<Edge>(host, edgeDescriptor(), edgeActivate, edgeProcess, edgeExt);
        const_cast<clap_plugin_t*>(p)->reset = [](const clap_plugin_t* pl) {
            std::fill(E(pl)->delay.begin(), E(pl)->delay.end(), std::array<float, 2>{});
            E(pl)->delayPos = 0;
            if (edgeRestMode(E(pl)->config[0])) {
                E(pl)->ring = {};
                E(pl)->played = E(pl)->unheard = 0;
                E(pl)->heldKey = -1;
            }
        };
        const_cast<clap_plugin_t*>(p)->on_main_thread = edgeMain;
        const_cast<clap_plugin_t*>(p)->start_processing = edgeStart;
        const_cast<clap_plugin_t*>(p)->stop_processing = edgeStop;
        return p;
    }
    if (!std::strcmp(id, noteEchoDescriptor()->id)) {
        gEchoGate.store(echoGate(), std::memory_order_release);
        return make<NoteEcho>(host, noteEchoDescriptor(), noteEchoActivate, noteEchoProcess,
                              noteEchoExt);
    }
    if (!std::strcmp(id, noteGenDescriptor()->id)) {
        const clap_plugin_t* p =
            make<NoteGen>(host, noteGenDescriptor(), noteGenActivate, noteGenProcess, noteGenExt);
        const_cast<clap_plugin_t*>(p)->reset = [](const clap_plugin_t* pl) { NG(pl)->frames = 0; };
        return p;
    }
    if (!std::strcmp(id, crashDescriptor()->id))
        return make<Crash>(host, crashDescriptor(), crashActivate, crashProcess, crashExt);
    if (!std::strcmp(id, memoryDescriptor()->id))
        return make<Memory>(host, memoryDescriptor(), memoryActivate, memoryProcess, memoryExt);
    for (const auto* desc : {qualityDescriptor(), hardwareDescriptor()})
        if (!std::strcmp(id, desc->id)) {
            const auto* p = make<Quality>(host, desc, qualityActivate, qualityProcess, qualityExt);
            const_cast<clap_plugin_t*>(p)->deactivate = [](const clap_plugin_t* q) {
                Q(q)->active = false;
            };
            return p;
        }
    for (const auto* desc : {keyMixDescriptor(), legacyKeyMixDescriptor(), wideKeyMixDescriptor()})
        if (!std::strcmp(id, desc->id))
            return make<KeyMix>(host, desc, keyMixActivate, keyMixProcess, keyMixExt);
    for (const auto* desc : {multiOutDescriptor(), multiOut48Descriptor()})
        if (!std::strcmp(id, desc->id))
            return make<MultiOut>(host, desc, multiOutActivate, multiOutProcess, multiOutExt);
    return nullptr;
}
const clap_plugin_factory_t kFactory = {factoryCount, factoryDesc, factoryCreate};

// The gate file is named in the environment, which outlives the library's own state.
std::atomic<unsigned>* deinitGate() {
    auto* words = supple::test::mapGateFile(std::getenv(supple::test::kLifecycleGateVariable));
    const auto deinit = static_cast<unsigned>(supple::test::GatedCall::Deinit);
    return words && words[3].load(std::memory_order_acquire) == deinit ? words : nullptr;
}
bool CLAP_ABI entryInit(const char*) {
    observe("library_init");
    if (auto* gate = deinitGate(); gate && gate[0].load() != 0 && gate[2].load() == 0)
        gate[4].store(1);
    return true;
}
void CLAP_ABI entryDeinit() {
    observe("library_deinit");
    supple::test::passGate(deinitGate(), supple::test::GatedCall::Deinit);
}
const void* CLAP_ABI entryFactory(const char* id) {
    return !std::strcmp(id, CLAP_PLUGIN_FACTORY_ID) ? &kFactory : nullptr;
}

}  // namespace

extern "C" CLAP_EXPORT void supple_fixture_set_observer(void (*observer)(const char*)) {
    gObserver.store(observer, std::memory_order_release);
}
extern "C" CLAP_EXPORT int supple_fixture_thread_failures() {
    return gThreadFailures.load(std::memory_order_relaxed);
}
extern "C" CLAP_EXPORT int supple_fixture_patch_starts() {
    return gPatchStarts.load(std::memory_order_acquire);
}

extern "C" CLAP_EXPORT const clap_plugin_entry_t clap_entry = {CLAP_VERSION_INIT, entryInit,
                                                               entryDeinit, entryFactory};

// Holds (1) or lets go (0) every in-process crash instance's process(), and
// how many process() calls have entered a hold so far.
extern "C" CLAP_EXPORT void supple_fixture_hold_process(int hold) {
    gHoldProcess.store(hold != 0, std::memory_order_release);
}
extern "C" CLAP_EXPORT int supple_fixture_held_process() {
    return gHeldProcess.load(std::memory_order_acquire);
}

extern "C" CLAP_EXPORT void supple_fixture_wait_patch_start(int previous) {
    while (gPatchStarts.load(std::memory_order_acquire) == previous) gPatchStarts.wait(previous);
}

extern "C" void supple_fixture_resize_stress() {
    const auto* gui =
        static_cast<const clap_host_gui_t*>(gEditorHost->get_extension(gEditorHost, CLAP_EXT_GUI));
    for (std::uint32_t width = 1; width <= 100000; ++width)
        gui->request_resize(gEditorHost, width, width ^ UINT32_MAX);
}
