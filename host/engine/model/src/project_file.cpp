// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "supple/model/project_file.h"

#include <algorithm>
#include <charconv>
#include <iterator>
#include <map>
#include <new>
#include <set>

#include "migration.h"
#include "project_codec.h"
#include "supple/base/sha256.h"
#include "supple/model/freeze.h"
#include "supple/model/schemas.h"
#include "version_objects.h"

namespace supple::model {

namespace {

constexpr std::string_view kSection = "branches";

void diffAt(const std::string& path, const json::Value* main, const json::Value* doc, int depth,
            json::Value& set, json::Value& remove) {
    if (!doc) {
        remove.push_back(path);
        return;
    }
    if (main && *main == *doc) return;
    if (!main || depth == 0 || !main->isObject() || !doc->isObject()) {
        set[path] = *doc;
        return;
    }
    for (const auto& m : main->asObject())
        diffAt(json::pointerJoin(path, m.key), &m.value, doc->find(m.key), depth - 1, set, remove);
    for (const auto& m : doc->asObject())
        if (!main->find(m.key))
            diffAt(json::pointerJoin(path, m.key), nullptr, &m.value, depth - 1, set, remove);
}

// The objects in which `doc` differs from `main`: {set: {pointer: value},
// remove: [pointer]}, each member omitted when empty.
json::Value stateDelta(const json::Value& main, const json::Value& doc) {
    json::Value set = json::Value::object(), remove = json::Value::array();
    for (const auto& m : main.asObject())
        if (m.key != "schema")
            diffAt(json::pointerJoin("", m.key), &m.value, doc.find(m.key), objectDepth(m.key), set,
                   remove);
    for (const auto& m : doc.asObject())
        if (m.key != "schema" && !main.find(m.key))
            diffAt(json::pointerJoin("", m.key), nullptr, &m.value, objectDepth(m.key), set,
                   remove);
    json::Value out = json::Value::object();
    if (set.size()) out["set"] = std::move(set);
    if (remove.size()) out["remove"] = std::move(remove);
    return out;
}

Result<detail::ProjectReader> applyDelta(const json::Value& main, const Session& raw,
                                         const json::Value& delta, const std::string& path) {
    auto bad = [&](std::string message, std::string where) {
        return Error("history.saved", std::move(message), path + where,
                     "the branches section is damaged; main still opens without it");
    };
    if (!delta.isObject()) return bad("expected a state object", "");
    for (const auto& m : delta.asObject())
        if (m.key != "set" && m.key != "remove") return bad("unknown member", "/" + m.key);
    // Only current-format documents can reuse decoded sections. Older versions
    // migrate as a whole, because a migration can edit more than one section.
    detail::ProjectReader reader(json::Value::object());
    auto& doc = reader.doc;
    const auto* schema = main.find("schema");
    if (schema && *schema == kProjectSchema) {
        reader.base = &raw;
        for (const auto& m : main.asObject()) {
            if (m.key == "project" || objectDepth(m.key))
                reader.inherited.insert(m.key);
            else
                doc[m.key] = m.value;
        }
    } else
        doc = main;
    auto walk = [&](std::string_view pointer,
                    bool create) -> Result<std::pair<json::Value*, std::string>> {
        auto tokens = json::pointerSplit(pointer);
        if (!tokens || tokens->empty() || tokens->size() > 3)
            return Error("history.saved", "not an object pointer: " + std::string(pointer));
        // Materialise a section at its first edit, including a top-level removal.
        const auto& key = tokens->front();
        if (reader.inherited.erase(key)) doc[key] = *main.find(key);
        json::Value* at = &doc;
        for (std::size_t i = 0; i + 1 < tokens->size(); ++i) {
            if (!at->isObject())
                return Error("history.saved", "no object at " + std::string(pointer));
            json::Value* next = at->asObject().find((*tokens)[i]);
            if (!next) {
                if (!create) return Error("history.saved", "nothing at " + std::string(pointer));
                next = &((*at)[(*tokens)[i]] = json::Value::object());
            }
            at = next;
        }
        if (!at->isObject()) return Error("history.saved", "no object at " + std::string(pointer));
        return std::pair{at, tokens->back()};
    };
    if (const auto* remove = delta.find("remove")) {
        if (!remove->isArray()) return bad("expected an array", "/remove");
        for (std::size_t i = 0; i < remove->size(); ++i) {
            const auto& pointer = remove->at(i);
            if (!pointer.isString())
                return bad("expected a pointer", "/remove/" + std::to_string(i));
            auto at = walk(pointer.asString(), false);
            if (!at || !at->first->asObject().erase(at->second))
                return bad("nothing to remove at " + pointer.asString(),
                           "/remove/" + std::to_string(i));
        }
    }
    if (const auto* set = delta.find("set")) {
        if (!set->isObject()) return bad("expected an object", "/set");
        for (const auto& m : set->asObject()) {
            auto at = walk(m.key, true);
            if (!at) return bad(at.error().message, json::pointerJoin("/set", m.key));
            (*at->first)[at->second] = m.value;
        }
    }
    if (reader.base && (!doc.find("schema") || *doc.find("schema") != kProjectSchema)) {
        for (auto key : reader.inherited) doc[key] = *main.find(key);
        reader.inherited.clear();
    }
    return reader;
}

json::Value countersJson(const Counters& c) {
    json::Value out = json::Value::object();
    for (std::size_t k = 0; k < kKindCount; ++k)
        out[std::string(prefix(static_cast<Kind>(k)))] = c.next[k];
    return out;
}

const char* opName(Change::Op op) {
    switch (op) {
        case Change::Op::Add:
            return "add";
        case Change::Op::Remove:
            return "remove";
        case Change::Op::Update:
            break;
    }
    return "update";
}

json::Value idList(const std::vector<Id>& ids) {
    json::Value out = json::Value::array();
    for (Id id : ids) out.push_back(id.str());
    return out;
}

json::Value versionJson(const Version& v, const Session& main) {
    json::Value e = json::Value::object();
    json::Value parents = json::Value::array();
    for (auto p : v.parents) parents.push_back(p);
    e["parents"] = std::move(parents);
    e["label"] = v.txn.label;
    if (!v.txn.origin.empty()) e["origin"] = v.txn.origin;
    if (v.timeMs) e["time_ms"] = v.timeMs;
    if (!v.txn.invocations.empty()) {
        json::Value list = json::Value::array();
        for (const auto& i : v.txn.invocations) {
            auto step = json::Value::object({{"command", i.command}, {"args", i.args}});
            if (i.joined) step["joined"] = true;
            if (i.minor) step["minor"] = *i.minor;
            if (i.edit) {
                json::Value edit = json::Value::array();
                edit.push_back(i.edit->version);
                edit.push_back(i.edit->created);
                step["edit"] = std::move(edit);
            }
            if (i.passed) step["passed"] = true;
            if (i.moved) step["moved"] = true;
            if (!i.extra.empty()) {
                json::Value extra = json::Value::object();
                for (const auto& [copy, of] : i.extra) extra[copy.str()] = of.str();
                step["extra"] = std::move(extra);
            }
            list.push_back(std::move(step));
        }
        e["invocations"] = std::move(list);
    }
    if (!v.changes.empty()) {
        json::Value list = json::Value::array();
        for (const auto& c : v.changes) {
            json::Value pair = json::Value::array();
            pair.push_back(opName(c.op));
            pair.push_back(c.id.str());
            list.push_back(std::move(pair));
        }
        e["changes"] = std::move(list);
    }
    if (!v.created.empty()) e["created"] = idList(v.created);
    if (v.squashedSteps) e["squashed_steps"] = v.squashedSteps;
    if (!v.squashedFields.empty()) {
        json::Value fields = json::Value::object();
        for (const auto& [id, names] : v.squashedFields) {
            json::Value list = json::Value::array();
            for (const auto& n : names) list.push_back(n);
            fields[id.str()] = std::move(list);
        }
        e["squashed_fields"] = std::move(fields);
    }
    if (v.replayOf) e["replay_of"] = v.replayOf;
    if (!v.mergeRemap.empty()) {
        json::Value remap = json::Value::object();
        for (const auto& [from, to] : v.mergeRemap) remap[from.str()] = to.str();
        e["merge_remap"] = std::move(remap);
    }
    if (v.id != main.version)
        e["state"] = stateDelta(detail::projectDocument(main, v.session.get()),
                                detail::projectDocument(*v.session, &main));
    return e;
}

// --- decoding ----------------------------------------------------------------------------

struct Reader {
    std::string base;  // the JSON pointer of what is read
    Error fail(std::string message, std::string_view where = {}) const {
        return Error("history.saved", std::move(message), base + std::string(where),
                     "the branches section is damaged; main still opens without it");
    }
};

Result<std::uint64_t> unsignedAt(const json::Value& v, const std::string& path) {
    if (!v.isInt() || v.asInt() < 0)
        return Error("history.saved", "expected a non-negative integer", path,
                     "the branches section is damaged; main still opens without it");
    return static_cast<std::uint64_t>(v.asInt());
}

Result<Id> idAt(const json::Value& v, const std::string& path) {
    auto id = v.isString() ? Id::parse(v.asString()) : std::nullopt;
    if (!id)
        return Error("history.saved", "expected an object id", path,
                     "the branches section is damaged; main still opens without it");
    return *id;
}

Result<std::vector<Id>> idsAt(const json::Value* v, const std::string& path) {
    std::vector<Id> out;
    if (!v) return out;
    if (!v->isArray())
        return Error("history.saved", "expected an array of ids", path,
                     "the branches section is damaged; main still opens without it");
    for (std::size_t i = 0; i < v->size(); ++i) {
        auto id = idAt(v->at(i), path + "/" + std::to_string(i));
        if (!id) return std::move(id).error();
        out.push_back(*id);
    }
    return out;
}

Result<std::map<Id, Id>> idMapAt(const json::Value& v, const std::string& path) {
    std::map<Id, Id> out;
    if (!v.isObject())
        return Error("history.saved", "expected an object", path,
                     "the branches section is damaged; main still opens without it");
    for (const auto& m : v.asObject()) {
        const std::string where = json::pointerJoin(path, m.key);
        auto from = idAt(json::Value(m.key), where);
        auto to = idAt(m.value, where);
        if (!from) return std::move(from).error();
        if (!to) return std::move(to).error();
        out[*from] = *to;
    }
    return out;
}

Result<Counters> countersAt(const json::Value* v, const std::string& path) {
    Counters c;
    if (!v || !v->isObject())
        return Error("history.saved", "expected next_ids", path,
                     "the branches section is damaged; main still opens without it");
    for (const auto& m : v->asObject()) {
        const auto kind = kindFromPrefix(m.key);
        auto n = unsignedAt(m.value, json::pointerJoin(path, m.key));
        if (!n) return std::move(n).error();
        if (!kind || *n > UINT32_MAX)
            return Error("history.saved", "not an id counter", json::pointerJoin(path, m.key),
                         "the branches section is damaged; main still opens without it");
        c[*kind] = static_cast<std::uint32_t>(*n);
    }
    // A missing mr, sc or cl counter (a file from before 2.16 or 2.18, or one
    // that went through an older build) stays 0: VersionStore::restore
    // derives it.
    return c;
}

// Objects equal to their first parent's share its entry and revision; the
// others take the version's own number. Merges compare revisions to tell an
// untouched object from a changed one, and files do not store them.
template <class T>
void shareRevisions(IdMap<T>& map, const IdMap<T>* parent, std::uint64_t rev) {
    if (parent && parent->sameStorage(map)) return;
    typename IdMap<T>::Builder b(map);
    bool same = parent && parent->size() == map.size();
    for (const auto& e : map) {
        const auto* p = parent ? parent->entry(e.id) : nullptr;
        if (p && (p->value == e.value || toJson(*p->value) == toJson(*e.value))) {
            b.put(e.id, p->rev, p->value);
        } else {
            b.put(e.id, rev, e.value);
            same = false;
        }
    }
    map = same ? *parent : b.build();
}

void shareRevisions(Session& s, const Session* p) {
    const auto rev = s.version;
    forEachCollection(s, [&]<class T>(IdMap<T>& map) {
        shareRevisions(map, p ? &Traits<T>::map(*p) : nullptr, rev);
    });
    // Sharing object revisions above can replace the storage used to build a
    // view, even on the root. Keep its source in sync or the first unrelated
    // edit will look like a new tempo map or a harmony change to readers.
    if (p && s.tempo.sameStorage(p->tempo) && s.meters.sameStorage(p->meters))
        s.timeMap = p->timeMap;
    else if (!s.tempo.sameStorage(s.timeMap->sourceTempo) ||
             !s.meters.sameStorage(s.timeMap->sourceMeters))
        s.timeMap =
            std::make_shared<const SessionTimeMap>(SessionTimeMap{*s.timeMap, s.tempo, s.meters});
    if (p && s.context.sameStorage(p->context))
        s.contextView = p->contextView;
    else if (!s.context.sameStorage(s.contextView->source))
        s.contextView = std::make_shared<const ContextView>(
            ContextView{s.context, s.contextView->keys, s.contextView->chords});
    if (!p) return;
    if (s.project != p->project && toJson(*s.project) == toJson(*p->project))
        s.project = p->project;
    if (s.extraSections && p->extraSections && json::identical(*s.extraSections, *p->extraSections))
        s.extraSections = p->extraSections;
    if (s.blobs == p->blobs) {
        s.blobs = p->blobs;
        return;
    }
    for (const auto& [hash, blob] : s.blobs)
        if (const auto found = p->blobs.find(hash); found != p->blobs.end())
            s.blobs.put(hash, found->second);
    if (s.blobs == p->blobs) s.blobs = p->blobs;
}

// `minor` is the file's: of the build that recorded the steps which don't say.
Result<Version> versionFrom(const json::Value& e, std::uint64_t id, int minor, const Reader& r,
                            const InvocationCheck& check) {
    if (!e.isObject()) return r.fail("expected a version object");
    static const std::set<std::string_view> members{
        "parents", "label",          "origin",          "time_ms",   "invocations", "changes",
        "created", "squashed_steps", "squashed_fields", "replay_of", "merge_remap", "state"};
    for (const auto& m : e.asObject())
        if (!members.contains(m.key)) return r.fail("unknown member", "/" + m.key);
    Version v;
    v.id = id;
    const auto* parents = e.find("parents");
    if (!parents || !parents->isArray()) return r.fail("expected parents", "/parents");
    for (std::size_t i = 0; i < parents->size(); ++i) {
        auto p = unsignedAt(parents->at(i), r.base + "/parents/" + std::to_string(i));
        if (!p) return std::move(p).error();
        v.parents.push_back(*p);
    }
    auto text = [&](const char* key, std::string& out) -> Status {
        const auto* x = e.find(key);
        if (!x) return okStatus();
        if (!x->isString()) return r.fail("expected a string", std::string("/") + key);
        out = x->asString();
        return okStatus();
    };
    SUPPLE_TRY(text("label", v.txn.label));
    SUPPLE_TRY(text("origin", v.txn.origin));
    auto number = [&](const char* key, std::uint64_t& out) -> Status {
        const auto* x = e.find(key);
        if (!x) return okStatus();
        auto n = unsignedAt(*x, r.base + "/" + key);
        if (!n) return std::move(n).error();
        out = *n;
        return okStatus();
    };
    SUPPLE_TRY(number("time_ms", v.timeMs));
    SUPPLE_TRY(number("squashed_steps", v.squashedSteps));
    SUPPLE_TRY(number("replay_of", v.replayOf));
    if (const auto* list = e.find("invocations")) {
        if (!list->isArray()) return r.fail("expected an array", "/invocations");
        for (std::size_t i = 0; i < list->size(); ++i) {
            const auto& inv = list->at(i);
            const auto* command = inv.find("command");
            const auto* args = inv.find("args");
            if (!inv.isObject() || !command || !command->isString() || !args)
                return r.fail("expected {command, args}", "/invocations/" + std::to_string(i));
            Invocation step{command->asString(), *args};
            const auto* made = inv.find("minor");
            if (made && !made->isInt())
                return r.fail("expected an integer",
                              "/invocations/" + std::to_string(i) + "/minor");
            if (const auto by = made ? made->asInt() : minor; by < kProjectMinor)
                step.minor = static_cast<int>(by);
            if (step.minor) migrateStep(step);
            const auto* joined = inv.find("joined");
            if (joined && !joined->isBool())
                return r.fail("expected a boolean",
                              "/invocations/" + std::to_string(i) + "/joined");
            // An older file doesn't tell a batch from the moves of one gesture, which come to
            // the same in one transaction as in several.
            step.joined = joined ? joined->asBool() : i > 0 && minor < 32 && !v.squashedSteps;
            if (const auto* passed = inv.find("passed"))
                step.passed = passed->isBool() && passed->asBool();
            if (const auto* moved = inv.find("moved"))
                step.moved = moved->isBool() && moved->asBool();
            if (const auto* edit = inv.find("edit")) {
                const std::string where = "/invocations/" + std::to_string(i) + "/edit";
                if (!edit->isArray() || edit->size() != 2)
                    return r.fail("expected [version, created]", where);
                auto first = unsignedAt(edit->at(0), r.base + where + "/0");
                auto count = unsignedAt(edit->at(1), r.base + where + "/1");
                if (!first) return std::move(first).error();
                if (!count) return std::move(count).error();
                step.edit = {*first, *count};
            }
            if (const auto* extra = inv.find("extra")) {
                auto ids = idMapAt(*extra, r.base + "/invocations/" + std::to_string(i) + "/extra");
                if (!ids) return std::move(ids).error();
                step.extra = std::move(*ids);
            }
            if (check)
                if (Status allowed = check(step); !allowed)
                    return Error("history.command", allowed.error().message,
                                 r.base + "/invocations/" + std::to_string(i),
                                 "a saved branch may hold only edits of the session; main still "
                                 "opens without the branches");
            v.txn.invocations.push_back(std::move(step));
        }
    }
    if (const auto* list = e.find("changes")) {
        if (!list->isArray()) return r.fail("expected an array", "/changes");
        for (std::size_t i = 0; i < list->size(); ++i) {
            const auto& pair = list->at(i);
            const std::string where = "/changes/" + std::to_string(i);
            if (!pair.isArray() || pair.size() != 2 || !pair.at(0).isString())
                return r.fail("expected [op, id]", where);
            const auto& op = pair.at(0).asString();
            Change c{Change::Op::Update, {}};
            if (op == "add")
                c.op = Change::Op::Add;
            else if (op == "remove")
                c.op = Change::Op::Remove;
            else if (op != "update")
                return r.fail("op is add, remove or update", where + "/0");
            auto object = idAt(pair.at(1), r.base + where + "/1");
            if (!object) return std::move(object).error();
            c.id = *object;
            v.changes.push_back(c);
        }
    }
    auto created = idsAt(e.find("created"), r.base + "/created");
    if (!created) return std::move(created).error();
    v.created = std::move(*created);
    if (const auto* fields = e.find("squashed_fields")) {
        if (!fields->isObject()) return r.fail("expected an object", "/squashed_fields");
        for (const auto& m : fields->asObject()) {
            const std::string where = json::pointerJoin(r.base + "/squashed_fields", m.key);
            auto object = idAt(json::Value(m.key), where);
            if (!object) return std::move(object).error();
            if (!m.value.isArray()) return Reader{where}.fail("expected field names");
            auto& names = v.squashedFields[*object];
            for (std::size_t i = 0; i < m.value.size(); ++i) {
                if (!m.value.at(i).isString())
                    return Reader{where}.fail("expected a field name", "/" + std::to_string(i));
                names.insert(m.value.at(i).asString());
            }
        }
    }
    if (const auto* remap = e.find("merge_remap")) {
        auto ids = idMapAt(*remap, r.base + "/merge_remap");
        if (!ids) return std::move(ids).error();
        v.mergeRemap = std::move(*ids);
    }
    return v;
}

// What opening the head of a branch had to say, and main's, which holds most of the same, had not.
std::vector<schema::Warning> ownWarnings(const SavedBranch& branch, const std::string& path,
                                         const std::vector<schema::Warning>& all,
                                         const std::vector<schema::Warning>& mains) {
    std::vector<schema::Warning> out;
    for (const schema::Warning& w : all)
        if (std::ranges::none_of(mains, [&](const schema::Warning& said) {
                return said.code == w.code && said.message == w.message && said.path == w.path;
            }))
            out.push_back({w.code, "on the branch \"" + branch.name + "\": " + w.message, path});
    return out;
}

Result<VersionStore> restoreBranches(const json::Value& mainDoc, const json::Value& section,
                                     const Session& main, const Session& raw,
                                     std::vector<schema::Warning>* warnings,
                                     const InvocationCheck& check) {
    const Reader r{"/branches"};
    if (!section.isObject()) return r.fail("expected an object");
    const auto minor = detail::documentMinor(mainDoc);
    if (!minor) return minor.error();
    static const std::set<std::string_view> members{"current", "next_version", "main_hash", "refs",
                                                    "versions"};
    for (const auto& m : section.asObject())
        if (!members.contains(m.key)) return r.fail("unknown member", "/" + m.key);
    const auto* hash = section.find("main_hash");
    if (!hash || !hash->isString()) return r.fail("expected main_hash", "/main_hash");
    if (hash->asString() != "sha256:" + sha256Hex(json::writeCanonical(mainDoc)))
        return Error("history.stale",
                     "main was changed by a program that does not keep branches, so the saved "
                     "branches no longer fit it",
                     "/branches/main_hash", "main opens alone");
    SavedHistory saved;
    const auto* current = section.find("current");
    if (!current || !current->isString()) return r.fail("expected current", "/current");
    saved.current = current->asString();
    const auto* next = section.find("next_version");
    if (!next) return r.fail("expected next_version", "/next_version");
    auto nextVersion = unsignedAt(*next, "/branches/next_version");
    if (!nextVersion) return std::move(nextVersion).error();
    saved.next = *nextVersion;

    const auto* refs = section.find("refs");
    if (!refs || !refs->isObject()) return r.fail("expected refs", "/refs");
    for (const auto& m : refs->asObject()) {
        const Reader at{json::pointerJoin("/branches/refs", m.key)};
        if (!m.value.isObject()) return at.fail("expected a branch object");
        for (const auto& f : m.value.asObject())
            if (f.key != "head" && f.key != "base" && f.key != "redo" && f.key != "next_ids")
                return at.fail("unknown member", "/" + f.key);
        SavedBranch b;
        b.name = m.key;
        const auto* head = m.value.find("head");
        const auto* base = m.value.find("base");
        if (!head || !base) return at.fail("expected head and base");
        auto h = unsignedAt(*head, at.base + "/head");
        auto bs = unsignedAt(*base, at.base + "/base");
        if (!h) return std::move(h).error();
        if (!bs) return std::move(bs).error();
        b.head = *h;
        b.base = *bs;
        if (const auto* redo = m.value.find("redo")) {
            if (!redo->isArray()) return at.fail("expected an array", "/redo");
            for (std::size_t i = 0; i < redo->size(); ++i) {
                auto id = unsignedAt(redo->at(i), at.base + "/redo/" + std::to_string(i));
                if (!id) return std::move(id).error();
                b.redo.push_back(*id);
            }
        }
        auto counters = countersAt(m.value.find("next_ids"), at.base + "/next_ids");
        if (!counters) return std::move(counters).error();
        b.allocated = *counters;
        if (b.name == "main")
            saved.branches.insert(saved.branches.begin(), std::move(b));
        else
            saved.branches.push_back(std::move(b));
    }
    if (saved.branches.empty() || saved.branches.front().name != "main")
        return r.fail("there is no main branch", "/refs");
    const std::uint64_t mainHead = saved.branches.front().head;

    const auto* versions = section.find("versions");
    if (!versions || !versions->isObject()) return r.fail("expected versions", "/versions");
    // Every version's record first, then the states oldest first: each is
    // decoded and at once shares what equals its first parent's (already
    // shared), so memory grows with what the versions change, not with
    // their number times the document.
    std::map<std::uint64_t, const json::Value*> states;
    for (const auto& m : versions->asObject()) {
        const Reader at{json::pointerJoin("/branches/versions", m.key)};
        std::uint64_t id = 0;
        const auto parsed = std::from_chars(m.key.data(), m.key.data() + m.key.size(), id);
        if (parsed.ec != std::errc{} || parsed.ptr != m.key.data() + m.key.size() ||
            std::to_string(id) != m.key)
            return at.fail("version keys are decimal numbers");
        auto v = versionFrom(m.value, id, *minor, at, check);
        if (!v) return std::move(v).error();
        const auto* state = m.value.find("state");
        if (id == mainHead && state)
            return at.fail("main's head is the document; it has no state", "/state");
        if (id != mainHead && !state) return at.fail("expected state", "/state");
        states.emplace(id, state);
        saved.versions.emplace(id, std::move(*v));
    }
    if (!saved.versions.contains(mainHead))
        return r.fail("main's head is not among the versions", "/refs/main/head");
    std::map<std::uint64_t, std::vector<schema::Warning>> said;  // by the heads
    const auto pathOf = [](std::uint64_t id) { return "/branches/versions/" + std::to_string(id); };
    for (auto& [id, v] : saved.versions) {
        const Reader at{pathOf(id)};
        Session session;
        if (id == mainHead) {
            session = main;
        } else {
            auto doc = applyDelta(mainDoc, raw, *states.at(id), at.base + "/state");
            if (!doc) return std::move(doc).error();
            const auto heads = std::ranges::count(saved.branches, id, &SavedBranch::head);
            auto decoded = doc->decode(warnings && heads ? &said[id] : nullptr);
            if (!decoded) {
                Error e = std::move(decoded).error();
                return at.fail("its state does not load: " + e.toString(), "/state");
            }
            session = std::move(*decoded);
        }
        session.version = id;
        const Session* parent = nullptr;
        if (!v.parents.empty())
            if (const auto it = saved.versions.find(v.parents.front());
                it != saved.versions.end() && it->first < id)
                parent = it->second.session.get();
        shareRevisions(session, parent);
        v.session = std::make_shared<const Session>(std::move(session));
    }
    std::vector<schema::Warning> own;
    for (const SavedBranch& branch : saved.branches)
        if (const auto of = said.find(branch.head); of != said.end())
            std::ranges::move(
                ownWarnings(branch, pathOf(branch.head) + "/state", of->second, *warnings),
                std::back_inserter(own));
    auto store = VersionStore::restore(std::move(saved));
    if (store && warnings) std::ranges::move(own, std::back_inserter(*warnings));
    return store;
}

}  // namespace

int objectDepth(std::string_view section) {
    static const std::set<std::string_view> keyed{
        "tracks",           "items",  "takes", "fx",    "routes",  "envelopes",
        "automation_items", "groups", "racks", "blobs", "modules", "cables",
        "modulations",      "scenes", "clips"};
    static const std::set<std::string_view> nested{"tempo", "rulers", "sources", "context"};
    if (keyed.contains(section)) return 1;
    if (nested.contains(section)) return 2;
    return 0;
}

namespace {
constexpr std::string_view kAutosavedThrough = "autosaved_through";
json::Value withAutosavedThrough(json::Value doc, std::optional<std::uint64_t> through) {
    // Beside the document, as `branches` is: main's hash does not cover it.
    if (through)
        doc[std::string(kAutosavedThrough)] =
            static_cast<std::int64_t>(std::min(*through, kAutosaveNumberMax));
    return doc;
}
json::Value projectFileToJsonImpl(const VersionStore& store, bool history,
                                  std::span<const HeldSettings> held);
bool sameSettings(const FxInstance& a, const FxInstance& b) {
    return a.plugin.id == b.plugin.id && a.plugin.format == b.plugin.format && a.patch == b.patch &&
           a.state == b.state && a.params == b.params && a.displaced == b.displaced;
}
}  // namespace

Session withHeld(Session s, std::span<const HeldSettings> held, bool head) {
    std::optional<FrozenObjects> frozen;
    for (const HeldSettings& h : held) {
        const auto* entry = s.fx.entry(h.fx);
        if ((h.edited && !head) || !entry || !sameSettings(*entry->value, h.project)) continue;
        if (!frozen) frozen.emplace(s);
        if (frozen->owner(h.fx) || frozen->rackHome(h.fx)) continue;
        FxInstance fx = *entry->value;
        fx.state = h.now.state;
        fx.params = h.now.params;
        fx.displaced = h.now.displaced;
        // Of the same revision, or a merge would take it for an edit.
        s.fx = s.fx.with(h.fx, entry->rev, std::make_shared<const FxInstance>(std::move(fx)));
        s.blobs.put(*h.now.state, h.state);
    }
    return s;
}

json::Value projectFileToJson(const VersionStore& store, bool history,
                              std::optional<std::uint64_t> autosavedThrough,
                              std::span<const HeldSettings> held) {
    return withAutosavedThrough(projectFileToJsonImpl(store, history, held), autosavedThrough);
}

namespace {
json::Value projectFileToJsonImpl(const VersionStore& store, bool history,
                                  std::span<const HeldSettings> held) {
    SavedHistory saved = store.saved(history);
    auto head = store.head("main");
    if (!held.empty()) {
        const auto current = store.headVersion(store.branch());
        const auto put = [&](std::shared_ptr<const Session>& s) {
            s = std::make_shared<const Session>(withHeld(*s, held, s->version == current));
        };
        put(head);
        for (auto& [id, v] : saved.versions) put(v.session);
    }
    const SavedBranch& main = saved.branches.front();
    if (saved.branches.size() == 1 && saved.versions.size() == 1 && main.redo.empty()) {
        // No step is saved that could name a state from before.
        Session alone = *head;
        dropUnusedStates(alone);
        return projectToJson(alone);
    }
    // A step that took over earlier ones has the states that those name: the file has main's here.
    head = saved.versions.at(main.head).session;
    json::Value doc = projectToJson(*head);
    auto section =
        json::Value::object({{"current", saved.current},
                             {"next_version", saved.next},
                             {"main_hash", "sha256:" + sha256Hex(json::writeCanonical(doc))}});
    json::Value refs = json::Value::object();
    for (const auto& b : saved.branches) {
        auto ref = json::Value::object({{"head", b.head}, {"base", b.base}});
        if (!b.redo.empty()) {
            json::Value redo = json::Value::array();
            for (auto id : b.redo) redo.push_back(id);
            ref["redo"] = std::move(redo);
        }
        ref["next_ids"] = countersJson(b.allocated);
        refs[b.name] = std::move(ref);
    }
    section["refs"] = std::move(refs);
    json::Value versions = json::Value::object();
    for (const auto& [id, v] : saved.versions) versions[std::to_string(id)] = versionJson(v, *head);
    section["versions"] = std::move(versions);
    doc[kSection] = std::move(section);
    return doc;
}
}  // namespace

std::string serializeProjectFile(const VersionStore& store, bool history,
                                 std::optional<std::uint64_t> autosavedThrough,
                                 std::span<const HeldSettings> held) {
    return json::writeCanonical(projectFileToJson(store, history, autosavedThrough, held)) + "\n";
}

namespace {
Result<OpenedProject> readProjectFile(json::Value doc, std::vector<schema::Warning>* warnings,
                                      const InvocationCheck& check) {
    if (!doc.isObject()) return Error("project.type", "a project is a JSON object");
    const auto written = detail::documentMinor(doc);
    if (!written) return written.error();
    const auto minor = *written < kProjectMinor ? std::optional(*written) : std::nullopt;
    std::optional<json::Value> section;
    if (auto* found = doc.asObject().find(kSection)) {
        section = std::move(*found);
        doc.asObject().erase(kSection);
    }
    std::optional<std::uint64_t> through;
    if (auto* found = doc.asObject().find(std::string(kAutosavedThrough))) {
        if (found->isInt() && found->asInt() >= 0)
            through = static_cast<std::uint64_t>(found->asInt());
        else if (warnings)
            warnings->push_back({"project.autosaved_through",
                                 "autosaved_through is not a count; its autosaves are compared "
                                 "by file time",
                                 "/autosaved_through"});
        doc.asObject().erase(std::string(kAutosavedThrough));
    }
    Session raw;
    auto main = section ? detail::ProjectReader(doc).decode(warnings, &raw)
                        : detail::ProjectReader(std::move(doc)).decode(warnings);
    if (!main) return std::move(main).error();
    if (!section) return OpenedProject{VersionStore(std::move(*main)), through, {}, minor};
    Result<VersionStore> restored = Error("history.saved", "not restored");
    try {
        restored = restoreBranches(doc, *section, *main, raw, warnings, check);
    } catch (const std::bad_alloc&) {
        // Main loaded; the rest does not fit in memory: it is damage too.
        restored = Error("history.saved", "the saved branches do not fit in memory", "/branches",
                         "main opens alone");
    }
    if (!restored)
        return OpenedProject{VersionStore(std::move(*main)), through, std::move(restored).error(),
                             minor};
    return OpenedProject{std::move(*restored), through, {}, minor};
}

}  // namespace

Result<OpenedProject> projectFileFromJson(const json::Value& input,
                                          std::vector<schema::Warning>* warnings,
                                          const InvocationCheck& check) {
    return readProjectFile(input, warnings, check);
}

Result<OpenedProject> parseProjectFile(std::string_view text,
                                       std::vector<schema::Warning>* warnings,
                                       const InvocationCheck& check, std::size_t maxBytes) {
    try {
        auto doc = json::parse(text, {.maxBytes = maxBytes});
        if (!doc) return std::move(doc).error();
        return readProjectFile(std::move(*doc), warnings, check);
    } catch (const std::bad_alloc&) {
        return detail::outOfMemory();
    }
}

}  // namespace supple::model
