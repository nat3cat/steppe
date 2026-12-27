// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "step_result.h"

#include <algorithm>
#include <concepts>
#include <utility>

#include "replayed_names.h"
#include "supple/model/schemas.h"
#include "version_objects.h"

namespace supple::model {
namespace {

using Remap = std::map<Id, Id>;

Id called(const Remap& remap, Id there) {
    const auto found = remap.find(there);
    return found == remap.end() ? there : found->second;
}

// `here` with what the step added to such a list and without what it took out. What it put at the
// end goes there, and else behind what it follows on the branch.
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

class TakenOver {
  public:
    TakenOver(const Version& step, const Session& before, const Session& target,
              std::uint64_t version, Remap& remap, const ModuleSize& size)
        : step_(step),
          before_(before),
          after_(*step.session),
          target_(target),
          txn_(target, version),
          remap_(remap),
          size_(size) {}

    Result<Replayed> run() {
        for (const auto& [hash, blob] : after_.blobs)
            if (!before_.blobs.contains(hash)) txn_.putBlob(hash, blob);
        std::vector<Id> added;
        for (const Id there : step_.created)
            created_.push_back(isAbsent(there) ? there : add(there, added));
        for (const auto& [there, of] : extrasOf(step_))
            created_.of.emplace(add(there, added), called(remap_, of));
        // Once all of them have a name here, for they name each other.
        for (const Id there : added)
            SUPPLE_TRY(change(there, withTargetIds(after_, there, remap_)));
        for (const Change& c : step_.changes)
            if (c.op == Change::Op::Update) SUPPLE_TRY(change(c.id, edited(c.id)));
        for (const Change& c : step_.changes)
            if (c.op == Change::Op::Remove) remove(called(remap_, c.id));
        if (size_) placeModules(added);
        Replayed out;
        out.changes = txn_.changes();
        out.created = std::move(created_);
        auto session = txn_.commit(EditTxn::Source::Command);
        if (!session) return std::move(session).error();
        out.session = std::move(*session);
        return out;
    }

  private:
    Id here(Id there) const { return called(remap_, there); }

    Id add(Id there, std::vector<Id>& added) {
        Id made;
        withCollection(after_, there.kind, [&]<class T>(const IdMap<T>& map) {
            const T* object = map.find(there);
            const Id here = made = txn_.create(object ? T(*object) : T());
            if (here != there)
                remap_[there] = here;
            else
                remap_.erase(there);
            if (object)
                added.push_back(there);
            else  // the step removed it again
                txn_.remove<T>(here);
        });
        return made;
    }

    json::Value objectHere(Id here) const {
        if (here.kind == Kind::Project) return toJson(txn_.project());
        json::Value out;
        withCollection(before_, here.kind, [&]<class T>(const IdMap<T>&) {
            if (const T* object = txn_.get<T>(here)) out = toJson(*object);
        });
        return out;
    }

    // The target's object with the fields that the step changed.
    json::Value edited(Id there) const {
        const auto was = withTargetIds(before_, there, remap_),
                   now = withTargetIds(after_, there, remap_);
        json::Value out = objectHere(called(remap_, there));
        if (!out.isObject()) return out;
        for (const auto& field : changedFields(was, now)) {
            const json::Value* value = now.find(field);
            if (structural(field))
                out[field] = listWith(out.find(field), was.find(field), value);
            else if (value)
                out[field] = *value;
            else
                out.asObject().erase(field);
        }
        return out;
    }

    Status change(Id there, const json::Value& object) {
        const Id here = called(remap_, there);
        if (!object.isObject()) return gone(here);
        if (there.kind == Kind::Project) {
            auto project = schemaOf<Project>().decode(object);
            if (!project) return std::move(project).error();
            txn_.setProject(std::move(*project));
            return okStatus();
        }
        Status out = okStatus();
        withCollection(after_, there.kind, [&]<class T>(const IdMap<T>&) {
            auto value = schemaOf<T>().decode(object);
            if (!value)
                out = std::move(value).error();
            else {
                if constexpr (std::same_as<T, FxInstance>) bringState(*value);
                if (!txn_.put<T>(here, std::move(*value))) out = gone(here);
            }
        });
        return out;
    }

    // The branch may have had it before the step, from a plug-in that is gone here or has another.
    void bringState(const FxInstance& fx) {
        if (!fx.state || target_.blobs.contains(*fx.state)) return;
        if (const auto found = after_.blobs.find(*fx.state); found != after_.blobs.end())
            txn_.putBlob(found->first, found->second);
    }

    bool overlap(const RackModule& a, const RackModule& b) const {
        const auto [aw, ah] = size_(a);
        const auto [bw, bh] = size_(b);
        return a.x < b.x + bw && b.x < a.x + aw && a.y < b.y + bh && b.y < a.y + ah;
    }

    // The step put its modules where the branch had room. Those of a rack that would lie on one of
    // the target's go together to the right of all it has there.
    void placeModules(const std::vector<Id>& added) {
        std::map<Id, std::vector<Id>> racks;  // of what the step added, there
        for (const Id there : added)
            if (const auto* m =
                    there.kind == Kind::Module ? txn_.get<RackModule>(here(there)) : nullptr)
                racks[m->rack].push_back(there);
        for (const auto& [rack, modules] : racks) {
            double right = -kMaxRackCoordinate;  // of what the target has there
            bool covers = false;
            for (const auto& e : target_.modules) {
                const RackModule* other = txn_.get<RackModule>(e.id);
                if (!other || other->rack != rack) continue;
                right = std::max(right, other->x + size_(*other).first);
                for (const Id there : modules)
                    covers |= overlap(*txn_.get<RackModule>(here(there)), *other) &&
                              !overlappedThere(there, e.id);
            }
            if (!covers) continue;
            double left = kMaxRackCoordinate, mostRight = -kMaxRackCoordinate;
            for (const Id there : modules) {
                const double x = txn_.get<RackModule>(here(there))->x;
                left = std::min(left, x);
                mostRight = std::max(mostRight, x);
            }
            const double by = right + 16 - left;
            if (mostRight + by > kMaxRackCoordinate) continue;
            for (const Id there : modules)
                txn_.modify<RackModule>(here(there), [&](RackModule& m) { m.x += by; });
        }
    }

    // Whether the branch has the new module on that one of the target's too: it was put there.
    bool overlappedThere(Id module, Id other) const {
        const RackModule* a = after_.modules.find(module);
        return a && std::ranges::any_of(after_.modules, [&](const auto& e) {
                   return e.id != module && here(e.id) == other && overlap(*a, *e.value);
               });
    }

    void remove(Id here) {
        withCollection(before_, here.kind, [&]<class T>(const IdMap<T>&) { txn_.remove<T>(here); });
    }

    static Error gone(Id here) {
        return Error("branch.replay", here.str() + " is not there to take the step's result");
    }

    const Version& step_;
    const Session &before_, &after_, &target_;
    EditTxn txn_;
    Remap& remap_;
    const ModuleSize& size_;
    Created created_;  // as StepNames::created()
};

}  // namespace

Result<Replayed> resultOf(const Version& step, const Session& before, const Session& target,
                          std::uint64_t version, std::map<Id, Id>& remap, const ModuleSize& size) {
    return TakenOver(step, before, target, version, remap, size).run();
}

}  // namespace supple::model
