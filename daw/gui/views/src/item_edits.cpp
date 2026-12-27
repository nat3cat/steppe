// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// The edits ItemGestures offers without a drag: the clipboard, splitting,
// consolidating and deleting items, the selected automation points, and files
// dropped on the lanes.
#include "item_crossfades.h"
#include "item_gestures_internal.h"

#include <algorithm>
#include <cctype>
#include <iterator>
#include <map>
#include <set>

#include "supple/model/active_take.h"
#include "supple/model/groups.h"
#include "supple/model/item_edits.h"
#include "supple/ui/root.h"

namespace supple::views {
namespace {

Error noItems() { return Error("action.selection", "select items first"); }
Error noPoints() { return Error("action.selection", "select automation points first"); }
Error notAtPlayhead(bool audio) {
    return Error(
        "gui.item.playhead",
        std::string("the playhead is not inside a selected ") + (audio ? "audio " : "") + "item",
        {}, "move the playhead into an item that is selected");
}

}  // namespace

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
    const auto id = idIn(*r, "item");
    if (!id) return Error("gui.new_midi", "item.add returned no item");
    select({*id});
    if (onOpenMidi) onOpenMidi(*id);
    return *id;
}

std::vector<EditStep> ItemGestures::removals(const std::vector<model::Id>& items) const {
    std::vector<EditStep> steps;
    for (const model::Id id : items)
        steps.push_back({"item.remove", json::Value::object({{"item", id.str()}})});
    if (autoCrossfade) setFades(takenBack(view_.session(), {items.begin(), items.end()}), steps);
    return steps;
}

ItemGestures::Clip ItemGestures::clip() const {
    Clip c;
    c.generation = view_.projectGeneration();
    if (projectGeneration && projectGeneration() != c.generation) return c;
    const model::Session& s = view_.session();
    c.version = s.version;
    if (pinVersion) c.pin = pinVersion(c.version);
    c.now = view_.noteIds();
    // The rows that hold items, in order: channels and masters' lanes (ADR-0056).
    std::vector<model::Id> channels;
    for (const auto& row : view_.trackLayout().rows())
        if (holdsItem(s, row, nullptr)) channels.push_back(row.track);
    std::ptrdiff_t first = static_cast<std::ptrdiff_t>(channels.size());
    for (auto id : selection()) {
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
        copyAutomation(c);
    }
    return c;
}

Status ItemGestures::copySelection() {
    Clip c = clip();
    if (c.items.empty()) return noItems();
    clipboard_ = std::move(c);
    return {};
}

Status ItemGestures::cutSelection() {
    Clip c = clip();
    if (c.items.empty()) return noItems();
    if (!run) return {};
    std::vector<Goes> away;
    std::vector<model::Id> items;
    for (const auto& e : c.items) {
        away.push_back({e.item, std::nullopt, e.track});
        items.push_back(e.item);
    }
    std::vector<EditStep> steps = removals(items);
    std::ranges::move(automationAlong(away, false).steps, std::back_inserter(steps));
    auto r = run(c.items.size() == 1 ? "Cut item" : "Cut items", steps);
    if (!r) return std::move(r).error();
    clipboard_ = std::move(c);
    clearPoints();
    select({});
    return {};
}

Status ItemGestures::paste(double atBeat, std::optional<model::Id> track) {
    if (!canPaste()) {
        clearClipboard();
        return Error("gui.clipboard.empty", "no items are copied", {},
                     "select items and copy them first");
    }
    return pasteClip(clipboard_, atBeat, track,
                     clipboard_.items.size() == 1 ? "Paste item" : "Paste items");
}

Status ItemGestures::duplicateSelection() {
    Clip c = clip();
    if (c.items.empty()) return noItems();
    double end = 0;
    for (const auto& e : c.items) end = std::max(end, e.end);
    return pasteClip(c, end, std::nullopt,
                     c.items.size() == 1 ? "Duplicate item" : "Duplicate items");
}

Status ItemGestures::pasteClip(const Clip& c, double atBeat, std::optional<model::Id> track,
                               const std::string& label) {
    if (!run) return {};
    std::vector<model::Id> channels;
    std::vector<bool> masters;  // a master's lane takes audio items only
    for (const auto& row : view_.trackLayout().rows())
        if (holdsItem(view_.session(), row, nullptr)) {
            channels.push_back(row.track);
            masters.push_back(row.type == model::StripType::Master);
        }
    if (!track && c.anchorTrack) track = c.now(*c.anchorTrack);
    const auto anchor = std::find(channels.begin(), channels.end(), track);
    double start = 1e300;
    for (const auto& entry : c.items) start = std::min(start, entry.position);
    const model::Session& s = view_.session();
    const model::Session& copied = c.pin ? *c.pin : s;
    std::vector<Placed> placed;
    std::size_t dropped = 0;
    for (const auto& e : c.items) {
        const auto target = (anchor - channels.begin()) + e.channelOffset;
        if (anchor == channels.end() || target < 0 ||
            static_cast<std::size_t>(target) >= channels.size() ||
            (!e.audio && masters[static_cast<std::size_t>(target)])) {
            ++dropped;
            continue;
        }
        const std::string ref = "copy/" + std::to_string(placed.size());
        const model::Id to = channels[static_cast<std::size_t>(target)];
        const double beat = std::max(0.0, atBeat + (e.position - start));
        if (itemOf(copied, e.item))
            placed.push_back(placedAt(copied, s, e.item, ref, true, to, beat));
        else  // removed since, and only the engine still has it
            placed.push_back({.ref = ref,
                              .source = e.item,
                              .copy = true,
                              .track = to,
                              .start = beat,
                              .end = beat,
                              .fades = false});
    }
    auto args = json::Value::object({{"version", static_cast<std::int64_t>(c.version)}});
    if (placed.empty())
        return Error("gui.clipboard.targets",
                     "paste dropped " + std::to_string(dropped) + " items: no target track", {},
                     "select a target track with enough tracks below it");
    auto fades = autoCrossfade ? crossfades(s, placed) : std::map<std::string, Fades>{};
    args["items"] = json::Value::array();
    for (const Placed& p : placed) {
        auto item = json::Value::object(
            {{"item", p.source.str()}, {"track", p.track.str()}, {"position", p.start}});
        if (const auto own = fades.extract(p.ref)) {
            if (own.mapped().in) item["fade_in"] = *own.mapped().in;
            if (own.mapped().out) item["fade_out"] = *own.mapped().out;
        }
        args["items"].push_back(std::move(item));
    }
    // The items they landed on and the automation first: the answer read is the last step's.
    std::vector<EditStep> steps =
        automationPaste(c, atBeat, [&](std::ptrdiff_t channelOffset) -> std::optional<model::Id> {
            const auto target = (anchor - channels.begin()) + channelOffset;
            if (target < 0 || static_cast<std::size_t>(target) >= channels.size()) return {};
            return channels[static_cast<std::size_t>(target)];
        });
    setFades(fades, steps);
    steps.push_back({"item.paste", std::move(args)});
    auto r = run(label, steps);
    if (!r) return std::move(r).error();
    clearPoints();
    select(idsIn(*r, "items"));
    if (dropped && onError)
        onError(Error("gui.clipboard.targets", "paste dropped " + std::to_string(dropped) +
                                                   " items without a target track"));
    return {};
}

Status ItemGestures::deleteSelection() {
    if (selection().empty()) return noItems();
    if (!run) return {};
    auto r = run(selection().size() == 1 ? "Delete item" : "Delete items", removals(selection()));
    if (!r) return r.error();
    select({});
    return {};
}

bool ItemGestures::canConsolidate() const {
    return static_cast<bool>(model::consolidationGroups(view_.session(), selection()));
}
bool ItemGestures::canHeal() const {
    return static_cast<bool>(model::healingGroups(view_.session(), selection()));
}
void ItemGestures::consolidateSelection() {
    if (onConsolidate) onConsolidate(selection());
}
Status ItemGestures::healSelection() {
    if (selection().size() < 2)
        return Error("action.selection", "select the items on both sides of a split first");
    if (!run) return {};
    auto args = json::Value::object({{"items", json::Value::array()}});
    for (auto id : selection()) args["items"].push_back(id.str());
    auto result = run("Heal splits", {{"item.heal", std::move(args)}});
    if (!result) return result.error();
    select(idsIn(*result, "items"));
    return {};
}

Status ItemGestures::splitSelection(bool zeroCrossing) {
    if (selection().empty()) return noItems();
    if (!run) return {};
    const auto& s = view_.session();
    const double seconds = view_.playhead();
    std::set<model::Id> visited;
    std::vector<EditStep> steps;
    for (auto id : selection()) {
        if (visited.contains(id)) continue;
        const auto* item = s.items.find(id);
        if (!item) continue;
        const auto span = model::itemSpan(s, *item);
        if (!(seconds > span.startSec && seconds < span.endSec)) continue;
        const auto* take = model::activeTake(s, item);
        if (zeroCrossing && (!take || !take->source || take->source->kind != model::Kind::Media))
            continue;
        for (auto peer : model::linkedItems(s, id)) visited.insert(peer);
        auto args = json::Value::object({{"item", id.str()}, {"at", s.timeMap->beatAt(seconds)}});
        if (zeroCrossing) args["snap"] = "zero_crossing";
        steps.push_back({"item.split", std::move(args)});
    }
    if (steps.empty()) return notAtPlayhead(zeroCrossing);
    auto result = run(zeroCrossing ? "Split at prior zero crossing" : "Split at cursor", steps);
    if (!result) return result.error();
    return {};
}

Status ItemGestures::addStretchMarkerAtCursor() {
    if (selection().empty()) return noItems();
    if (!run) return {};
    const auto& s = view_.session();
    const double cursor = view_.playhead();
    std::set<model::Id> visited;
    std::vector<EditStep> steps;
    for (auto id : selection()) {
        const auto* item = s.items.find(id);
        const auto* take = model::activeTake(s, item);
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
    if (steps.empty()) return notAtPlayhead(true);
    auto result = run("Add stretch marker at cursor", steps);
    if (!result) return result.error();
    return {};
}

std::vector<model::EnvPoint> ItemGestures::selectedPoints(model::Id envId) const {
    const auto sel = pointSel_.find(envId);
    const model::Envelope* env =
        sel != pointSel_.end() ? view_.session().envelopes.find(envId) : nullptr;
    if (!env) return {};
    std::vector<model::EnvPoint> out, room;
    const auto& points = beatPoints(view_.session(), *env, room);
    for (std::size_t i : selectedIndices(points, sel->second)) out.push_back(points[i]);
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
    std::vector<model::EnvPoint> room;
    if (const model::Envelope* en = view_.session().envelopes.find(env))
        selectPoints(env, beatPoints(view_.session(), *en, room));
}

void ItemGestures::clearPoints() {
    if (!pointEnv_ && pointSel_.empty()) return;
    pointEnv_.reset();
    pointSel_.clear();
    mixed_ = false;
    if (root_) root_->requestAnimationFrame();
}

void ItemGestures::renamePoints(const Selection::Renamed& now) {
    PointSelection points;
    for (auto& [env, selected] : pointSel_)
        if (const auto to = now(env)) points.emplace(*to, std::move(selected));
    const bool mixed = mixed_;
    selectPoints(std::move(points), pointEnv_ ? now(*pointEnv_) : std::nullopt);
    mixed_ = mixed;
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
        std::vector<model::EnvPoint> room;
        const model::Session& s = view_.session();
        edits.push_back(
            {id, views::deletePoints(beatPoints(s, *s.envelopes.find(id), room), picked)});
    }
    return edits;
}

Status ItemGestures::deletePoints() {
    std::size_t count = 0;
    const EnvEdits edits = pointDeletions(&count);
    if (edits.empty()) return noPoints();
    return setPoints(edits, count == 1 ? "Delete envelope point" : "Delete envelope points");
}

Status ItemGestures::deleteAll() {
    if (!run) return Error("gui.unwired", "no command runner");
    std::size_t count = 0;
    const EnvEdits edits = pointDeletions(&count);
    // The points first: a take envelope goes with its item.
    std::vector<EditStep> steps = pointSteps(edits);
    std::ranges::move(removals(selection()), std::back_inserter(steps));
    if (steps.empty()) return {};
    if (auto r = run("Delete items and envelope points", steps); !r) return r.error();
    adoptPoints(edits);
    select({});
    return {};
}

Status ItemGestures::copyPoints() {
    PointClip clip;
    clip.now = view_.noteIds();
    double earliest = 0;
    for (model::Id id : pointEnvelopes()) {
        const model::Envelope* env = view_.session().envelopes.find(id);
        const auto frame = envFrame(view_, id, *env);
        const auto picked = selectedPoints(id);
        if (!frame || picked.empty()) continue;
        const double at = frame->offsetBeats + picked.front().pos;  // in time order
        earliest = clip.parts.empty() ? at : std::min(earliest, at);
        std::vector<model::EnvPoint> room;
        clip.parts.push_back({id,
                              views::copyPoints(beatPoints(view_.session(), *env, room), picked,
                                                frame->scale, envUnit(*env, frame->scale)),
                              at});
    }
    if (clip.parts.empty()) return noPoints();
    for (auto& part : clip.parts) part.at -= earliest;
    pointClip_ = std::move(clip);
    return {};
}

Status ItemGestures::cutPoints() {
    SUPPLE_TRY(copyPoints());
    return deletePoints();
}

ItemGestures::EnvEdits ItemGestures::pointPastes(const PointClip& clip, double atBeat,
                                                 std::optional<model::Id> only) const {
    EnvEdits edits;
    for (const auto& part : clip.parts) {
        const auto target = only ? only : clip.now(part.env);
        const model::Envelope* env = target ? view_.session().envelopes.find(*target) : nullptr;
        const auto frame = env ? envFrame(view_, *target, *env) : std::nullopt;
        if (!frame) continue;
        // Points are beats from the envelope's start (a take envelope: its item's).
        std::vector<model::EnvPoint> room;
        edits.push_back(
            {*target, views::pastePoints(beatPoints(view_.session(), *env, room), part.clip,
                                         atBeat + part.at - frame->offsetBeats, frame->scale,
                                         envUnit(*env, frame->scale))});
    }
    return edits;
}

Status ItemGestures::pastePoints(double atBeat, std::optional<model::Id> envId) {
    if (pointClip_.parts.empty())
        return Error("gui.clipboard.empty", "no automation points are copied", {},
                     "select automation points and copy them first");
    const bool one = pointClip_.parts.size() == 1;
    const std::optional<model::Id> only = !one ? std::nullopt : envId ? envId : pointEnv_;
    const EnvEdits edits = one && !only ? EnvEdits{} : pointPastes(pointClip_, atBeat, only);
    if (edits.empty() && one)
        return Error("gui.points.targets", "select an automation lane for the copied points");
    if (edits.empty())
        return Error("gui.points.targets", "the envelopes of the copied points aren't here", {},
                     "copy one envelope's points, and select the envelope to paste them into");
    std::size_t count = 0;
    for (const auto& edit : edits) count += edit.second.selected.size();
    return setPoints(edits, count == 1 ? "Paste envelope point" : "Paste envelope points");
}

Status ItemGestures::shapePoints(model::PointShape shape) {
    EnvEdits edits;
    const model::Session& s = view_.session();
    for (model::Id id : pointEnvelopes()) {
        std::vector<model::EnvPoint> room;
        edits.push_back({id, views::shapePoints(beatPoints(s, *s.envelopes.find(id), room),
                                                selectedPoints(id), shape)});
    }
    return setPoints(edits, "Envelope point shape");
}

void ItemGestures::drop(const std::vector<std::filesystem::path>& files, ui::Point at,
                        ImportEnded ended) {
    if (files.empty()) return;
    const LauncherPane& pane = view_.launcherPane();
    if (pane.visibleInTree() && pane.bounds().contains(at)) {
        const LauncherPane::Hit cell = pane.hitAt(at);
        if (cell.scene) {
            if (onImportClips) onImportClips(files, cell.track, *cell.scene, std::move(ended));
            return;
        }
        const Error nowhere("gui.launcher.drop", "There is no cell for a clip here", {},
                            "drop files on a channel's cell, or on the lanes");
        if (ended)
            ended(nowhere);
        else if (onError)
            onError(nowhere);
        return;
    }
    if (!onImport) return;
    const double position = view_.lanesRect().contains(at)
                                ? std::max(0.0, snap(beatAtX(at.x), false))
                                : view_.session().timeMap->beatAt(view_.playhead());
    std::optional<model::Id> track;
    if (const auto row = view_.bounds().contains(at) ? view_.rowAt(at.y) : std::nullopt;
        row && holdsItem(view_.session(), view_.trackLayout().rows()[*row], nullptr))
        track = view_.trackLayout().rows()[*row].track;
    onImport(files, track, position, std::move(ended));
}

}  // namespace supple::views
