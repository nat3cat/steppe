// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// The host's side of CLAP's preset discovery: the providers of a module say where their presets
// are and what each file holds.
#include <clap/clap.h>
#include <clap/factory/preset-discovery.h>

#include <algorithm>
#include <cstring>
#include <iterator>
#include <optional>
#include <set>
#include <string_view>
#include <tuple>

#include "clap_library.h"
#include "platform.h"
#include "preset_reading.h"
#include "supple/base/ascii.h"
#include "supple/product.h"

namespace supple::host {
namespace fs = std::filesystem;

namespace {

struct Location {
    std::uint32_t flags = 0, kind = 0;
    std::string path;
};

// What a provider declares while it starts.
struct Declared {
    std::vector<std::string> extensions;  // without the dot; empty: every file
    bool everyFile = false;
    std::vector<Location> locations;

    bool takes(const fs::path& file) const {
        if (everyFile || extensions.empty()) return true;
        const std::string name = platform::pathText(file.filename());
        return std::ranges::any_of(extensions, [&](const std::string& extension) {
            return name.size() > extension.size() &&
                   name[name.size() - extension.size() - 1] == '.' &&
                   ascii::equalsIgnoreCase(
                       std::string_view(name).substr(name.size() - extension.size()), extension);
        });
    }
};

struct Indexer {
    static Declared& of(const clap_preset_discovery_indexer_t* i) {
        return *static_cast<Declared*>(i->indexer_data);
    }
    static bool CLAP_ABI filetype(const clap_preset_discovery_indexer_t* i,
                                  const clap_preset_discovery_filetype_t* type) {
        if (!type) return false;
        if (type->file_extension && *type->file_extension)
            of(i).extensions.emplace_back(type->file_extension);
        else
            of(i).everyFile = true;
        return true;
    }
    static bool CLAP_ABI location(const clap_preset_discovery_indexer_t* i,
                                  const clap_preset_discovery_location_t* place) {
        if (!place) return false;
        const bool file = place->kind == CLAP_PRESET_DISCOVERY_LOCATION_FILE;
        if (!file && place->kind != CLAP_PRESET_DISCOVERY_LOCATION_PLUGIN) return false;
        if (file && (!place->location || !*place->location)) return false;
        of(i).locations.push_back({place->flags, place->kind, file ? place->location : ""});
        return true;
    }
    static bool CLAP_ABI soundpack(const clap_preset_discovery_indexer_t*,
                                   const clap_preset_discovery_soundpack_t*) {
        return true;
    }
    static const void* CLAP_ABI extension(const clap_preset_discovery_indexer_t*, const char*) {
        return nullptr;
    }
};

// Kinds of plug-in, which say nothing of a preset within one.
bool describesPlugin(std::string_view feature) {
    static constexpr std::string_view kKinds[] = {
        CLAP_PLUGIN_FEATURE_INSTRUMENT,  CLAP_PLUGIN_FEATURE_AUDIO_EFFECT,
        CLAP_PLUGIN_FEATURE_NOTE_EFFECT, CLAP_PLUGIN_FEATURE_NOTE_DETECTOR,
        CLAP_PLUGIN_FEATURE_ANALYZER,    CLAP_PLUGIN_FEATURE_MONO,
        CLAP_PLUGIN_FEATURE_STEREO,      CLAP_PLUGIN_FEATURE_SURROUND,
        CLAP_PLUGIN_FEATURE_AMBISONIC};
    return std::ranges::find(kKinds, feature) != std::end(kKinds);
}

// Takes what a provider says of one file, or of the plug-in itself.
class Receiver {
  public:
    // `group`: of a file's presets, before what the provider says of them.
    Receiver(const std::string& plugin, NativePreset base, PresetListing& out)
        : plugin_(plugin), base_(std::move(base)), out_(out) {
        clap_ = {this,      onError,    onBegin, onPlugin,  onSoundpack, onFlags,
                 onCreator, onDescribe, onTimes, onFeature, onExtra};
    }
    ~Receiver() { finish(); }
    Receiver(const Receiver&) = delete;
    Receiver& operator=(const Receiver&) = delete;
    const clap_preset_discovery_metadata_receiver_t* clap() const { return &clap_; }

  private:
    using Self = clap_preset_discovery_metadata_receiver_t;
    static Receiver& of(const Self* r) { return *static_cast<Receiver*>(r->receiver_data); }

    static void CLAP_ABI onError(const Self*, std::int32_t, const char*) {}
    static bool CLAP_ABI onBegin(const Self* r, const char* name, const char* key) {
        return of(r).begin(name ? name : "", key ? key : "");
    }
    static void CLAP_ABI onPlugin(const Self* r, const clap_universal_plugin_id_t* id) {
        if (!id || !id->id) return;
        of(r).named_ = true;
        // A provider may name the same plug-in's other formats too.
        if ((!id->abi || !std::strcmp(id->abi, "clap")) && of(r).plugin_ == id->id)
            of(r).ours_ = true;
    }
    static void CLAP_ABI onSoundpack(const Self*, const char*) {}
    static void CLAP_ABI onFlags(const Self* r, std::uint32_t flags) {
        if (of(r).preset_)
            of(r).preset_->factory = (flags & CLAP_PRESET_DISCOVERY_IS_FACTORY_CONTENT) != 0;
    }
    static void CLAP_ABI onCreator(const Self*, const char*) {}
    static void CLAP_ABI onDescribe(const Self*, const char*) {}
    static void CLAP_ABI onTimes(const Self*, clap_timestamp, clap_timestamp) {}
    static void CLAP_ABI onFeature(const Self* r, const char* feature) {
        auto& preset = of(r).preset_;
        if (preset && preset->group.empty() && feature && !describesPlugin(feature))
            preset->group = feature;
    }
    static void CLAP_ABI onExtra(const Self*, const char*, const char*) {}

    bool begin(std::string name, std::string key) {
        finish();
        if (out_.presets.size() >= kMaxPresets) {
            out_.truncated = true;
            return false;
        }
        preset_ = base_;
        if (!name.empty()) preset_->name = std::move(name);
        preset_->key = std::move(key);
        named_ = ours_ = false;
        return true;
    }
    // One that names no plug-in is for every one of the module.
    void finish() {
        if (preset_ && (ours_ || !named_) && !preset_->name.empty())
            out_.presets.push_back(std::move(*preset_));
        preset_.reset();
    }

    const std::string& plugin_;
    const NativePreset base_;
    PresetListing& out_;
    std::optional<NativePreset> preset_;
    bool named_ = false, ours_ = false;
    clap_preset_discovery_metadata_receiver_t clap_{};
};

class Provider {
  public:
    Provider(const clap_preset_discovery_factory_t& factory, const char* id) {
        indexer_ = {CLAP_VERSION_INIT,
                    product::kName.data(),  // literals, so they end with a NUL
                    product::kVendor.data(),  "",
                    product::kVersion.data(), &declared_,
                    Indexer::filetype,        Indexer::location,
                    Indexer::soundpack,       Indexer::extension};
        provider_ = factory.create(&factory, &indexer_, id);
        started_ = provider_ && provider_->init(provider_);
    }
    ~Provider() {
        if (provider_) provider_->destroy(provider_);
    }
    Provider(const Provider&) = delete;
    Provider& operator=(const Provider&) = delete;

    void read(const std::string& plugin, const std::function<bool()>& over, PresetListing& out) {
        if (!started_) return;
        for (const Location& place : declared_.locations) {
            const bool factory = (place.flags & CLAP_PRESET_DISCOVERY_IS_FACTORY_CONTENT) != 0;
            if (place.kind == CLAP_PRESET_DISCOVERY_LOCATION_PLUGIN) {
                describe(plugin, {.kind = NativePreset::Kind::ClapInternal, .factory = factory},
                         out);
                continue;
            }
            const fs::path root = platform::pathFromText(place.path);
            std::vector<fs::path> files;
            std::error_code ec;
            if (fs::is_regular_file(root, ec))
                files.push_back(root);
            else if (!filesBelow(root, kMaxPresetFiles, over, files))
                out.truncated = true;
            for (const fs::path& file : files) {
                if (file != root && !declared_.takes(file)) continue;
                if (over() || out.presets.size() >= kMaxPresets) {
                    out.truncated = true;
                    return;
                }
                describe(plugin,
                         {.kind = NativePreset::Kind::ClapFile,
                          .name = platform::pathText(file.stem()),
                          .group = file == root ? std::string() : groupBelow(file, root),
                          .factory = factory,
                          .location = platform::pathText(file)},
                         out);
            }
        }
    }

  private:
    void describe(const std::string& plugin, NativePreset base, PresetListing& out) {
        const bool file = base.kind == NativePreset::Kind::ClapFile;
        const std::string location = base.location;
        const Receiver receiver(plugin, std::move(base), out);
        (void)provider_->get_metadata(
            provider_,
            file ? CLAP_PRESET_DISCOVERY_LOCATION_FILE : CLAP_PRESET_DISCOVERY_LOCATION_PLUGIN,
            file ? location.c_str() : nullptr, receiver.clap());
    }

    Declared declared_;
    clap_preset_discovery_indexer_t indexer_{};
    const clap_preset_discovery_provider_t* provider_ = nullptr;
    bool started_ = false;
};

}  // namespace

Result<PresetListing> discoverPresets(const fs::path& module, const std::string& id,
                                      std::chrono::milliseconds budget) {
    const auto over = [until = std::chrono::steady_clock::now() + budget] {
        return std::chrono::steady_clock::now() >= until;
    };
    auto library = Library::open(module);
    if (!library) return std::move(library).error();
    const auto* factory = static_cast<const clap_preset_discovery_factory_t*>(
        (*library)->factory(CLAP_PRESET_DISCOVERY_FACTORY_ID));
    if (!factory)
        factory = static_cast<const clap_preset_discovery_factory_t*>(
            (*library)->factory(CLAP_PRESET_DISCOVERY_FACTORY_ID_COMPAT));
    PresetListing out;
    if (!factory) return out;
    const std::uint32_t count = factory->count(factory);
    for (std::uint32_t k = 0; k < count && !out.truncated; ++k) {
        const auto* described = factory->get_descriptor(factory, k);
        if (!described || !described->id) continue;
        Provider(*factory, described->id).read(id, over, out);
    }
    // Two providers may declare the same place, or one a folder inside another's.
    std::set<std::tuple<NativePreset::Kind, std::string, std::string>> seen;
    std::erase_if(out.presets, [&](const NativePreset& p) {
        return !seen.insert({p.kind, p.location, p.key}).second;
    });
    return out;
}

}  // namespace supple::host
