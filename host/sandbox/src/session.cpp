// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "supple/sandbox/session.h"

#include <algorithm>
#include <cctype>
#include <optional>
#include <utility>

#include "session_impl.h"
#include "supple/base/files.h"
#include "supple/commands/script_library.h"

namespace supple::sandbox {

namespace fs = std::filesystem;

namespace {
bool iequals(std::string_view a, std::string_view b) {
    return a.size() == b.size() && std::equal(a.begin(), a.end(), b.begin(), [](char x, char y) {
               return std::tolower(static_cast<unsigned char>(x)) ==
                      std::tolower(static_cast<unsigned char>(y));
           });
}
}  // namespace

// --- settings ----------------------------------------------------------------------

Status validate(const SessionSettings& s) {
    Error all("sandbox.settings", "invalid session settings");
    auto bad = [&](const char* path, std::string message, std::string hint) {
        all.details.emplace_back("sandbox.settings", std::move(message), path, std::move(hint));
    };
    if (!(s.sampleRate >= 8000 && s.sampleRate <= 384000))
        bad("/sample_rate", "sample rate out of range", "8000 .. 384000 Hz");
    if (s.blockSize < 1 || s.blockSize > 8192)
        bad("/block_size", "block size out of range", "1 .. 8192 frames");
    if (!(s.tempo >= 1 && s.tempo <= 999)) bad("/tempo", "tempo out of range", "1 .. 999 BPM");
    if (s.numerator < 1 || s.numerator > 64 || !isPowerOfTwo(s.denominator) || s.denominator > 64)
        bad("/meter", "invalid meter", "N/D with N 1..64 and D one of 1, 2, 4, 8, 16, 32, 64");
    if (!(s.tailLimitSeconds >= 0 && s.tailLimitSeconds <= 60))
        bad("/tail_limit_s", "tail limit out of range", "0 .. 60 seconds");
    if (all.details.empty()) return okStatus();
    if (all.details.size() == 1) return all.details.front();
    return all;
}

json::Value toJson(const SessionSettings& s) {
    return json::Value::object(
        {{"sample_rate", s.sampleRate},
         {"block_size", s.blockSize},
         {"tempo", s.tempo},
         {"meter", std::to_string(s.numerator) + "/" + std::to_string(s.denominator)},
         {"tail_limit_s", s.tailLimitSeconds}});
}

// --- session -------------------------------------------------------------------------

Session::Session(SessionOptions options) : options_(std::move(options)) {}

Session::~Session() {
    stopJobs();
    // Instances deactivate and unload in their destructors; renders stay on disk.
    txn_.reset();
    instances_.clear();
}

Result<std::unique_ptr<Session>> Session::open(SessionOptions options) {
    if (options.workdir.empty())
        return Error("sandbox.workdir", "no work directory given", {}, "pass --workdir DIR");
    std::error_code ec;
    fs::create_directories(options.workdir / "renders", ec);
    if (ec)
        return Error("sandbox.workdir", "cannot create " + options.workdir.string(), {},
                     "choose a writable directory");
    options.workdir = fs::absolute(options.workdir, ec);
    if (options.presetDir.empty()) options.presetDir = options.workdir / "presets";
    auto session = std::unique_ptr<Session>(new Session(std::move(options)));
    dsp_commands::nameScriptLibrary(session->scriptDir());
    return session;
}

// --- plugins -------------------------------------------------------------------------

Result<std::span<const host::PluginInfo>> Session::plugins(host::Rescan rescan) {
    if (!catalogue_ || rescan != host::Rescan::No) {
        const auto path =
            options_.pluginPath.empty() ? host::defaultSearchPath() : options_.pluginPath;
        host::ScanOptions options;
        options.retryFailed = rescan == host::Rescan::Failed;
        auto list = host::scan(path, options, &scanReport_);
        if (!list) return std::move(list).error();
        host::orderCatalogue(*list);  // the first location on the path wins an id
        catalogue_ = std::move(*list);
    }
    return std::span<const host::PluginInfo>(*catalogue_);
}

Result<host::PluginInfo> Session::findPlugin(std::string_view idOrPath) {
    const fs::path file = pathFromUtf8(idOrPath);
    const bool isPath =
        file.has_parent_path() || file.extension() == ".clap" || file.extension() == ".vst3";
    if (isPath) {
        if (!fs::exists(file))
            return Error("sandbox.unknown_plugin", "no such file: " + pathToUtf8(file), {},
                         "pass a plugin id from plugin.list or an existing .clap or .vst3 path");
        auto list = host::scan(std::span<const fs::path>(&file, 1));
        if (!list) return std::move(list).error();
        if (list->empty())
            return Error("sandbox.unknown_plugin", pathToUtf8(file) + " contains no plugins");
        if (list->size() > 1) {
            std::string ids;
            for (const auto& i : *list) ids += (ids.empty() ? "" : ", ") + i.id;
            return Error("sandbox.ambiguous_plugin", pathToUtf8(file) + " contains several plugins",
                         {}, "load one by id (add its directory to the plugin path): " + ids);
        }
        return list->front();
    }
    auto all = plugins();
    if (!all) return std::move(all).error();
    for (const auto& p : *all)
        if (p.id == idOrPath) return p;
    for (const auto& p : *all)
        if (iequals(p.id, idOrPath)) return p;
    std::vector<std::string> ids;
    for (const auto& p : *all) ids.push_back(p.id);
    return Error("sandbox.unknown_plugin", "no plugin with id '" + std::string(idOrPath) + "'", {},
                 closestHint(idOrPath, ids, "plugin.list"));
}

// --- instances and chain -------------------------------------------------------------

std::string Session::candidates() const {
    if (instances_.empty()) return "no instances are loaded; use plugin.load";
    std::string s = "loaded: ";
    bool first = true;
    for (const auto& [id, l] : instances_) {
        s += (first ? "" : ", ") + label(id, l->info);
        first = false;
    }
    return s;
}

const Session::Loaded* Session::findLoaded(std::string_view id) const {
    auto it = instances_.find(std::string(id));
    return it == instances_.end() ? nullptr : it->second.get();
}

Result<Session::Loaded*> Session::loaded(std::string_view id) {
    auto it = instances_.find(std::string(id));
    if (it == instances_.end())
        return Error("sandbox.unknown_instance", "no instance '" + std::string(id) + "'",
                     "/instance", candidates());
    return it->second.get();
}

Result<Session::Loaded*> Session::semantic(std::string_view id) {
    auto l = loaded(id);
    if (!l) return l;
    if (!(*l)->info.semantic)
        return Error("sandbox.not_semantic",
                     label((*l)->id, (*l)->info) + " has no semantic parameters or patches", {},
                     "use param.get/param.set with CLAP ids or names, and presets for state");
    return l;
}

Result<host::Instance*> Session::instance(std::string_view id) {
    auto l = loaded(id);
    if (!l) return std::move(l).error();
    return (*l)->instance.get();
}

const json::Value& Session::schema(std::string_view id) {
    static const json::Value kNull;
    auto it = instances_.find(std::string(id));
    if (it == instances_.end()) return kNull;
    Loaded& l = *it->second;
    if (!l.info.semantic) return l.schema;  // null: no semantic view
    // The plugin derives each parameter's "active" flag from its current
    // patch, so the schema captured at load goes stale the moment a patch adds
    // or drops a module (filter1.cutoff reads active: false until
    // filters.filter1 exists, while optimize.start already accepts it). Re-read
    // it here: a query-path call, and the plugin builds the document from its
    // own state.
    auto live = l.instance->semanticSchema();
    if (live)
        l.schema = std::move(*live);
    else if (!l.instance->info().semantic) {
        l.info.semantic = false;
        l.schema = {};
    }
    return l.schema;
}

Result<std::unique_ptr<Session::Loaded>> Session::makeLoaded(std::string id,
                                                             const host::PluginInfo& info) const {
    auto made = host::Instance::create(info, options_.identity);
    if (!made) return std::move(made).error();
    auto l = std::make_unique<Loaded>();
    l->id = std::move(id);
    l->instance = std::move(*made);
    l->info = l->instance->info();
    if (l->info.semantic) {
        auto schema = l->instance->semanticSchema();
        if (!schema) return std::move(schema).error();
        l->schema = std::move(*schema);
    }
    return l;
}

Result<std::string> Session::load(std::string_view pluginIdOrPath,
                                  std::optional<std::size_t> position) {
    auto info = findPlugin(pluginIdOrPath);
    if (!info) return std::move(info).error();
    const bool instrument = info->instrument;
    if (instrument && !chain_.empty()) {
        const Loaded* first = findLoaded(chain_.front());
        if (first && first->info.instrument)
            return Error(
                "sandbox.chain_order",
                "the chain already starts with instrument " + label(first->id, first->info), {},
                "remove it first (plugin.remove), or load an effect");
    }
    std::size_t at = instrument ? 0 : chain_.size();
    if (position) {
        if (*position > chain_.size())
            return Error("sandbox.position",
                         "position " + std::to_string(*position) + " is past the end of the chain",
                         "/position", "0 .. " + std::to_string(chain_.size()));
        if (instrument && *position != 0)
            return Error("sandbox.chain_order", info->name + " is an instrument", "/position",
                         "instruments go first (position 0)");
        if (!instrument && *position == 0 && !chain_.empty()) {
            const Loaded* first = findLoaded(chain_.front());
            if (first && first->info.instrument)
                return Error("sandbox.chain_order",
                             "position 0 is taken by instrument " + label(first->id, first->info),
                             "/position", "effects go after the instrument (position >= 1)");
        }
        at = *position;
    }
    const std::string id = "in_" + std::to_string(nextInstance_);
    auto made = makeLoaded(id, *info);
    if (!made) return std::move(made).error();
    ++nextInstance_;
    instances_.emplace(id, std::move(*made));
    chain_.insert(chain_.begin() + static_cast<std::ptrdiff_t>(at), id);
    return id;
}

Status Session::remove(std::string_view id) {
    auto it = instances_.find(std::string(id));
    if (it == instances_.end())
        return Error("sandbox.unknown_instance", "no instance '" + std::string(id) + "'",
                     "/instance", candidates());
    chain_.erase(std::remove(chain_.begin(), chain_.end(), it->first), chain_.end());
    if (txn_ && txn_->instanceIds.count(it->first))
        txn_->removed.emplace(it->first, std::move(it->second));  // restorable until commit
    instances_.erase(it);
    return okStatus();
}

Status Session::move(std::string_view id, std::size_t position) {
    auto l = loaded(id);
    if (!l) return std::move(l).error();
    if (position >= chain_.size())
        return Error("sandbox.position",
                     "position " + std::to_string(position) + " is past the end", "/position",
                     "0 .. " + std::to_string(chain_.size() - 1));
    auto cur = std::find(chain_.begin(), chain_.end(), (*l)->id);
    const auto from = static_cast<std::size_t>(cur - chain_.begin());
    const bool instrument = (*l)->info.instrument;
    if (instrument && position != 0)
        return Error("sandbox.chain_order", (*l)->info.name + " is an instrument", "/position",
                     "instruments stay first");
    if (!instrument && position == 0 && from != 0) {
        const Loaded* first = findLoaded(chain_.front());
        if (first && first->info.instrument)
            return Error("sandbox.chain_order",
                         "position 0 is taken by instrument " + label(first->id, first->info),
                         "/position", "effects go after the instrument");
    }
    const std::string moving = *cur;
    chain_.erase(cur);
    chain_.insert(chain_.begin() + static_cast<std::ptrdiff_t>(position), moving);
    return okStatus();
}

// --- settings / whole session ---------------------------------------------------------

Status Session::setSettings(const SessionSettings& s) {
    SUPPLE_TRY(validate(s));
    const bool reconfigure =
        s.sampleRate != settings_.sampleRate || s.blockSize != settings_.blockSize;
    settings_ = s;
    if (reconfigure)
        for (auto& [id, l] : instances_)
            if (l->instance->active()) l->instance->deactivate();
    return okStatus();
}

json::Value Session::summary() const {
    auto v = json::Value::object({{"settings", toJson(settings_)}});
    json::Value chain = json::Value::array();
    for (const auto& id : chain_) chain.push_back(id);
    v["chain"] = std::move(chain);
    json::Value ins = json::Value::object();
    for (const auto& [id, l] : instances_) {
        auto i = json::Value::object({{"plugin", l->info.id},
                                      {"name", l->info.name},
                                      {"instrument", l->info.instrument},
                                      {"semantic", l->info.semantic}});
        ins[id] = std::move(i);
    }
    v["instances"] = std::move(ins);
    json::Value rds = json::Value::object();
    for (const auto& [id, r] : renders_) {
        json::Value o = json::Value::object();
        if (!r.name.empty()) o["name"] = r.name;
        o["path"] = r.path.string();
        o["seconds"] = r.seconds;
        o["peak_dbfs"] = r.peakDbfs;
        rds[id] = std::move(o);
    }
    v["renders"] = std::move(rds);
    return v;
}

void Session::reset() {
    stopJobs();
    adoptBackgroundRenders();
    txn_.reset();
    chain_.clear();
    instances_.clear();
    for (const auto& [id, r] : renders_) removeRenderFiles(r);
    renders_.clear();
    settings_ = {};
}

// --- background jobs ------------------------------------------------------------------

Result<Session::CloneState> Session::snapshotInstance(std::string_view id) {
    auto lr = loaded(id);
    if (!lr) return std::move(lr).error();
    Loaded& l = **lr;
    auto state = l.instance->saveState();
    if (!state) return std::move(state).error();
    return CloneState{l.info, options_.identity, std::move(*state)};
}

void Session::startJob(std::function<void(supple::StopToken)> work) {
    for (auto it = jobs_.begin(); it != jobs_.end();) {
        if (it->finished->load(std::memory_order_acquire)) {
            if (it->thread.joinable()) it->thread.join();
            it = jobs_.erase(it);
        } else {
            ++it;
        }
    }
    auto finished = std::make_shared<std::atomic<bool>>(false);
    jobs_.push_back(
        JobThread{supple::JoiningThread([w = std::move(work), finished](supple::StopToken st) {
                      w(st);
                      finished->store(true, std::memory_order_release);
                  }),
                  std::move(finished)});
}

void Session::stopJobs() {
    for (auto& t : jobs_) t.thread.request_stop();
    for (auto& t : jobs_)
        if (t.thread.joinable()) t.thread.join();
    jobs_.clear();
}

void Session::tick() {
    adoptBackgroundRenders();
    // Finished job threads are joined and dropped (startJob also prunes).
    for (auto it = jobs_.begin(); it != jobs_.end();) {
        if (it->finished->load(std::memory_order_acquire)) {
            if (it->thread.joinable()) it->thread.join();
            it = jobs_.erase(it);
        } else {
            ++it;
        }
    }
}

}  // namespace supple::sandbox
