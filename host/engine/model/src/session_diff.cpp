// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "supple/model/launcher.h"
#include "supple/model/session.h"

#include <algorithm>
#include <set>

#include "supple/model/schemas.h"

namespace supple::model {

namespace {

// Calls `changed(op, id, before, after)` for each entry the two maps do not
// share, in ID order; the missing side of an add or a remove is null.
template <class T, class F>
void walkChanges(const IdMap<T>& a, const IdMap<T>& b, F&& changed) {
    if (a.sameStorage(b)) return;
    auto ia = a.begin(), ib = b.begin();
    while (ia != a.end() || ib != b.end()) {
        if (ib == b.end() || (ia != a.end() && ia->id < ib->id)) {
            changed(Change::Op::Remove, ia->id, ia->value.get(), nullptr);
            ++ia;
        } else if (ia == a.end() || ib->id < ia->id) {
            changed(Change::Op::Add, ib->id, nullptr, ib->value.get());
            ++ib;
        } else {
            if (ia->value != ib->value)
                changed(Change::Op::Update, ia->id, ia->value.get(), ib->value.get());
            ++ia;
            ++ib;
        }
    }
}

// The members of two JSON objects that differ, in name order.
std::vector<std::string> differingFields(const json::Value& a, const json::Value& b) {
    std::set<std::string> keys;
    for (const auto* v : {&a, &b})
        for (const auto& m : v->asObject()) keys.insert(m.key);
    std::vector<std::string> fields;
    for (const auto& k : keys) {
        const json::Value *x = a.find(k), *y = b.find(k);
        if (!x || !y || *x != *y) fields.push_back(k);
    }
    return fields;
}

template <class T>
void diffMap(const IdMap<T>& a, const IdMap<T>& b, std::vector<ObjectDiff>& out) {
    walkChanges(a, b, [&](Change::Op op, Id id, const T* before, const T* after) {
        std::vector<std::string> fields;
        if (op == Change::Op::Update) {
            fields = differingFields(toJson(*before), toJson(*after));
            if (fields.empty()) return;
        }
        out.push_back({op, id, std::move(fields)});
    });
}

// Where a kind's objects sit in a diff (the spec's "kind order as in section 1"). Every
// kind is named, so one added to Kind is a -Wswitch error here.
int diffRank(Kind k) {
    switch (k) {
        case Kind::Project:
            return 0;
        case Kind::TempoPoint:
            return 1;
        case Kind::Meter:
            return 2;
        case Kind::Marker:
            return 3;
        case Kind::Region:
            return 4;
        case Kind::Track:
            return 5;
        case Kind::Group:
            return 6;
        case Kind::Item:
            return 7;
        case Kind::Take:
            return 8;
        case Kind::Fx:
            return 9;
        case Kind::Media:
            return 10;
        case Kind::Midi:
            return 11;
        case Kind::Route:
            return 12;
        case Kind::Envelope:
            return 13;
        case Kind::AutoItem:
            return 14;
        case Kind::Rack:
            return 15;
        case Kind::Module:
            return 16;
        case Kind::Cable:
            return 17;
        case Kind::Modulation:
            return 18;
        case Kind::Context:
            return 19;
        case Kind::Scene:
            return 20;
        case Kind::Clip:
            return 21;
        case Kind::Lane:
        case Kind::RenderJob:
            return 22;  // not objects of a session's collections
    }
    return 22;
}

}  // namespace

std::vector<Id> changedObjects(const Session& a, const Session& b) {
    std::vector<Id> out;
    if (a.project != b.project) out.push_back(kProject);
    forEachCollection(a, [&]<class T>(const IdMap<T>& before) {
        walkChanges(before, Traits<T>::map(b),
                    [&](Change::Op, Id id, const T*, const T*) { out.push_back(id); });
    });
    return out;
}

std::vector<ObjectDiff> diff(const Session& a, const Session& b) {
    std::vector<ObjectDiff> out;
    const auto from = toJson(*a.project), to = toJson(*b.project);
    std::vector<std::string> fields;
    for (const auto& member : from.asObject()) {
        const auto* after = to.find(member.key);
        if (!after || member.value != *after) fields.push_back(member.key);
    }
    for (const auto& member : to.asObject())
        if (!from.find(member.key)) fields.push_back(member.key);
    if (!fields.empty()) out.push_back({Change::Op::Update, kProject, std::move(fields)});
    // Every collection (forEachCollection lists them all), then in the spec's kind order;
    // the sort is stable, so objects of one kind stay in ID order.
    const auto objects = static_cast<std::ptrdiff_t>(out.size());
    forEachCollection(
        a, [&]<class T>(const IdMap<T>& before) { diffMap(before, Traits<T>::map(b), out); });
    std::stable_sort(out.begin() + objects, out.end(),
                     [](const ObjectDiff& x, const ObjectDiff& y) {
                         return diffRank(x.id.kind) < diffRank(y.id.kind);
                     });
    return out;
}

}  // namespace supple::model
