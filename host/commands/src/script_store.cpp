// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "script_store.h"

#include <algorithm>
#include <map>
#include <set>
#include <span>
#include <system_error>
#include <utility>

#include "supple/base/files.h"
#include "supple/script_compiler.h"
#include "supple/script_program.h"

namespace supple::dsp_commands {
namespace detail {
namespace {
const char* kindName(scriptc::ParamModel::Kind k) {
    using K = scriptc::ParamModel::Kind;
    switch (k) {
        case K::Integer:
            return "integer";
        case K::Choice:
            return "choice";
        case K::Toggle:
            return "toggle";
        default:
            return "continuous";
    }
}

// The library's other scripts whose plugin has `id`, by name. The player
// offers one plugin per ID (the first it finds), so a name among them may
// not be the code that plays.
std::vector<std::string> scriptsWithId(const Host& a, const std::string& id,
                                       const std::string& except) {
    std::vector<std::string> out;
    for (const auto& name : scriptNames(a.scriptDir)) {
        if (name == except) continue;
        auto text = readTextFile(scriptPath(a, name), scriptc::kMaxScriptBytes);
        if (!text) continue;
        const scriptc::Result r = scriptc::compile(*text);
        if (r.program && r.program->info().id == id) out.push_back(name);
    }
    return out;
}
}  // namespace

Compiled compile(const std::string& source) {
    const scriptc::Result r = scriptc::compile(source);
    Compiled out;
    out.ok = r.program != nullptr;
    for (const scriptc::Message& m : r.diagnostics)
        out.diagnostics.push_back(
            {m.error ? "error" : "warning", m.code, m.message, m.hint, m.line, m.column});
    if (r.program) {
        PluginSummary p{
            r.program->info().id,
            r.program->info().name,
            r.program->kind() == scriptc::PluginKind::Instrument ? "instrument" : "effect",
            {},
            {}};
        for (const scriptc::ParamModel& m : r.program->params()) {
            ParamEntry e{m.key, m.name, kindName(m.kind), {},      m.min,
                         m.max, m.def,  m.choices,        m.output};
            if (const auto unit = m.unitName(); !unit.empty()) e.unit = unit;
            p.params.push_back(std::move(e));
        }
        for (const scriptc::FileModel& m : r.program->files()) {
            FileEntry e{m.key,
                        m.name,
                        m.kind == scriptc::FileModel::Kind::Impulse ? "impulse" : "audio",
                        {}};
            if (!m.description.empty()) e.description = m.description;
            if (!p.files) p.files.emplace();
            p.files->push_back(std::move(e));
        }
        out.plugin = std::move(p);
    }
    return out;
}

Status validName(const std::string& name, const std::string& path) {
    const bool ok =
        !name.empty() && name.size() <= 64 && name[0] >= 'a' && name[0] <= 'z' &&
        std::all_of(name.begin(), name.end(), [](char c) {
            return (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_' || c == '-';
        });
    if (!ok)
        return Error("dsp.name", "'" + name + "' is not a script name", path,
                     "use 1-64 lower-case letters, digits, '_' or '-', starting with a letter: "
                     "\"tilt_eq\"");
    return {};
}

fs::path scriptPath(const Host& a, const std::string& name) {
    return a.scriptDir / name / (name + ".cpp");
}

std::vector<std::string> scriptNames(const fs::path& folder) {
    std::vector<std::string> names;
    std::error_code ec;
    for (fs::directory_iterator it(folder, ec), end; !ec && it != end; it.increment(ec)) {
        auto name = it->path().filename().string();
        if (fs::is_regular_file(it->path() / (name + ".cpp"), ec)) names.push_back(std::move(name));
    }
    std::sort(names.begin(), names.end());
    return names;
}

std::vector<std::pair<std::string, fs::path>> readableScripts(const Host& a) {
    std::vector<std::pair<std::string, fs::path>> out;
    std::set<std::string> seen;
    const auto add = [&](const fs::path& folder) {
        for (auto& name : scriptNames(folder))
            if (seen.insert(name).second) {
                auto file = folder / name / (name + ".cpp");
                out.emplace_back(std::move(name), std::move(file));
            }
    };
    add(a.scriptDir);
    for (const auto& folder : a.projectScripts) add(folder);
    return out;
}

fs::path readPath(const Host& a, const std::string& name) {
    std::error_code ec;
    const auto own = scriptPath(a, name);
    if (fs::is_regular_file(own, ec)) return own;
    for (const auto& folder : a.projectScripts)
        if (auto file = folder / name / (name + ".cpp"); fs::is_regular_file(file, ec)) return file;
    return own;
}

Result<std::string> readScript(const Host& a, const std::string& name, const std::string& path) {
    SUPPLE_TRY(validName(name, path));
    const fs::path file = readPath(a, name);
    std::error_code ec;
    if (!fs::is_regular_file(file, ec)) {
        std::string known;
        for (const auto& [n, _] : readableScripts(a)) known += (known.empty() ? "" : ", ") + n;
        return Error("dsp.unknown", "no script '" + name + "' in " + a.scriptDir.string(), path,
                     known.empty() ? "write one with dsp.write" : "there are: " + known);
    }
    return readTextFile(file, scriptc::kMaxScriptBytes);
}

Status uniqueId(const Host& a, const std::string& id, const std::string& name,
                const std::string& path) {
    const std::vector<std::string> others = scriptsWithId(a, id, name);
    if (others.empty()) return {};
    std::string list;
    for (const auto& n : others) list += (list.empty() ? "" : ", ") + n;
    return Error("dsp.id_taken",
                 "the script " + list + " already has the id " + id +
                     ", and the player plays one plugin per id",
                 path, "give Info.id a value no other script in the library has");
}

Result<host::PluginInfo> scriptPlugin(const Host& s, const std::string& id, const char* hint) {
    if (auto info = s.findPlugin(id)) return info;
    (void)s.rescan();  // A script may have been written since the last scan.
    if (auto info = s.findPlugin(id)) return info;
    return Error("dsp.not_listed", "no plugin has the id " + id, "/script", hint);
}

Result<host::PluginInfo> resolvePlugin(const Host& s, const std::optional<std::string>& plugin,
                                       const std::optional<std::string>& script, const char* hint) {
    if (plugin) {
        auto info = s.findPlugin(*plugin);
        if (!info) return std::move(info).error().at("/plugin");
        return info;
    }
    auto text = readScript(s, *script, "/script");
    if (!text) return std::move(text).error();
    auto compiled = compile(*text);
    if (!compiled.plugin)
        return Error("dsp.compile", "the script does not compile", "/script",
                     "dsp.check {name: \"" + *script + "\"} gives its diagnostics");
    const auto& id = compiled.plugin->id;
    SUPPLE_TRY(uniqueId(s, id, *script, "/script"));
    return scriptPlugin(s, id, hint);
}

}  // namespace detail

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
        const auto existing = readTextFile(path, scriptc::kMaxScriptBytes);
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
        if (ec || size > scriptc::kMaxScriptBytes) continue;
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
        auto text = readTextFile(folder / name / (name + ".cpp"), scriptc::kMaxScriptBytes);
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

}  // namespace supple::dsp_commands
