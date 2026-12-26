// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "settings/preferences.h"

#include <array>
#include <optional>
#include <utility>

#include "supple/base/paths.h"

namespace supple::gui {
namespace {

constexpr std::string_view kSchema = "supple.preferences/1.14";

template <class T, std::size_t N>
using Names = std::array<std::pair<T, const char*>, N>;

constexpr Names<model::Monitor, 3> kMonitors{
    {{model::Monitor::Off, "off"}, {model::Monitor::On, "on"}, {model::Monitor::Auto, "auto"}}};
constexpr Names<model::Isolation, 3> kIsolations{{{model::Isolation::InProcess, "in_process"},
                                                  {model::Isolation::SharedBridge, "shared_bridge"},
                                                  {model::Isolation::Dedicated, "dedicated"}}};

template <class T, std::size_t N>
const char* nameOf(const Names<T, N>& names, T value) {
    for (const auto& [v, name] : names)
        if (v == value) return name;
    return names.front().second;
}

bool clickVolumeInRange(double db) { return db >= -60 && db <= 6; }

Error threadLimitError() {
    return Error("preferences.audio_threads", "audio processing thread limit is out of range",
                 "/audio_threads", "use 0 for Automatic or an integer from 1 to 64");
}

Error clickVolumeError() {
    return Error("preferences.click_volume_db", "the metronome's level is out of range",
                 "/click_volume_db", "a number of dB from -60 to 6");
}

Error renderDirectoryError() {
    return Error("preferences.render_directory", "render_directory must be an absolute path",
                 "/render_directory", "choose the folder in the render dialog");
}

// The members of one document, each checked on its own: a wrong one is a
// problem and leaves its default.
struct Reader {
    const json::Value& doc;
    std::vector<Error>& problems;

    void flag(const std::string& key, bool& out) {
        const json::Value* v = doc.find(key);
        if (v && v->isBool())
            out = v->asBool();
        else if (v)
            problems.push_back(Error("preferences." + key, key + " must be true or false",
                                     "/" + key, "use true or false"));
    }
    template <class T, std::size_t N>
    void name(const std::string& key, const Names<T, N>& names, T& out) {
        const json::Value* v = doc.find(key);
        if (!v) return;
        std::string all;
        for (const auto& [value, word] : names) {
            if (v->isString() && v->asString() == word) {
                out = value;
                return;
            }
            all += (all.empty() ? "" : ", ") + std::string(word);
        }
        problems.push_back(Error("preferences." + key, key + " must be one of " + all, "/" + key,
                                 "one of " + all));
    }
    // An object with a parser of its own.
    template <class T, class Parse>
    void part(const std::string& key, Parse parse, T& out) {
        const json::Value* v = doc.find(key);
        if (!v) return;
        if (auto parsed = parse(*v)) {
            out = std::move(*parsed);
        } else {
            Error e = std::move(parsed).error();
            e.code = "preferences." + key;
            if (!e.path.starts_with("/" + key)) e.path = "/" + key + e.path;
            problems.push_back(std::move(e));
        }
    }
};

std::optional<RememberedLoad> rememberedLoad(const json::Value& item) {
    if (!item.isObject()) return std::nullopt;
    auto text = [&](const char* key) {
        const json::Value* v = item.find(key);
        return v && v->isString() ? v->asString() : std::string();
    };
    RememberedLoad load{text("format"), text("id"),     text("build_id"), text("mode"),
                        text("name"),   text("vendor"), text("version")};
    if (const json::Value* ms = item.find("remembered_ms"); ms && ms->isInt())
        load.rememberedMs = ms->asInt();
    const bool known = load.mode == "normal" || load.mode == "bridge" || load.mode == "disable";
    if (load.format.empty() || load.id.empty() || load.buildId.empty() || !known)
        return std::nullopt;
    return load;
}

json::Value rememberedJson(const RememberedLoad& load) {
    auto item = json::Value::object({{"format", load.format},
                                     {"id", load.id},
                                     {"build_id", load.buildId},
                                     {"mode", load.mode},
                                     {"remembered_ms", load.rememberedMs}});
    if (!load.name.empty()) item["name"] = load.name;
    if (!load.vendor.empty()) item["vendor"] = load.vendor;
    if (!load.version.empty()) item["version"] = load.version;
    return item;
}

void read(const json::Value& doc, Preferences& out, std::vector<Error>& problems) {
    Reader in{doc, problems};
    in.name("default_monitor", kMonitors, out.defaultMonitor);
    in.flag("hybrid_scheduling", out.hybridScheduling);
    in.flag("lock_memory", out.lockMemory);
    in.flag("prevent_deep_idle", out.preventDeepIdle);
    in.flag("copy_imported_media", out.copyImports);
    in.flag("stack_recorded_takes", out.stackRecordedTakes);
    in.flag("automation_follows_items", out.automationFollowsItems);
    in.flag("render_open_folder", out.renderOpenFolder);
    in.name("plugin_isolation", kIsolations, out.pluginIsolation);
    in.part("audio", parseAudioDevice, out.audio);
    in.part("sync", [](const json::Value& v) { return engine::parseSyncSettings(v); }, out.sync);
    if (const auto* v = doc.find("audio_threads")) {
        if (v->isInt() && v->asInt() >= 0 && v->asInt() <= 64)
            out.audioThreads = static_cast<unsigned>(v->asInt());
        else
            problems.push_back(threadLimitError());
    }
    if (const auto* v = doc.find("click_volume_db")) {
        if (v->isNumber() && clickVolumeInRange(v->asDouble()))
            out.clickVolumeDb = v->asDouble();
        else
            problems.push_back(clickVolumeError());
    }
    if (const auto* v = doc.find("render_directory")) {
        if (v->isString() && std::filesystem::path(v->asString()).is_absolute())
            out.renderDirectory = v->asString();
        else
            problems.push_back(renderDirectoryError());
    }
    if (const auto* v = doc.find("plugin_overrides")) {
        if (!v->isArray()) {
            problems.push_back(Error("preferences.plugin_overrides",
                                     "plugin_overrides must be an array", "/plugin_overrides",
                                     "remove the field to forget every remembered choice"));
            return;
        }
        for (std::size_t i = 0; i < v->asArray().size(); ++i) {
            if (auto load = rememberedLoad(v->asArray()[i]))
                out.rememberedLoads.push_back(std::move(*load));
            else
                problems.push_back(Error("preferences.plugin_overrides",
                                         "a remembered choice needs a format, an id, a build_id "
                                         "and a mode of normal, bridge or disable",
                                         "/plugin_overrides/" + std::to_string(i),
                                         "remove the entry, or forget it in Preferences"));
        }
    }
}

}  // namespace

std::filesystem::path Preferences::defaultFile(std::string_view slug) {
    if (const auto root = paths::config(); !root.empty()) return root / slug / "preferences.json";
    return {};
}

json::Loaded<Preferences> Preferences::load(const std::filesystem::path& file) {
    return json::loadConfig(file, kSchema, Preferences{}, read);
}

Status Preferences::check() const {
    if (audioThreads > 64) return threadLimitError();
    if (!clickVolumeInRange(clickVolumeDb)) return clickVolumeError();
    if (!renderDirectory.empty() && !renderDirectory.is_absolute()) return renderDirectoryError();
    if (pluginIsolation == model::Isolation::Inherit)
        return Error("preferences.plugin_isolation", "inherit is not a default isolation",
                     "/plugin_isolation", "use in_process, shared_bridge or dedicated");
    return {};
}

Status Preferences::save(const std::filesystem::path& file) const {
    SUPPLE_TRY(check());
    auto doc = json::Value::object({{"schema", std::string(kSchema)},
                                    {"default_monitor", nameOf(kMonitors, defaultMonitor)},
                                    {"audio_threads", static_cast<std::int64_t>(audioThreads)},
                                    {"hybrid_scheduling", hybridScheduling},
                                    {"lock_memory", lockMemory},
                                    {"prevent_deep_idle", preventDeepIdle},
                                    {"copy_imported_media", copyImports},
                                    {"stack_recorded_takes", stackRecordedTakes},
                                    {"click_volume_db", clickVolumeDb},
                                    {"automation_follows_items", automationFollowsItems},
                                    {"plugin_isolation", nameOf(kIsolations, pluginIsolation)},
                                    {"render_open_folder", renderOpenFolder}});
    doc["audio"] = audioDeviceJson(audio);
    doc["sync"] = engine::syncSettingsJson(sync);
    if (!renderDirectory.empty()) doc["render_directory"] = renderDirectory.string();
    if (!rememberedLoads.empty()) {
        json::Value loads = json::Value::array();
        for (const RememberedLoad& load : rememberedLoads) loads.push_back(rememberedJson(load));
        doc["plugin_overrides"] = std::move(loads);
    }
    return json::saveConfig(file, doc);
}

PreferencesStore::PreferencesStore(engine::EngineApp& app, Preferences values,
                                   std::filesystem::path file)
    : app_(app), values_(std::move(values)), file_(std::move(file)) {
    // What the engine cannot do yet shows beside the setting (memoryLockStatus…).
    (void)apply(nullptr);
}

Status PreferencesStore::change(const Edit& edit) {
    Preferences next = values_;
    edit(next);
    if (next == values_) return {};
    SUPPLE_TRY(next.check());
    SUPPLE_TRY(next.save(file_));
    const Preferences before = std::exchange(values_, std::move(next));
    Status applied = apply(&before);
    if (onChange) onChange();
    return applied;
}

Status PreferencesStore::setStackRecordedTakes(bool on) {
    SUPPLE_TRY(change([on](Preferences& p) { p.stackRecordedTakes = on; }));
    app_.setStackRecordedTakes(on);
    if (onChange) onChange();
    return {};
}

Status PreferencesStore::apply(const Preferences* before) {
    auto changed = [&](auto member) { return !before || before->*member != values_.*member; };
    Status result;
    auto attempt = [&](Status s) {
        if (result) result = std::move(s);
    };
    if (changed(&Preferences::defaultMonitor)) app_.setDefaultMonitor(values_.defaultMonitor);
    if (changed(&Preferences::audioThreads))
        attempt(app_.engineHost().setAudioThreadLimit(values_.audioThreads));
    if (changed(&Preferences::hybridScheduling))
        app_.engineHost().setHybridScheduling(values_.hybridScheduling);
    if (changed(&Preferences::lockMemory))
        attempt(app_.engineHost().setMemoryLock(values_.lockMemory));
    if (changed(&Preferences::preventDeepIdle))
        attempt(app_.engineHost().setPreventDeepIdle(values_.preventDeepIdle));
    if (changed(&Preferences::renderDirectory) && !values_.renderDirectory.empty())
        app_.setRendersDir(values_.renderDirectory);
    if (changed(&Preferences::copyImports)) app_.setCopyImportedMedia(values_.copyImports);
    if (changed(&Preferences::stackRecordedTakes))
        app_.setStackRecordedTakes(values_.stackRecordedTakes);
    if (changed(&Preferences::clickVolumeDb)) {
        engine::MetronomeSettings metronome = app_.transport().metronome();
        metronome.volumeDb = values_.clickVolumeDb;
        app_.transport().setMetronome(metronome);
    }
    if (changed(&Preferences::pluginIsolation))
        attempt(app_.setPluginIsolation(values_.pluginIsolation));
    return result;  // the audio device and sync settings are applied by their dialogs
}

}  // namespace supple::gui
