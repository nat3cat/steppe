// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "supple/commands/dsp.h"
#include "dsp_export.h"
#include "dsp_preview.h"

namespace supple::dsp_commands {
namespace {
// The line, from 1, that holds byte `at` of `text`.
std::int64_t lineAt(const std::string& text, std::size_t at) {
    return 1 + std::count(text.begin(), text.begin() + static_cast<std::ptrdiff_t>(at), '\n');
}

// A few characters of `text` from `at`, line breaks and tabs shown.
std::string excerpt(const std::string& text, std::size_t at) {
    std::string out;
    for (std::size_t i = at; i < text.size() && i < at + 24; ++i)
        out += text[i] == '\n'   ? "\\n"
               : text[i] == '\r' ? "\\r"
               : text[i] == '\t' ? "\\t"
                                 : std::string(1, text[i]);
    return out;
}

}  // namespace

const char* const kGain = R"(#include <supple/script.h>

struct Gain : Effect {
    static constexpr Info info = {.name = "Gain", .id = "com.example.gain"};
    Param gain = decibels("Gain", -24, 24, 0).smoothed(20).help("The level change.");

    void process(Block& io) {
        for (int c = 0; c < io.channels; ++c)
            for (int i = 0; i < io.frames; ++i) io[c][i] *= dbToGain(gain.at(i));
    }
};
)";

// `text` after `edits`, each replacing the one place its old text is in the
// script as the edits before it left it; an error at the first edit whose old
// text is nowhere, or in more than one place.
// The edits in turn, each old text found exactly once; errors carry `code`
// and name `getter`, the command that shows the text as it stands.
Result<std::string> applyEdits(std::string text, const std::vector<Replacement>& edits,
                               const std::string& code, const std::string& getter) {
    // Plain line ends as Windows ones, where the script has those.
    auto crlf = [](const std::string& from) {
        std::string out;
        for (std::size_t i = 0; i < from.size(); ++i) {
            if (from[i] == '\n' && (i == 0 || from[i - 1] != '\r')) out += '\r';
            out += from[i];
        }
        return out;
    };
    for (std::size_t k = 0; k < edits.size(); ++k) {
        std::string old = edits[k].before, replacement = edits[k].after;
        // A script saved with Windows line ends, edited with text copied
        // without them (as a caller usually has it).
        if (text.find(old) == std::string::npos && old.find('\n') != std::string::npos &&
            old.find('\r') == std::string::npos && text.find("\r\n") != std::string::npos) {
            old = crlf(old);
            replacement = crlf(replacement);
        }
        const std::string path = "/edits/" + std::to_string(k) + "/old";
        const std::string which = "edit " + std::to_string(k) + "'s old text";
        const std::size_t at = text.find(old);
        if (at == std::string::npos) {
            // The longest start of it that the script has, to say where it
            // parts, when that start is in one place.
            std::size_t lo = 0, hi = old.size();
            while (lo < hi) {
                const std::size_t mid = (lo + hi + 1) / 2;
                if (text.find(old.data(), 0, mid) != std::string::npos)
                    lo = mid;
                else
                    hi = mid - 1;
            }
            std::string message = which + " is not in the script";
            const std::size_t from = lo > 0 ? text.find(old.data(), 0, lo) : std::string::npos;
            if (from != std::string::npos &&
                text.find(old.data(), from + 1, lo) == std::string::npos) {
                message += ": its first " + std::to_string(lo) + " characters are, at line " +
                           std::to_string(lineAt(text, from)) + ", where the script goes on \"" +
                           excerpt(text, from + lo) + "\" and old with \"" + excerpt(old, lo) +
                           "\"";
            }
            return Error(code, message, path,
                         getter +
                             " gives the script as it stands; copy old from it exactly, "
                             "spaces and line breaks included");
        }
        if (text.find(old, at + 1) != std::string::npos) {
            std::string lines;
            std::size_t count = 0;
            for (std::size_t p = at; p != std::string::npos; p = text.find(old, p + 1))
                if (++count <= 5)
                    lines += (lines.empty() ? "" : ", ") + std::to_string(lineAt(text, p));
            return Error(code,
                         which + " is in the script " + std::to_string(count) +
                             " times (at lines " + lines + (count > 5 ? ", ..." : "") + ")",
                         path, "give old more of the text around the place, so it is in one place");
        }
        text.replace(at, old.size(), replacement);
    }
    return text;
}

Status checkInstrument(const std::string& source, const std::string& id) {
    const auto result = detail::compile(source);
    if (result.ok && result.plugin && result.plugin->kind == "instrument" &&
        result.plugin->id == id)
        return {};
    for (const auto& diagnostic : result.diagnostics)
        if (diagnostic.severity == "error")
            return Error(
                "dsp.compile",
                "generated DSP line " + std::to_string(diagnostic.line) + ": " + diagnostic.message,
                "/source", diagnostic.hint.empty() ? "simplify the voice" : diagnostic.hint);
    return Error("dsp.compile", "invalid generated instrument", "/source",
                 "check the voice and the DSP identity");
}

Status storeInstrument(const Host& host, const std::string& name, const std::string& source) {
    SUPPLE_TRY(detail::validName(name, "/name"));
    const auto path = detail::scriptPath(host, name);
    const auto bytes =
        std::span(reinterpret_cast<const std::uint8_t*>(source.data()), source.size());
    if (auto saved = writeFileNew(path, bytes); !saved) {
        if (saved.error().code != "file.exists") return saved.error();
        std::error_code ec;
        if (!std::filesystem::is_regular_file(std::filesystem::symlink_status(path, ec)))
            return Error("dsp.conflict", "a non-file exists at " + path.string(), "/source",
                         "move it before installing the instrument");
        const auto existing = readTextFile(path, detail::kMaxScriptBytes);
        if (!existing || *existing != source)
            return Error("dsp.conflict", "the existing script " + name + " has changed", "/source",
                         "keep the edited version or rename the instrument to install another");
    }
    return {};
}
namespace {
ScriptLibrary::Files libraryFiles(const std::filesystem::path& folder) {
    ScriptLibrary::Files files;
    for (const auto& name : detail::scriptNames(folder)) {
        auto path = folder / name / (name + ".cpp");
        std::error_code ec;
        const auto size = std::filesystem::file_size(path, ec);
        if (ec || size > detail::kMaxScriptBytes) continue;
        const auto written = std::filesystem::last_write_time(path, ec);
        if (!ec) files.emplace(name, std::pair{size, written});
    }
    return files;
}
}  // namespace

Result<ScriptLibrary> inspectLibrary(const std::filesystem::path& folder,
                                     const std::function<bool()>& cancelled) {
    ScriptLibrary result;
    result.files = libraryFiles(folder);
    for (const auto& [name, file] : result.files) {
        if (cancelled && cancelled())
            return Error("job.cancelled", "library check cancelled", {}, "check again");
        auto text = readTextFile(folder / name / (name + ".cpp"), detail::kMaxScriptBytes);
        if (!text) continue;
        const auto compiled = scriptc::compile(*text);
        if (compiled.program) result.owners.emplace(compiled.program->info().id, name);
    }
    return result;
}

bool ScriptLibrary::current(const std::filesystem::path& folder) const {
    return libraryFiles(folder) == files;
}

Status ScriptLibrary::available(const std::string& id, const std::string& name) const {
    const auto [first, last] = owners.equal_range(id);
    for (auto it = first; it != last; ++it)
        if (it->second != name)
            return Error("dsp.id_taken", "the script " + it->second + " already has the id " + id,
                         "/source", "give the other script its own id before installing");
    return {};
}

Result<bool> installInstrument(const Host& host, const std::string& name, const std::string& source,
                               const std::string& id) {
    SUPPLE_TRY(detail::validName(name, "/name"));
    SUPPLE_TRY(detail::uniqueId(host, id, name, "/source"));
    SUPPLE_TRY(storeInstrument(host, name, source));
    const auto listed = host.rescan();
    return listed &&
           std::any_of(listed->begin(), listed->end(), [&](const auto& p) { return p.id == id; });
}

void registerCommands(cmd::Registry& registry, Access app, const std::string& effect,
                      cmd::Exposure exposure) {
    registerScripts(registry, app, exposure);
    registerDspTest(registry, app, effect, exposure);
    registerDspExport(registry, app, exposure);
    registerDspPreview(registry, app, exposure);
}

}  // namespace supple::dsp_commands
