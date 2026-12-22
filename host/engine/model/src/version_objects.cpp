// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "supple/model/versions.h"

#include "version_objects.h"

#include <algorithm>
#include <functional>
#include <optional>
#include <set>
#include "supple/model/schemas.h"

namespace supple::model {

bool sameMediaFile(const MediaSource& a, const MediaSource& b) {
    return a.path == b.path && a.format == b.format && a.sampleRate == b.sampleRate &&
           a.channels == b.channels && a.frames == b.frames;
}

std::vector<Change> coalesce(const std::vector<Change>& a, const std::vector<Change>& b) {
    std::map<Id, Change::Op> m;
    for (const auto& list : {std::cref(a), std::cref(b)})
        for (const Change& c : list.get()) {
            auto it = m.find(c.id);
            if (it == m.end()) {
                m.emplace(c.id, c.op);
            } else if (it->second == Change::Op::Add && c.op == Change::Op::Remove) {
                m.erase(it);
            } else if (it->second != Change::Op::Add) {
                it->second = c.op;
            }
        }
    std::vector<Change> out;
    for (const auto& [id, op] : m) out.push_back({op, id});
    return out;
}

namespace {

template <class T>
EntryInfo info(const IdMap<T>& m, Id id) {
    const auto* e = m.entry(id);
    return e ? EntryInfo{true, e->rev} : EntryInfo{};
}
}  // namespace

EntryInfo entryInfo(const Session& s, Id id) {
    switch (id.kind) {
        case Kind::Project:
            return {true, s.version};
        case Kind::Track:
            return info(s.tracks, id);
        case Kind::Item:
            return info(s.items, id);
        case Kind::Take:
            return info(s.takes, id);
        case Kind::Media:
            return info(s.media, id);
        case Kind::Midi:
            return info(s.midi, id);
        case Kind::Fx:
            return info(s.fx, id);
        case Kind::Route:
            return info(s.routes, id);
        case Kind::Envelope:
            return info(s.envelopes, id);
        case Kind::AutoItem:
            return info(s.autoItems, id);
        case Kind::Marker:
            return info(s.markers, id);
        case Kind::Region:
            return info(s.regions, id);
        case Kind::Group:
            return info(s.groups, id);
        case Kind::TempoPoint:
            return info(s.tempo, id);
        case Kind::Meter:
            return info(s.meters, id);
        case Kind::Rack:
            return info(s.racks, id);
        case Kind::Module:
            return info(s.modules, id);
        case Kind::Cable:
            return info(s.cables, id);
        case Kind::Modulation:
            return info(s.modulations, id);
        case Kind::Context:
            return info(s.context, id);
        case Kind::Scene:
            return info(s.scenes, id);
        case Kind::Clip:
            return info(s.clips, id);
        // Kinds with no Session collection. No `default`: a new kind must be
        // placed here or above, or the build fails (-Wswitch).
        case Kind::Lane:
        case Kind::RenderJob:
            return {};
    }
    return {};
}

json::Value objectJson(const Session& s, Id id) {
    auto enc = [&](const auto& map) -> json::Value {
        const auto* v = map.find(id);
        return v ? toJson(*v) : json::Value();
    };
    switch (id.kind) {
        case Kind::Project:
            return toJson(*s.project);
        case Kind::Track:
            return enc(s.tracks);
        case Kind::Item:
            return enc(s.items);
        case Kind::Take:
            return enc(s.takes);
        case Kind::Media:
            return enc(s.media);
        case Kind::Midi:
            return enc(s.midi);
        case Kind::Fx:
            return enc(s.fx);
        case Kind::Route:
            return enc(s.routes);
        case Kind::Envelope:
            return enc(s.envelopes);
        case Kind::AutoItem:
            return enc(s.autoItems);
        case Kind::Marker:
            return enc(s.markers);
        case Kind::Region:
            return enc(s.regions);
        case Kind::Group:
            return enc(s.groups);
        case Kind::TempoPoint:
            return enc(s.tempo);
        case Kind::Meter:
            return enc(s.meters);
        case Kind::Rack:
            return enc(s.racks);
        case Kind::Module:
            return enc(s.modules);
        case Kind::Cable:
            return enc(s.cables);
        case Kind::Modulation:
            return enc(s.modulations);
        case Kind::Context:
            return enc(s.context);
        case Kind::Scene:
            return enc(s.scenes);
        case Kind::Clip:
            return enc(s.clips);
        case Kind::Lane:
        case Kind::RenderJob:
            return {};
    }
    return {};
}

namespace {

// The JSON Schema of an object's encoding: it marks the ID fields.
template <class T>
const json::Value& schemaFor(const IdMap<T>&) {
    static const json::Value schema = schemaOf<T>().jsonSchema();
    return schema;
}
const json::Value* objectSchema(const Session& s, Id id) {
    switch (id.kind) {
        case Kind::Project: {
            static const json::Value schema = schemaOf<Project>().jsonSchema();
            return &schema;
        }
        case Kind::Track:
            return &schemaFor(s.tracks);
        case Kind::Item:
            return &schemaFor(s.items);
        case Kind::Take:
            return &schemaFor(s.takes);
        case Kind::Media:
            return &schemaFor(s.media);
        case Kind::Midi:
            return &schemaFor(s.midi);
        case Kind::Fx:
            return &schemaFor(s.fx);
        case Kind::Route:
            return &schemaFor(s.routes);
        case Kind::Envelope:
            return &schemaFor(s.envelopes);
        case Kind::AutoItem:
            return &schemaFor(s.autoItems);
        case Kind::Marker:
            return &schemaFor(s.markers);
        case Kind::Region:
            return &schemaFor(s.regions);
        case Kind::Group:
            return &schemaFor(s.groups);
        case Kind::TempoPoint:
            return &schemaFor(s.tempo);
        case Kind::Meter:
            return &schemaFor(s.meters);
        case Kind::Rack:
            return &schemaFor(s.racks);
        case Kind::Module:
            return &schemaFor(s.modules);
        case Kind::Cable:
            return &schemaFor(s.cables);
        case Kind::Modulation:
            return &schemaFor(s.modulations);
        case Kind::Context:
            return &schemaFor(s.context);
        case Kind::Scene:
            return &schemaFor(s.scenes);
        case Kind::Clip:
            return &schemaFor(s.clips);
        case Kind::Lane:
        case Kind::RenderJob:
            return nullptr;
    }
    return nullptr;
}

}  // namespace

bool structural(const std::string& field) {
    return field == "masters" || field == "children" || field == "chain" ||
           field == "input_chain" || field == "takes" || field == "items";
}

std::set<std::string> changedFields(const json::Value& a, const json::Value& b) {
    std::set<std::string> out;
    std::set<std::string> keys;
    if (a.isObject())
        for (const auto& m : a.asObject()) keys.insert(m.key);
    if (b.isObject())
        for (const auto& m : b.asObject()) keys.insert(m.key);
    for (const auto& k : keys) {
        const json::Value* x = a.isObject() ? a.find(k) : nullptr;
        const json::Value* y = b.isObject() ? b.find(k) : nullptr;
        if ((!x) != (!y) || (x && y && !(*x == *y))) out.insert(k);
    }
    return out;
}

std::set<std::string> changedFields(const Session& before, const Session& after, Id id) {
    return changedFields(objectJson(before, id), objectJson(after, id));
}

namespace {

// "^tr_[0-9]+$" (one kind) or "^[a-z]{2}_[0-9]+$" (any kind).
bool idPattern(const json::Value* schema, const char* key) {
    const json::Value* p = schema && schema->isObject() ? schema->find(key) : nullptr;
    if (!p || !p->isString()) return false;
    const std::string& s = p->asString();
    constexpr std::string_view kTail = "_[0-9]+$";
    return s.size() > kTail.size() + 1 && s.front() == '^' &&
           std::string_view(s).substr(s.size() - kTail.size()) == kTail;
}

std::string remapped(const std::string& text, const std::map<Id, Id>& remap) {
    if (auto id = Id::parse(text))
        if (auto it = remap.find(*id); it != remap.end()) return it->second.str();
    return text;
}

// `inner` (A's IDs -> B's) followed by `outer` (B's IDs -> C's): A's IDs -> C's.
// An ID that `inner` keeps names the same object on B.
}  // namespace

std::map<Id, Id> compose(const std::map<Id, Id>& inner, const std::map<Id, Id>& outer) {
    std::map<Id, Id> out;
    for (const auto& [a, b] : inner) {
        const auto c = outer.find(b);
        out.emplace(a, c == outer.end() ? b : c->second);
    }
    for (const auto& [b, c] : outer)
        if (!inner.count(b)) out.emplace(b, c);
    return out;
}

namespace {

bool typeMatches(const json::Value& v, const json::Value& schema) {
    const json::Value* t = schema.find("type");
    if (!t || !t->isString()) return true;
    const std::string& s = t->asString();
    return (s == "string" && v.isString()) || (s == "object" && v.isObject()) ||
           (s == "array" && v.isArray()) || (s == "number" && v.isNumber()) ||
           (s == "integer" && v.isNumber()) || (s == "boolean" && v.isBool()) ||
           (s == "null" && v.isNull());
}

// A oneOf/anyOf alternative applies when its tag constants match (tagged
// variants) and its type matches.
bool alternativeMatches(const json::Value& v, const json::Value& alt) {
    if (!alt.isObject() || !typeMatches(v, alt)) return false;
    if (const json::Value* props = alt.find("properties");
        props && props->isObject() && v.isObject())
        for (const auto& p : props->asObject())
            if (const json::Value* c = p.value.isObject() ? p.value.find("const") : nullptr) {
                const json::Value* x = v.find(p.key);
                if (!x || !(*x == *c)) return false;
            }
    return true;
}

using Defs = std::map<std::string, const json::Value*>;

json::Value remapWalk(const json::Value& v, const json::Value* schema, Defs defs,
                      const std::map<Id, Id>& remap, int depth) {
    if (!schema || !schema->isObject() || depth > 64) return v;
    if (const json::Value* d = schema->find("$defs"); d && d->isObject())
        for (const auto& m : d->asObject()) defs[m.key] = &m.value;
    if (const json::Value* ref = schema->find("$ref"); ref && ref->isString()) {
        constexpr std::string_view kPrefix = "#/$defs/";
        const std::string& r = ref->asString();
        if (r.rfind(kPrefix, 0) == 0)
            if (auto it = defs.find(r.substr(kPrefix.size())); it != defs.end())
                return remapWalk(v, it->second, defs, remap, depth + 1);
        return v;
    }
    for (const char* k : {"oneOf", "anyOf"})
        if (const json::Value* alts = schema->find(k); alts && alts->isArray()) {
            for (const auto& alt : alts->asArray())
                if (alternativeMatches(v, alt)) return remapWalk(v, &alt, defs, remap, depth + 1);
            return v;
        }
    if (v.isString()) {
        if (const json::Value* p = schema->find("pattern");
            p && p->isString() &&
            (p->asString() == kCableEndPattern ||
             p->asString() == "^mo_[0-9]+\\.[a-z][a-z0-9_]*$" ||
             p->asString() == "^(mo|fx)_[0-9]+\\.[a-z][a-z0-9_]*$")) {
            const std::string& text = v.asString();
            const auto dot = text.find('.');
            if (dot == std::string::npos) return v;
            return json::Value(remapped(text.substr(0, dot), remap) + text.substr(dot));
        }
        return idPattern(schema, "pattern") ? json::Value(remapped(v.asString(), remap)) : v;
    }
    if (v.isArray()) {
        const json::Value* items = schema->find("items");
        json::Value out = json::Value::array();
        for (const auto& x : v.asArray())
            out.push_back(remapWalk(x, items, defs, remap, depth + 1));
        return out;
    }
    if (v.isObject()) {
        const json::Value* props = schema->find("properties");
        const json::Value* extra = schema->find("additionalProperties");
        const bool idKeys = idPattern(schema->find("propertyNames"), "pattern");
        json::Value out = json::Value::object();
        for (const auto& m : v.asObject()) {
            const json::Value* sub = props && props->isObject() ? props->find(m.key) : nullptr;
            if (!sub) sub = extra;
            out[idKeys ? remapped(m.key, remap) : m.key] =
                remapWalk(m.value, sub, defs, remap, depth + 1);
        }
        return out;
    }
    return v;
}

}  // namespace

json::Value remapIds(const json::Value& args, const json::Value& schema,
                     const std::map<Id, Id>& remap) {
    if (remap.empty()) return args;
    return remapWalk(args, &schema, {}, remap, 0);
}

json::Value withTargetIds(const Session& s, Id id, const std::map<Id, Id>& remap) {
    const json::Value* schema = objectSchema(s, id);
    json::Value object = objectJson(s, id);
    return schema ? remapIds(object, *schema, remap) : object;
}

std::set<std::uint64_t> reachableFrom(const std::map<std::uint64_t, Version>& versions,
                                      std::vector<std::uint64_t> from) {
    std::set<std::uint64_t> reached;
    while (!from.empty()) {
        const std::uint64_t id = from.back();
        from.pop_back();
        if (!reached.insert(id).second) continue;
        if (const auto it = versions.find(id); it != versions.end())
            from.insert(from.end(), it->second.parents.begin(), it->second.parents.end());
    }
    return reached;
}
}  // namespace supple::model
