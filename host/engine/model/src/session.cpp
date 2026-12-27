// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "supple/model/session.h"
#include "session_check.h"
#include "supple/model/audio_warp.h"
#include "supple/model/groups.h"
#include "supple/model/numeric.h"
#include "version_objects.h"

#include <algorithm>

#include "supple/model/freeze.h"

namespace supple::model {

void BlobStore::put(const std::string& key, std::shared_ptr<const Blob> blob) {
    if (auto it = find(key); it != end() && it->second == blob) return;
    if (data_.use_count() != 1) data_ = std::make_shared<Map>(*data_);
    (*data_)[key] = std::move(blob);
}

Session Session::create(Project project) {
    Session s;
    s.project = std::make_shared<const Project>(std::move(project));
    for (auto& n : s.next.next) n = 1;
    EditTxn txn(s, 0);
    Track master;
    master.name = "Master";
    master.type = StripType::Master;
    txn.insert(kMaster, std::move(master));  // the master is tr_0
    txn.create(TempoPointObj{0.0, 120.0, false});
    txn.create(MeterObj{1, 4, 4});
    auto out = txn.commit();
    return std::move(out).value();
}

// --- transactions --------------------------------------------------------------------------

EditTxn::EditTxn(const Session& base, std::uint64_t version) : base_(base), draft_(base) {
    draft_.version = version;
}

void EditTxn::setProject(Project p) {
    editValidated_ = false;
    draft_.project = std::make_shared<const Project>(std::move(p));
    projectChanged_ = true;
}

void EditTxn::putBlob(const std::string& hash, std::shared_ptr<const Blob> blob) {
    editValidated_ = false;
    draft_.blobs.put(hash, std::move(blob));
}

void EditTxn::record(Change::Op op, Id id) {
    editValidated_ = false;
    auto it = changes_.find(id);
    if (it == changes_.end()) {
        changes_.emplace(id, op);
        return;
    }
    Change::Op& cur = it->second;
    if (cur == Change::Op::Add && op == Change::Op::Remove)
        changes_.erase(it);  // created and removed in one transaction: nothing happened
    else if (cur == Change::Op::Add)
        ;  // add + update = add
    else
        cur = op;  // update + update = update; update + remove = remove
}

std::vector<Change> EditTxn::changes() const {
    std::vector<Change> out;
    out.reserve(changes_.size());
    for (const auto& [id, op] : changes_) out.push_back({op, id});
    if (projectChanged_) out.push_back({Change::Op::Update, kProject});
    return out;
}

void EditTxn::copiedPeer(Id made, Id original, const std::vector<Id>& bundle) {
    if (!bundle.empty())
        copiedPeers_[made] = {bundle, original};
    else if (const auto from = copiedPeers_.find(original); from != copiedPeers_.end())
        copiedPeers_[made] = CopiedPeer(from->second);
}

void EditTxn::removeDependents(Id object) {
    switch (object.kind) {
        case Kind::Envelope:
            removeWhere<AutomationItem>([&](const auto& item) { return item.envelope == object; });
            return;
        case Kind::Track:
        case Kind::Take:
        case Kind::Route:
        case Kind::Fx:
        case Kind::Module:
        case Kind::Group:
            break;
        default:
            return;
    }
    removeWhere<Envelope>([&](const auto& env) { return env.target.object == object; });
    removeWhere<Modulation>(
        [&](const auto& m) { return m.source.module == object || m.target.object == object; });
    if (object.kind == Kind::Fx)
        removeWhere<Route>([&](const auto& route) { return route.to.fx == object; });
}

Status EditTxn::updateViews() const {
    auto& s = draft_;
    if (!s.context.sameStorage(s.contextView->source))
        s.contextView = std::make_shared<const ContextView>(buildContextView(s.context));
    if (!s.tempo.empty() && !s.meters.empty() && s.tempo.sameStorage(s.timeMap->sourceTempo) &&
        s.meters.sameStorage(s.timeMap->sourceMeters))
        return {};

    // Derive the time map from the tempo points and meter changes.
    std::vector<time::TempoPoint> tempo;
    for (const auto& e : s.tempo)
        tempo.push_back({e.value->beat, e.value->bpm,
                         e.value->ramp ? time::TempoShape::Ramp : time::TempoShape::Step});
    std::sort(tempo.begin(), tempo.end(),
              [](const auto& a, const auto& b) { return a.beat < b.beat; });
    std::vector<time::MeterChange> meter;
    for (const auto& e : s.meters)
        meter.push_back({e.value->bar, e.value->numerator, e.value->denominator});
    std::sort(meter.begin(), meter.end(),
              [](const auto& a, const auto& b) { return a.bar < b.bar; });
    auto map = time::TimeMap::create(std::move(tempo), std::move(meter));
    if (!map) {
        Error e = std::move(map).error();
        e.code = "model.invariant";
        return e;
    }
    s.timeMap =
        std::make_shared<const SessionTimeMap>(SessionTimeMap{std::move(*map), s.tempo, s.meters});
    return {};
}

void EditTxn::copiedThrough(std::size_t first, const Created& prepared) {
    for (std::size_t k = first; k < created_.size(); ++k) {
        const auto copy = created_.of.find(created_[k]);
        if (copy == created_.of.end()) continue;
        std::optional<Id> of = copy->second;
        while (of && std::ranges::find(prepared, *of) != prepared.end()) {
            const auto from = prepared.of.find(*of);
            of = from == prepared.of.end() ? std::nullopt : std::optional(from->second);
        }
        if (of)
            copy->second = *of;
        else
            created_.of.erase(copy);
    }
}

Session EditTxn::preview() const {
    // An incomplete tempo edit still previews against the base timeline.
    if (!updateViews()) draft_.timeMap = base_.timeMap;
    return draft_;
}

Status EditTxn::validateEdit(double playbackRate, const EditFields& fields) {
    // Permit a step to leave intermediate tempo edits for a later step to finish.
    if (!updateViews()) draft_.timeMap = base_.timeMap;
    const bool live = playbackRate > draft_.project->sampleRate;
    auto check = [&]() -> Status {
        if (!live) return validateNumeric(draft_);
        auto session = draft_;
        auto project = *session.project;
        project.sampleRate = playbackRate;
        session.project = std::make_shared<const Project>(std::move(project));
        return validateNumeric(session);
    };
    if (auto valid = check(); !valid) {
        // Only numeric errors point at supplied fields. Group errors keep the full model path.
        auto error = std::move(valid).error();
        const auto field = error.path.substr(error.path.rfind('/') + 1);
        if (fields && fields().find(field)) error.path = "/" + field;
        return error;
    }
    SUPPLE_TRY(validateGroups(draft_));
    editValidated_ = !live;
    return {};
}

Result<Session> EditTxn::commit(Source source) {
    if (committed_) return Error("model.txn", "transaction already committed");
    committed_ = true;
    if (source == Source::Command) SUPPLE_TRY(validateStripRules(draft_));
    SUPPLE_TRY(updateViews());
    if (linksCopies_ && !copiedPeers_.empty())
        linkCopiedPeers(*this, Session(draft_), copiedPeers_);
    SUPPLE_TRY(checkStructure(draft_, editValidated_, source));
    if (source != Source::Migration) SUPPLE_TRY(validateFrozenEdit(base_, draft_));
    if (source == Source::Command) dropUnusedStates(draft_, &base_);
    return draft_;
}

}  // namespace supple::model
