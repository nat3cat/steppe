// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// dsp.export (ADR-0032 §5): a script as a plug-in for other hosts, or as a project that builds one.
#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <utility>

#include "clap_export.h"
#include "dsp_commands.h"
#include "script_store.h"
#include "source_export.h"
#include "supple/base/files.h"
#include "supple/script_compiler.hpp"
#include "supple/script_program.hpp"

namespace supple::dsp_commands {
namespace {
using namespace exporting;
namespace fs = std::filesystem;

enum class Format { Clap, Source };

struct ExportArgs {
    std::string script;
    std::optional<Format> format;
    std::optional<std::string> folder;
    std::optional<License> license;
};
struct ExportResult {
    std::string path, id, name, format;
    std::optional<std::string> player;
    std::optional<std::int64_t> bytes;
    std::optional<std::string> notices;
};

Result<ExportResult> exportScript(const Host& s, const ExportArgs& a) {
    if (a.folder && !pathFromUtf8(*a.folder).is_absolute())
        return Error("dsp.path", "'" + *a.folder + "' is not an absolute folder", "/folder",
                     "give the whole path, such as /home/<you>/.clap");
    auto text = detail::readScript(s, a.script, "/script");
    if (!text) return std::move(text).error();
    const scriptc::Result built = scriptc::compile(*text);
    if (!built.program)
        return Error("dsp.compile", "the script does not compile", "/script",
                     "dsp.check {name: \"" + a.script + "\"} gives its diagnostics");
    const scriptc::Program& program = *built.program;
    const std::string &id = program.info().id, &name = program.info().name;
    SUPPLE_TRY(detail::uniqueId(s, id, a.script, "/script"));
    const fs::path exports = s.scriptDir / a.script / "export";

    if (a.format == Format::Source) {
        const fs::path dest = a.folder ? pathFromUtf8(*a.folder) : exports / (a.script + "-source");
        SUPPLE_TRY(writeProject(dest, a.script, *text, program, a.license.value_or(License::Mit)));
        return ExportResult{pathToUtf8(dest), id, name, "source", {}, {}, {}};
    }

    auto player = detail::scriptPlugin(s, id, "the script player must be on the plugin path");
    if (!player) return std::move(player).error();
    if (player->format != "clap" || player->path.extension() != ".clap")
        return Error("dsp.player",
                     id + " is played by " + pathToUtf8(player->path) + ", not a .clap", "/script",
                     "put the script player's .clap on the plugin path");
    auto made = binary_export::writeClap(
        player->path, id, a.folder ? pathFromUtf8(*a.folder) : exports, name, a.script, *text);
    if (!made) return std::move(made).error();
    return ExportResult{
        pathToUtf8(made->file),   id, name, "clap", pathToUtf8(player->path), made->bytes,
        pathToUtf8(made->notices)};
}
}  // namespace

void registerDspExport(cmd::Registry& registry, Access app, cmd::Exposure exposure) {
    using cmd::Command;
    using cmd::Context;
    using cmd::Kind;
    Command<ExportArgs, ExportResult> c("dsp.export", Kind::Action, exposure);
    c.summary = "Export a DSP script as a plugin: a CLAP file, or C++ source.";
    c.description =
        "format clap (the default): copies the platform's script player and embeds the script "
        "in its trailer (Linux/Windows) or bundle resource (macOS, re-signed ad hoc with the "
        "system codesign tool). The copy is a plugin of its own, under the script's id and name, "
        "that plays this version of the script in any CLAP host (it reads no library), "
        "written to <folder>/<plugin name>.clap (default: the script's folder, under export/) "
        "with the licenses to ship beside it (notices). It runs on this platform, as fast as "
        "the player it copies (a debug build's is slow). format source: a C++ project of the "
        "plugin template that builds the same plugin (same id, parameters and state) as "
        "CLAP and VST3, plus AU on macOS, with the "
        "script compiled as C++, written to the empty "
        "<folder> (default: the script's folder, under export/<script>-source); its README "
        "says how to build it, and license (MIT unless GPL-3.0-or-later) is the license of its "
        "own files. Export again after changing the script; an export does not follow the "
        "library.";
    c.tags = {"dsp"};
    c.args =
        schema::object<ExportArgs>("dsp_export_args")
            .field("script", &ExportArgs::script,
                   schema::string().minLength(1).doc("a name from dsp.list"))
            .field("format", &ExportArgs::format,
                   schema::enumeration<Format>({{Format::Clap, "clap"}, {Format::Source, "source"}})
                       .doc("clap (default): a plugin file; source: a C++ project"))
            .field("folder", &ExportArgs::folder,
                   schema::string().minLength(1).doc(
                       "an absolute folder to write to (for clap, ~/.clap installs it for this "
                       "user); for source, empty or new"))
            .field("license", &ExportArgs::license,
                   schema::enumeration<License>(
                       {{License::Mit, "MIT"}, {License::Gpl3, "GPL-3.0-or-later"}})
                       .doc("source: the license of the project's own files (default MIT)"))
            .build();
    c.result = schema::object<ExportResult>("dsp_export_result")
                   .field("path", &ExportResult::path,
                          schema::string().doc("the plugin file, or the project's folder"))
                   .field("id", &ExportResult::id)
                   .field("name", &ExportResult::name)
                   .field("format", &ExportResult::format, schema::string().doc("clap or source"))
                   .field("player", &ExportResult::player,
                          schema::string().doc("clap: the script player it was copied from"))
                   .field("bytes", &ExportResult::bytes, schema::integer().min(0))
                   .field("notices", &ExportResult::notices,
                          schema::string().doc("clap: the licenses to ship with the plugin"))
                   .build();
    c.errors = {{"dsp.sign", "macOS: ad-hoc bundle signing failed or codesign is unavailable",
                 "restore the player and system codesign tool, or use format source"},
                {"dsp.compile", "the script does not compile", "dsp.check gives its diagnostics"},
                {"dsp.id_taken", "another script in the library has the script's id",
                 "give each script its own Info.id"},
                {"dsp.not_listed", "the script compiles but no plugin has its id",
                 "put the script player on the plugin path"},
                {"dsp.player", "the plugin with the script's id is not the script player",
                 "give the script an id no other plugin has"},
                {"dsp.notices", "the player's license or notices cannot be read",
                 "restore the license and notices beside the player before exporting"},
                {"dsp.path", "the folder is relative, or (source) not empty",
                 "give an absolute folder; for source, a new one"},
                {"dsp.plugin_name", "source: the plugin's name cannot name a project",
                 "rename it in Info.name"},
                {"dsp.no_parameter",
                 "source: the project's tests need a parameter a host can automate, plainly named",
                 "declare one"},
                {"dsp.kit", "source: no export kit beside the stock plugins",
                 "build the script-export-kit target"}};
    {
        auto args = json::Value::object({{"script", "gain"}});
        json::Value source = json::Value::object();
        source["script"] = "gain";
        source["format"] = "source";
        c.examples = {{"Export a script from the library as a plugin file", std::move(args),
                       detail::j(R"({"path":"<any>","id":"com.example.gain","name":"Gain",
                                     "format":"clap","player":"<any>","bytes":"<any>",
                                     "notices":"<any>"})"),
                       "dsp_player_export"},
                      {"Export it as a C++ project", std::move(source),
                       detail::j(R"({"path":"<any>","id":"com.example.gain","name":"Gain",
                                     "format":"source"})"),
                       "dsp_script"}};
    }
    c.run = [app](const ExportArgs& a, Context& ctx) { return exportScript(app(ctx), a); };
    registry.add(std::move(c));
}

}  // namespace supple::dsp_commands
