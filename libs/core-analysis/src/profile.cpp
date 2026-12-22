// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
//
// A target profile: what a sound should measure, and how far one is from it.
#include <cmath>
#include <limits>

#include "descriptors.h"
#include "ltas.h"
#include "report_json.h"
#include "supple/base/closest.h"

namespace supple::analysis {

namespace {

// A mean by weight that no weight, however large or small, can overflow.
class WeightedMean {
  public:
    void add(double value, double weight) {
        if (weight == 0) return;
        if (weight > scale_) {
            weights_ *= scale_ / weight;
            scale_ = weight;
        }
        const double scaled = weight / scale_;
        const double next = weights_ + scaled;
        mean_ = mean_ * (weights_ / next) + value * (scaled / next);
        weights_ = next;
    }
    double value() const { return mean_; }

  private:
    double mean_ = 0.0, weights_ = 0.0, scale_ = 0.0;
};

// What one entry of "targets" asks for: a value and a tolerance, or a range.
struct Target {
    double weight = 1.0;
    std::optional<double> value, low, high;
    double tolerance = 0.0;

    // 0 is what was asked for and 1 the edge of the tolerance; outside a
    // range, how many of its widths away.
    double distance(double measured) const {
        if (value) return std::fabs(measured - *value) / tolerance;
        const double lo = low.value_or(-1e300), hi = high.value_or(1e300);
        const double span = hi - lo < 1e299 && hi > lo ? hi - lo : 1.0;
        return measured < lo ? (lo - measured) / span : measured > hi ? (measured - hi) / span : 0;
    }
    bool passes(double distance) const { return distance <= (value ? 1.0 : 0.0); }
};

// A member that is a finite number; nothing when it is missing or is not one.
std::optional<double> number(const json::Value& t, const char* member) {
    const json::Value* v = t.find(member);
    if (!v || !v->isNumber() || !std::isfinite(v->asDouble())) return {};
    return v->asDouble();
}

Result<Target> readTarget(const json::Value& t, const std::string& path) {
    if (!t.isObject()) return Error("analysis.profile", "a target is an object", path);
    Target out;
    if (t.find("weight")) {
        const auto weight = number(t, "weight");
        if (!weight || *weight <= 0.0)
            return Error("analysis.profile.weight", "weight must be a positive number",
                         path + "/weight");
        out.weight = *weight;
    }
    if (t.find("target")) {
        out.value = number(t, "target");
        out.tolerance = number(t, "tolerance").value_or(0.0);
        if (!out.value || out.tolerance <= 0.0)
            return Error("analysis.profile", "target needs a number and a positive tolerance", path,
                         R"(e.g. {"target": 1200, "tolerance": 150})");
        return out;
    }
    if (!t.find("min") && !t.find("max"))
        return Error("analysis.profile", "a target has target+tolerance or min/max", path);
    out.low = number(t, "min");
    out.high = number(t, "max");
    if ((t.find("min") && !out.low) || (t.find("max") && !out.high) ||
        (out.low && out.high && *out.low > *out.high))
        return Error("analysis.profile.range", "min and max must be ordered numbers", path);
    return out;
}

Result<const Descriptor*> readKey(const std::string& key, const std::string& path) {
    if (const Descriptor* d = findDescriptor(key)) return d;
    std::vector<std::string_view> keys;
    for (const Descriptor& d : descriptors()) keys.push_back(d.key);
    const std::string best = closestMatch(key, keys);
    return Error("analysis.profile.key", "unknown report key \"" + key + "\"", path,
                 best.empty() ? "keys are dotted report paths, e.g. spectral.centroid_hz.median"
                              : "did you mean \"" + best + "\"?");
}

Result<std::array<double, kThirdOctaves>> readLtas(const json::Value& ltas) {
    if (!ltas.isArray() || ltas.size() != static_cast<std::size_t>(kThirdOctaves))
        return Error("analysis.profile", "ltas holds 31 relative band levels (dB)", "/ltas");
    std::array<double, kThirdOctaves> levels{};
    for (std::size_t i = 0; i < levels.size(); ++i) {
        const json::Value& v = ltas.at(i);
        if (!v.isNumber() || !std::isfinite(v.asDouble()))
            return Error("analysis.profile.ltas", "LTAS levels must be numbers",
                         "/ltas/" + std::to_string(i));
        levels[i] = v.asDouble();
    }
    return levels;
}

}  // namespace

Result<ProfileResult> evaluate(const Report& report, const json::Value& profile) {
    if (!profile.isObject()) return Error("analysis.profile", "a profile is an object", "");
    if (const auto* s = profile.find("schema");
        !s || !s->isString() || s->asString() != "supple.analysis-profile/1.0")
        return Error("analysis.profile.schema",
                     "profile schema must be supple.analysis-profile/1.0", "/schema");
    ProfileResult r;
    r.pass = true;
    WeightedMean loss;
    const auto add = [&](TargetResult t) {
        r.pass = r.pass && t.pass;
        loss.add(t.distance, t.weight);
        r.targets.push_back(std::move(t));
    };
    if (const auto* targets = profile.find("targets")) {
        if (!targets->isObject())
            return Error("analysis.profile", "targets must be an object", "/targets");
        for (const auto& m : targets->asObject()) {
            const std::string path = "/targets/" + m.key;
            const auto descriptor = readKey(m.key, path);
            if (!descriptor) return descriptor.error();
            const auto target = readTarget(m.value, path);
            if (!target) return target.error();
            TargetResult t;
            t.key = m.key;
            t.weight = target->weight;
            // Audio without it (the f0 of a drum loop) is far off, not exempt.
            t.distance = 10.0;
            if (const double v = (*descriptor)->value(report); std::isfinite(v)) {
                t.value = v;
                t.distance = target->distance(v);
                t.pass = target->passes(t.distance);
            }
            add(std::move(t));
        }
    }
    if (const auto* ltas = profile.find("ltas")) {
        const auto want = readLtas(*ltas);
        if (!want) return want.error();
        if (!report.spectral)
            return Error("analysis.profile", "the report has no spectral section", "/ltas");
        TargetResult t;
        t.key = "ltas";
        t.value = ltasRms(*want, report.spectral->ltasDb, nullptr);
        t.distance = *t.value / 3.0;  // 3 dB RMS = one tolerance
        t.pass = t.distance <= 1.0;
        add(std::move(t));
    }
    r.loss = loss.value();
    return r;
}

json::Value toJson(const ProfileResult& r) {
    json::Value out = json::Value::object();
    json::Value& targets = out["targets"] = json::Value::array();
    for (const TargetResult& t : r.targets)
        targets.push_back(
            json::Value::object({{"key", t.key},
                                 {"value", t.value ? rounded(*t.value, 3) : json::Value()},
                                 {"pass", t.pass},
                                 {"distance", rounded(t.distance, 3)}}));
    out["loss"] = rounded(r.loss, 3);
    out["pass"] = r.pass;
    return out;
}

}  // namespace supple::analysis
