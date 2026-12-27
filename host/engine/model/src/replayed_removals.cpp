// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "replayed_removals.h"

#include <algorithm>
#include <string>
#include <utility>

#include "version_objects.h"

namespace supple::model {
namespace {

bool namesAbsent(const json::Value& value) { return std::ranges::any_of(idsIn(value), isAbsent); }

json::Value rowsHere(const json::Value* list) {
    json::Value out = json::Value::array();
    if (list && list->isArray())
        for (const auto& row : list->asArray())
            if (!namesAbsent(row)) out.push_back(row);
    return out;
}

// `names` for the IDs of an object, with absent() for what is not `here`.
std::map<Id, Id> namesFor(const json::Value& object, const Session& here, std::map<Id, Id> names) {
    for (const Id id : idsIn(object))
        if (const Id is = named(id, names); !entryInfo(here, is).exists)
            names[id] = absent(id.kind);
    return names;
}

// Whether a take plays the audio or MIDI.
bool played(const EditTxn& txn, Id source) {
    return std::ranges::any_of(txn.all<Take>(),
                               [&](const auto& take) { return take.value->source == source; });
}

}  // namespace

bool onlyLost(const json::Value* was, const json::Value* now, const IsGone& gone) {
    const auto lost = [&](const json::Value& value) {
        const auto id = value.isString() ? Id::parse(value.asString()) : std::nullopt;
        return id && gone(*id);
    };
    if (!was) return false;
    if (!was->isArray()) return lost(*was);
    json::Array left = was->asArray();
    if (std::erase_if(left, lost) == 0) return false;
    const bool none = !now || !now->isArray() || now->asArray().empty();
    // One alone may be no group or bundle any more.
    return none ? left.size() < 2 : now->asArray() == left;
}

std::optional<json::Value> withoutGone(const json::Value& args, const json::Value& schema,
                                       const IsGone& gone) {
    // Which of the texts are IDs only the schema tells.
    std::map<Id, Id> marks;
    for (const Id id : idsIn(args))
        if (gone(id)) marks[id] = absent(id.kind, 1);  // lackedBy() gives no such name
    if (marks.empty()) return args;
    const json::Value marked = remapIds(args, schema, marks);
    if (!marked.isObject()) return args;
    json::Value out = args;
    for (const auto& [name, value] : args.asObject()) {
        const json::Value* with = marked.find(name);
        if (!with || *with == value) continue;
        if (!value.isArray()) return {};
        json::Value rows = json::Value::array();
        for (std::size_t k = 0; k < value.size(); ++k)
            if (value.at(k) == with->at(k)) rows.push_back(value.at(k));
        if (rows.size() == 0) return {};
        out[name] = std::move(rows);
    }
    return out;
}

Result<std::map<Id, json::Value>> lacking(const StepDone& done, const Session& here,
                                          const std::map<Id, Id>& names) {
    std::map<Id, Id> back;  // from those of `from` to the target's
    for (const auto& [to, from] : done.names) back.emplace(from, to);
    back = compose(back, names);
    std::map<Id, json::Value> out;
    for (const Id id : done.objects) {
        const Id was = named(id, done.names), is = named(id, names);
        const bool has = entryInfo(here, is).exists;
        if (!entryInfo(done.to, id).exists) {
            if (has && entryInfo(done.from, was).exists) out[is] = {};
            continue;
        }
        if (done.dead(id) && !has) continue;
        const auto before =
            withTargetIds(done.from, was, namesFor(objectJson(done.from, was), here, back));
        const auto after =
            withTargetIds(done.to, id, namesFor(objectJson(done.to, id), here, names));
        const auto fields = changedFields(before, after);
        if (fields.empty()) continue;
        const auto gone = [&](Id other) {  // since `from`
            return done.dead(other) && !entryInfo(here, named(other, names)).exists &&
                   entryInfo(done.from, other).exists && !entryInfo(done.to, other).exists;
        };
        const auto followed = [&](const std::string& field) {
            return onlyLost(objectJson(done.from, was).find(field),
                            objectJson(done.to, id).find(field), gone);
        };
        if (!has && std::ranges::all_of(fields, followed)) continue;
        if (!has)
            return Error("branch.replay", id.str() + " of its branch is needed, but is not here");
        const json::Value now = objectJson(here, is);
        json::Value to = now;
        for (const std::string& field : fields) {
            const auto *then = before.find(field), *value = after.find(field),
                       *current = now.find(field);
            const bool list = structural(field) ||
                              (then && then->isArray() && namesAbsent(*then)) ||
                              (value && value->isArray() && namesAbsent(*value));
            if (list) {
                const json::Value from = rowsHere(then), rows = rowsHere(value);
                to[field] = listWith(current, &from, &rows);
            } else if (followed(field) || (value && namesAbsent(*value))) {
                // Something else stands for it here, or the branch goes on to change it.
            } else if (value) {
                to[field] = *value;
            } else {
                to.asObject().erase(field);
            }
            if (const auto* made = to.find(field);
                !current && made && made->isArray() && made->size() == 0)
                to.asObject().erase(field);
        }
        if (!changedFields(now, to).empty()) out[is] = std::move(to);
    }
    return out;
}

Status doRest(Version& made, const std::map<Id, json::Value>& rest) {
    return amend(made, [&](EditTxn& txn) -> Status {
        for (const auto& [id, object] : rest)
            if (object.isObject()) SUPPLE_TRY(putObject(txn, id, object));
        for (const auto& [id, object] : rest) {
            if (object.isObject()) continue;
            if ((id.kind == Kind::Media || id.kind == Kind::Midi) && played(txn, id)) continue;
            removeObject(txn, id);
        }
        return okStatus();
    });
}

}  // namespace supple::model
