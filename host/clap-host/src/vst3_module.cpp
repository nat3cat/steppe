// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "vst3_module.h"

#include <algorithm>
#include <cctype>
#include <fstream>
#include <iterator>
#include <map>
#include <mutex>
#include <optional>
#include <string>

#include "platform.h"
#include "supple/diagctx/inventory.h"
#include "supple/diagctx/scope.h"
#include "supple/json/json.h"

namespace supple::host {
namespace fs = std::filesystem;

std::shared_ptr<VST3::Hosting::Module> moduleFor(const fs::path& path) {
    static auto& mutex = *new std::mutex;
    static auto& cache = *new std::map<std::string, std::shared_ptr<VST3::Hosting::Module>>;
    std::lock_guard lock(mutex);
    const auto key = platform::pathText(path.lexically_normal());
    if (auto found = cache.find(key); found != cache.end()) return found->second;
    // Loading runs the module's own code. Its cell in the execution table is kept for as
    // long as the module is, which is the life of the process.
    const std::uint32_t cell = diagctx::acquireCell();
    diagctx::announce(cell, diagctx::InstanceKind::Vst3Library, diagctx::InstanceOrigin::Foreign,
                      diagctx::InstanceMode::InProcess, diagctx::InstanceState::Loading, 0, {});
    std::string error;
    std::shared_ptr<VST3::Hosting::Module> module;
    {
        diagctx::MainScope opening(cell, diagctx::Entry::LibraryOpen);
        module = VST3::Hosting::Module::create(key, error);
    }
    if (module) {
        cache[key] = module;
        diagctx::announceState(cell, diagctx::InstanceState::Active);
    } else {
        diagctx::announceRemove(cell);
        diagctx::releaseCell(cell);
    }
    return module;
}

namespace {
std::string classId(const VST3::Hosting::ClassInfo& info) { return "vst3:" + info.ID().toString(); }

// Steinberg's moduleinfo writer emits JSON5 comments and trailing commas.
// Normalize those two forms before handing the metadata to core-json.
std::string moduleJson(std::string_view input) {
    std::string out;
    out.reserve(input.size());
    bool quoted = false, escaped = false;
    for (std::size_t i = 0; i < input.size(); ++i) {
        const char c = input[i];
        if (quoted) {
            out.push_back(c);
            if (escaped)
                escaped = false;
            else if (c == '\\')
                escaped = true;
            else if (c == '"')
                quoted = false;
            continue;
        }
        if (c == '"') {
            quoted = true;
            out.push_back(c);
            continue;
        }
        if (c == '/' && i + 1 < input.size() && input[i + 1] == '/') {
            i += 2;
            while (i < input.size() && input[i] != '\n') ++i;
            out.push_back('\n');
            continue;
        }
        if (c == '/' && i + 1 < input.size() && input[i + 1] == '*') {
            i += 2;
            while (i + 1 < input.size() && !(input[i] == '*' && input[i + 1] == '/')) ++i;
            ++i;
            out.push_back(' ');
            continue;
        }
        if (c == ',') {
            std::size_t next = i + 1;
            while (next < input.size() && std::isspace(static_cast<unsigned char>(input[next])))
                ++next;
            if (next < input.size() && (input[next] == '}' || input[next] == ']')) continue;
        }
        out.push_back(c);
    }
    return out;
}

std::optional<std::vector<PluginInfo>> scanModuleInfo(const fs::path& path) {
    std::ifstream file(path / "Contents/Resources/moduleinfo.json");
    if (!file) return std::nullopt;
    const std::string source((std::istreambuf_iterator<char>(file)),
                             std::istreambuf_iterator<char>());
    auto parsed = json::parse(moduleJson(source));
    if (!parsed || !parsed->isObject()) return std::nullopt;
    const auto* classes = parsed->find("Classes");
    if (!classes || !classes->isArray()) return std::nullopt;
    std::string factoryVendor;
    if (const auto* factory = parsed->find("Factory Info"); factory && factory->isObject()) {
        if (const auto* vendor = factory->find("Vendor"); vendor && vendor->isString())
            factoryVendor = vendor->asString();
    }
    std::vector<PluginInfo> found;
    for (const auto& cls : classes->asArray()) {
        if (!cls.isObject()) return std::nullopt;
        const auto* category = cls.find("Category");
        if (!category || !category->isString() || category->asString() != "Audio Module Class")
            continue;
        const auto* cid = cls.find("CID");
        const auto* name = cls.find("Name");
        if (!cid || !cid->isString() || !name || !name->isString()) return std::nullopt;
        auto uid = VST3::UID::fromString(cid->asString());
        if (!uid) return std::nullopt;
        PluginInfo info;
        info.format = "vst3";
        info.id = "vst3:" + uid->toString();
        info.path = path;
        info.name = name->asString();
        info.vendor = factoryVendor;
        if (const auto* vendor = cls.find("Vendor"); vendor && vendor->isString())
            info.vendor = vendor->asString();
        if (const auto* version = cls.find("Version"); version && version->isString())
            info.version = version->asString();
        if (const auto* categories = cls.find("Sub Categories");
            categories && categories->isArray()) {
            for (const auto& value : categories->asArray()) {
                if (!value.isString()) return std::nullopt;
                info.features.push_back(value.asString());
            }
        }
        info.instrument = std::find(info.features.begin(), info.features.end(), "Instrument") !=
                          info.features.end();
        found.push_back(std::move(info));
    }
    return found;
}
}  // namespace

Result<std::vector<PluginInfo>> scanVst3Module(const fs::path& path) {
    if (auto listed = scanModuleInfo(path)) return std::move(*listed);
    std::vector<PluginInfo> result;
    auto module = moduleFor(path);
    if (!module)
        return Error("host.scan.load", "cannot load VST3 bundle " + path.string(), "/path",
                     "check that the bundle is built for this platform");
    auto factory = module->getFactory();
    const auto vendor = factory.info().vendor();
    for (const auto& cls : factory.classInfos()) {
        if (cls.category() != "Audio Module Class") continue;
        PluginInfo info;
        info.format = "vst3";
        info.id = classId(cls);
        info.path = path;
        info.name = cls.name();
        info.vendor = cls.vendor().empty() ? vendor : cls.vendor();
        info.version = cls.version();
        info.features = cls.subCategories();
        info.instrument = std::find(info.features.begin(), info.features.end(), "Instrument") !=
                          info.features.end();
        result.push_back(std::move(info));
    }
    return result;
}

std::vector<fs::path> defaultVst3SearchPath() { return platform::pluginPaths(true); }
}  // namespace supple::host
