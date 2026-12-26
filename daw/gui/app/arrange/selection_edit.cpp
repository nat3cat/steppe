// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "arrange/selection_edit.h"
#include "supple/model/groups.h"

#include <algorithm>
#include <iterator>
#include <set>
#include <vector>

namespace supple::gui {
namespace {

constexpr double kSilenceDb = -150.0, kTopDb = 12.0;
constexpr const char* kShared[] = {"mute",         "solo",     "armed",        "monitor",
                                   "phase_invert", "mono",     "record_input", "record_midi",
                                   "volume_db",    "pan",      "width",        "pan_left",
                                   "pan_right",    "pan_mode", "pan_law"};

const model::Track* trackOf(const model::Session& s, const std::string& text) {
    const auto id = model::Id::parse(text);
    return id ? s.tracks.find(*id) : nullptr;
}

}  // namespace

Result<json::Value> SelectionEdit::set(json::Value args, const std::string& gesture) {
    const auto origin = cmd::Origin::gui("gui", gesture);
    if (const auto* bypass = args.find("bypass_groups"); bypass && bypass->asBool())
        return commands_.tryRun("track.set", std::move(args), origin);
    const auto* named = args.find("track");
    const std::string track = named && named->isString() ? named->asString() : std::string();
    const model::Session s = commands_.app().head();
    const auto* source = trackOf(s, track);
    if (!source) return commands_.tryRun("track.set", std::move(args), origin);
    std::vector<std::string> seeds{track};
    const bool shared = std::any_of(std::begin(kShared), std::end(kShared),
                                    [&](const char* k) { return args.find(k) != nullptr; });
    if (const auto id = model::Id::parse(track); shared && id && selection_.hasTrack(*id))
        for (model::Id other : selection_.tracksIn(s))  // the touched member drives its component
            if (other != *id) seeds.push_back(other.str());
    std::map<std::string, json::Value> edits;
    std::map<std::string, std::string> relativeLevel;
    std::map<std::string, std::map<std::string, std::string>> relativePan;
    for (const auto& seed : seeds) edits[seed] = args;
    for (const char* field : {"volume_db", "pan", "width", "pan_left", "pan_right", "pan_mode",
                              "pan_law", "mute", "solo", "armed", "monitor"}) {
        const auto* value = args.find(field);
        if (!value) continue;
        const std::string attribute = std::string_view(field) == "volume_db" ? "volume" : field;
        std::set<std::string> covered;
        for (const auto& seed : seeds) {
            if (covered.contains(seed)) continue;
            const auto id = model::Id::parse(seed);
            if (!id) continue;
            const auto targets = model::linkedTracks(s, *id, attribute);
            for (auto target : targets) {
                const auto text = target.str();
                if (!edits.contains(text)) edits[text] = json::Value::object();
                edits[text][field] = *value;
                covered.insert(text);
                if (targets.size() > 1) {
                    if (attribute == "volume") relativeLevel[text] = seed;
                    if (attribute == "pan" || attribute == "width" || attribute == "pan_left" ||
                        attribute == "pan_right")
                        relativePan[field][text] = seed;
                }
            }
        }
    }
    const bool level = args.find("volume_db"), pan = args.find("pan") || args.find("width") ||
                                                     args.find("pan_left") ||
                                                     args.find("pan_right");
    // A control moves from where it stands on the screen, which a curve may decide.
    const auto automated = level || pan ? automation_.read() : views::AutomatedControls{};
    const auto shown = [&](const std::string& id) {
        model::Track room;
        return views::shownTrack(automated, *model::Id::parse(id), *trackOf(s, id), room);
    };
    if (!gesture.empty() && (level || pan) && gesture != gesture_) {
        gesture_ = gesture;
        start_.clear();
        for (const auto& [id, unused] : edits) {
            (void)unused;
            if (trackOf(s, id)) start_[id] = shown(id);
        }
    }
    const bool drag = !gesture.empty() && gesture == gesture_ && start_.contains(track);
    std::string replaced;
    const auto* audio = args.find("record_input");
    const auto* midi = args.find("record_midi");
    if (seeds.size() > 1 && ((audio && !audio->isNull()) || (midi && !midi->isNull())))
        for (const auto& seed : seeds) {
            const auto* t = trackOf(s, seed);
            const auto* route = t && t->record.input ? s.routes.find(*t->record.input) : nullptr;
            if (route && route->from.module)
                replaced +=
                    (replaced.empty() ? "" : ", ") + model::trackLabel(s, *model::Id::parse(seed));
        }
    json::Value last = json::Value::object();
    auto apply = [&]() -> Status {
        for (auto& [id, each] : edits) {
            const auto* t = trackOf(s, id);
            if (!t) continue;
            each["track"] = id;
            each["bypass_groups"] = true;
            if (t->type != model::StripType::Channel && id != track) {
                for (const char* field : {"monitor", "record_input", "record_midi", "record_rack"})
                    each.asObject().erase(field);
                // Masters are armed to record their output (ADR-0056); busses never.
                if (t->type == model::StripType::Buss) each.asObject().erase("armed");
            }
            const auto start = drag && start_.contains(id) ? start_.at(id) : shown(id);
            if (each.find("volume_db") && (drag || relativeLevel.contains(id))) {
                const auto& driver = drag ? track : relativeLevel.at(id);
                const double ref = drag ? start_.at(track).volumeDb : shown(driver).volumeDb;
                const double desired = args["volume_db"].asDouble();
                each["volume_db"] =
                    desired <= kSilenceDb ? kSilenceDb
                    : (ref <= kSilenceDb || start.volumeDb <= kSilenceDb)
                        ? (id == driver ? desired : start.volumeDb)
                        : std::clamp(start.volumeDb + desired - ref, kSilenceDb, kTopDb);
            }
            for (const auto& [field, member] : {std::pair{"pan", &model::Track::pan},
                                                {"width", &model::Track::width},
                                                {"pan_left", &model::Track::panLeft},
                                                {"pan_right", &model::Track::panRight}}) {
                if (each.find(field) && (drag || relativePan[field].contains(id))) {
                    const double ref =
                        drag ? start_.at(track).*member : shown(relativePan[field].at(id)).*member;
                    each[field] =
                        std::clamp(start.*member + args[field].asDouble() - ref, -100.0, 100.0);
                }
            }
            if (t->type == model::StripType::Master && id != track)
                for (const char* field : {"width", "pan_left", "pan_right", "pan_mode", "pan_law"})
                    each.asObject().erase(field);
            auto one = commands_.tryRun("track.set", each, origin);
            if (!one) return std::move(one).error();
            last = std::move(*one);
        }
        return {};
    };
    if (edits.size() <= 1)
        SUPPLE_TRY(apply());
    else
        SUPPLE_TRY(commands_.tryTransact("Edit " + std::to_string(edits.size()) + " tracks", apply,
                                         origin));
    if (!replaced.empty()) commands_.notices().say("Replaced rack inputs on " + replaced);
    return last;
}

void SelectionEdit::run(json::Value args, const std::string& gesture) {
    if (const auto done = set(std::move(args), gesture); !done)
        commands_.notices().error(done.error());
}

}  // namespace supple::gui
