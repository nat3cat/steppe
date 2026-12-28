// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
//
// A script compiled as C++ (a source export, a stock module), as a Code
// (supple/script_code.h): what runs it cannot tell it from one the script
// compiler made, and it describes the same plugin or module.
//
//   namespace supple::script::user {
//   #include "script/tilt.cpp"
//   }
//   using Tilt = supple::script::user::Tilt;
//   const NativeCode<Tilt> code([](const Tilt& t) {
//       return NamedMembers{{&t.tilt, "tilt"}, {&t.pivot, "pivot"}};
//   });
//
// The description comes from the script itself: Info from `info`, each
// Param's spec from its constructor, in declaration order. What C++ cannot
// see is a member's name, which a patch key is made from: the keys of
// parameters, files and sources come with the code, by member (what the
// script compiler worked out). A member without one there takes the key
// withKey() gives, or else its label's (labelKey). Shared members report
// where they are as they are constructed, as Params do. Scripts never see
// this header.
#pragma once

#include <algorithm>
#include <cctype>
#include <cstddef>
#include <limits>
#include <memory>
#include <optional>
#include <string>
#include <type_traits>
#include <utility>
#include <vector>

#include "supple/base/ascii.h"
#include "supple/script.h"
#include "supple/script_code.h"
#include "supple/script_runtime.h"

namespace supple::script::detail {

// A member of a script's struct and its patch key; for a row of them
// (Params<N>, Inputs<N>, Outputs<N>) the stem of its elements' keys.
class NamedMember {
  public:
    NamedMember(const void* member, const char* key) : first_(member), key_(key) {}
    template <class T, class Spec, int N>
    NamedMember(const Members<T, Spec, N>* row, const char* stem)
        : first_(&(*row)[0]), stride_(sizeof(T)), count_(N), key_(stem) {}

    // The key of this member, or of this element of the row; else empty.
    std::string keyOf(const void* member) const {
        const auto at =
            static_cast<const unsigned char*>(member) - static_cast<const unsigned char*>(first_);
        if (count_ == 0) return at == 0 ? key_ : std::string();
        if (at < 0 || at % stride_ != 0 || at / stride_ >= count_) return {};
        return key_ + '_' + std::to_string(at / stride_ + 1);
    }

  private:
    const void* first_;
    std::ptrdiff_t stride_ = 0, count_ = 0;
    std::string key_;
};
using NamedMembers = std::vector<NamedMember>;

// What a script compiled as C++ declares, collected while one instance is
// made.
namespace native {

struct FactoryCollector final : PatchBuilder {
    const std::vector<ParamModel>& params;
    const std::vector<const Param*>& members;
    std::vector<FactoryPatchModel>& patches;
    FactoryCollector(const std::vector<ParamModel>& p, const std::vector<const Param*>& m,
                     std::vector<FactoryPatchModel>& out)
        : params(p), members(m), patches(out) {}
    void add(const char* name) override { patches.push_back({name ? name : "", {}, {}, {}}); }
    size_t index(const Param& p) const {
        for (size_t i = 0; i < members.size(); ++i)
            if (members[i] == &p) return i;
        return members.size();
    }
    void set(const Param& param, double physical) override {
        if (patches.empty()) add("");
        const size_t i = index(param);
        patches.back().values.emplace_back(i < params.size() ? params[i].id : 0, physical);
    }
    void set(const Param& param, const char* key) override {
        const size_t i = index(param);
        double value = std::numeric_limits<double>::quiet_NaN();
        if (i < params.size() && params[i].kind == ParamModel::Kind::Choice && key)
            for (size_t j = 0; j < params[i].choices.size(); ++j)
                if (choiceKey(params[i], j) == key) value = static_cast<double>(j);
        set(param, value);
    }
    void route(const char* route, double amount, const char* via) override {
        if (patches.empty()) add("");
        patches.back().routes.push_back({route ? route : "", via ? via : "", amount});
    }
    void file(const void* member, const char* reference) override {
        if (patches.empty()) add("");
        uint32_t id = 0;
        for (size_t i = 0; i < fileMembers.size(); ++i)
            if (fileMembers[i] == member) id = fileModels[i].id;
        patches.back().files.emplace_back(id, reference ? reference : "");
    }
    std::vector<const void*> fileMembers;
    std::vector<FileModel> fileModels;
};

static_assert(static_cast<int>(FileSpec::Kind::Sampler) ==
              static_cast<int>(FileModel::Kind::Sampler));
static_assert(static_cast<int>(FileSpec::Kind::Impulse) ==
              static_cast<int>(FileModel::Kind::Impulse));
static_assert(static_cast<int>(SignalKind::Phase) == static_cast<int>(PortModel::Signal::Phase));

// What the script compiler makes of the same spec. The enums match
// script.h's, value for value.
static_assert(static_cast<int>(ParamSpec::Kind::Toggle) ==
              static_cast<int>(ParamModel::Kind::Toggle));
static_assert(static_cast<int>(Unit::Meters) == static_cast<int>(ParamModel::Unit::Meters));
static_assert(static_cast<int>(Unit::Bpm) == static_cast<int>(ParamModel::Unit::Bpm));
static_assert(static_cast<int>(Curve::Pow) == static_cast<int>(ParamModel::Curve::Pow));
inline ParamModel model(const ParamSpec& s) {
    ParamModel m;
    m.key = s.key;
    m.id = s.id;
    m.kind = static_cast<ParamModel::Kind>(s.kind);
    m.name = s.name;
    m.min = s.min;
    m.max = s.max;
    m.def = s.def;
    m.unit = static_cast<ParamModel::Unit>(s.unit);
    m.curve = static_cast<ParamModel::Curve>(s.curve);
    m.curveK = s.curveK;
    for (const char* c : s.choices) m.choices.emplace_back(c);
    for (const char* k : s.choiceKeys) m.choiceKeys.emplace_back(k);
    m.group = s.group;
    m.description = s.description;
    m.smoothingMs = s.smoothingMs;
    m.automatable = s.automatable;
    m.modulatable = s.modulatable;
    m.polyModulatable = s.polyModulatable;
    m.restarts = s.restart;
    m.offAtMinimum = s.offAtMinimum;
    m.output = s.output;
    m.bypass = s.bypass;
    m.hidden = s.hidden;
    for (const char* r : s.roles) m.roles.emplace_back(r);
    m.routeMin = s.routeMin;
    m.routeMax = s.routeMax;
    return m;
}

struct Collector final : ParamRegistrar {
    std::vector<const Param*> params;
    std::vector<ParamModel> models;
    std::vector<const void*> files;
    std::vector<FileModel> fileModels;
    std::vector<std::pair<const void*, int>> shared;
    void declareShared(void* member, int bytes) override { shared.emplace_back(member, bytes); }
    std::vector<const void*> ports;
    std::vector<PortModel> portModels;
    int inputs = 0, outputs = 0;
    void declarePort(void* member, const PortSpec& spec) override {
        const auto text = [](const char* s) { return std::string(s ? s : ""); };
        ports.push_back(member);
        PortModel m;
        m.key = text(spec.key);
        m.name = text(spec.name);
        m.description = text(spec.description);
        m.group = text(spec.group);
        m.signal = static_cast<PortModel::Signal>(spec.signal);
        m.output = spec.output;
        m.normal = spec.normalValue;
        m.index = spec.output ? outputs++ : inputs++;
        portModels.push_back(std::move(m));
    }
    int indexOf(const Param* param) const {
        const auto found = std::find(params.begin(), params.end(), param);
        return found == params.end() ? -1 : static_cast<int>(found - params.begin());
    }
    void declare(Param& param, const ParamSpec& spec) override {
        const int source = spec.prototype ? indexOf(spec.prototype) : -1;
        auto m = source < 0 ? model(spec)
                            : models[static_cast<size_t>(source)].repeated(spec.name, spec.key,
                                                                           spec.group, spec.def);
        m.id = spec.id;
        for (int c = 0; c < spec.conditionCount && c < ParamSpec::kConditions; ++c)
            m.activeWhen.push_back(condition(spec.conditions[c]));
        params.push_back(&param);
        models.push_back(std::move(m));
    }
    // A condition on a parameter declared above, its options as indices
    // (what the script compiler makes of it). One the definition must
    // refuse -- on no parameter so far, an option unknown -- names no
    // parameter or holds -1.
    ParamModel::Condition condition(const ParamSpec::Condition& c) const {
        using Kind = ParamSpec::Condition::Kind;
        ParamModel::Condition out;
        out.param = indexOf(c.param);
        if (out.param < 0) return out;
        const ParamModel& on = models[static_cast<size_t>(out.param)];
        if (c.kind == Kind::Above || c.kind == Kind::Below) {
            (c.kind == Kind::Above ? out.above : out.below) = c.bound;
            return out;
        }
        const bool unless = c.kind == Kind::Unless;
        const bool toggle = on.kind == ParamModel::Kind::Toggle;
        std::vector<bool> named(toggle ? 2 : on.choices.size(), false);
        if (toggle && c.options.size() == 0) named[1] = true;
        for (const char* option : c.options) {
            const auto k = findChoice(on, option);
            if (toggle || !k) {
                out.values.push_back(-1);
                return out;
            }
            named[*k] = true;
        }
        for (size_t k = 0; k < named.size(); ++k)
            if (named[k] != unless) out.values.push_back(static_cast<int>(k));
        return out;
    }
    std::vector<const void*> sources;
    std::vector<SourceModel> sourceModels;
    void declareSource(Source& source, const SourceSpec& spec) override {
        sources.push_back(&source);
        SourceModel m;
        m.key = spec.key;
        m.name = spec.name;
        m.description = spec.description;
        m.perVoice = spec.perVoice;
        m.bipolar = spec.bipolar;
        sourceModels.push_back(std::move(m));
    }
    void declareFile(void* member, const FileSpec& spec) override {
        files.push_back(member);
        FileModel m;
        m.key = spec.key;
        m.kind = static_cast<FileModel::Kind>(spec.kind);
        m.name = spec.name;
        m.description = spec.description;
        m.def = spec.def ? spec.def : "";
        fileModels.push_back(std::move(m));
    }
};
// Each description has the same member offset and key rules: the key
// withKey() gave, else the member's among `named`, else the label's.
template <class T, class Member, class Model>
void bindMembers(const T& object, const NamedMembers& named, const std::vector<Member>& members,
                 std::vector<Model>& models) {
    const auto* base = reinterpret_cast<const unsigned char*>(&object);
    for (size_t i = 0; i < members.size(); ++i) {
        const auto* member = members[i];
        auto& m = models[i];
        m.offset = static_cast<int>(reinterpret_cast<const unsigned char*>(member) - base);
        for (const NamedMember& n : named) {
            if (!m.key.empty()) break;
            m.key = n.keyOf(member);
        }
        if (m.key.empty()) m.key = ascii::labelKey(m.name);
        if constexpr (requires { m.id; }) {
            if (m.id == 0) m.id = keyId(m.key);
        }
    }
}
inline std::vector<SharedModel> sharedMembers(const void* object, const Collector& collector) {
    const auto* base = static_cast<const unsigned char*>(object);
    std::vector<SharedModel> result;
    result.reserve(collector.shared.size());
    for (const auto& [member, bytes] : collector.shared)
        result.push_back(SharedModel{
            {}, static_cast<int>(static_cast<const unsigned char*>(member) - base), bytes});
    return result;
}

inline InfoModel model(const Info& i) {
    InfoModel m;
    m.name = i.name;
    m.id = i.id;
    m.vendor = i.vendor;
    m.version = i.version;
    m.description = i.description;
    m.url = i.url;
    for (const char* f : i.features)
        if (f && *f) m.features.emplace_back(f);
    for (int w : i.channels)
        if (w > 0) m.channels.push_back(w);
    m.sidechain = i.sidechain;
    for (const char* o : i.outputs)
        if (o && *o) m.outputs.emplace_back(o);
    m.voices = i.voices;
    m.latency = i.latency;
    m.tail = i.tail;
    for (const char* key : i.retiredKeys) m.retiredKeys.emplace_back(key ? key : "");
    return m;
}
inline InfoModel model(const ModuleInfo& i) {
    const auto text = [](const char* s) { return std::string(s ? s : ""); };
    InfoModel m;
    m.name = text(i.name);
    m.id = text(i.id);
    m.vendor = text(i.vendor);
    m.version = text(i.version);
    m.description = text(i.description);
    m.url = text(i.url);
    for (const char* t : i.tags)
        if (t && *t) m.tags.emplace_back(t);
    m.width = i.width;
    m.height = i.height;
    return m;
}

// The hooks a struct has, by the signatures script.h gives them.
template <class T>
Hooks hooks() {
    Hooks h;
    if constexpr (requires(T& t) { t.prepare(); })
        h.prepare = [](void*, void* self) { static_cast<T*>(self)->prepare(); };
    if constexpr (requires(T& t) { t.update(); })
        h.update = [](void*, void* self) { static_cast<T*>(self)->update(); };
    if constexpr (requires(T& t, Canvas& g) { t.draw(g); })
        h.draw = [](void*, void* self, void* g) {
            static_cast<T*>(self)->draw(*static_cast<Canvas*>(g));
        };
    if constexpr (requires(T& t, Pointer& p) { t.pointer(p); })
        h.pointer = [](void*, void* self, void* p) {
            static_cast<T*>(self)->pointer(*static_cast<Pointer*>(p));
        };
    if constexpr (std::is_base_of_v<Module, T>) {
        if constexpr (requires(T& t) { t.process(0); })
            h.processFrames = [](void*, void* self, std::int64_t frames) {
                static_cast<T*>(self)->process(static_cast<int>(frames));
            };
        if constexpr (requires(T& t, Panel& p) { t.panel(p); })
            h.panel = [](void*, void* self, void* p) {
                static_cast<T*>(self)->panel(*static_cast<Panel*>(p));
            };
        return h;
    }
    if constexpr (requires(T& t, Block& b) { t.process(b); })
        h.process = [](void*, void* self, void* block) {
            static_cast<T*>(self)->process(*static_cast<Block*>(block));
        };
    if constexpr (requires(T& t, Editor& e) { t.editor(e); })
        h.editor = [](void*, void* self, void* e) {
            static_cast<T*>(self)->editor(*static_cast<Editor*>(e));
        };
    if constexpr (requires(T& t) { t.startVoice(0); })
        h.startVoice = [](void*, void* self, std::int64_t v) {
            static_cast<T*>(self)->startVoice(static_cast<int>(v));
        };
    if constexpr (requires(T& t) { t.startVoice(0, true); })
        h.startVoiceRetrigger = [](void*, void* self, std::int64_t v, std::int64_t retrigger) {
            static_cast<T*>(self)->startVoice(static_cast<int>(v), retrigger != 0);
        };
    if constexpr (requires(T& t) { t.releaseVoice(0); })
        h.releaseVoice = [](void*, void* self, std::int64_t v) {
            static_cast<T*>(self)->releaseVoice(static_cast<int>(v));
        };
    if constexpr (requires(T& t) { t.stopVoice(0); })
        h.stopVoice = [](void*, void* self, std::int64_t v) {
            static_cast<T*>(self)->stopVoice(static_cast<int>(v));
        };
    if constexpr (requires(T& t) { t.pedalChange(0, 0); })
        h.pedalChange = [](void*, void* self, std::int64_t number, std::int64_t value) {
            static_cast<T*>(self)->pedalChange(static_cast<int>(number), static_cast<int>(value));
        };
    if constexpr (requires(T& t, NoteNames& n) { t.noteNames(n); })
        h.noteNames = [](void*, void* self, void* n) {
            static_cast<T*>(self)->noteNames(*static_cast<NoteNames*>(n));
        };
    return h;
}

}  // namespace native

template <class T>
class NativeCode final : public Code {
  public:
    // What reset() copies back (copyAudioState): the members audio code can
    // change, by assignment. A stock build generates it from the script
    // compiler's Program::audioStateMembers(); without it, the whole struct.
    using AudioState = void (*)(T& dst, const T& src);
    using Names = NamedMembers (*)(const T&);
    // The ids of the parameters prepare() may read (Program::prepareReads()),
    // as a stock build generates them; without it, any of them.
    using PrepareReads = std::optional<std::vector<uint32_t>>;

    explicit NativeCode(Names names = nullptr, AudioState audioState = nullptr,
                        const PrepareReads& prepareReads = std::nullopt)
        : audioState_(audioState) {
        static_assert(std::is_base_of_v<Plugin, T> || std::is_base_of_v<Module, T>,
                      "a script's struct derives from Effect, Instrument or Module");
        about_.kind = std::is_base_of_v<Module, T>       ? PluginKind::Module
                      : std::is_base_of_v<Instrument, T> ? PluginKind::Instrument
                      : std::is_base_of_v<NoteEffect, T> ? PluginKind::NoteEffect
                                                         : PluginKind::Effect;
        about_.info = native::model(T::info);
        // One instance, made to watch its members declare themselves.
        native::Collector collector;
        auto probe = collectMembers<T>(collector);
        about_.params = std::move(collector.models);
        about_.files = std::move(collector.fileModels);
        about_.sources = std::move(collector.sourceModels);
        about_.ports = std::move(collector.portModels);
        const NamedMembers named = names ? names(*probe) : NamedMembers{};
        native::bindMembers(*probe, named, collector.params, about_.params);
        native::bindMembers(*probe, named, collector.files, about_.files);
        native::bindMembers(*probe, named, collector.sources, about_.sources);
        native::bindMembers(*probe, named, collector.ports, about_.ports);
        about_.shared = native::sharedMembers(probe.get(), collector);
        if (prepareReads) {
            prepareReads_.emplace();
            for (const ParamModel& p : about_.params)
                prepareReads_->push_back(std::find(prepareReads->begin(), prepareReads->end(),
                                                   p.id) != prepareReads->end());
        }
        if constexpr (requires(T& t, Patches& p) { t.factoryPatches(p); }) {
            native::FactoryCollector builder(about_.params, collector.params,
                                             about_.factoryPatches);
            builder.fileMembers = collector.files;
            builder.fileModels = about_.files;
            Patches patches(builder);
            probe->factoryPatches(patches);
        }
        if (about_.kind == PluginKind::Module) {
            if (about_.params.size() > 256)
                error_ = "script.module.param_limit: a module has at most 256 parameters";
            else if (collector.inputs > 32 || collector.outputs > 32)
                error_ = "script.module.port_limit: a module has at most 32 inputs and 32 outputs";
        }
        if (valid()) hooks_ = native::hooks<T>();
    }

    // A module past its limits can be read, but not made or run: create()
    // and every hook are null.
    bool valid() const { return error_.empty(); }
    const std::string& error() const { return error_; }

    void* create() const override { return valid() ? new T() : nullptr; }
    void destroy(void* self) const override { delete static_cast<T*>(self); }
    void copy(void* dst, const void* src) const override {
        *static_cast<T*>(dst) = *static_cast<const T*>(src);
    }
    // The runtime record and AudioState's members; the whole struct when
    // there is no AudioState (a handwritten NativeCode, an editable export:
    // a reset stays complete as their authors add members).
    void copyAudioState(void* dst, const void* src) const override {
        if (!audioState_) return copy(dst, src);
        if constexpr (std::is_base_of_v<Plugin, T>) {
            static_assert(sizeof(Effect) == sizeof(Plugin) &&
                              sizeof(Instrument) == sizeof(Plugin) &&
                              sizeof(NoteEffect) == sizeof(Plugin),
                          "the runtime bases hold only Plugin's record");
            T& to = *static_cast<T*>(dst);
            const T& from = *static_cast<const T*>(src);
            static_cast<Plugin&>(to) = static_cast<const Plugin&>(from);
            audioState_(to, from);
        }
    }

  private:
    AudioState audioState_ = nullptr;
    std::string error_;
};

}  // namespace supple::script::detail
