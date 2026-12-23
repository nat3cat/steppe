// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include <optional>
#include <string>
#include <vector>

#include "dsp_commands.h"
#include "dsp_test.h"

namespace supple::dsp_commands {

void registerDspTest(cmd::Registry& registry, Access app, const std::string& exampleEffect,
                     cmd::Exposure exposure) {
    using namespace test;
    using cmd::Command;
    using cmd::Context;
    using cmd::Kind;
    Command<TestArgs, TestResult> c("dsp.test", Kind::Action, exposure);
    c.summary = "Play test signals or notes through a plugin; measure levels, THD, pitch.";
    c.description =
        "Give plugin (an id: a script's, or any effect's or instrument's) or script (a name in "
        "the library). A fresh instance, set by patch (a merge patch) when given, plays each "
        "signal. An effect: sine (frequency_hz; gain_db and thd_percent), sweep (20 Hz to 20 "
        "kHz), impulse (response_db at octave centres), pink noise and silence, each peaking at "
        "level_db; and file, audio_file played as it is (resampled to the render's rate, mono "
        "on both channels, at most 60 s), the only signal when signals is not given. An "
        "instrument, at velocity 0.8: notes (a note, then a chord), note (A4; "
        "pitch_hz, the pitch heard), and silence (no notes); release_ms is how long the sound "
        "lasts after the last release. Each reports peak and RMS in dBFS, DC, samples beyond 0 "
        "dBFS and denormals; problems says in words what looks wrong (clipping, DC, sound from "
        "silence, no output, a note out of tune, sound that never dies away, non-finite "
        "samples the framework silenced, a script stopped by its loop budget or indexing "
        "outside an array). cpu_percent is measured, so it varies between runs. save: true "
        "keeps each output as a WAV (path) for analyze and compare. "
        "automation is a list of {param, at_s, value}: semantic patch keys and physical "
        "values, as discrete sample-accurate changes applied to every signal (no implicit "
        "ramps). automation.max_step is the largest adjacent-sample change in full-scale "
        "amplitude; baseline_max_step uses the same render without automation; excess_step "
        "is their positive difference. A step above both four times baseline and 0.05 "
        "suggests clicks or zipper noise: a screening heuristic, not proof of an artifact "
        "or of inaudibility. Choose sidechain for a timed generator or sidechain_file for "
        "a recorded key starting at frame zero. A shorter key falls silent at its end. "
        "The middle half of the key (for a file, of its overlap) is measured "
        "against a connected silent key with identical automation. gain_change_db is "
        "negative for ducking, null if either output is below -120 dBFS. Slow attack may "
        "not settle in that window. Each pass has a fresh instance and initial patch. "
        "THD and impulse response are omitted during automation or a non-silent key; "
        "gain_db then describes the changing render, not static gain. notes supplies an "
        "instrument's sequence ({key, velocity, start_s, length_s}), replacing the notes "
        "signal; defaults become notes and silence. Do not combine it with the A4 note "
        "signal or select only silence. release_ms starts at its last note-off. "
        "Times round to samples at the render rate; spans must fit within seconds. "
        "sample_rate renders at that rate instead of the session's (sandbox) or the "
        "project's (DAW); latency is in samples at the rate used, which sample_rate in the "
        "result reports. meters gives a semantic plugin's read-only parameters (its meters "
        "and readouts) by patch key in physical units, as they stood when the signal ended "
        "(the tail after it does not move them). traces gives what a script's trace(name, "
        "value) calls recorded over the signal, in trace_points intervals of "
        "trace_interval_s: for each name, the last value in each interval and the lowest and "
        "highest, null where none was given.";
    c.tags = {"dsp", "analysis"};
    auto automationEvent = schema::object<AutomationEvent>("dsp_automation_event")
                               .field("param", &AutomationEvent::param,
                                      schema::string().minLength(1).doc("semantic patch key"))
                               .field("at_s", &AutomationEvent::atS, schema::number().min(0))
                               .field("value", &AutomationEvent::value,
                                      schema::any().doc("physical value, enum key or boolean"))
                               .build();
    auto sidechainArgs = schema::object<SidechainArgs>("dsp_sidechain_args")
                             .field("signal", &SidechainArgs::signal,
                                    schema::enumeration<Signal>({{Signal::Sine, "sine"},
                                                                 {Signal::Sweep, "sweep"},
                                                                 {Signal::Impulse, "impulse"},
                                                                 {Signal::Noise, "noise"},
                                                                 {Signal::Silence, "silence"}}))
                             .defaultValue(Signal::Sine)
                             .field("level_db", &SidechainArgs::levelDb,
                                    schema::number().range(-60, 0).unit(units::Unit::dB))
                             .defaultValue(-6.0)
                             .field("frequency_hz", &SidechainArgs::frequencyHz,
                                    schema::number().range(10, 20000).unit(units::Unit::Hz))
                             .defaultValue(100.0)
                             .field("start_s", &SidechainArgs::startS,
                                    schema::number().min(0).doc("default: 0.25 * seconds"))
                             .field("length_s", &SidechainArgs::lengthS,
                                    schema::number().exclusiveMin(0).doc("default: 0.5 * seconds"))
                             .build();
    auto note = schema::object<Note>("dsp_test_note")
                    .field("key", &Note::key, schema::integerOf<int>().range(0, 127))
                    .field("velocity", &Note::velocity, schema::number().exclusiveMin(0).max(1))
                    .defaultValue(0.8)
                    .field("start_s", &Note::startS, schema::number().min(0))
                    .field("length_s", &Note::lengthS, schema::number().exclusiveMin(0))
                    .build();
    c.args = schema::object<TestArgs>("dsp_test_args")
                 .field("plugin", &TestArgs::plugin, schema::string().minLength(1))
                 .field("script", &TestArgs::script, schema::string().minLength(1))
                 .field("patch", &TestArgs::patch)
                 .field("signals", &TestArgs::signals,
                        schema::arrayOf(signalSchema())
                            .doc("default: effects five, or file with audio_file; instruments "
                                 "three, or notes and silence with custom notes"))
                 .field("audio_file", &TestArgs::audioFile,
                        schema::string().minLength(1).doc(
                            "the absolute path of a WAV, FLAC or MP3 (10 minutes at most) the file "
                            "signal plays through an effect"))
                 .field("automation", &TestArgs::automation,
                        schema::arrayOf(automationEvent)
                            .minItems(1)
                            .maxItems(1024)
                            .doc("discrete physical-value changes on every signal"))
                 .field("sidechain", &TestArgs::sidechain,
                        sidechainArgs.doc("timed generated key input"))
                 .field("sidechain_file", &TestArgs::sidechainFile,
                        schema::string().minLength(1).doc(
                            "absolute path to a WAV, FLAC or MP3 key (up to 10 minutes)"))
                 .field("notes", &TestArgs::notes,
                        schema::arrayOf(note).minItems(1).maxItems(1024).doc(
                            "instrument sequence replacing the notes stimulus"))
                 .field("level_db", &TestArgs::levelDb,
                        schema::number().range(-60, 0).unit(units::Unit::dB))
                 .defaultValue(-12.0)
                 .field("frequency_hz", &TestArgs::frequencyHz,
                        schema::number().range(10, 20000).unit(units::Unit::Hz))
                 .defaultValue(1000.0)
                 .field("seconds", &TestArgs::seconds, schema::number().range(0.1, 10))
                 .defaultValue(1.0)
                 .field("sample_rate", &TestArgs::sampleRate,
                        schema::number()
                            .range(8000, 384000)
                            .unit(units::Unit::Hz)
                            .doc("default: the session's or project's rate"))
                 .field("save", &TestArgs::save)
                 .defaultValue(false)
                 .field("trace_points", &TestArgs::tracePoints,
                        schema::integerOf<int>().range(1, 4096).doc(
                            "intervals the signal's traces are kept in"))
                 .defaultValue(100)
                 .build();
    auto point = schema::object<ResponsePoint>("dsp_response_point")
                     .field("hz", &ResponsePoint::hz)
                     .field("db", &ResponsePoint::db)
                     .build();
    auto automationResult = schema::object<AutomationResult>("dsp_automation_result")
                                .field("max_step", &AutomationResult::maxStep)
                                .field("baseline_max_step", &AutomationResult::baselineMaxStep)
                                .field("excess_step", &AutomationResult::excessStep)
                                .build();
    schema::Schema<json::Value> nullableNumber(
        "number or null",
        [](const json::Value& v, json::Value& out, schema::DecodeCtx& ctx,
           const std::string& path) {
            if (!v.isNull()) {
                double value = 0.0;
                if (!schema::number().decodeInto(v, value, ctx, path)) return false;
            }
            out = v;
            return true;
        },
        [](const json::Value& v) { return v; }, detail::j(R"({"type":["number","null"]})"));
    auto sidechainResult =
        schema::object<SidechainResult>("dsp_sidechain_result")
            .field("rms_dbfs", &SidechainResult::rmsDbfs)
            .field("reference_rms_dbfs", &SidechainResult::referenceRmsDbfs)
            .field("gain_change_db", &SidechainResult::gainChangeDb, nullableNumber)
            .build();
    auto traceResult =
        schema::object<TraceResult>("dsp_trace_result")
            .field("name", &TraceResult::name)
            .field("last", &TraceResult::last,
                   schema::any().doc("each interval's last value, or null"))
            .field("low", &TraceResult::low, schema::any().doc("each interval's lowest"))
            .field("high", &TraceResult::high, schema::any().doc("each interval's highest"))
            .field("non_finite", &TraceResult::nonFinite,
                   schema::integer().min(0).doc("NaN or infinity given, not kept"))
            .build();
    auto signal = schema::object<SignalResult>("dsp_signal_result")
                      .field("signal", &SignalResult::signal)
                      .field("peak_dbfs", &SignalResult::peakDbfs)
                      .field("rms_dbfs", &SignalResult::rmsDbfs)
                      .field("dc", &SignalResult::dc)
                      .field("clipped", &SignalResult::clipped, schema::integer().min(0))
                      .field("denormals", &SignalResult::denormals, schema::integer().min(0))
                      .field("gain_db", &SignalResult::gainDb,
                             schema::number().doc("sine: the fundamental out against in"))
                      .field("thd_percent", &SignalResult::thdPercent)
                      .field("response_db", &SignalResult::response, schema::arrayOf(point))
                      .field("pitch_hz", &SignalResult::pitchHz,
                             schema::number().doc("note: the pitch heard (A4 is 440 Hz)"))
                      .field("release_ms", &SignalResult::releaseMs,
                             schema::number().doc("an instrument's: sound after the last release"))
                      .field("path", &SignalResult::path)
                      .field("automation", &SignalResult::automation, automationResult)
                      .field("sidechain", &SignalResult::sidechain, sidechainResult)
                      .field("meters", &SignalResult::meters,
                             schema::any().doc("read-only parameters (meters) by patch key, "
                                               "physical, as of the signal's end"))
                      .field("trace_interval_s", &SignalResult::traceIntervalS,
                             schema::number().doc("each trace interval's length"))
                      .field("traces", &SignalResult::traces,
                             schema::arrayOf(traceResult).doc("what trace() recorded, by name"))
                      .build();
    c.result = schema::object<TestResult>("dsp_test_result")
                   .field("plugin", &TestResult::plugin)
                   .field("sample_rate", &TestResult::sampleRate,
                          schema::number().unit(units::Unit::Hz).doc("the rate rendered at"))
                   .field("latency", &TestResult::latency, schema::integer().doc("samples"))
                   .field("signals", &TestResult::signals, schema::arrayOf(signal))
                   .field("cpu_percent", &TestResult::cpuPercent,
                          schema::number().doc("of real time, measured"))
                   .field("problems", &TestResult::problems)
                   .field("log", &TestResult::log)
                   .build();
    c.errors = {{"dsp.args", "neither or both of plugin and script", "give exactly one"},
                {"dsp.id_taken", "another script in the library has the script's id",
                 "give each script its own Info.id"},
                {"dsp.not_listed", "the script compiles but no plugin has its id",
                 "put the script player on the plugin path"},
                {"dsp.not_effect", "the plugin takes no audio and no notes",
                 "test an effect or an instrument"},
                {"dsp.signal", "a signal the plugin cannot play",
                 "an effect plays audio signals, an instrument notes"},
                {"dsp.automation", "unavailable parameter or automation time outside the render",
                 "choose a writable semantic parameter and a time before seconds"},
                {"dsp.sidechain", "no key input, multiple keys or invalid key timing",
                 "use one key on a plugin with a sidechain, within seconds if timed"},
                {"dsp.notes", "invalid custom sequence or signal selection",
                 "use an instrument, notes or notes and silence, and spans within seconds"},
                {"dsp.frequency", "a sine at or above half the sample rate",
                 "lower frequency_hz or raise sample_rate"},
                {"dsp.file",
                 "the file signal without audio_file, or a file that is not absolute, is over 10 "
                 "minutes or holds no audio",
                 "give an absolute path to a WAV, FLAC or MP3 with audio"}};
    if (!exampleEffect.empty()) {
        auto args =
            json::Value::object({{"plugin", exampleEffect}, {"signals", json::Value::array()}});
        args["signals"].push_back("sine");
        c.examples = {{"Measure an effect with a sine", args,
                       detail::j(R"({"plugin":"<any>","sample_rate":"<any>","latency":"<any>",
                          "signals":"<any>","cpu_percent":"<any>","problems":"<any>","log":"<any>"})"),
                       "empty"}};
        auto expected = detail::j(
            R"({"plugin":"<any>","sample_rate":"<any>","latency":"<any>","signals":"<any>",
                                     "cpu_percent":"<any>","problems":"<any>","log":"<any>"})");
        c.examples.push_back({"Automate an effect in dB",
                              detail::j(R"({"plugin":"com.suppleaudio.test.gain","signals":["sine"],
                              "automation":[{"param":"gain","at_s":0.253,"value":-12},
                                            {"param":"gain","at_s":0.753,"value":0}]})"),
                              expected, "empty"});
        c.examples.push_back(
            {"Measure a timed sidechain",
             detail::j(R"({"plugin":"com.suppleaudio.test.keymix","signals":["sine"],
                                            "sidechain":{"level_db":-6}})"),
             expected, "empty"});
        c.examples.push_back({"Measure an effect at 96 kHz",
                              detail::j(R"({"plugin":"com.suppleaudio.test.gain","signals":["sine"],
                              "sample_rate":96000})"),
                              expected, "empty"});
        c.examples.push_back({"Play a custom note sequence",
                              detail::j(R"({"plugin":"com.suppleaudio.test.sine",
                              "notes":[{"key":60,"start_s":0.013,"length_s":0.2},
                                       {"key":67,"velocity":0.6,"start_s":0.303,"length_s":0.4}]})"),
                              expected, "empty"});
    }
    c.run = [app](const TestArgs& a, Context& ctx) { return runTest(app(ctx), a); };
    registry.add(std::move(c));
}

}  // namespace supple::dsp_commands
