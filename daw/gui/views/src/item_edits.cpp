// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// The edits ItemGestures offers without a drag: the clipboard, splitting,
// consolidating and deleting items, the selected automation points, and files
// dropped on the lanes.
#include "item_gestures_internal.h"

#include <algorithm>
#include <cctype>
#include <set>

#include "supple/model/groups.h"
#include "supple/model/item_edits.h"
#include "supple/ui/root.h"

namespace supple::views {

Result<model::Id> ItemGestures::newMidiItem(model::Id track, double fromBeat,
                                            std::optional<double> toBeat) {
    if (!run) return Error("gui.unwired", "no command runner");
    const model::Session& s = view_.session();
    const int bar = s.timeMap->barBeat(std::max(0.0, fromBeat)).bar;
    const double start = s.timeMap->beatOfBar(bar);
    const double oneBar = s.timeMap->beatOfBar(bar + 1) - start;
    const double length = std::max(oneBar, toBeat.value_or(0.0) - start);
    auto args = json::Value::object(
        {{"track", track.str()}, {"bar", static_cast<std::int64_t>(bar)}, {"length", length}});
    args["notation"] = "voice midi; 1: r:*";  // an empty MIDI source (a bar of rest)
    args["name"] = "MIDI";
    auto r = run("New MIDI item", {{"item.add", std::move(args)}});
    if (!r) return std::move(r).error();
    const json::Value* item = r->find("item");
    const auto id = item && item->isString() ? model::Id::parse(item->asString()) : std::nullopt;
    if (!id) return Error("gui.new_midi", "item.add returned no item");
    selection_ = {*id};
    changed();
    if (onOpenMidi) onOpenMidi(*id);
    return *id;
}

ItemGestures::Clip ItemGestures::clip() const {
    Clip c;
    c.generation = view_.projectGeneration();
    if (projectGeneration && projectGeneration() != c.generation) return c;
    const model::Session& s = view_.session();
    c.version = s.version;
    if (pinVersion) c.pin = pinVersion(c.version);
    // The rows that hold items, in order: channels and masters' lanes (ADR-0057).
    std::vector<model::Id> channels;
    for (const auto& row : view_.trackLayout().rows())
        if (holdsItem(s, row, nullptr)) channels.push_back(row.track);
    std::ptrdiff_t first = static_cast<std::ptrdiff_t>(channels.size());
    for (auto id : selection_) {
        const auto* item = itemOf(s, id);
        if (!item) continue;
        const auto found = std::find(channels.begin(), channels.end(), item->track);
        if (found == channels.end()) continue;
        const auto index = found - channels.begin();
        first = std::min(first, index);
        c.items.push_back({id, startBeat(s, *item), startBeat(s, *item) + lengthBeats(s, *item),
                           item->track, index, audioItem(s, *item)});
    }
    if (!c.items.empty()) {
        c.anchorTrack = channels[static_cast<std::size_t>(first)];
        for (auto& item : c.items) item.channelOffset -= first;
    }
    return c;
}

void ItemGestures::copySelection() {
    Clip c = clip();
    if (!c.items.empty()) clipboard_ = std::move(c);
}

Status ItemGestures::cutSelection() {
    Clip c = clip();
    if (c.items.empty() || !run) return {};
    std::vector<EditStep> steps;
    for (const auto& e : c.items) {
        auto args = json::Value::object({{"item", e.item.str()}});
        steps.push_back({"item.remove", std::move(args)});
    }
    auto r = run(c.items.size() == 1 ? "Cut item" : "Cut items", steps);
    if (!r) return std::move(r).error();
    clipboard_ = std::move(c);
    selection_.clear();
    changed();
    return {};
}

Status ItemGestures::paste(double atBeat, std::optional<model::Id> track) {
    if (!canPaste()) clearClipboard();
    return pasteClip(clipboard_, atBeat, track,
                     clipboard_.items.size() == 1 ? "Paste item" : "Paste items");
}

Status ItemGestures::duplicateSelection() {
    Clip c = clip();
    if (c.items.empty()) return {};
    double end = 0;
    for (const auto& e : c.items) end = std::max(end, e.end);
    return pasteClip(c, end, std::nullopt,
                     c.items.size() == 1 ? "Duplicate item" : "Duplicate items");
}

Status ItemGestures::pasteClip(const Clip& c, double atBeat, std::optional<model::Id> track,
                               const std::string& label) {
    if (c.items.empty() || !run) return {};
    std::vector<model::Id> channels;
    std::vector<bool> masters;  // a master's lane takes audio items only (ADR-0057)
    for (const auto& row : view_.trackLayout().rows())
        if (holdsItem(view_.session(), row, nullptr)) {
            channels.push_back(row.track);
            masters.push_back(row.type == model::StripType::Master);
        }
    const auto anchor = std::find(channels.begin(), channels.end(),
                                  track.value_or(c.anchorTrack.value_or(model::Id{})));
    double start = 1e300;
    for (const auto& entry : c.items) start = std::min(start, entry.position);
    json::Value placements = json::Value::array();
    std::size_t dropped = 0;
    for (const auto& e : c.items) {
        const auto target = (anchor - channels.begin()) + e.channelOffset;
        if (anchor == channels.end() || target < 0 ||
            static_cast<std::size_t>(target) >= channels.size() ||
            (!e.audio && masters[static_cast<std::size_t>(target)])) {
            ++dropped;
            continue;
        }
        placements.push_back(
            json::Value::object({{"item", e.item.str()},
                                 {"track", channels[static_cast<std::size_t>(target)].str()},
                                 {"position", std::max(0.0, atBeat + (e.position - start))}}));
    }
    auto args = json::Value::object({{"version", static_cast<std::int64_t>(c.version)}});
    if (placements.asArray().empty())
        return Error("gui.clipboard.targets",
                     "paste dropped " + std::to_string(dropped) + " items: no target track", {},
                     "select a target track with enough tracks below it");
    args["items"] = std::move(placements);
    auto r = run(label, {{"item.paste", std::move(args)}});
    if (!r) return std::move(r).error();
    selection_.clear();
    if (const json::Value* made = r->find("items"); made && made->isArray())
        for (const json::Value& id : made->asArray())
            if (auto parsed = model::Id::parse(id.asString())) selection_.push_back(*parsed);
    changed();
    if (dropped && onError)
        onError(Error("gui.clipboard.targets", "paste dropped " + std::to_string(dropped) +
                                                   " items without a target track"));
    return {};
}

Status ItemGestures::deleteSelection() {
    if (selection_.empty() || !run) return {};
    std::vector<EditStep> steps;
    for (model::Id item : selection_) {
        auto args = json::Value::object({{"item", item.str()}});
        steps.push_back({"item.remove", std::move(args)});
    }
    auto r = run(selection_.size() == 1 ? "Delete item" : "Delete items", steps);
    if (!r) return r.error();
    selection_.clear();
    changed();
    return {};
}

bool ItemGestures::canConsolidate() const {
    return static_cast<bool>(model::consolidationGroups(view_.session(), selection_));
}
bool ItemGestures::canHeal() const {
    return static_cast<bool>(model::healingGroups(view_.session(), selection_));
}
void ItemGestures::consolidateSelection() {
    if (onConsolidate) onConsolidate(selection_);
}
Status ItemGestures::healSelection() {
    if (!run) return {};
    auto args = json::Value::object({{"items", json::Value::array()}});
    for (auto id : selection_) args["items"].push_back(id.str());
    auto result = run("Heal splits", {{"item.heal", std::move(args)}});
    if (!result) return result.error();
    selection_.clear();
    if (const auto* items = result->find("items"))
        for (const auto& item : items->asArray())
            if (auto id = model::Id::parse(item.asString())) selection_.push_back(*id);
    changed();
    return {};
}

Status ItemGestures::splitSelection(bool zeroCrossing) {
    if (!run) return {};
    const auto& s = view_.session();
    const double seconds = view_.playhead();
    std::set<model::Id> visited;
    std::vector<EditStep> steps;
    for (auto id : selection_) {
        if (visited.contains(id)) continue;
        const auto* item = s.items.find(id);
        if (!item) continue;
        const auto span = model::itemSpan(s, *item);
        if (!(seconds > span.startSec && seconds < span.endSec)) continue;
        const auto* take = item->activeTake ? s.takes.find(*item->activeTake) : nullptr;
        if (zeroCrossing && (!take || !take->source || take->source->kind != model::Kind::Media))
            continue;
        for (auto peer : model::linkedItems(s, id)) visited.insert(peer);
        auto args = json::Value::object({{"item", id.str()}, {"at", s.timeMap->beatAt(seconds)}});
        if (zeroCrossing) args["snap"] = "zero_crossing";
        steps.push_back({"item.split", std::move(args)});
    }
    if (steps.empty()) return {};
    auto result = run(zeroCrossing ? "Split at prior zero crossing" : "Split at cursor", steps);
    if (!result) return result.error();
    return {};
}

Status ItemGestures::addStretchMarkerAtCursor() {
    if (!run) return {};
    const auto& s = view_.session();
    const double cursor = view_.playhead();
    std::set<model::Id> visited;
    std::vector<EditStep> steps;
    for (auto id : selection_) {
        const auto* item = s.items.find(id);
        const auto* take = item && item->activeTake ? s.takes.find(*item->activeTake) : nullptr;
        if (!take || !take->source || take->source->kind != model::Kind::Media ||
            visited.contains(*item->activeTake))
            continue;
        const auto span = model::itemSpan(s, *item);
        if (!(cursor > span.startSec && cursor < span.endSec)) continue;
        visited.insert(*item->activeTake);
        visited.insert(take->warpPeers.begin(), take->warpPeers.end());
        auto args = json::Value::object(
            {{"take", item->activeTake->str()}, {"item_pos", cursor - span.startSec}});
        steps.push_back({"take.stretch.add", std::move(args)});
    }
    if (steps.empty()) return {};
    auto result = run("Add stretch marker at cursor", steps);
    if (!result) return result.error();
    return {};
}

std::vector<model::EnvPoint> ItemGestures::selectedPoints(model::Id envId) const {
    const auto sel = pointSel_.find(envId);
    const model::Envelope* env =
        sel != pointSel_.end() ? view_.session().envelopes.find(envId) : nullptr;
    if (!env) return {};
    std::vector<model::EnvPoint> out;
    for (std::size_t i : selectedIndices(env->points, sel->second)) out.push_back(env->points[i]);
    return out;
}

std::vector<model::EnvPoint> ItemGestures::selectedPoints() const {
    std::vector<model::EnvPoint> out;
    for (const auto& entry : pointSel_) {
        const auto picked = selectedPoints(entry.first);
        out.insert(out.end(), picked.begin(), picked.end());
    }
    return out;
}

std::vector<model::Id> ItemGestures::pointEnvelopes() const {
    std::vector<model::Id> out;
    for (const auto& entry : pointSel_)
        if (!selectedPoints(entry.first).empty()) out.push_back(entry.first);
    return out;
}

void ItemGestures::selectPoints(model::Id env, std::vector<model::EnvPoint> points) {
    selectPoints(PointSelection{{env, std::move(points)}}, env);
}

void ItemGestures::selectPoints(PointSelection points, std::optional<model::Id> last) {
    pointEnv_ = last;
    pointSel_ = std::move(points);
    std::erase_if(pointSel_, [](const auto& entry) { return entry.second.empty(); });
    mixed_ = false;
    if (root_) root_->requestAnimationFrame();
}

void ItemGestures::togglePoint(model::Id env, const model::EnvPoint& point) {
    PointSelection points = pointSel_;  // other lanes' points stay
    points[env] = selectedPoints(env);
    views::togglePoint(points[env], point);
    selectPoints(std::move(points), env);
}

void ItemGestures::selectAllPoints(model::Id env) {
    if (const model::Envelope* en = view_.session().envelopes.find(env))
        selectPoints(env, en->points);
}

void ItemGestures::clearPoints() {
    if (!pointEnv_ && pointSel_.empty()) return;
    pointEnv_.reset();
    pointSel_.clear();
    mixed_ = false;
    if (root_) root_->requestAnimationFrame();
}

std::vector<model::Id> ItemGestures::shownEnvelopes() const {
    const model::Session& s = view_.session();
    std::vector<model::Id> out;
    for (const TrackRow& row : view_.trackLayout().rows())
        if (row.env) out.push_back(*row.env);
    for (const auto& e : s.envelopes)  // drawn on their items
        if (e.value->target.object.kind == model::Kind::Take && e.value->visible)
            out.push_back(e.id);
    return out;
}

std::vector<EditStep> ItemGestures::pointSteps(const EnvEdits& edits) const {
    std::vector<EditStep> steps;
    for (const auto& [env, edit] : edits) {
        steps.push_back(
            {"env.points.set",
             json::Value::object({{"env", env.str()}, {"points", pointsJson(edit.points)}})});
    }
    return steps;
}

void ItemGestures::adoptPoints(const EnvEdits& edits) {
    PointSelection points;
    for (const auto& [env, edit] : edits) points[env] = edit.selected;
    const bool kept = !pointEnv_ || edits.empty() || points.contains(*pointEnv_);
    selectPoints(std::move(points), kept ? pointEnv_ : std::optional(edits.front().first));
}

Status ItemGestures::setPoints(const EnvEdits& edits, const std::string& label) {
    if (!run) return Error("gui.unwired", "no command runner");
    if (edits.empty()) return {};
    if (auto r = run(label, pointSteps(edits)); !r) return r.error();
    adoptPoints(edits);
    return {};
}

ItemGestures::EnvEdits ItemGestures::pointDeletions(std::size_t* count) const {
    EnvEdits edits;
    *count = 0;
    for (model::Id id : pointEnvelopes()) {
        const auto picked = selectedPoints(id);
        *count += picked.size();
        edits.push_back(
            {id, views::deletePoints(view_.session().envelopes.find(id)->points, picked)});
    }
    return edits;
}

Status ItemGestures::deletePoints() {
    std::size_t count = 0;
    const EnvEdits edits = pointDeletions(&count);
    return setPoints(edits, count == 1 ? "Delete envelope point" : "Delete envelope points");
}

Status ItemGestures::deleteAll() {
    if (!run) return Error("gui.unwired", "no command runner");
    std::size_t count = 0;
    const EnvEdits edits = pointDeletions(&count);
    // The points first: a take envelope goes with its item.
    std::vector<EditStep> steps = pointSteps(edits);
    for (model::Id item : selection_) {
        auto args = json::Value::object({{"item", item.str()}});
        steps.push_back({"item.remove", std::move(args)});
    }
    if (steps.empty()) return {};
    if (auto r = run("Delete items and envelope points", steps); !r) return r.error();
    adoptPoints(edits);
    selection_.clear();
    changed();
    return {};
}

void ItemGestures::copyPoints() {
    PointClip clip;
    double earliest = 0;
    for (model::Id id : pointEnvelopes()) {
        const model::Envelope* env = view_.session().envelopes.find(id);
        const auto frame = envFrame(view_, id, *env);
        const auto picked = selectedPoints(id);
        if (!frame || picked.empty()) continue;
        const double at = frame->offsetBeats + picked.front().pos;  // in time order
        earliest = clip.parts.empty() ? at : std::min(earliest, at);
        clip.parts.push_back(
            {id, views::copyPoints(env->points, picked, frame->scale, envUnit(*env, frame->scale)),
             at});
    }
    if (clip.parts.empty()) return;
    for (auto& part : clip.parts) part.at -= earliest;
    pointClip_ = std::move(clip);
}

Status ItemGestures::cutPoints() {
    copyPoints();
    return deletePoints();
}

Status ItemGestures::pastePoints(double atBeat, std::optional<model::Id> envId) {
    const bool one = pointClip_.parts.size() == 1;
    EnvEdits edits;
    std::size_t count = 0;
    for (const auto& part : pointClip_.parts) {
        const std::optional<model::Id> target =
            one ? (envId ? envId : pointEnv_) : std::optional(part.env);
        const model::Envelope* env = target ? view_.session().envelopes.find(*target) : nullptr;
        const auto frame = env ? envFrame(view_, *target, *env) : std::nullopt;
        if (!frame) continue;
        // Points are beats from the envelope's start (a take envelope: its item's).
        edits.push_back({*target, views::pastePoints(env->points, part.clip,
                                                     atBeat + part.at - frame->offsetBeats,
                                                     frame->scale, envUnit(*env, frame->scale))});
        count += part.clip.points.size();
    }
    return setPoints(edits, count == 1 ? "Paste envelope point" : "Paste envelope points");
}

Status ItemGestures::shapePoints(model::PointShape shape) {
    EnvEdits edits;
    for (model::Id id : pointEnvelopes())
        edits.push_back({id, views::shapePoints(view_.session().envelopes.find(id)->points,
                                                selectedPoints(id), shape)});
    return setPoints(edits, "Envelope point shape");
}

const char* importArg(const std::filesystem::path& file) {
    std::string ext = file.extension().string();
    for (char& c : ext) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return ext == ".mid" || ext == ".midi" ? "midi_file" : "audio_file";
}

Status ItemGestures::drop(const std::vector<std::filesystem::path>& files, ui::Point at) {
    if (files.empty() || !run) return {};
    const model::Session& s = view_.session();
    const double position =
        view_.lanesRect().contains(at) ? std::max(0.0, snap(beatAtX(at.x), false)) : 0.0;
    const auto row = rowAt(at.y);
    std::vector<EditStep> steps;
    for (std::size_t i = 0; i < files.size(); ++i) {
        std::string track;
        if (i == 0 && row &&
            holdsItem(view_.session(), view_.trackLayout().rows()[*row], nullptr)) {
            track = view_.trackLayout().rows()[*row].track.str();
        } else {
            auto add = json::Value::object({{"name", files[i].stem().string()}});
            steps.push_back({"track.add", std::move(add)});
            track =
                "$step" + std::to_string(steps.size() - 1) + ".track";  // the runner substitutes it
        }
        auto item = json::Value::object({{"track", track}, {"position", position}});
        item[importArg(files[i])] = files[i].string();
        steps.push_back({"item.add", std::move(item)});
    }
    (void)s;
    auto r = run(files.size() == 1 ? "Drop file" : "Drop files", steps);
    if (!r) return std::move(r).error();
    return {};
}

}  // namespace supple::views
