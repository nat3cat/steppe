// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "schema_parts.h"
#include "supple/model/schemas.h"

namespace supple::model {
Schema<CableEnd> cableEndSchema() {
    auto ex = json::Value::object({{"type", "string"}, {"pattern", std::string(kCableEndPattern)}});
    return Schema<CableEnd>(
        "cable end",
        [](const json::Value& v, CableEnd& out, schema::DecodeCtx& c, const std::string& p) {
            auto end = v.isString() ? CableEnd::parse(v.asString()) : std::nullopt;
            if (!end) {
                c.error("schema.cable_end", "expected \"<module>.<key>\"", p,
                        "e.g. \"mo_3.out\", \"mo_4.cutoff\" or \"fx_9.12\"");
                return false;
            }
            out = std::move(*end);
            return true;
        },
        [](const CableEnd& end) { return json::Value(end.str()); }, ex);
}

namespace {
// A module's knobs by key: numbers, choices' keys and toggles' bools.
Schema<json::Value> moduleParamsSchema() {
    auto spec = json::Value::object({{"type", "object"}});
    json::Value values = json::Value::object();
    values["type"] =
        json::Array{json::Value("number"), json::Value("string"), json::Value("boolean")};
    spec["additionalProperties"] = std::move(values);
    return {"module params",
            [](const json::Value& v, json::Value& out, schema::DecodeCtx& c, const std::string& p) {
                if (!v.isObject()) {
                    c.error("schema.type", "expected an object of parameter values", p);
                    return false;
                }
                for (const auto& m : v.asObject())
                    if (!(m.value.isNumber() && std::isfinite(m.value.asDouble())) &&
                        !m.value.isString() && !m.value.isBool()) {
                        c.error("schema.type", "a parameter is a number, a choice's key or a bool",
                                json::pointerJoin(p, m.key), "e.g. {\"cutoff\": 800}");
                        return false;
                    }
                out = v;
                return true;
            },
            [](const json::Value& v) { return v; }, spec};
}
}  // namespace

template <>
const Schema<Rack>& schemaOf<Rack>() {
    static const Schema<Rack> s = [] {
        const Rack d;
        ObjectBuilder<Rack> b = schema::object<Rack>("rack");
        b.field("track", &Rack::track, idSchema());
        b.field("name", &Rack::name, str());
        dflt(b, d.name);
        b.field("align", &Rack::align, schema::boolean());  // 2.30
        dflt(b, d.align);
        return b.build();
    }();
    return s;
}

template <>
const Schema<RackModule>& schemaOf<RackModule>() {
    static const Schema<RackModule> s = [] {
        const RackModule d;
        ObjectBuilder<RackModule> b = schema::object<RackModule>("module");
        b.field("rack", &RackModule::rack, idSchema());
        b.field("type", &RackModule::type, str());
        b.field("version", &RackModule::version, str());
        dflt(b, d.version);
        b.field("label", &RackModule::label, str());
        dflt(b, d.label);
        b.field("x", &RackModule::x, num().range(-kMaxRackCoordinate, kMaxRackCoordinate));
        dflt(b, d.x);
        b.field("y", &RackModule::y, num().range(-kMaxRackCoordinate, kMaxRackCoordinate));
        dflt(b, d.y);
        b.field("params", &RackModule::params, moduleParamsSchema());
        dflt(b, d.params);
        b.field("bypass", &RackModule::bypass, boolean());
        dflt(b, d.bypass);
        b.field("source", &RackModule::source, idSchema());
        b.field("source_off", &RackModule::sourceOff, boolean());
        dflt(b, d.sourceOff);
        b.field("source_sends", &RackModule::sourceSends, boolean());
        dflt(b, d.sourceSends);
        b.field("device", &RackModule::device, str());
        b.field("fx", &RackModule::fx, idSchema());
        b.field("learn", &RackModule::learn, schema::arrayOf(paramLearnSchema()));
        dflt(b, d.learn);
        return b.build();
    }();
    return s;
}

template <>
const Schema<Cable>& schemaOf<Cable>() {
    static const Schema<Cable> s = [] {
        const Cable d;
        ObjectBuilder<Cable> b = schema::object<Cable>("cable");
        b.field("from", &Cable::from, cableEndSchema());
        b.field("to", &Cable::to, cableEndSchema());
        b.field("amount", &Cable::amount, num());
        b.field("color", &Cable::color, str());
        dflt(b, d.color);
        return b.build();
    }();
    return s;
}

template <>
const Schema<Modulation>& schemaOf<Modulation>() {
    static const Schema<Modulation> s = [] {
        const Modulation d;
        auto source = schema::object<ModSource>("mod_source")
                          .field("module", &ModSource::module, idSchema())
                          .field("input", &ModSource::input, str().minLength(1))
                          .build();
        auto target = schema::object<EnvTarget>("env_target")
                          .field("object", &EnvTarget::object, idSchema())
                          .field("param", &EnvTarget::param, str().minLength(1))
                          .build();
        ObjectBuilder<Modulation> b = schema::object<Modulation>("modulation");
        b.field("source", &Modulation::source, source);
        b.field("target", &Modulation::target, target);
        b.field("depth", &Modulation::depth, num());
        b.field("enabled", &Modulation::enabled, boolean());
        dflt(b, d.enabled);
        b.field("lane", &Modulation::lane, boolean());
        dflt(b, d.lane);
        return b.build();
    }();
    return s;
}
}  // namespace supple::model
