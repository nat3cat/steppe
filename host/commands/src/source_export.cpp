// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "source_export.h"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cstddef>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

#include "supple/base/files.h"
#include "supple/host/app_paths.h"
#include "supple/script_catalog.hpp"

namespace supple::dsp_commands::exporting {
namespace fs = std::filesystem;

namespace {
// The kit beside the stock plugins: template/, suite/ and files/.
Result<fs::path> exportKit() {
    std::error_code ec;
    const auto stock = host::stockPluginDir();
    const fs::path kit = stock ? stock->parent_path() / "script-export" : fs::path();
    if (kit.empty() || !fs::is_directory(kit / "template" / "framework", ec) ||
        !fs::is_directory(kit / "suite", ec) || !fs::is_directory(kit / "files", ec))
        return Error("dsp.kit", "no source export kit beside the stock plugins", "/format",
                     "build the script-export-kit target, or export format clap");
    return kit;
}

// Text that lands in a quoted CMake string: no quotes, escapes, variables,
// list separators or line breaks.
std::string cmakeText(std::string_view text) {
    std::string out;
    for (const char c : text) {
        if (c == '"')
            out += '\'';
        else if (c == '\n' || c == '\r' || c == '\t')
            out += ' ';
        else if (!(static_cast<unsigned char>(c) < 0x20 || c == '\\' || c == '$' || c == ';' ||
                   c == '@'))
            out += c;
    }
    return out;
}

// Why a plugin's name cannot name a product (a bundle's file name on every
// platform, and a quoted CMake string), or "" when it can.
std::string unusableName(const std::string& name) {
    for (const char c : name)
        if (static_cast<unsigned char>(c) < 0x20 ||
            std::string_view("/\\:*?\"<>|$;@").find(c) != std::string_view::npos)
            return std::string("it contains '") + c + "'";
    if (name.back() == '.' || name.back() == ' ') return "it ends in a dot or a space";
    std::string device;
    for (const char c : name.substr(0, name.find('.')))
        device += static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
    while (!device.empty() && device.back() == ' ') device.pop_back();
    for (const char* d : {"CON", "PRN", "AUX", "NUL"})
        if (device == d) return "it is a Windows device name";
    if (device.size() == 4 && (device.starts_with("COM") || device.starts_with("LPT")) &&
        std::isdigit(static_cast<unsigned char>(device[3])))
        return "it is a Windows device name";
    return "";
}

// The vendor, or a name made from the id's second word: com.example.tilt -> Example.
std::string vendorOf(const scriptc::InfoModel& info) {
    if (!info.vendor.empty()) return info.vendor;
    const size_t a = info.id.find('.');
    const size_t b = info.id.find('.', a + 1);
    std::string word = a == std::string::npos ? info.id : info.id.substr(a + 1, b - a - 1);
    if (!word.empty())
        word[0] = static_cast<char>(std::toupper(static_cast<unsigned char>(word[0])));
    return word;
}

// Four letters or digits for the AU manufacturer, made from the vendor.
std::string manufacturerCode(const std::string& vendor) {
    std::string code;
    for (const char c : vendor)
        if (std::isalnum(static_cast<unsigned char>(c)) && code.size() < 4) code += c;
    while (code.size() < 4) code += 'x';
    code[0] = static_cast<char>(std::toupper(static_cast<unsigned char>(code[0])));
    return code;
}

// The parameter the project's host tests move, an eighth of its range up
// from its default, expecting an effect's output to differ from its input:
// a level in decibels when there is one (a neutral bell stays neutral
// whatever its frequency), else the first a host can automate. The tests
// find it by name, which travels through CMake into a C string, so only a
// name with none of " \ $ ; @ or control characters will do. "" for none.
bool plainName(std::string_view name) {
    return std::none_of(name.begin(), name.end(), [](char c) {
        return static_cast<unsigned char>(c) < 0x20 || c == '"' || c == '\\' || c == '$' ||
               c == ';' || c == '@';
    });
}
std::string smokeParam(const scriptc::Program& program) {
    std::string first;
    for (const scriptc::ParamModel& p : program.params()) {
        if (!p.automatable || p.output || p.hidden || !plainName(p.name)) continue;
        if (p.unit == scriptc::ParamModel::Unit::Decibels && p.def < p.max) return p.name;
        if (first.empty()) first = p.name;
    }
    return first;
}

// Writes the source project for `program` (compiled from `source`, the
// library's script `name`) into the empty folder `dest`.
Status writeSource(const fs::path& kit, const fs::path& dest, const std::string& name,
                   const std::string& source, const scriptc::Program& program, License license) {
    const scriptc::InfoModel& info = program.info();
    const std::string vendor = vendorOf(info);
    const std::string smoke = smokeParam(program);
    // The kind and bus layouts the player's glue gives the script
    // (script_definition.cpp): an instrument is stereo unless it says.
    const auto kind = program.kind();
    const bool instrument = kind == scriptc::PluginKind::Instrument;
    const bool noteEffect = kind == scriptc::PluginKind::NoteEffect;
    std::vector<int> widths = info.channels;
    if (widths.empty() && !noteEffect)
        widths = instrument ? std::vector<int>{2} : std::vector<int>{2, 1};
    std::string channels;
    for (int w : noteEffect ? std::vector<int>{} : widths)
        channels += (channels.empty() ? "" : " ") + std::to_string(w);
    std::string code;
    for (const char c : name)
        if (std::isalnum(static_cast<unsigned char>(c))) code += c;
    auto version = readTextFile(kit / "template" / "framework" / "VERSION.txt", 64);
    if (!version) return std::move(version).error();
    while (!version->empty() && std::isspace(static_cast<unsigned char>(version->back())))
        version->pop_back();
    const auto today = std::chrono::year_month_day(
        std::chrono::floor<std::chrono::days>(std::chrono::system_clock::now()));
    const std::string year = std::to_string(static_cast<int>(today.year()));
    std::string features;  // a CMake list
    for (const auto& f : info.features) features += (features.empty() ? "" : ";") + f;
    std::string outputs;  // CMake arguments, one quoted name each
    for (const auto& o : info.outputs)
        outputs += (outputs.empty() ? "\"" : " \"") + cmakeText(o) + "\"";
    if (outputs.empty()) outputs = "\"\"";
    const bool gpl = license == License::Gpl3;
    const std::string holder = cmakeText(vendor);
    auto values = scriptc::catalogFields(program, name + ".cpp");
    values.insert(
        {{"ID", info.id},
         {"VERSION", info.version},
         {"DESCRIPTION",
          cmakeText(info.description.empty() ? info.name + ", a DSP script." : info.description)},
         {"VENDOR", holder},
         {"URL", cmakeText(info.url)},
         {"YEAR", year},
         {"HOLDER", holder},
         {"COPYRIGHT", "Copyright (c) " + year + " " + holder},
         {"CODE", code},
         {"KIND", instrument   ? "instrument"
                  : noteEffect ? "note-effect"
                               : "effect"},
         {"CHANNELS", channels},
         {"FEATURES", features},
         {"AUX_OUTPUTS", outputs},
         {"MANUFACTURER", manufacturerCode(vendor)},
         {"TAG", script::detail::stateTag(info.id)},
         {"SMOKE_PARAM", smoke},
         {"LICENSE", gpl ? "GPL-3.0-or-later" : "MIT"},
         {"LICENSE_TEXT", gpl ? info.name +
                                    " is free software, licensed under the GNU General Public "
                                    "License version 3 or (at your option) any later version; see "
                                    "[LICENSE](LICENSE)."
                              : info.name + " is MIT licensed; see [LICENSE](LICENSE)."},
         {"FRAMEWORK_VERSION", *version}});

    std::error_code ec;
    const auto copyTree = [&](const fs::path& from, const fs::path& to) -> Status {
        fs::create_directories(to, ec);
        fs::copy(from, to, fs::copy_options::recursive, ec);
        if (ec)
            return Error("file.write", "cannot copy " + from.string() + " to " + to.string() +
                                           ": " + ec.message());
        return {};
    };
    SUPPLE_TRY(copyTree(kit / "template", dest));
    SUPPLE_TRY(copyTree(kit / "suite", dest / "suite"));
    const fs::path files = kit / "files";
    for (fs::recursive_directory_iterator it(files, ec), end; !ec && it != end; it.increment(ec)) {
        if (!it->is_regular_file(ec)) continue;
        fs::path rel = fs::relative(it->path(), files, ec);
        if (rel.extension() == ".in") rel.replace_extension();
        auto text = readTextFile(it->path(), std::size_t(1) << 20);
        if (!text) return std::move(text).error();
        SUPPLE_TRY(writeFileAtomic(dest / rel, scriptc::substitute(std::move(*text), values)));
    }
    if (ec) return Error("file.read", "cannot read the export kit: " + ec.message());
    SUPPLE_TRY(writeFileAtomic(dest / "product" / "script" / (name + ".cpp"), source));
    const fs::path licenses = dest / "framework";
    if (gpl) {
        auto text = readTextFile(licenses / "tools" / "licenses" / "GPL-3.0-or-later.txt");
        if (!text) return std::move(text).error();
        SUPPLE_TRY(writeFileAtomic(dest / "LICENSE", *text));
    } else {
        auto text = readTextFile(licenses / "LICENSE");
        if (!text) return std::move(text).error();
        const size_t at = text->find("Copyright (c) ");
        if (at != std::string::npos)
            text->replace(at, text->find('\n', at) - at, "Copyright (c) " + year + " " + holder);
        SUPPLE_TRY(writeFileAtomic(dest / "LICENSE", *text));
    }
    return {};
}
}  // namespace

Status writeProject(const fs::path& dest, const std::string& name, const std::string& source,
                    const scriptc::Program& program, License license) {
    const scriptc::InfoModel& info = program.info();
    if (const std::string why = unusableName(info.name); !why.empty())
        return Error("dsp.plugin_name", "'" + info.name + "' cannot name a project: " + why,
                     "/script",
                     "rename it in Info.name: letters, digits, spaces and - _ . ( ) are safe");
    if (smokeParam(program).empty())
        return Error("dsp.no_parameter",
                     info.name +
                         " has no parameter a host can automate with a plain name, "
                         "which the project's own tests set",
                     "/script",
                     "declare one, such as Param mix = percent(\"Mix\", 100); its name "
                     "may not hold quotes, backslashes, $, ; or @");
    auto kit = exportKit();
    if (!kit) return std::move(kit).error();
    std::error_code ec;
    if (fs::exists(dest, ec) && !fs::is_empty(dest, ec))
        return Error("dsp.path", dest.string() + " is not empty", "/folder",
                     "give a new folder, such as " + dest.string() + "-2");
    return writeSource(*kit, dest, name, source, program, license);
}

}  // namespace supple::dsp_commands::exporting
