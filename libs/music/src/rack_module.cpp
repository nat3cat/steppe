// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// A module() export written as an ordinary custom rack module
// (docs/specs/music-module-export.md). The body is the component's verified
// instructions printed by Component::writeBody with generated names, as the
// live instrument prints them; each of the module's 16 channels keeps its
// own copy of the component's state and delay lanes.
#include <supple/music/rack_module.h>
#include <supple/product.h>

#include <algorithm>
#include <iterator>
#include <string>
#include <vector>

#include "delay_pool.h"
#include "observer.h"

namespace supple::music {
namespace {

using detail::Component;
using detail::ExportRecord;

// Channels a rack cable carries (ADR-0062).
constexpr int kChannels = 16;

constexpr std::string_view kKindNames[] = {"audio", "cv", "pitch", "gate", "unipolar", "phase"};

std::string factory(PortKind kind, bool output) {
    return std::string(kKindNames[static_cast<int>(kind)]) + (output ? "Out" : "In");
}

// A C++ string literal. The texts are checked printable ASCII.
std::string literal(std::string_view text) {
    std::string out = "\"";
    for (char ch : text) {
        if (ch == '"' || ch == '\\') out += '\\';
        out += ch;
    }
    return out + "\"";
}

// Labels of letters, digits and '-', two or more, joined by '.', as the
// module compiler requires of ModuleInfo.id.
bool reverseDns(std::string_view id) {
    if (id.empty() || id.size() > 255 || id.find('.') == id.npos || id.front() == '.' ||
        id.back() == '.' || id.find("..") != id.npos)
        return false;
    return std::all_of(id.begin(), id.end(), [](char c) {
        return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') ||
               c == '.' || c == '-';
    });
}

std::string exportNames(const std::vector<ExportRecord>& exports) {
    std::string out;
    for (const auto& e : exports) out += (out.empty() ? "" : ", ") + e.info.name;
    return out;
}

Result<const ExportRecord*> findExport(const detail::Plan& plan, std::string_view name) {
    const auto& all = plan.exports;
    if (all.empty())
        return Error(kModuleExportCode, "the program exports no module", "/export",
                     "declare one: module('Clay', clay, {inputs = {x = 'audio'}, "
                     "output = 'audio'}), where clay = component [[...]]");
    if (name.empty()) {
        if (all.size() == 1) return &all.front();
        return Error(kModuleExportCode, "the program exports several modules", "/export",
                     "choose one with export: " + exportNames(all));
    }
    for (const auto& e : all)
        if (e.info.name == name) return &e;
    return Error(kModuleExportCode, "the program exports no module '" + std::string(name) + "'",
                 "/export", "it exports " + exportNames(all));
}

// The delay memory of an exported module: for each of its 16 channels one
// buffer with one ring per delay call, sized at the actual rate in
// prepare(). Lanes, rings, the tap convention and the read and push
// arithmetic are delay_pool.h's (DelayNote), so a channel delays exactly as
// a note of the component does offline. Written here rather than by
// delay_pool.h so the module's layout is its own: memory is
// 16 * delayVoiceElements(seconds, rate) doubles per placed module.
Result<std::string> channelDelaySource(const std::vector<double>& seconds) {
    if (auto ok = detail::checkDelayLayout(seconds); !ok) return Error(ok.error());
    const std::string S = std::to_string(seconds.size());
    const std::string V = std::to_string(kChannels);
    const std::string L = std::to_string(kChannels * static_cast<int>(seconds.size()));
    std::string table;
    for (std::size_t k = 0; k < seconds.size(); ++k)
        table += (k ? ", " : "") + detail::delayReal(seconds[k]);
    return R"dsp(    // Delay memory: one buffer per channel, one ring per delay call in it,
    // sized at the sample rate. A ring reads 0 past what was pushed into it.
    struct DelayLane {
        int base = 0;
        int length = 2;
        int write = 0;
        int fresh = 0;
        double longest = 1.0;
    };
    struct DelayPool {
        Array<double, )dsp" +
           S + "> seconds = {" + table + R"dsp(};
        Array<Buffer<double>, )dsp" +
           V + R"dsp(> memory;
        Array<DelayLane, )dsp" +
           L + R"dsp(> lanes;

        void prepare(double rate) {
            for (int v = 0; v < )dsp" +
           V + R"dsp(; ++v) {
                int at = 0;
                for (int k = 0; k < )dsp" +
           S + R"dsp(; ++k) {
                    DelayLane& l = lanes[v * )dsp" +
           S + R"dsp( + k];
                    l.base = at;
                    l.length = ceilToInt(clamp(seconds[k] * rate, 1.0, 16777216.0)) + 1;
                    l.write = 0;
                    l.fresh = 0;
                    l.longest = l.length - 1;
                    at += l.length;
                }
                memory[v].resize(at);
            }
        }
        // Delay call k's signal `samples` ago on channel v: 1 is the sample
        // pushed last.
        double read(int v, int k, double samples) const {
            const DelayLane& l = lanes[v * )dsp" +
           S + R"dsp( + k];
            const double d = samples == samples ? clamp(samples, 1.0, l.longest) : 1.0;
            const double whole = floor(d);
            const int w = toInt(whole);
            int a = l.write - w;
            if (a < 0) a += l.length;
            const int b = a == 0 ? l.length - 1 : a - 1;
            const double x0 = w <= l.fresh ? memory[v][l.base + a] : 0.0;
            const double x1 = w < l.fresh ? memory[v][l.base + b] : 0.0;
            return lerp(x0, x1, d - whole);
        }
        void push(int v, int k, double x) {
            DelayLane& l = lanes[v * )dsp" +
           S + R"dsp( + k];
            memory[v][l.base + l.write] = isFinite(x) ? x : 0.0;
            l.write = l.write + 1 < l.length ? l.write + 1 : 0;
            if (l.fresh < l.length) l.fresh += 1;
        }
    };
    DelayPool delays;
)dsp";
}

Result<std::string> source(const detail::Plan& plan, const ExportRecord& record,
                           const std::string& id) {
    const ModuleExport& e = record.info;
    const Component& c = plan.components[static_cast<std::size_t>(record.component)];
    std::string out = "#include <supple/script.h>\n\n// " + e.name +
                      ": generated from music code by music.module. Install the export\n"
                      "// again rather than editing this file: the same id replaces it. The "
                      "component\n// it runs, as checked:\n//\n";
    for (std::size_t at = 0; at < c.canonical.size();) {
        auto end = c.canonical.find('\n', at);
        if (end == std::string::npos) end = c.canonical.size();
        const auto text = std::string_view(c.canonical).substr(at, end - at);
        out += text.empty() ? "//\n" : "//   " + std::string(text) + "\n";
        at = end + 1;
    }
    const std::string description = e.description.empty()
                                        ? "The music code component " + e.component +
                                              " as a poly module: each channel keeps its own state."
                                        : e.description;
    out +=
        "\nstruct MusicModule : Module {\n"
        "    static constexpr ModuleInfo info = {.name = " +
        literal(e.name) + ",\n                                        .id = " + literal(id) +
        ",\n                                        .vendor = \"Music code\",\n"
        "                                        .version = \"1.0.0\",\n"
        "                                        .description = " +
        literal(description) +
        ",\n                                        .tags = {\"music-code\", \"poly\"}};\n\n";
    for (std::size_t k = 0; k < e.inputs.size(); ++k) {
        const auto& p = e.inputs[k];
        const std::string help =
            p.help.empty() ? "The component's " + p.input + ", per channel." : p.help;
        out += "    Input in" + std::to_string(k) + " = " + factory(p.kind, false) + "(" +
               literal(p.input) + ").withKey(" + literal(p.key) + ")";
        if (p.normal != 0) out += ".normal(" + detail::delayReal(p.normal) + ")";
        out += ".help(" + literal(help) + ");\n";
    }
    const std::string outputHelp =
        e.outputHelp.empty() ? "What " + e.component + " returns, one channel per input channel."
                             : e.outputHelp;
    const bool outTaken = std::any_of(e.inputs.begin(), e.inputs.end(), [](const auto& p) {
        return p.input == "Out" || p.input == "out";
    });
    out += "    Output out = " + factory(e.output, true) + "(" +
           literal(outTaken ? "Output" : "Out") + ").withKey(" + literal(e.outputKey) + ").help(" +
           literal(outputHelp) + ");\n";

    Component::Names names;
    for (std::size_t k = 0; k < c.inputs.size(); ++k)
        names.inputs.push_back("in" + std::to_string(k) + "[c][i]");
    for (std::size_t k = 0; k < c.fields.size(); ++k)
        names.state.push_back("s.s" + std::to_string(k));
    names.rate = "rate";
    names.prefix = "m_";
    names.output = "m_out";
    std::string pool;
    if (!c.delays.empty()) {
        auto text = channelDelaySource(c.delays);
        if (!text) return Error(text.error()).at("/export");
        pool = std::move(*text);
        names.delays = "delays";
        names.voice = "c";
        names.delayBase = 0;
    }
    auto body = c.writeBody(names, "                ");
    if (!body) return Error(body.error()).at("/export");

    std::string reset;
    if (!c.fields.empty()) {
        out +=
            "\n    // Each channel's state, from the declared values.\n    struct ChannelState {\n";
        for (std::size_t k = 0; k < c.fields.size(); ++k) {
            out += "        double s" + std::to_string(k) + " = " + detail::delayReal(c.init[k]) +
                   ";\n";
            reset += "            lanes[c].s" + std::to_string(k) + " = " +
                     detail::delayReal(c.init[k]) + ";\n";
        }
        out += "    };\n    Array<ChannelState, " + std::to_string(kChannels) + "> lanes;\n";
    }
    if (!pool.empty()) out += "\n" + pool;
    out += "\n    void prepare() {\n";
    if (!reset.empty())
        out += "        for (int c = 0; c < " + std::to_string(kChannels) + "; ++c) {\n" + reset +
               "        }\n";
    if (!pool.empty()) out += "        delays.prepare(sampleRate());\n";
    out +=
        "    }\n\n"
        "    void process(int frames) {\n"
        "        const double rate = sampleRate();\n"
        "        for (int c = 0; c < channels(); ++c) {\n";
    if (!c.fields.empty()) out += "            ChannelState& s = lanes[c];\n";
    out += "            for (int i = 0; i < frames; ++i) {\n" + *body +
           "                out[c][i] = m_out;\n"
           "            }\n"
           "        }\n"
           "    }\n"
           "};\n";
    return out;
}

}  // namespace

std::string_view portKindName(PortKind kind) { return kKindNames[static_cast<int>(kind)]; }

std::optional<PortKind> portKindNamed(std::string_view name) {
    for (int k = 0; k < static_cast<int>(std::size(kKindNames)); ++k)
        if (kKindNames[k] == name) return static_cast<PortKind>(k);
    return std::nullopt;
}

std::string defaultRackModuleId(std::string_view slug) {
    return std::string(product::kVendorId) + ".music-module." + std::string(slug);
}

std::vector<ModuleExport> moduleExports(const Program& program) {
    std::vector<ModuleExport> out;
    for (const auto& e : detail::Inspector::plan(program).exports) out.push_back(e.info);
    return out;
}

Result<RackModule> rackModule(const Program& program, std::string_view name,
                              const RackModuleOptions& options) {
    const auto& plan = detail::Inspector::plan(program);
    auto record = findExport(plan, name);
    if (!record) return std::move(record).error();
    const ExportRecord& e = **record;
    std::string id = options.id.empty() ? defaultRackModuleId(e.info.slug) : options.id;
    if (!reverseDns(id))
        return Error(kModuleExportCode, "'" + id + "' is not a module id", "/id",
                     "use a reverse-DNS name: words of letters, digits and '-' joined by '.', "
                     "e.g. com.yourname." +
                         e.info.slug);
    auto text = source(plan, e, id);
    if (!text) return std::move(text).error();
    return RackModule{e.info, std::move(id), std::move(*text)};
}

}  // namespace supple::music
