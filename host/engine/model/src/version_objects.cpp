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

void dropUnusedStates(Session& s, const Session* before) {
    if (s.blobs.begin() == s.blobs.end()) return;
    std::set<std::string_view> used;
    for (const auto& fx : s.fx)
        if (fx.value->state) used.insert(*fx.value->state);
    const auto stays = [&](const auto& entry) {
        return used.contains(entry.first) || (before && !before->blobs.contains(entry.first));
    };
    if (std::all_of(s.blobs.begin(), s.blobs.end(), stays)) return;
    BlobStore kept;
    for (const auto& entry : s.blobs)
        if (stays(entry)) kept.put(entry.first, entry.second);
    s.blobs = std::move(kept);
}

void keepNamedStates(Version& step, const std::vector<Invocation>& calls, const Session& from) {
    std::set<std::string_view> lacking;
    for (const auto& [hash, blob] : from.blobs)
        if (!step.session->blobs.contains(hash)) lacking.insert(hash);
    if (lacking.empty()) return;
    std::set<std::string_view> named;
    const std::function<void(const json::Value&)> look = [&](const json::Value& v) {
        if (v.isString())
            if (const auto hash = lacking.find(v.asString()); hash != lacking.end())
                named.insert(*hash);
        if (v.isArray())
            for (const auto& x : v.asArray()) look(x);
        if (v.isObject())
            for (const auto& x : v.asObject()) look(x.value);
    };
    for (const Invocation& call : calls) look(call.args);
    if (named.empty()) return;
    Session s = *step.session;
    for (const auto hash : named) {
        const std::string key(hash);
        s.blobs.put(key, from.blobs.at(key));
    }
    step.session = std::make_shared<const Session>(std::move(s));
}

void takeNamedStates(Version& step, const Version& folded) {
    keepNamedStates(step, folded.txn.invocations, *folded.session);
    keepNamedStates(step, step.txn.invocations, *folded.session);
}

EntryInfo entryInfo(const Session& s, Id id) {
    if (id.kind == Kind::Project) return {true, s.version};
    EntryInfo out;
    withCollection(s, id.kind, [&](const auto& map) {
        if (const auto* e = map.entry(id)) out = {true, e->rev};
    });
    return out;
}

json::Value objectJson(const Session& s, Id id) {
    if (id.kind == Kind::Project) return toJson(*s.project);
    json::Value out;
    withCollection(s, id.kind, [&](const auto& map) {
        if (const auto* object = map.find(id)) out = toJson(*object);
    });
    return out;
}

namespace {

// The JSON Schema of an object's encoding: it marks the ID fields.
template <class T>
const json::Value& schemaFor() {
    static const json::Value schema = schemaOf<T>().jsonSchema();
    return schema;
}

}  // namespace

Status putObject(EditTxn& txn, Id id, const json::Value& object) {
    if (id.kind == Kind::Project) {
        auto project = schemaOf<Project>().decode(object);
        if (!project) return std::move(project).error();
        txn.setProject(std::move(*project));
        return okStatus();
    }
    Status out = okStatus();
    withCollection(txn.preview(), id.kind, [&]<class T>(const IdMap<T>&) {
        auto decoded = schemaOf<T>().decode(object);
        if (decoded)
            txn.modify<T>(id, [&](T& to) { to = std::move(*decoded); });
        else
            out = std::move(decoded).error();
    });
    return out;
}

void removeObject(EditTxn& txn, Id id) {
    withCollection(txn.preview(), id.kind, [&]<class T>(const IdMap<T>&) { txn.remove<T>(id); });
}

Status amend(Version& made, const std::function<Status(EditTxn&)>& change) {
    EditTxn txn(*made.session, made.id);
    SUPPLE_TRY(change(txn));
    made.changes = coalesce(made.changes, txn.changes());
    auto session = txn.commit();
    if (!session) return std::move(session).error();
    made.session = std::make_shared<const Session>(std::move(*session));
    return okStatus();
}

bool structural(const std::string& field) {
    return field == "masters" || field == "children" || field == "chain" ||
           field == "input_chain" || field == "takes" || field == "items";
}

json::Value listWith(const json::Value* here, const json::Value* was, const json::Value* now) {
    const auto rows = [](const json::Value* list) {
        return list && list->isArray() ? list->asArray() : json::Array{};
    };
    const auto before = rows(was), after = rows(now);
    auto out = rows(here);
    const auto has = [](const auto& list, const json::Value& row) {
        return std::ranges::find(list, row) != list.end();
    };
    if (out == before) return json::Value(after);  // in its order too
    std::erase_if(out, [&](const auto& row) { return has(before, row) && !has(after, row); });
    std::size_t end = after.size();  // from here on all is new
    while (end > 0 && !has(before, after[end - 1])) --end;
    for (std::size_t i = 0; i < after.size(); ++i) {
        if (has(before, after[i]) || has(out, after[i])) continue;
        auto at = out.end();
        if (i < end) at = i == 0 ? out.begin() : std::ranges::find(out, after[i - 1]);
        if (i > 0 && at != out.end()) ++at;
        out.insert(at, after[i]);
    }
    return json::Value(std::move(out));
}

bool chosenWhereMade(const std::string& field) {
    return field == "name" || field == "color" || field == "x" || field == "y";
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

bool names(const json::Value& args, const std::string& id) {
    if (args.isString()) return args.asString() == id;
    if (args.isArray())
        return std::ranges::any_of(args.asArray(), [&](const auto& v) { return names(v, id); });
    if (!args.isObject()) return false;
    return std::ranges::any_of(args.asObject(), [&](const auto& member) {
        return member.key == id || names(member.value, id);
    });
}

std::set<Id> idsIn(const json::Value& args) {
    std::set<Id> out;
    const auto add = [&](const std::string& text) {
        if (const auto id = Id::parse(std::string_view(text).substr(0, text.find('.'))))
            out.insert(*id);
    };
    const std::function<void(const json::Value&)> look = [&](const json::Value& v) {
        if (v.isString()) add(v.asString());
        if (v.isArray())
            for (const auto& x : v.asArray()) look(x);
        if (v.isObject())
            for (const auto& x : v.asObject()) {
                add(x.key);
                look(x.value);
            }
    };
    look(args);
    return out;
}

Id lackedBy(std::uint64_t id, std::size_t nth, Kind kind) {
    return absent(kind, static_cast<std::uint32_t>(2 + (id * 64 + nth) % (INT32_MAX - 1)));
}

Id named(Id id, const std::map<Id, Id>& names) {
    const auto found = names.find(id);
    return found == names.end() ? id : found->second;
}

std::map<Id, Id> compose(const std::map<Id, Id>& inner, const std::map<Id, Id>& outer) {
    std::map<Id, Id> out;
    std::set<Id> given;
    for (const auto& [a, b] : inner) {
        const auto c = outer.find(b);
        out.emplace(a, c == outer.end() ? b : c->second);
        given.insert(b);
    }
    // What `inner` gives to another is not the name of an object that it leaves as it is: that
    // would make two of what `outer` calls it.
    for (const auto& [b, c] : outer)
        if (!inner.count(b) && !given.contains(b)) out.emplace(b, c);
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
    if (id.kind == Kind::Project) return remapIds(toJson(*s.project), schemaFor<Project>(), remap);
    json::Value out;
    withCollection(s, id.kind, [&]<class T>(const IdMap<T>& map) {
        if (const T* object = map.find(id)) out = remapIds(toJson(*object), schemaFor<T>(), remap);
    });
    return out;
}

std::vector<Invocation::Edit> editsOf(const std::map<std::uint64_t, Version>& versions,
                                      const Version& step) {
    std::vector<Invocation::Edit> out;
    for (const Invocation& i : step.txn.invocations)
        if (i.edit) out.push_back(*i.edit);
    const auto& calls = step.txn.invocations;
    if (out.empty() || !calls.front().edit) {
        out.clear();
        if (step.squashedSteps) return out;
        // Older builds say only which step it ran again, itself perhaps one that did.
        const auto source = versions.find(step.replayOf);
        if (step.replayOf && step.replayOf < step.id && source != versions.end())
            return editsOf(versions, source->second);
        return {{step.replayOf ? step.replayOf : step.id, step.created.size()}};
    }
    std::uint64_t created = 0;
    for (const auto& edit : out) created += std::min<std::uint64_t>(edit.created, 1u << 30);
    if (created != step.created.size()) out.clear();
    return out;
}

void nameEdits(const std::map<std::uint64_t, Version>& versions, const Version& step,
               std::vector<Invocation>& invocations) {
    if (invocations.empty() || invocations.front().edit) return;
    // One that stands for several has them on its invocations, or they are not known.
    if (const auto edits = editsOf(versions, step); edits.size() == 1)
        invocations.front().edit = edits.front();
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
