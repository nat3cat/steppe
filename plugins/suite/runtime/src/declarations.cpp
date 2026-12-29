// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
//
// What a script declares: its members as they are constructed, its factory
// patches, and the keys of both.
#include <algorithm>
#include <cmath>
#include <set>
#include <string>

#include "supple/base/ascii.h"
#include "supple/script.h"
#include "supple/script_code.h"
#include "supple/script_runtime.h"

namespace supple::script {

void NoteNames::add(int key, const char* name) {
    if (key < 0 || key > 127 || !name) return;
    std::string& kept = table_->name[static_cast<std::size_t>(key)];
    if (kept.empty()) kept = name;
}

Patches& Patches::add(const char* name) {
    builder_->add(name);
    return *this;
}
Patches& Patches::set(const Param& param, double physical) {
    builder_->set(param, physical);
    return *this;
}
Patches& Patches::set(const Param& param, const char* choiceKey) {
    builder_->set(param, choiceKey);
    return *this;
}
Patches& Patches::route(const char* route, double amount) {
    builder_->route(route, amount, "");
    return *this;
}
Patches& Patches::route(const char* route, double amount, const char* via) {
    builder_->route(route, amount, via ? via : "");
    return *this;
}
Patches& Patches::file(const AudioFile& file, const char* factoryFile) {
    builder_->file(&file, factoryFile ? factoryFile : "");
    return *this;
}
Patches& Patches::file(const Convolver& file, const char* factoryFile) {
    builder_->file(&file, factoryFile ? factoryFile : "");
    return *this;
}

namespace detail {

bool factoryFileName(std::string_view reference) {
    constexpr std::string_view prefix = "factory:";
    if (reference.size() <= prefix.size() || reference.size() > 128 ||
        reference.substr(0, prefix.size()) != prefix)
        return false;
    return reference.substr(prefix.size()).find_first_of(std::string_view("/\\:\0", 4)) ==
           std::string_view::npos;
}

std::string choiceKey(const ParamModel& param, size_t k) {
    if (k < param.choiceKeys.size()) return param.choiceKeys[k];
    return k < param.choices.size() ? ascii::labelKey(param.choices[k]) : std::string();
}

std::optional<size_t> findChoice(const ParamModel& param, std::string_view text) {
    for (size_t k = 0; k < param.choices.size(); ++k)
        if (param.choices[k] == text || choiceKey(param, k) == text) return k;
    return std::nullopt;
}

std::string factoryPatchProblems(const std::vector<ParamModel>& params,
                                 const std::vector<FactoryPatchModel>& patches) {
    std::set<std::string> names;
    for (const auto& patch : patches) {
        if (patch.name.empty() || patch.name.size() > 64 || !names.insert(patch.name).second)
            return "factory patch names must be unique, nonempty and at most 64 bytes";
        std::set<uint32_t> ids;
        for (const auto& [id, value] : patch.values) {
            auto p = std::find_if(params.begin(), params.end(),
                                  [id](const auto& m) { return m.id == id; });
            if (p == params.end() || p->output || !ids.insert(id).second || !std::isfinite(value) ||
                value < p->min || value > p->max ||
                (p->kind != ParamModel::Kind::Continuous && value != std::floor(value)))
                return "factory patch '" + patch.name +
                       "' sets an unknown, readonly, duplicate or invalid parameter value";
        }
    }
    return {};
}

}  // namespace detail

namespace detail {
namespace {
template <class T, class Spec>
T numbered(const Spec& spec, int index) {
    const std::string suffix = std::to_string(index + 1);
    const std::string name = std::string(spec.name ? spec.name : "") + " " + suffix;
    const std::string key = spec.key && *spec.key ? std::string(spec.key) + "_" + suffix : "";
    Spec element = spec;
    element.name = name.c_str();
    element.key = key.c_str();
    if constexpr (requires { spec.elementDefaults; })
        if (static_cast<size_t>(index) < spec.elementDefaults.size())
            element.def = spec.elementDefaults.begin()[index];
    return T(element);
}
}  // namespace
Param numberedParam(const ParamSpec& s, int i) { return numbered<Param>(s, i); }
Input numberedInput(const PortSpec& s, int i) { return numbered<Input>(s, i); }
Output numberedOutput(const PortSpec& s, int i) { return numbered<Output>(s, i); }
void resetMember(Param& p, double*) { ParamBinding::reset(p); }
void resetMember(Input& p, double*) {
    PortBinding::bindInput(p, nullptr, nullptr, 0, 0, 0);
    PortBinding::setSlot(p, -1);
}
void resetMember(Output& p, double* spare) {
    *spare = 0.0;
    PortBinding::bindOutput(p, nullptr, spare, 0, 1, 0);
    PortBinding::setSlot(p, -1);
    PortBinding::setLatency(p, 0);
}
}  // namespace detail

namespace detail {
namespace {
class GroupRegistrar final : public ParamRegistrar {
  public:
    GroupRegistrar(ParamRegistrar* outer, const GroupSpec& spec, int index)
        : outer_(outer), spec_(spec), index_(index) {}
    void declare(Param& param, const ParamSpec& spec) override {
        if (index_ < 0) return ParamBinding::reset(param);
        ParamSpec element = spec;
        if (static_cast<size_t>(index_) < spec.elementDefaults.size()) {
            element.def = spec.elementDefaults.begin()[index_];
            ParamBinding::setValue(param, element.def, false);
        }
        if (!outer_) return;
        const std::string number = std::to_string(index_ + 1);
        const std::string group = std::string(spec_.name) + " " + number;
        const std::string name = group + " " + spec.name;
        // Only what withKey() says: else the member's name makes the key, which
        // whoever collects these knows.
        std::string key;
        if (*spec.key)
            key = (*spec_.key ? spec_.key : ascii::labelKey(spec_.name)) + number + "." + spec.key;
        const std::string path = *spec.group ? group + "/" + spec.group : group;
        element.name = name.c_str();
        element.key = key.c_str();
        element.group = path.c_str();
        outer_->declare(param, element);
    }

  private:
    ParamRegistrar* outer_;
    GroupSpec spec_;
    int index_;
};
}  // namespace

GroupScope::GroupScope(const GroupSpec& spec, int index)
    : outer_(registrar()), own_(new GroupRegistrar(outer_, spec, index)) {
    setRegistrar(own_);
}
GroupScope::~GroupScope() {
    setRegistrar(outer_);
    delete own_;
}
}  // namespace detail

Param::Param(const ParamSpec& spec) {
    value_ = spec.def;
    min_ = spec.min;
    offAtMinimum_ = spec.offAtMinimum;
    if (auto* r = detail::registrar()) r->declare(*this, spec);
}

AudioFile::AudioFile(const FileSpec& spec) {
    if (auto* r = detail::registrar()) r->declareFile(this, spec);
}
Convolver::Convolver(const FileSpec& spec) {
    if (auto* r = detail::registrar()) r->declareFile(this, spec);
}
Source::Source(const SourceSpec& spec) {
    low_ = spec.bipolar ? -1.0 : 0.0;
    perVoice_ = spec.perVoice;
    if (auto* r = detail::registrar()) r->declareSource(*this, spec);
}

Param::Param(const Param& other) { *this = other; }

Input::Input(const PortSpec& spec) {
    if (auto* r = detail::registrar()) r->declarePort(this, spec);
}
Output::Output(const PortSpec& spec) {
    if (auto* r = detail::registrar()) r->declarePort(this, spec);
}

Param& Param::operator=(const Param& other) {
    value_ = other.value_;
    glide_ = other.glide_;
    glideFrames_ = other.glideFrames_;
    mod_ = other.mod_;
    modStride_ = other.modStride_;
    modChannels_ = other.modChannels_;
    changed_ = other.changed_;
    offAtMinimum_ = other.offAtMinimum_;
    min_ = other.min_;
    reported_ = other.reported_;
    slot_ = other.slot_;
    return *this;
}

double Param::gain() const {
    if (offAtMinimum_ && value_ <= min_) return 0.0;
    return value_ == 0.0 ? 1.0 : std::pow(10.0, value_ / 20.0);
}

}  // namespace supple::script
