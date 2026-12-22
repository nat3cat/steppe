// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "module_library.h"

#include <algorithm>
#include <set>

#include "module_catalog.h"
#include "supple/base/files.h"
#include "supple/engine/app.h"
#include "supple/script_compiler.hpp"
#include "supple/script_program.hpp"

namespace supple::engine::detail {

namespace fs = std::filesystem;

CompiledModule compileModule(std::string_view source, rack::Origin origin, const fs::path& path) {
    CompiledModule out;
    scriptc::Result r = scriptc::compile(source);
    for (const scriptc::Message& m : r.diagnostics)
        out.diagnostics.push_back(
            {m.error ? "error" : "warning", m.code, m.message, m.hint, m.line, m.column});
    if (!r.program) return out;
    if (r.program->kind() != scriptc::PluginKind::Module) {
        out.diagnostics.push_back(
            {"error", "rack.not_a_module", "the script is a plug-in, not a module", "", 0, 0});
        out.diagnostics.back().hint =
            "derive the struct from Module, with a ModuleInfo, Inputs, Outputs and "
            "process(int frames) (module.get com.suppleaudio.rack.vca shows one)";
        return out;
    }
    auto code = scriptc::moduleCode(std::move(r.program));
    if (!code) {
        out.diagnostics.push_back(
            {"error", "rack.module", "the module could not be built", "", 0, 0});
        return out;
    }
    auto type =
        rack::ModuleType::fromCode(std::move(code), origin, std::string(source), path.string());
    if (const std::string problems = type->problems(); !problems.empty()) {
        out.diagnostics.push_back({"error", "rack.description", problems,
                                   "fix the ModuleInfo, the keys or the counts it names", 0, 0});
        return out;
    }
    out.type = std::move(type);
    return out;
}

fs::path modulePath(const fs::path& dir, std::string_view name) {
    return dir / std::string(name) / (std::string(name) + ".cpp");
}

std::string moduleName(const rack::ModuleType& type) {
    if ((type.origin() != rack::Origin::Library && type.origin() != rack::Origin::Project) ||
        type.path().empty())
        return {};
    return fs::path(type.path()).stem().string();
}

Status validModuleName(std::string_view name, const std::string& path) {
    const bool ok =
        !name.empty() && name.size() <= 64 && name[0] >= 'a' && name[0] <= 'z' &&
        std::all_of(name.begin(), name.end(), [](char c) {
            return (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_' || c == '-';
        });
    if (!ok)
        return Error("module.name", "'" + std::string(name) + "' is not a library name", path,
                     "use 1-64 lower-case letters, digits, '_' or '-', starting with a letter: "
                     "\"wavefolder\"");
    return {};
}

Result<std::string> availableModuleName(const fs::path& dir, std::string_view stem,
                                        std::string_view replaceId) {
    SUPPLE_TRY(validModuleName(stem, "/name"));
    for (std::uint64_t n = 1;; ++n) {
        const std::string suffix = n == 1 ? "" : "-" + std::to_string(n);
        const std::string name = std::string(stem.substr(0, 64 - suffix.size())) + suffix;
        const fs::path file = modulePath(dir, name);
        std::error_code ec;
        for (const auto& folder : {dir, file.parent_path()}) {
            const auto kind = fs::symlink_status(folder, ec);
            if ((ec && ec != std::errc::no_such_file_or_directory) ||
                (fs::exists(kind) && !fs::is_directory(kind)))
                return Error("module.path", "cannot use module folder " + folder.string(),
                             folder.string(), "choose a regular directory without links");
        }
        const fs::file_status status = fs::symlink_status(file, ec);
        if (ec && ec != std::errc::no_such_file_or_directory)
            return Error("module.path", "cannot inspect " + file.string() + ": " + ec.message(),
                         file.string(), "check the module folder's permissions and path");
        if (!fs::exists(status)) return name;
        if (!replaceId.empty() && fs::is_regular_file(status)) {
            if (auto source = readTextFile(file, kMaxModuleBytes)) {
                const auto compiled = compileModule(*source, rack::Origin::Project, file);
                if (compiled.type && compiled.type->id() == replaceId) return name;
            }
        }
    }
}

namespace {

// `base` with `dir`'s modules as `origin` in place of its types of that origin.
std::shared_ptr<const rack::Catalog> loadFolder(const std::shared_ptr<const rack::Catalog>& base,
                                                const fs::path& dir, rack::Origin origin,
                                                std::vector<std::string>* skipped) {
    auto catalog = std::make_shared<rack::Catalog>(*base);
    catalog->clear(origin);
    if (dir.empty()) return catalog;
    auto skip = [&](const fs::path& file, const std::string& why) {
        if (skipped) skipped->push_back(file.string() + ": " + why);
    };
    std::vector<std::string> names;
    std::error_code ec;
    fs::directory_iterator it(dir, ec), end;
    if (ec) {
        if (ec != std::errc::no_such_file_or_directory) skip(dir, ec.message());
        return catalog;
    }
    for (; !ec && it != end; it.increment(ec)) {
        const std::string name = it->path().filename().string();
        if (validModuleName(name, {})) names.push_back(name);
    }
    if (ec) skip(dir, ec.message());
    std::sort(names.begin(), names.end());
    for (const std::string& name : names) {
        const fs::path file = modulePath(dir, name);
        ec.clear();
        if (!fs::is_regular_file(file, ec)) {
            skip(file, ec ? ec.message() : "not a regular source file");
            continue;
        }
        auto text = readTextFile(file, kMaxModuleBytes);
        if (!text) {
            skip(file, text.error().message);
            continue;
        }
        CompiledModule compiled = compileModule(*text, origin, file);
        if (!compiled.type) {
            std::string why = "it does not compile";
            for (const auto& d : compiled.diagnostics)
                if (d.severity == "error") {
                    why += ": " + d.message;
                    break;
                }
            skip(file, why);
            continue;
        }
        const auto* taken = catalog->find(compiled.type->id());
        if (taken &&
            (taken->type->origin() == origin || taken->type->origin() == rack::Origin::Host ||
             taken->type->origin() == rack::Origin::Stock)) {
            skip(file,
                 "its id " + compiled.type->id() + " is taken by " +
                     (taken->type->origin() == origin ? "the folder's " + moduleName(*taken->type)
                                                      : std::string("a built-in module")));
            continue;
        }
        if (std::string problems = catalog->add(compiled.type); !problems.empty())
            skip(file, problems);
    }
    return catalog;
}

}  // namespace

std::shared_ptr<const rack::Catalog> loadModuleLibrary(
    const std::shared_ptr<const rack::Catalog>& base, const fs::path& dir,
    std::vector<std::string>* skipped) {
    return loadFolder(base, dir, rack::Origin::Library, skipped);
}

std::shared_ptr<const rack::Catalog> loadProjectModules(
    const std::shared_ptr<const rack::Catalog>& base, const fs::path& dir,
    std::vector<std::string>* skipped) {
    return loadFolder(base, dir, rack::Origin::Project, skipped);
}

Status saveProjectModules(const rack::Catalog& catalog, const std::vector<std::string>& types,
                          const fs::path& dir) {
    std::set<std::string> written;
    for (const std::string& id : types) {
        const auto* entry = catalog.find(id);
        if (!entry) continue;
        const rack::ModuleType& t = *entry->type;
        if (t.origin() != rack::Origin::Library && t.origin() != rack::Origin::Project) continue;
        const std::string name = moduleName(t);
        if (name.empty() || t.source().empty() || !written.insert(id).second) continue;
        auto destination = availableModuleName(dir, name, id);
        if (!destination) return std::move(destination).error();
        const fs::path file = modulePath(dir, *destination);
        if (auto old = readTextFile(file, kMaxModuleBytes); old && *old == t.source()) continue;
        SUPPLE_TRY(writeFileAtomic(file, t.source()));
    }
    return {};
}

json::Value diagnosticsJson(const std::vector<ModuleDiagnostic>& diagnostics) {
    json::Value out = json::Value::array();
    for (const ModuleDiagnostic& d : diagnostics) {
        auto x = json::Value::object(
            {{"severity", d.severity}, {"code", d.code}, {"message", d.message}});
        if (!d.hint.empty()) x["hint"] = d.hint;
        if (d.line > 0) {
            x["line"] = d.line;
            x["column"] = d.column;
        }
        out.push_back(std::move(x));
    }
    return out;
}

Status checkModuleId(const rack::Catalog& catalog, const std::string& name, const std::string& id,
                     const char* path) {
    for (const auto* entry :
         {catalog.find(id, rack::Origin::Host), catalog.find(id, rack::Origin::Stock)})
        if (entry)
            return Error("module.id_taken",
                         "the built-in module " + entry->type->info().name + " has the id " + id +
                             "; not saved",
                         path,
                         "give ModuleInfo.id your own id (\"com.<you>.<name>\"); module.fork "
                         "copies a built-in module under a new id");
    if (const auto* entry = catalog.find(id, rack::Origin::Library);
        entry && moduleName(*entry->type) != name)
        return Error("module.id_taken",
                     "the library's " + moduleName(*entry->type) + " already has the id " + id +
                         "; not saved",
                     path, "give ModuleInfo.id a value no other library module has");
    return {};
}

}  // namespace supple::engine::detail

namespace supple::engine {
namespace fs = std::filesystem;

std::string libraryNameFor(const std::string& id) {
    const auto dot = id.rfind('.');
    std::string out;
    for (char ch : id.substr(dot == std::string::npos ? 0 : dot + 1)) {
        if (ch >= 'A' && ch <= 'Z') ch = static_cast<char>(ch - 'A' + 'a');
        out += (ch >= 'a' && ch <= 'z') || (ch >= '0' && ch <= '9') || ch == '-' ? ch : '_';
    }
    if (out.empty() || out[0] < 'a' || out[0] > 'z') out = "m" + out;
    return out.substr(0, 64);
}

std::shared_ptr<const rack::ModuleType> libraryType(const rack::Catalog& c,
                                                    const std::string& name) {
    for (const auto* e : c.list())
        if (e->type->origin() == rack::Origin::Library && detail::moduleName(*e->type) == name)
            return e->type;
    return nullptr;
}

namespace {

std::size_t modulesPlaying(const model::Session& s, const std::string& id) {
    std::size_t n = 0;
    for (const auto& m : s.modules) n += m.value->type == id;
    return n;
}

}  // namespace

Result<json::Value> saveLibraryModule(EngineApp& e, const std::string& name,
                                      const std::string& source, const char* path) {
    SUPPLE_TRY(detail::validModuleName(name, "/name"));
    if (source.size() > detail::kMaxModuleBytes)
        return Error("module.size",
                     "the module is " + std::to_string(source.size()) + " bytes, more than 1 MiB",
                     path, "split it into smaller modules");
    const fs::path file = detail::modulePath(e.moduleDir(), name);
    detail::CompiledModule compiled = detail::compileModule(source, rack::Origin::Library, file);
    const rack::Catalog& catalog = *e.modules();
    const auto before = libraryType(catalog, name);
    if (compiled.type) SUPPLE_TRY(detail::checkModuleId(catalog, name, compiled.type->id(), path));
    SUPPLE_TRY(writeFileAtomic(file, source));
    auto out =
        json::Value::object({{"name", name},
                             {"path", file.string()},
                             {"ok", compiled.type != nullptr},
                             {"diagnostics", detail::diagnosticsJson(compiled.diagnostics)}});
    if (compiled.type) {
        auto next = std::make_shared<rack::Catalog>(catalog);
        if (before && before->id() != compiled.type->id())
            next->remove(before->id(), rack::Origin::Library);
        if (std::string problems = next->add(compiled.type); !problems.empty())
            return Error("module.description", problems, path, "fix what it names");
        // A project's copy of it gives way: the edit is what plays, and the
        // project's next save copies it.
        next->remove(compiled.type->id(), rack::Origin::Project);
        const std::string id = compiled.type->id();
        out["type"] = describeModuleType(*compiled.type);
        e.setModules(std::move(next));
        out["reloaded"] = static_cast<std::int64_t>(modulesPlaying(e.view(), id));
    } else if (before) {
        out["playing"] = before->id() + ": racks keep the last version that compiled";
    }
    return out;
}

}  // namespace supple::engine
