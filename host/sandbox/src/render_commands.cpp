// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// render: notes, a MIDI file or audio through the chain.
#include <cstdint>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "analysis_commands.h"
#include "command_helpers.h"
#include "supple/base/files.h"
#include "supple/cmd/inline_audio.h"
#include "supple/notation/notation.h"

namespace supple::sandbox {

namespace {
enum class Analyze { None, Summary, Standard, Full };
struct RenderArgs {
    std::optional<std::string> notation, midiFile, audioFile;
    std::optional<double> bars, seconds, tempo, tailS;
    std::optional<std::string> name;
    Analyze analyze = Analyze::None;
    bool preview = false;       // docs/specs/command-bus.md
    bool includeAudio = false;  // docs/specs/command-bus.md
};
struct RenderResultArgs {
    std::string render, path;
    std::optional<std::string> previewPath;
    std::optional<json::Value> inlineAudio, inlineAudioOmitted;
    double seconds = 0, peakDbfs = 0, tailS = 0;
    bool tailCapped = false;
    std::int64_t latencySamples = 0;
    std::optional<std::vector<std::string>> warnings, log;
    std::optional<json::Value> analysis;
};

// Builds a Session RenderInput from the render command's arguments.
Result<RenderInput> renderInput(Session& s, const RenderArgs& a,
                                std::vector<std::string>& warnings) {
    const int sources = (a.notation ? 1 : 0) + (a.midiFile ? 1 : 0) + (a.audioFile ? 1 : 0);
    if (sources > 1)
        return Error("render.input", "give one of notation, midi_file or audio_file", {},
                     "render one input at a time");
    RenderInput in;
    in.name = a.name.value_or("");
    in.tempo = a.tempo;
    in.tailSeconds = a.tailS;
    midi::Meter meter{s.settings().numerator, s.settings().denominator};
    if (a.notation) {
        auto compiled = notation::compile(*a.notation);
        if (!compiled) {
            Error e = std::move(compiled).error();
            if (e.path.empty() || e.path.front() != '/') e.path = "/notation";
            return e;
        }
        for (const auto& w : compiled->warnings)
            warnings.push_back(w.code + " at " + w.path + ": " + w.message);
        if (!in.tempo && compiled->tempo) in.tempo = compiled->tempo;
        if (!compiled->barMeters.empty()) {
            meter = compiled->barMeters.front();
            in.meter = meter;
        }
        in.barMeters = std::move(compiled->barMeters);
        in.notes = std::move(compiled->sequence);
    }
    if (a.midiFile) {
        auto bytes = readFile(*a.midiFile, 64u << 20);
        if (!bytes) return std::move(bytes).error().at("/midi_file");
        midi::SmfInfo info;
        auto seq = midi::readSmf(*bytes, &info);
        if (!seq) return std::move(seq).error().at("/midi_file");
        if (!in.tempo && !info.tempos.empty()) in.tempo = info.tempos.front().second;
        if (!info.meters.empty()) {
            meter = info.meters.front().second;
            in.meter = meter;
        }
        if (info.tempos.size() > 1)
            warnings.push_back("midi_file has tempo changes; the sandbox renders at one tempo");
        in.notes = std::move(*seq);
    }
    if (a.audioFile) {
        auto audio = audio::readAudio(*a.audioFile);
        if (!audio) return std::move(audio).error().at("/audio_file");
        if (audio->truncated)
            warnings.push_back("audio_file is truncated; rendering what is there");
        if (audio->sampleRate != s.settings().sampleRate)
            return Error("render.input_rate",
                         "audio_file is at " + json::formatDouble(audio->sampleRate) +
                             " Hz, the session at " + json::formatDouble(s.settings().sampleRate),
                         "/audio_file", "set the session rate to match (session.set sample_rate)");
        in.audio = std::move(*audio);
    }
    if (a.bars) {
        if (!(*a.bars > 0 && *a.bars <= 1000))
            return Error("render.length", "bars out of range", "/bars", "(0, 1000]");
        const double tempo = in.tempo.value_or(s.settings().tempo);
        const double beatsPerBar = meter.numerator * 4.0 / meter.denominator;
        in.seconds = *a.bars * beatsPerBar * 60.0 / tempo;
    }
    if (a.seconds) in.seconds = a.seconds;
    return in;
}
}  // namespace

void registerRenderCommands(cmd::Registry& registry) {
    // render
    {
        Command<RenderArgs, RenderResultArgs> c("render", Kind::Action, Exposure::McpTool);
        c.summary = "Render notes, a MIDI file or an audio file through the chain to a WAV.";
        c.description =
            "notation: a phrase in the notation (see the notation guide), e.g. \"voice lead; 1: "
            "C4:q E4:q G4:h | C5:w\". "
            "midi_file / audio_file: paths (audio at the session rate). bars/seconds override the "
            "length; the tail after it is rendered until silence (tail_s caps it). Returns the "
            "render id for analyze/compare and the WAV path. preview: true also writes a 16-bit "
            "WAV (preview_path); include_audio: true names it (else the float WAV) in "
            "inline_audio, which an MCP client receives as audio content.";
        c.tags = {"render"};
        c.args =
            schema::object<RenderArgs>("render_args")
                .field("notation", &RenderArgs::notation, schema::string().doc("Notation text."))
                .field("midi_file", &RenderArgs::midiFile)
                .field("audio_file", &RenderArgs::audioFile)
                .field("bars", &RenderArgs::bars, schema::number().exclusiveMin(0).max(1000))
                .field("seconds", &RenderArgs::seconds, schema::number().exclusiveMin(0).max(600))
                .field("tempo", &RenderArgs::tempo,
                       schema::number().range(1, 999).unit(units::Unit::bpm))
                .field("tail_s", &RenderArgs::tailS, schema::number().range(0, 60))
                .field("name", &RenderArgs::name, schema::string().maxLength(200))
                .field("analyze", &RenderArgs::analyze,
                       schema::enumeration<Analyze>({{Analyze::None, "none"},
                                                     {Analyze::Summary, "summary"},
                                                     {Analyze::Standard, "standard"},
                                                     {Analyze::Full, "full"}})
                           .doc("Also analyze the render (see the analyze command); summary is "
                                "compact (≤ 400 tokens)."))
                .defaultValue(Analyze::None)
                .field("preview", &RenderArgs::preview,
                       schema::boolean().doc("Also write a 16-bit WAV to listen to (preview_path)"))
                .defaultValue(false)
                .omitIfDefault()
                .field("include_audio", &RenderArgs::includeAudio,
                       schema::boolean().doc("Name the preview (else the WAV) in inline_audio; an "
                                             "MCP client receives it as audio content"))
                .defaultValue(false)
                .omitIfDefault()
                .build();
        c.result = schema::object<RenderResultArgs>("render_result")
                       .field("render", &RenderResultArgs::render)
                       .field("path", &RenderResultArgs::path)
                       .field("preview_path", &RenderResultArgs::previewPath)
                       .field("inline_audio", &RenderResultArgs::inlineAudio)
                       .field("inline_audio_omitted", &RenderResultArgs::inlineAudioOmitted)
                       .field("seconds", &RenderResultArgs::seconds)
                       .field("peak_dbfs", &RenderResultArgs::peakDbfs)
                       .field("tail_s", &RenderResultArgs::tailS)
                       .field("tail_capped", &RenderResultArgs::tailCapped)
                       .field("latency_samples", &RenderResultArgs::latencySamples)
                       .field("warnings", &RenderResultArgs::warnings, stringList())
                       .field("log", &RenderResultArgs::log, stringList())
                       .field("analysis", &RenderResultArgs::analysis)
                       .build();
        c.errors = {
            {"notation.*", "the notation does not compile", "the error has line:col and a hint"},
            {"render.empty_chain", "nothing is loaded", "plugin.load first"},
            {"render.not_instrument", "notes given but the first plugin is an effect",
             "load an instrument first"},
            {"render.input_rate", "audio_file at another sample rate", "session.set sample_rate"}};
        c.examples = {
            {"Render a phrase", obj(R"({"notation": "voice lead; 1: A4:q E5:q r:h"})"),
             obj(R"({"render": "rd_1", "path": "<any>", "seconds": "<any>", "peak_dbfs": "<any>", "tail_s": "<any>", "tail_capped": false, "latency_samples": 0})"),
             "synth_loaded"}};
        c.run = [](const RenderArgs& a, Context& ctx) -> Result<RenderResultArgs> {
            Session& s = S(ctx);
            std::vector<std::string> warnings;
            auto in = renderInput(s, a, warnings);
            if (!in) return std::move(in).error();
            in->preview = a.preview;
            auto rec = s.render(*in);
            if (!rec) return std::move(rec).error();
            const RenderRecord& r = **rec;
            RenderResultArgs out;
            out.render = r.id;
            out.path = r.path.string();
            // Rounded for readability: 0.1 ms and 0.01 dB are below anything audible.
            auto round = [](double v, double step) { return std::round(v / step) * step; };
            out.seconds = round(r.seconds, 1e-4);
            out.peakDbfs = round(r.peakDbfs, 0.01);
            out.tailS = round(r.tailSeconds, 1e-4);
            out.tailCapped = r.tailCapped;
            out.latencySamples = r.latency;
            if (!r.previewPath.empty()) out.previewPath = r.previewPath.string();
            if (a.includeAudio) {
                json::Value named = json::Value::object();
                const std::vector<std::filesystem::path> files{
                    r.previewPath.empty() ? r.path : r.previewPath};
                cmd::addInlineAudio(named, files, ctx);
                out.inlineAudio = *named.find("inline_audio");
                if (const auto* omitted = named.find("inline_audio_omitted"))
                    out.inlineAudioOmitted = *omitted;
            }
            if (!warnings.empty()) out.warnings = std::move(warnings);
            if (!r.log.empty()) out.log = r.log;
            if (a.analyze != Analyze::None) {
                const auto detail = a.analyze == Analyze::Full       ? analysis::Detail::Full
                                    : a.analyze == Analyze::Standard ? analysis::Detail::Standard
                                                                     : analysis::Detail::Summary;
                auto report = analyzeRender(s, r.id, detail);
                if (!report) return std::move(report).error();
                if (RenderRecord* rec2 = s.mutableRender(r.id)) rec2->analysis = *report;
                out.analysis = std::move(*report);
            }
            return out;
        };
        registry.add(std::move(c));
    }
}

}  // namespace supple::sandbox
