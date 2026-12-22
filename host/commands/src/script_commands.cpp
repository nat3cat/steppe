// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// dsp.write, dsp.edit, dsp.check, dsp.get and dsp.list. Instances that play a script follow its
// edits by themselves.
#include <algorithm>
#include <cstdint>
#include <optional>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include "dsp_commands.h"
#include "script_store.h"
#include "supple/base/files.h"
#include "supple/script_compiler.h"

namespace supple::dsp_commands {
namespace {
using namespace detail;

struct WriteArgs {
    std::string name, source;
};
struct WriteResult {
    std::string name, path;
    bool ok = false;
    std::vector<Diagnostic> diagnostics;
    std::optional<PluginSummary> plugin;
    bool listed = false;
};
struct EditArgs {
    std::string name;
    std::vector<Replacement> edits;
};
struct CheckArgs {
    std::optional<std::string> name, source;
};
struct NameArgs {
    std::string name;
};
struct GetResult {
    std::string name, path, source;
};
struct ListArgs {};
struct ListEntry {
    std::string name, path;
    bool ok = false;
    std::int64_t errors = 0;
    std::optional<std::string> id, pluginName;
};
struct ListResult {
    std::string library;
    std::vector<ListEntry> scripts;
};

// Saves `source` as the library's script `name` and compiles it: what
// dsp.write and dsp.edit return. `path` is the argument the source came from.
Result<WriteResult> saveScript(const Host& owner, const std::string& name,
                               const std::string& source, const std::string& path) {
    if (source.size() > scriptc::kMaxScriptBytes)
        return Error("dsp.size",
                     "the script is " + std::to_string(source.size()) + " bytes, more than 1 MiB",
                     path, "split it up");
    const fs::path file = scriptPath(owner, name);
    Compiled compiled = compile(source);
    if (compiled.plugin) SUPPLE_TRY(uniqueId(owner, compiled.plugin->id, name, path));
    SUPPLE_TRY(writeFileAtomic(file, source));
    WriteResult out{name,
                    file.string(),
                    compiled.ok,
                    std::move(compiled.diagnostics),
                    std::move(compiled.plugin),
                    false};
    if (out.plugin) {
        // The player lists the library afresh at each scan.
        auto found = owner.rescan();
        if (found)
            out.listed = std::any_of(found->begin(), found->end(),
                                     [&](const auto& p) { return p.id == out.plugin->id; });
    }
    return out;
}

schema::Schema<Diagnostic> diagnosticSchema() {
    return schema::object<Diagnostic>("dsp_diagnostic")
        .field("severity", &Diagnostic::severity, schema::string().doc("error or warning"))
        .field("code", &Diagnostic::code, schema::string().doc("script.<area>.<what>"))
        .field("message", &Diagnostic::message)
        .field("hint", &Diagnostic::hint, schema::string().doc("what to write instead"))
        .field("line", &Diagnostic::line)
        .field("column", &Diagnostic::column)
        .build();
}

schema::Schema<PluginSummary> pluginSchema() {
    auto param = schema::object<ParamEntry>("dsp_param")
                     .field("key", &ParamEntry::key, schema::string().doc("the patch key"))
                     .field("name", &ParamEntry::name)
                     .field("kind", &ParamEntry::kind,
                            schema::string().doc("continuous, integer, choice or toggle"))
                     .field("unit", &ParamEntry::unit, schema::string().doc("dB, Hz, ms, % ..."))
                     .field("min", &ParamEntry::min)
                     .field("max", &ParamEntry::max)
                     .field("default", &ParamEntry::def)
                     .field("choices", &ParamEntry::choices)
                     .field("meter", &ParamEntry::meter,
                            schema::boolean().doc("an output the plugin reports"))
                     .build();
    auto file =
        schema::object<FileEntry>("dsp_file")
            .field("key", &FileEntry::key, schema::string().doc("the patch's properties key"))
            .field("name", &FileEntry::name)
            .field("kind", &FileEntry::kind,
                   schema::string().doc("audio (a sample) or impulse (a Convolver's response)"))
            .field("description", &FileEntry::description)
            .build();
    return schema::object<PluginSummary>("dsp_plugin")
        .field("id", &PluginSummary::id)
        .field("name", &PluginSummary::name)
        .field("kind", &PluginSummary::kind,
               schema::string().doc("effect (audio in, audio out) or instrument (notes in)"))
        .field("params", &PluginSummary::params, schema::arrayOf(param))
        .field("files", &PluginSummary::files,
               schema::arrayOf(file).doc(
                   "the script's files (AudioFile, Convolver), when it has any: give each an "
                   "absolute path in a patch, {\"properties\": {\"<key>\": \"/path.wav\"}}"))
        .build();
}

schema::Schema<WriteResult> writeResultSchema() {
    return schema::object<WriteResult>("dsp_write_result")
        .field("name", &WriteResult::name)
        .field("path", &WriteResult::path)
        .field("ok", &WriteResult::ok, schema::boolean().doc("it compiled"))
        .field("diagnostics", &WriteResult::diagnostics, schema::arrayOf(diagnosticSchema()))
        .field("plugin", &WriteResult::plugin, pluginSchema())
        .field("listed", &WriteResult::listed,
               schema::boolean().doc("plugin.list shows it (the script player is on the plugin "
                                     "path)"))
        .build();
}
}  // namespace

void registerScripts(cmd::Registry& registry, Access app, cmd::Exposure exposure) {
    using cmd::Command;
    using cmd::Context;
    using cmd::Kind;
    const auto gainArgs = [] { return json::Value::object({{"name", "gain"}, {"source", kGain}}); };
    {
        Command<WriteArgs, WriteResult> c("dsp.write", Kind::Action, exposure);
        c.summary = "Save a DSP script to the library and compile it, with diagnostics.";
        c.description =
            "Writes <library>/<name>/<name>.cpp (replacing it), compiles it and returns the "
            "compiler's diagnostics, each with a hint. A script that compiles becomes a plugin "
            "of the script player under the id its Info gives: plugin.list shows it (listed) "
            "and fx.add loads it. Instances already playing it pick up the change within half "
            "a second, crossfaded; one that fails to compile leaves them playing the old code. "
            "Language: the dsp-language guide.";
        c.tags = {"dsp"};
        c.args = schema::object<WriteArgs>("dsp_write_args")
                     .field("name", &WriteArgs::name,
                            schema::string().minLength(1).doc("the script's folder and file name"))
                     .field("source", &WriteArgs::source,
                            schema::string().minLength(1).doc("the whole C++ file"))
                     .build();
        c.result = writeResultSchema();
        c.errors = {{"dsp.name", "not a script name", "use lower-case letters, digits, _ or -"},
                    {"dsp.size", "the script is longer than 1 MiB", "split it up"},
                    {"dsp.id_taken", "another script in the library has its id; not saved",
                     "give Info.id a value no other script has"}};
        c.examples = {{"Save a gain script", gainArgs(),
                       j(R"({"name":"gain","path":"<any>","ok":true,"diagnostics":[],
                             "plugin":"<any>","listed":"<any>"})"),
                       "empty"}};
        c.run = [app](const WriteArgs& a, Context& ctx) -> Result<WriteResult> {
            SUPPLE_TRY(validName(a.name, "/name"));
            return saveScript(app(ctx), a.name, a.source, "/source");
        };
        registry.add(std::move(c));
    }
    {
        Command<EditArgs, WriteResult> c("dsp.edit", Kind::Action, exposure);
        c.summary = "Replace text in a library script and compile it, as dsp.write.";
        c.description =
            "For a change to part of a script, instead of sending all of it to dsp.write. Each "
            "edit replaces old, which must be in the script exactly once, with new (empty "
            "deletes it). The edits apply in order, each to the script as the ones before left "
            "it, and all or none: when one fails, nothing is saved and the error says where old "
            "and the script part. Then as dsp.write: it saves the script, compiles it and "
            "returns the diagnostics; instances playing it follow within half a second. A script "
            "only "
            "the open project has is saved to the library, whose version plays from then on.";
        c.tags = {"dsp"};
        auto replacement =
            schema::object<Replacement>("dsp_edit")
                .field("old", &Replacement::before,
                       schema::string().minLength(1).doc("text the script has in one place"))
                .field("new", &Replacement::after, schema::string().doc("what replaces it"))
                .build();
        c.args = schema::object<EditArgs>("dsp_edit_args")
                     .field("name", &EditArgs::name, schema::string().minLength(1))
                     .field("edits", &EditArgs::edits,
                            schema::arrayOf(replacement).minItems(1).maxItems(256))
                     .build();
        c.result = writeResultSchema();
        c.errors = {{"dsp.unknown", "no such script", "dsp.list names the library's scripts"},
                    {"dsp.edit", "an edit's old text is not in the script, or in several places",
                     "copy old exactly from dsp.get's source, with enough around it to be unique"},
                    {"dsp.size", "the script would be longer than 1 MiB", "split it up"},
                    {"dsp.id_taken", "another script in the library has its id; not saved",
                     "give Info.id a value no other script has"}};
        c.examples = {{"Widen a parameter's range",
                       j(R"({"name":"gain","edits":[{"old":"-24, 24, 0","new":"-36, 36, 0"}]})"),
                       j(R"({"name":"gain","path":"<any>","ok":true,"diagnostics":[],
                             "plugin":"<any>","listed":"<any>"})"),
                       "dsp_script"}};
        c.run = [app](const EditArgs& a, Context& ctx) -> Result<WriteResult> {
            const auto owner = app(ctx);
            auto text = readScript(owner, a.name, "/name");
            if (!text) return std::move(text).error();
            auto edited = applyEdits(std::move(*text), a.edits);
            if (!edited) return std::move(edited).error();
            return saveScript(owner, a.name, *edited, "/edits");
        };
        registry.add(std::move(c));
    }
    {
        Command<CheckArgs, Compiled> c("dsp.check", Kind::Query, cmd::Exposure::McpTool);
        c.summary = "Check a custom C++ DSP instrument or effect without saving it.";
        c.description =
            "Give source (a whole script) or name (one in the library). ok is true when it "
            "compiles; plugin then lists its id, name and parameters as the patch shows them.";
        c.tags = {"dsp"};
        c.args = schema::object<CheckArgs>("dsp_check_args")
                     .field("name", &CheckArgs::name, schema::string().minLength(1))
                     .field("source", &CheckArgs::source, schema::string().minLength(1))
                     .build();
        c.result =
            schema::object<Compiled>("dsp_check_result")
                .field("ok", &Compiled::ok)
                .field("diagnostics", &Compiled::diagnostics, schema::arrayOf(diagnosticSchema()))
                .field("plugin", &Compiled::plugin, pluginSchema())
                .build();
        c.errors = {{"dsp.args", "neither or both of name and source", "give exactly one"},
                    {"dsp.unknown", "no such script", "dsp.list names the library's scripts"}};
        c.examples = {{"Check a script in the library", j(R"({"name":"gain"})"),
                       j(R"({"ok":true,"diagnostics":[],"plugin":"<any>"})"), "dsp_script"},
                      {"A mistake, with its hint", j(R"({"source":"struct X : Effect {};"})"),
                       j(R"({"ok":false,"diagnostics":"<any>"})"), "empty"}};
        c.run = [app](const CheckArgs& a, Context& ctx) -> Result<Compiled> {
            if (a.name.has_value() == a.source.has_value())
                return Error("dsp.args", "give exactly one of name and source", "",
                             "source checks text; name checks a script in the library");
            if (a.source) return compile(*a.source);
            auto text = readScript(app(ctx), *a.name, "/name");
            if (!text) return std::move(text).error();
            return compile(*text);
        };
        registry.add(std::move(c));
    }
    {
        Command<NameArgs, GetResult> c("dsp.get", Kind::Query, exposure);
        c.summary = "Read a DSP script from the library.";
        c.tags = {"dsp"};
        c.args = schema::object<NameArgs>("dsp_get_args")
                     .field("name", &NameArgs::name, schema::string().minLength(1))
                     .build();
        c.result = schema::object<GetResult>("dsp_get_result")
                       .field("name", &GetResult::name)
                       .field("path", &GetResult::path)
                       .field("source", &GetResult::source)
                       .build();
        c.errors = {{"dsp.unknown", "no such script", "dsp.list names the library's scripts"}};
        c.examples = {{"Read a script", j(R"({"name":"gain"})"),
                       j(R"({"name":"gain","path":"<any>","source":"<any>"})"), "dsp_script"}};
        c.run = [app](const NameArgs& a, Context& ctx) -> Result<GetResult> {
            const auto owner = app(ctx);
            auto text = readScript(owner, a.name, "/name");
            if (!text) return std::move(text).error();
            return GetResult{a.name, readPath(owner, a.name).string(), std::move(*text)};
        };
        registry.add(std::move(c));
    }
    {
        Command<ListArgs, ListResult> c("dsp.list", Kind::Query, exposure);
        c.summary = "List the DSP scripts in the library, compiled, with their plugin ids.";
        c.description =
            "Scripts only the open project has, in a scripts folder beside it or in its media "
            "folder, follow the library's; path tells them apart.";
        c.tags = {"dsp"};
        c.args = schema::object<ListArgs>("dsp_list_args").build();
        auto entry = schema::object<ListEntry>("dsp_list_entry")
                         .field("name", &ListEntry::name)
                         .field("path", &ListEntry::path)
                         .field("ok", &ListEntry::ok, schema::boolean().doc("it compiles"))
                         .field("errors", &ListEntry::errors, schema::integer().min(0))
                         .field("id", &ListEntry::id, schema::string().doc("its plugin's id"))
                         .field("plugin_name", &ListEntry::pluginName)
                         .build();
        c.result = schema::object<ListResult>("dsp_list_result")
                       .field("library", &ListResult::library)
                       .field("scripts", &ListResult::scripts, schema::arrayOf(entry))
                       .build();
        c.examples = {
            {"An empty library", j("{}"), j(R"({"library":"<any>","scripts":[]})"), "empty"}};
        c.run = [app](const ListArgs&, Context& ctx) -> Result<ListResult> {
            const auto owner = app(ctx);
            ListResult out{owner.scriptDir.string(), {}};
            for (const auto& [name, file] : readableScripts(owner)) {
                ListEntry e{name, file.string(), false, 0, {}, {}};
                if (auto text = readTextFile(file, scriptc::kMaxScriptBytes)) {
                    const Compiled compiled = compile(*text);
                    e.ok = compiled.ok;
                    e.errors =
                        std::count_if(compiled.diagnostics.begin(), compiled.diagnostics.end(),
                                      [](const Diagnostic& d) { return d.severity == "error"; });
                    if (compiled.plugin) {
                        e.id = compiled.plugin->id;
                        e.pluginName = compiled.plugin->name;
                    }
                } else {
                    e.errors = 1;
                }
                out.scripts.push_back(std::move(e));
            }
            return out;
        };
        registry.add(std::move(c));
    }
}

}  // namespace supple::dsp_commands
