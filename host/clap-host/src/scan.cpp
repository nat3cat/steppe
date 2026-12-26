// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "scan.h"

#include "bridge_process.h"
#include "clap_library.h"
#include "supple/base/files.h"
#include "supple/base/hash.h"
#include "supple/base/stop.h"
#include "supple/json/json.h"
#include "supple/product.h"
#include "supple/script_export.h"
#include "vst3_module.h"

#include "platform.h"
#include "supple/base/paths.h"
#include "supple/host/app_paths.h"
#include "supple/host/bridge.h"
#include "supple/host/child_process.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cerrno>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iterator>
#include <optional>
#include <set>
#include <thread>

namespace supple::host {
namespace fs = std::filesystem;
namespace {
constexpr std::string_view kSchema = "supple.plugin-scan/1.0";
// The cache record's own version: 2 leaves the script player out.
constexpr std::int64_t kCacheVersion = 2;

// Whether the module is a script player (or a player export), whose plugins
// are the scripts in its library: what it offers changes while its file
// stays the same, so no record of it can be trusted.
bool scriptPlayer(const fs::path& module) {
    std::error_code ec;
    if (fs::is_directory(module, ec)) {
        for (fs::directory_iterator it(module / "Contents/MacOS", ec), end; it != end;
             it.increment(ec)) {
            if (ec) break;
            if (it->is_regular_file(ec) && scriptPlayer(it->path())) return true;
        }
        return false;
    }
    std::ifstream in(module, std::ios::binary);
    const std::string_view mark = scriptc::kPlayerMark;
    std::string window;
    char chunk[1 << 16];
    while (in.read(chunk, sizeof chunk) || in.gcount() > 0) {
        window.append(chunk, static_cast<std::size_t>(in.gcount()));
        if (window.find(mark) != std::string::npos) return true;
        window.erase(0, window.size() - std::min(window.size(), mark.size() - 1));
    }
    return false;
}

Error invalidOutput() { return ReaderTask{.code = "host.scan", .what = "scan"}.invalidOutput(); }

json::Value pluginsJson(const std::vector<PluginInfo>& plugins) {
    auto list = json::Value::array();
    for (const auto& p : plugins) {
        auto item = json::Value::object({{"id", p.id},
                                         {"name", p.name},
                                         {"vendor", p.vendor},
                                         {"version", p.version},
                                         {"description", p.description},
                                         {"format", p.format},
                                         {"path", platform::pathText(p.path)},
                                         {"instrument", p.instrument},
                                         {"semantic", p.semantic}});
        auto features = json::Value::array();
        for (const auto& f : p.features) features.push_back(f);
        item["features"] = std::move(features);
        list.push_back(std::move(item));
    }
    return list;
}

bool bundleDirectory(const fs::path& path) {
    if (path.extension() == ".vst3") return true;
#if defined(__APPLE__)
    if (path.extension() == ".clap") return true;
#endif
    return false;
}
bool moduleFile(const fs::path& path) {
    if (path.extension() == ".clap") return true;
#if defined(_WIN32)
    if (path.extension() == ".vst3") return true;
#endif
    return false;
}

std::vector<fs::path> modules(std::span<const fs::path> roots) {
    std::vector<fs::path> result;
    std::set<fs::path> seen;
    for (const auto& root : roots) {
        std::error_code ec;
        std::vector<fs::path> found;
        if (fs::is_regular_file(root, ec) ||
            (bundleDirectory(root) && fs::is_directory(root, ec))) {
            found.push_back(root);
        } else if (fs::is_directory(root, ec)) {
            for (fs::recursive_directory_iterator
                     it(root, fs::directory_options::skip_permission_denied, ec),
                 end;
                 it != end; it.increment(ec)) {
                if (ec) break;
                if (bundleDirectory(it->path()) && it->is_directory(ec)) {
                    found.push_back(it->path());
                    it.disable_recursion_pending();
                } else if (moduleFile(it->path()) && it->is_regular_file(ec)) {
                    found.push_back(it->path());
                }
            }
        }
        std::sort(found.begin(), found.end());
        for (const auto& path : found) {
            auto canonical = fs::canonical(path, ec);
            if (!ec && seen.insert(canonical).second) {
                // VST3's loader derives the binary name from the bundle name.
                // Preserve its discovered alias for loading, canonicalize only
                // its cache identity. CLAP binary aliases do not affect loading.
                auto loadPath = path.extension() == ".vst3"
                                    ? fs::absolute(path, ec).lexically_normal()
                                    : std::move(canonical);
                if (!ec) result.push_back(std::move(loadPath));
            }
        }
    }
    return result;
}

// Apple libc++ uses a 128-bit file-clock representation. Keep every digit,
// including negative/minimum values, without narrowing or nonstandard overloads.
std::string timestampText(auto value) {
    const bool negative = value < 0;
    std::string text;
    do {
        const int digit = static_cast<int>(value % 10);
        text += static_cast<char>('0' + (digit < 0 ? -digit : digit));
        value /= 10;
    } while (value != 0);
    if (negative) text += '-';
    std::reverse(text.begin(), text.end());
    return text;
}

// A bundle's directory mtime alone misses replacement/touch of an existing
// binary or moduleinfo.json. Record every regular file's size and timestamp.
Result<json::Value> fingerprint(const fs::path& module) {
    std::error_code ec;
    const auto canonical = fs::canonical(module, ec);
    if (ec)
        return Error("host.scan.stat", "cannot resolve module " + platform::pathText(module),
                     "/path");
    std::vector<fs::path> files;
    if (fs::is_regular_file(module, ec)) {
        files.push_back(module);
    } else {
        std::vector<fs::path> ancestors{canonical};
        for (fs::recursive_directory_iterator
                 it(module, fs::directory_options::follow_directory_symlink, ec),
             end;
             it != end; it.increment(ec)) {
            if (ec) break;
            ancestors.resize(static_cast<std::size_t>(it.depth()) + 1);
            if (it->is_directory(ec)) {
                const auto directory = fs::canonical(it->path(), ec);
                if (ec) break;
                if (std::find(ancestors.begin(), ancestors.end(), directory) != ancestors.end())
                    it.disable_recursion_pending();
                else
                    ancestors.push_back(directory);
            }
            if (it->is_regular_file(ec)) files.push_back(it->path());
            if (ec) break;
        }
    }
    auto key = json::Value::object({{"path", platform::pathText(canonical)}});
    auto stats = json::Value::array();
    std::sort(files.begin(), files.end());
    for (const auto& file : files) {
        if (ec) break;
        const auto size = fs::file_size(file, ec);
        if (ec) break;
        const auto time = fs::last_write_time(file, ec);
        if (ec) break;
        auto stat =
            json::Value::object({{"path", platform::pathText(file.lexically_relative(module))}});
        // Strings preserve the filesystem's complete integer range in JSON.
        stat["size"] = std::to_string(size);
        stat["mtime"] = timestampText(time.time_since_epoch().count());
        stats.push_back(std::move(stat));
    }
    if (ec)
        return Error("host.scan.stat",
                     "cannot stat module " + platform::pathText(module) + ": " + ec.message(),
                     "/path", "check file permissions");
    key["files"] = std::move(stats);
    return key;
}

fs::path cacheDirectory() {
    auto root = paths::cache();
    if (!root.is_absolute()) {
#if defined(__linux__)
        const auto home = paths::home();
        root = home.is_absolute() ? home / ".cache" : fs::path{};
#else
        root.clear();
#endif
    }
    if (root.empty()) return {};
    return root / product::kSlug / "plugin-scan";
}

fs::path cacheFile(const fs::path& directory, const fs::path& module) {
    // A filename hash only: the full canonical path is checked in the record,
    // so even a hash collision can only cause a cache miss.
    const std::uint64_t hash = fnv1a(platform::pathText(module));
    return directory / (std::to_string(hash) + ".json");
}

ReaderTask scanTask(const fs::path& module, const ScanOptions& options) {
    return {{"--scan", platform::pathText(module)},
            "host.scan",
            "scan",
            "rescan to try it again",
            options.timeoutMs,
            options.maxOutputBytes,
            options.cancelled};
}

Result<std::vector<PluginInfo>> supervise(const fs::path& executable, const fs::path& module,
                                          const ScanOptions& options) {
    auto answer = askReader(executable, scanTask(module, options));
    if (!answer) return std::move(answer).error();
    auto result = parseScanReply(answer->reply, module);
    if (result && answer->failed) return invalidOutput();
    return result;
}

}  // namespace

fs::path readerExecutable(const fs::path& given) {
    auto bridge = given.empty() ? bridgeExecutable() : given;
    if (bridge.empty()) bridge = findBridgeExecutable(std::string(product::kSlug) + "-bridge");
    std::error_code ec;
    if (bridge.empty() || !fs::is_regular_file(bridge, ec) || !platform::executable(bridge))
        return {};
    return bridge;
}

Error ReaderTask::invalidOutput() const {
    return Error(code + ".invalid_output", "the plugin's " + what + " returned invalid output",
                 "/path",
                 "update the bridge and plugin, then change/reinstall the module to retry");
}

Result<ReaderAnswer> askReader(const fs::path& bridge, const ReaderTask& task) {
    auto child = ChildProcess::spawn(bridge, task.args);
    if (!child)
        return Error(task.code + ".spawn", child.error().message, "/path", child.error().hint);
    auto output = (*child)->collect(
        std::chrono::steady_clock::now() + std::chrono::milliseconds(task.timeoutMs),
        task.maxOutputBytes, task.cancelled);
    if (!output) {
        const auto& error = output.error();
        if (error.code == "child.cancelled")
            return Error(task.code + ".cancelled", "the plugin's " + task.what + " was cancelled");
        if (error.code == "child.timeout")
            return Error(task.code + ".timeout",
                         "the plugin's " + task.what + " timed out after " +
                             std::to_string(task.timeoutMs) + " ms",
                         "/path", task.again + ", or repair or reinstall it");
        if (error.code == "child.output_limit")
            return Error(task.code + ".output_limit",
                         "the plugin's " + task.what + " output exceeds " +
                             std::to_string(task.maxOutputBytes) + " bytes",
                         "/path", "update the plugin/bridge");
        if (error.code == "child.wait")
            return Error(task.code + ".wait", "cannot observe the " + task.what + "'s exit",
                         "/path", error.hint);
        return Error(task.code + ".io", "cannot read the " + task.what + "'s output", "/path",
                     error.hint);
    }
    if (output->crashed) {
#if defined(_WIN32)
        constexpr const char* cause = "exit code ";
#else
        constexpr const char* cause = "signal ";
#endif
        return Error(task.code + ".crashed",
                     "the plugin crashed its " + task.what + " with " + std::string(cause) +
                         std::to_string(output->exitCode),
                     "/path", task.again + ", or repair or reinstall it");
    }
    auto parsed = json::parse(output->text, {.maxDepth = 32, .maxBytes = task.maxOutputBytes});
    if (!parsed) return task.invalidOutput();
    return ReaderAnswer{std::move(*parsed), output->exitCode != 0};
}

json::Value scanReply(const Result<std::vector<PluginInfo>>& result) {
    auto reply = json::Value::object({{"schema", kSchema}});
    if (result) {
        reply["plugins"] = pluginsJson(*result);
    } else {
        auto error = json::Value::object();
        error["code"] = result.error().code;
        error["message"] = result.error().message;
        error["path"] = result.error().path;
        error["hint"] = result.error().hint;
        reply["error"] = std::move(error);
    }
    return reply;
}

Result<std::vector<PluginInfo>> parseScanReply(const json::Value& reply, const fs::path& module,
                                               std::optional<bool> vst3Format) {
    const bool vst3 = vst3Format.value_or(module.extension() == ".vst3");
    const auto* schema = reply.find("schema");
    if (!schema || !schema->isString() || schema->asString() != kSchema) return invalidOutput();
    const auto* error = reply.find("error");
    const auto* plugins = reply.find("plugins");
    if (error) {
        if (plugins || !error->isObject()) return invalidOutput();
        for (const auto field : {"code", "message", "path", "hint"}) {
            const auto* v = error->find(field);
            if (!v || !v->isString()) return invalidOutput();
        }
        if (error->find("code")->asString().empty()) return invalidOutput();
        return Error(error->find("code")->asString(), error->find("message")->asString(),
                     error->find("path")->asString(), error->find("hint")->asString());
    }
    if (!plugins || !plugins->isArray() || plugins->size() > 4096) return invalidOutput();
    std::vector<PluginInfo> result;
    for (const auto& item : plugins->asArray()) {
        if (!item.isObject()) return invalidOutput();
        for (const auto field :
             {"id", "name", "vendor", "version", "description", "format", "path"}) {
            const auto* v = item.find(field);
            if (!v || !v->isString()) return invalidOutput();
        }
        const auto* instrument = item.find("instrument");
        const auto* semantic = item.find("semantic");
        const auto* features = item.find("features");
        if (!instrument || !instrument->isBool() || !semantic || !semantic->isBool() || !features ||
            !features->isArray() || item.find("path")->asString() != platform::pathText(module) ||
            item.find("id")->asString().empty())
            return invalidOutput();
        PluginInfo info;
        info.id = item.find("id")->asString();
        info.name = item.find("name")->asString();
        info.vendor = item.find("vendor")->asString();
        info.version = item.find("version")->asString();
        info.description = item.find("description")->asString();
        info.format = item.find("format")->asString();
        if (info.format != (vst3 ? "vst3" : "clap")) return invalidOutput();
        info.path = module;
        info.instrument = instrument->asBool();
        info.semantic = semantic->asBool();
        for (const auto& feature : features->asArray()) {
            if (!feature.isString()) return invalidOutput();
            info.features.push_back(feature.asString());
        }
        result.push_back(std::move(info));
    }
    return result;
}

Result<std::vector<PluginInfo>> scan(std::span<const fs::path> paths) {
    return scan(paths, ScanOptions{});
}

namespace {
using Outcome = Result<std::vector<PluginInfo>>;

// One module of a scan. Only one thread at a time touches it.
struct Module {
    fs::path path;       // as found
    fs::path canonical;  // as the cache and the child name it
    json::Value key;     // what its files were like
    fs::path record;     // its cache file; empty: never cached
    std::optional<Outcome> outcome;
    bool cached = false;
    std::optional<Error> warning;
};

// What the cache says of `m`, if it is about the files as they are and need not be tried again.
void readCache(Module& m, const ScanOptions& options) {
    if (m.record.empty()) return;
    const std::size_t limit = options.maxOutputBytes + (1u << 20);
    auto text = readTextFile(m.record, limit);
    if (!text) return;
    auto record = json::parse(*text, {.maxDepth = 32, .maxBytes = limit});
    if (!record) return;
    const auto is = [&](const char* name, const json::Value& value) {
        const auto* v = record->find(name);
        return v && *v == value;
    };
    const auto* reply = record->find("reply");
    if (!reply || !is("schema", json::Value(std::string(kSchema))) ||
        !is("version", json::Value(kCacheVersion)) || !is("key", m.key))
        return;
    auto known = parseScanReply(*reply, m.canonical, m.path.extension() == ".vst3");
    // A failure is read back only if it is one, not a record that cannot be read.
    if (!known && (options.retryFailed || !reply->find("error") || scanReply(known) != *reply))
        return;
    if (known)
        for (auto& info : *known) info.path = m.path;
    m.outcome = std::move(known);
    m.cached = true;
}

// A failure of the plug-in's, not of this machine at this moment.
bool lasting(const Error& error) {
    static constexpr std::string_view kCodes[] = {
        "host.scan.crashed",      "host.scan.timeout", "host.scan.invalid_output",
        "host.scan.output_limit", "host.load",         "host.scan.load"};
    return std::find(std::begin(kCodes), std::end(kCodes), error.code) != std::end(kCodes);
}

void writeCache(Module& m) {
    if (m.record.empty() || (!*m.outcome && !lasting(m.outcome->error()))) return;
    // Not for a module that changed while it was read.
    const auto after = fingerprint(m.path);
    if (!after || *after != m.key || scriptPlayer(m.path)) return;
    auto record = json::Value::object({{"schema", kSchema},
                                       {"version", kCacheVersion},
                                       {"key", m.key},
                                       {"reply", scanReply(*m.outcome)}});
    if (*m.outcome)
        for (auto& info : record["reply"]["plugins"].asArray())
            info["path"] = platform::pathText(m.canonical);
    if (auto written = writeFileAtomic(m.record, json::writeCanonical(record)); !written)
        m.warning = written.error();
}

bool cancelled(const ScanOptions& options) { return options.cancelled && options.cancelled(); }

// Reads each module in a bridge of its own, several at once. Most of the time of a first scan is
// the plug-ins' own start.
void readInBridges(std::span<Module* const> modules, const fs::path& bridge,
                   const ScanOptions& options) {
    std::atomic<std::size_t> next{0};
    const auto work = [&] {
        for (std::size_t k = next++; k < modules.size() && !cancelled(options); k = next++) {
            modules[k]->outcome = supervise(bridge, modules[k]->path, options);
            writeCache(*modules[k]);
        }
    };
    const std::size_t atOnce =
        options.atOnce ? options.atOnce : std::clamp(std::thread::hardware_concurrency(), 1u, 4u);
    std::vector<JoiningThread> helpers;
    for (std::size_t k = 1; k < std::min(atOnce, modules.size()); ++k) helpers.emplace_back(work);
    work();
}
}  // namespace

void omitRetiredCopies(std::vector<fs::path>& files, const fs::path& stock,
                       const fs::path& sessions) {
    // Incremental builds and in-place upgrades may leave the previous
    // public module in place. Never open it ahead of its private reader.
    // A same-named plug-in anywhere outside our own staging area is the
    // user's and follows the usual search-path rules.
    if (stock == sessions) return;
    std::set<fs::path> readers;
    for (const auto& path : files)
        if (path.parent_path() == sessions) readers.insert(path.filename());
    if (readers.empty()) return;
    std::erase_if(files, [&](const fs::path& path) {
        return path.parent_path() == stock && readers.contains(path.filename());
    });
}

Result<std::vector<PluginInfo>> scan(std::span<const fs::path> paths, const ScanOptions& options,
                                     ScanReport* report) {
    ScanReport found;
    struct Publish {
        ScanReport& found;
        ScanReport* target;
        ~Publish() {
            if (target) *target = std::move(found);
        }
    } publish{found, report};
    if (options.timeoutMs <= 0 || options.maxOutputBytes == 0 ||
        options.maxOutputBytes > (64u << 20))
        return Error("host.scan.options",
                     "a scan needs a positive timeout and output limit <= 64 MiB");
    const auto bridge =
        options.forceInProcess ? fs::path() : readerExecutable(options.bridgeExecutable);
    const bool bridgeMissing = !options.forceInProcess && bridge.empty();
    if (bridgeMissing && options.superviseAll)
        return Error("host.scan.unsupervised", "a background scan needs the plugin bridge",
                     "/bridge",
                     "install the bridge beside the application, or scan in the foreground");
    if (bridgeMissing) {
        found.warnings.emplace_back("host.scan.unsupervised",
                                    "plugin bridge unavailable; scanning in process", "/bridge",
                                    "install the bridge beside the application");
        std::fprintf(stderr, "%s\n", found.warnings.back().toString().c_str());
    }
    const auto directory =
        options.cacheDirectory.empty() ? cacheDirectory() : options.cacheDirectory;
    const auto stock = stockPluginDir();
    const auto sessions = sessionPluginDir();
    // An explicit scan of the readers alone is useful for inspecting them.
    // In the application's search path they only resolve saved references.
    const bool appScan = stock && std::find(paths.begin(), paths.end(), *stock) != paths.end();

    auto files = modules(paths);
    if (appScan && sessions) omitRetiredCopies(files, *stock, *sessions);
    std::vector<Module> all(files.size());
    std::vector<Module*> supervised;
    for (std::size_t k = 0; k < files.size() && !cancelled(options); ++k) {
        Module& m = all[k];
        m.path = files[k];
        const bool ours = (stock && m.path.parent_path() == *stock) ||
                          (sessions && m.path.parent_path() == *sessions);
        if (options.forceInProcess || (ours && !options.superviseAll)) {
            m.outcome = scanModuleInProcess(m.path);
            continue;
        }
        auto key = fingerprint(m.path);
        if (!key) {
            m.outcome = std::move(key).error();
            continue;
        }
        m.key = std::move(*key);
        m.canonical = platform::pathFromText(m.key.find("path")->asString());
        // Ours are cheap to read, and a script player's plug-ins are not in its file
        // (scriptPlayer(), asked before a record is written).
        if (!directory.empty() && !ours) m.record = cacheFile(directory, m.canonical);
        readCache(m, options);
        if (m.outcome) continue;
        if (bridgeMissing)
            m.outcome = scanModuleInProcess(m.path);  // only what a bridge found is written
        else
            supervised.push_back(&m);
    }
    readInBridges(supervised, bridge, options);
    if (cancelled(options)) return Error("host.scan.cancelled", "the scan was cancelled");

    std::vector<PluginInfo> plugins;
    for (Module& m : all) {
        if (m.cached) ++found.cachedModules;
        if (m.warning) found.warnings.push_back(std::move(*m.warning));
        if (*m.outcome) {
            if (appScan && sessions && m.path.parent_path() == *sessions)
                for (auto& plugin : **m.outcome) plugin.sessionOnly = true;
            std::move((*m.outcome)->begin(), (*m.outcome)->end(), std::back_inserter(plugins));
        } else
            found.failures.push_back({m.path, m.outcome->error(), m.cached});
    }
    return plugins;
}

fs::path pluginImageFile(const PluginInfo& info) {
    if (info.format == "vst3" || info.path.empty()) return {};
    return platform::bundleExecutable(info.path);
}

std::vector<fs::path> defaultSearchPath() {
    auto out = platform::pluginPaths(false);
    const auto vst3 = defaultVst3SearchPath();
    out.insert(out.end(), vst3.begin(), vst3.end());
    return out;
}

void orderCatalogue(std::vector<PluginInfo>& list) {
    // Stable: scan() returns plugins in search-path order, which is the priority.
    std::stable_sort(list.begin(), list.end(),
                     [](const PluginInfo& a, const PluginInfo& b) { return a.id < b.id; });
}

bool shadowed(std::span<const PluginInfo> catalogue, std::size_t index) {
    return index > 0 && index < catalogue.size() && catalogue[index - 1].id == catalogue[index].id;
}

namespace {
bool hasFeature(const clap_plugin_descriptor_t* d, const char* feature) {
    if (!d->features) return false;
    for (const char* const* f = d->features; *f; ++f)
        if (std::strcmp(*f, feature) == 0) return true;
    return false;
}
}  // namespace

Result<std::vector<PluginInfo>> scanModuleInProcess(const fs::path& file) {
    std::error_code ec;
    if (file.extension() == ".vst3") return scanVst3Module(file);
    std::vector<PluginInfo> out;
    {
        auto lib = Library::open(file);
        if (!lib) return lib.error();
        const auto* factory = (*lib)->factory();
        const uint32_t n = factory->get_plugin_count(factory);
        for (uint32_t i = 0; i < n; ++i) {
            const auto* d = factory->get_plugin_descriptor(factory, i);
            if (!d || !d->id) continue;
            PluginInfo info;
            info.id = d->id;
            info.name = d->name ? d->name : "";
            info.vendor = d->vendor ? d->vendor : "";
            info.version = d->version ? d->version : "";
            info.description = d->description ? d->description : "";
            info.path = file;
            if (d->features)
                for (const char* const* f = d->features; *f; ++f) info.features.emplace_back(*f);
            info.instrument = hasFeature(d, CLAP_PLUGIN_FEATURE_INSTRUMENT);
            // Semantic support needs an instance to ask.
            auto probe = Instance::create(info, HostIdentity{});
            if (probe) info.semantic = (*probe)->info().semantic;
            out.push_back(std::move(info));
        }
    }
    return out;
}

}  // namespace supple::host
