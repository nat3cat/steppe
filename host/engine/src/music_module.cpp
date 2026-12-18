// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// music.module (docs/specs/music-module-export.md): evaluates a music
// program, takes one of its module() exports and installs it as an ordinary
// custom rack module, as module.write does. Evaluating the program never
// installs anything; only this command does.
#include "music_module.h"

#include <supple/music/rack_module.h>

#include <filesystem>

#include "module_library.h"
#include "music_library.h"
#include "rack_commands.h"
#include "supple/engine/app.h"
#include "supple/time/timeline.h"

namespace supple::engine {

// From module_commands.cpp and rack_commands.cpp.
Result<json::Value> saveLibraryModule(EngineApp& e, const std::string& name,
                                      const std::string& source, const char* path);
json::Value describeModuleType(const rack::ModuleType& t);

namespace music_code {
namespace {

namespace fs = std::filesystem;
using cmd::Context;
using cmd::Kind;

struct ModuleArgs {
    std::optional<std::string> source, library, exported, name, id;
    bool dryRun = false, includeSource = false;
};

json::Value j(std::string_view text) { return json::parse(text).value(); }

json::Value portsJson(const music::ModuleExport& e) {
    auto inputs = json::Value::array();
    for (const auto& p : e.inputs)
        inputs.push_back(json::Value::object({{"key", p.key},
                                              {"input", p.input},
                                              {"kind", std::string(music::portKindName(p.kind))},
                                              {"normal", p.normal}}));
    return json::Value::object(
        {{"inputs", std::move(inputs)},
         {"output", json::Value::object({{"key", e.outputKey},
                                         {"kind", std::string(music::portKindName(e.output))}})}});
}

// The library name: the caller's, or the one a library module with this id
// already has (installing again replaces it), or the export's slug, or the
// first free slug-2, slug-3, ...
Result<std::string> placement(EngineApp& e, const ModuleArgs& a, const std::string& slug,
                              const std::string& id) {
    const fs::path dir = e.moduleDir();
    if (a.name) {
        SUPPLE_TRY(detail::validModuleName(*a.name, "/name"));
        auto free = detail::availableModuleName(dir, *a.name, id);
        if (!free) return std::move(free).error();
        if (*free != *a.name)
            return Error(music::kModuleExportCode,
                         "the library's " + *a.name + " holds another module", "/name",
                         "choose another name, or leave name out to take " + *free);
        return *a.name;
    }
    if (const auto* entry = e.modules()->find(id, rack::Origin::Library))
        if (auto name = detail::moduleName(*entry->type); !name.empty()) return name;
    return detail::availableModuleName(dir, slug, id);
}

Result<json::Value> install(const ModuleArgs& a, Context& ctx) {
    auto& e = ctx.service<EngineApp>();
    if (a.source.has_value() == a.library.has_value())
        return Error("command.invalid_args", "give source or library", "/source",
                     "source: a music program; library: a saved program's name");
    std::string text;
    double length = 4;
    int seed = 1;
    if (a.library) {
        auto saved = readLibraryScore(e, *a.library);
        if (!saved) return Error(saved.error()).at("/library");
        text = std::move(saved->source);
        length = saved->length;
        seed = saved->seed;
    } else {
        text = *a.source;
    }
    // Only the declarations matter, so a score over the render budget, or
    // one with no notes at all, still exports.
    const time::TimeMap tempo;
    music::Context context{tempo, {}, 48000, 0, length, seed, {}};
    context.allowInstrumentOnly = true;
    context.inspectOnly = true;
    auto program = music::compile(text, context);
    if (!program) {
        auto error = std::move(program).error();
        if (error.code == "music.input" || error.code == "music.part") {
            error.code = music::kModuleExportCode;
            error.hint =
                "export the component and module declaration in a standalone program "
                "without an input recording or MIDI part";
        }
        return error;
    }
    music::RackModuleOptions options;
    if (a.id) options.id = *a.id;
    auto made = music::rackModule(*program, a.exported.value_or(""), options);
    if (!made) return std::move(made).error();

    // Compiled before anything is saved: a module that would not compile is
    // never written into the library.
    const auto compiled = detail::compileModule(made->source, rack::Origin::Library);
    if (!compiled.type) {
        std::string first;
        for (const auto& d : compiled.diagnostics)
            if (d.severity == "error") {
                first = d.message + " (line " + std::to_string(d.line) + ")";
                break;
            }
        return Error(
            music::kModuleExportCode,
            "the module written for " + made->exported.name + " does not compile: " + first,
            "/export", "check the export with dry_run and report the source");
    }
    auto name = placement(e, a, made->exported.slug, made->id);
    if (!name) return std::move(name).error();

    json::Value out;
    if (a.dryRun) {
        SUPPLE_TRY(detail::checkModuleId(*e.modules(), *name, made->id, "/id"));
        out = json::Value::object({{"name", *name},
                                   {"path", detail::modulePath(e.moduleDir(), *name).string()},
                                   {"ok", true},
                                   {"diagnostics", detail::diagnosticsJson(compiled.diagnostics)},
                                   {"type", describeModuleType(*compiled.type)}});
    } else {
        auto saved = saveLibraryModule(e, *name, made->source, "/source");
        if (!saved) return std::move(saved).error();
        out = std::move(*saved);
    }
    out["export"] = made->exported.name;
    out["id"] = made->id;
    out["ports"] = portsJson(made->exported);
    out["installed"] = !a.dryRun;
    if (a.dryRun || a.includeSource) out["source"] = made->source;
    return out;
}

constexpr const char* kClayProgram =
    "local clay = component [[\n"
    "struct Clay : Processor {\n"
    "    double y = 0;\n"
    "    double process(double x, double heat) {\n"
    "        y += 0.1 * (tanh((1 + 4 * heat) * x) - y);\n"
    "        return y;\n"
    "    }\n"
    "};]]\n"
    "module('Clay', clay, {inputs = {x = 'audio', heat = 'cv'}, output = 'audio'})\n";

}  // namespace

void registerModuleExport(cmd::Registry& registry) {
    auto c = rackCommand<ModuleArgs>(
        "music.module", Kind::Action,
        "Install a music program's module() export as a custom rack module.");
    c.tags = {"music", "rack", "modular"};
    c.description =
        "source (a music program) or library (a saved one's name). Use a standalone program "
        "without a recording or MIDI part. A module('Name', component, {inputs = {x = 'audio', "
        "heat = 'cv'}, "
        "output = 'audio'}) declaration in it only marks an export, and only this command "
        "installs one. export picks a declaration by name (needed when there are several). The "
        "component becomes a poly module: one port per process() input and one output, each up "
        "to 16 channels, each channel with its own state. It is written into the module library "
        "as module.write does (name: its library name, default the export's in lower case, or "
        "the name it was installed under before; id: default <vendor>.music-module.<name>), so "
        "module.add takes its id and racks playing it are rebuilt. Installing again replaces the "
        "module with the same id. dry_run checks and compiles it and returns its source, saving "
        "nothing.";
    c.args =
        schema::object<ModuleArgs>("music_module_args")
            .field("source", &ModuleArgs::source,
                   schema::string().minLength(1).maxLength(music::kSourceBytes))
            .field("library", &ModuleArgs::library,
                   schema::string().minLength(1).maxLength(96).doc("A saved music program's name."))
            .field("export", &ModuleArgs::exported,
                   schema::string().minLength(1).maxLength(63).doc(
                       "The module() declaration's name; optional with one export."))
            .field("name", &ModuleArgs::name,
                   schema::string().minLength(1).maxLength(64).doc(
                       "Library name: lower case, digits, '_' or '-'."))
            .field("id", &ModuleArgs::id,
                   schema::string().minLength(3).maxLength(255).doc(
                       "ModuleInfo.id, a reverse-DNS name."))
            .field("dry_run", &ModuleArgs::dryRun)
            .defaultValue(false)
            .field("include_source", &ModuleArgs::includeSource)
            .defaultValue(false)
            .build();
    c.errors = {{"music.module", "no such export, a refused declaration, a bad id or a taken name",
                 "the message names what to change"},
                {"module.id_taken", "a built-in or another library module has the id",
                 "give id your own reverse-DNS name"},
                {"module.name", "not a library name", "lower case, digits, '_' or '-'"}};
    c.examples = {{"Install a saturator component as a rack module",
                   json::Value(json::Value::object()),
                   j(R"({"name": "clay", "path": "<any>", "ok": true, "diagnostics": [],
                        "type": "<any>", "reloaded": 0, "export": "Clay", "id": "<any>",
                        "ports": "<any>", "installed": true})"),
                   "empty"}};
    c.examples[0].args["source"] = std::string(kClayProgram);
    c.run = install;
    registry.add(std::move(c));
}

}  // namespace music_code
}  // namespace supple::engine
