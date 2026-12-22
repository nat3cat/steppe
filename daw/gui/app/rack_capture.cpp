// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// The rack window's captures: the notes a module plays as a MIDI item, and the
// takes that stay linked to it (docs/specs/rack-link-editor.md).
#include <algorithm>
#include <cmath>

#include "rack_window_internal.h"
#include "supple/ui/widgets.h"
#include "supple/views/modulation_words.h"

namespace supple::gui {

using namespace rack_detail;

std::optional<NoteOutputs> rack_detail::noteOutputs(const rack::ModuleType& type) {
    NoteOutputs o;
    for (int k = 0; k < static_cast<int>(type.outputs().size()); ++k) {
        const auto& port = type.output(k);
        if (port.signal == Signal::Pitch && o.pitch.empty()) o.pitch = port.key;
        if (port.signal == Signal::Gate && o.gate.empty()) o.gate = port.key;
        if (port.key == "velocity") o.velocity = port.key;
    }
    if (o.pitch.empty() || o.gate.empty()) return std::nullopt;
    return o;
}

namespace {

// The bar the playhead is in (1: the song's start).
int playheadBar(engine::EngineApp& app) {
    const auto t = app.transport().state();
    return app.head().timeMap->barBeat(t ? t->beat : 0.0).bar;
}

}  // namespace

void RackWindow::captureNotes(model::Id module, model::Id track, int bars) {
    const model::Session& s = app_.head();
    const model::RackModule* m = s.modules.find(module);
    const auto* type = m && catalog_ ? catalog_->find(m->type) : nullptr;
    const auto outputs = type ? noteOutputs(*type->type) : std::nullopt;
    if (!outputs || capture_) return;
    const int bar = std::max(1, playheadBar(app_));
    const double from = s.timeMap->beatOfBar(bar);
    const double beats = s.timeMap->beatOfBar(bar + bars) - from;
    auto args = json::Value::object({{"rack", m->rack.str()},
                                     {"pitch", module.str() + "." + outputs->pitch},
                                     {"gate", module.str() + "." + outputs->gate}});
    if (!outputs->velocity.empty()) args["velocity"] = module.str() + "." + outputs->velocity;
    args["track"] = track.str();
    args["beats"] = beats;
    args["from_beat"] = from;
    args["async"] = true;
    args["link"] = true;  // Linked captures… refreshes it (rack.md §7.4)
    auto r = exec("rack.capture", std::move(args));
    if (!r) return;
    const std::string job = json::text(*r, "job");
    if (job.empty()) return;
    capture_ = Capturing{job, track, "Capturing notes\u2026"};
    notice_.clear();
    showCapture();
}

bool RackWindow::pollCapture() {
    if (!capture_) return false;
    auto args = json::Value::object({{"job", capture_->job}});
    auto got = dispatcher_.execute({"job.get", std::move(args), kOrigin});
    const std::string state = got ? json::text(*got, "status") : std::string();
    if (state == "running") {
        const json::Value* progress = got->find("progress");
        const json::Value* fraction = progress ? progress->find("fraction") : nullptr;
        std::string text = capture_->refresh ? "Refreshing capture\u2026" : "Capturing notes\u2026";
        if (fraction && fraction->isNumber() && fraction->asDouble() > 0)
            text += " " +
                    std::to_string(static_cast<int>(std::lround(fraction->asDouble() * 100))) +
                    " %";
        if (text == capture_->progress) return false;
        capture_->progress = std::move(text);
        showCapture();
        return true;
    }
    const std::optional<model::Id> track = capture_->track;
    const bool refresh = capture_->refresh;
    capture_.reset();
    if (!got) {
        report(got.error());
    } else if (state == "done") {
        const json::Value* result = got->find("result");
        const json::Value* count = result ? result->find("notes") : nullptr;
        const auto n = result ? json::integer(*result, "notes") : 0;
        const std::string notes = std::to_string(n) + (n == 1 ? " note" : " notes");
        const std::string where = track && app_.head().tracks.contains(*track)
                                      ? model::trackLabel(app_.head(), *track)
                                      : std::string();
        if (refresh)
            notice_ = (count ? "Refreshed: " + notes : std::string("Recording refreshed")) +
                      (where.empty() ? "" : " on " + where);
        else
            notice_ = n == 0 ? "No notes: the gate did not rise in those bars"
                             : "Captured " + notes + " to " + where;
        noticeVersion_ = app_.head().version;
    } else if (state == "failed") {
        const json::Value* e = got->find("error");
        const std::string code = e ? json::text(*e, "code") : std::string();
        // The rack, the channel's items or the tempo changed while it
        // rendered: nothing was added (or replaced).
        if (code == "rack.capture_stale")
            report(Error(code, refresh ? "The rack or what it plays changed while refreshing; "
                                         "refresh again"
                                       : "The rack or the channel changed while capturing; "
                                         "capture again"));
        else if (code == "rack.capture_edited")
            report(Error(code, "The take changed during refresh. Your edits were kept."));
        else
            report(Error(code, e ? json::text(*e, "message") : "The capture failed", "",
                         e ? json::text(*e, "hint") : std::string()));
    } else {
        notice_ = refresh ? "Refresh stopped" : "Capture stopped";
        noticeVersion_ = app_.head().version;
    }
    showCapture();
    return true;
}

void RackWindow::stopCapture() {
    if (!capture_) return;
    auto args = json::Value::object({{"job", capture_->job}});
    (void)exec("job.cancel", std::move(args));
    (void)pollCapture();
}

void RackWindow::showCapture() {
    if (stop_ && stop_->visible != capture_.has_value()) {
        stop_->visible = capture_.has_value();
        stop_->relayout();
    }
    if (status_) status_->setText(status());
}

void RackWindow::captureMenu(model::Id module, ui::Point at) {
    const model::Session& s = app_.head();
    std::vector<ui::MenuItem> items;
    for (const auto& e : s.tracks) {
        if (e.value->type != model::StripType::Channel) continue;
        items.push_back(
            {model::trackLabel(s, e.id), "",
             [this, module, at, track = e.id] {
                 const int bar = playheadBar(app_);
                 std::vector<ui::MenuItem> lengths;
                 lengths.push_back({"From bar " + std::to_string(bar), "", {}, false});
                 for (int bars : {1, 2, 4, 8, 16})
                     lengths.push_back(
                         {std::to_string(bars) + (bars == 1 ? " bar" : " bars"), "",
                          [this, module, track, bars] { captureNotes(module, track, bars); }});
                 root().openMenu("rack.capture.length", std::move(lengths), {at.x, at.y, 1, 1});
             },
             true, false, false, root().theme().trackColor(e.value->color)});
    }
    if (items.empty()) items.push_back({"No channels to capture to", "", {}, false});
    if (const model::RackModule* m = s.modules.find(module)) {
        items.push_back(ui::MenuItem::divider());
        items.push_back({"Linked captures\u2026", "",
                         [this, rack = m->rack, at] { linksMenu(rack, at); }, !capture_});
    }
    root().openMenu("rack.capture.track", std::move(items), {at.x, at.y, 1, 1});
}

namespace {
// A link's row in Linked captures…: where its take is, and what it says now.
struct LinkRow {
    std::string label, detail, take, stateHash;
    std::optional<model::Id> track;
    bool refreshable = false;
};
LinkRow linkRow(const model::Session& s, const json::Value& link) {
    LinkRow row;
    row.take = json::text(link, "take");
    row.stateHash = json::text(link, "state_hash");
    const std::string status = json::text(link, "status");
    const auto track = model::Id::parse(json::text(link, "track"));
    if (track && s.tracks.contains(*track)) row.track = *track;
    const json::Value* position = link.find("position");
    if (row.track && position && position->isNumber())
        row.label = model::trackLabel(s, *row.track) + ", bar " +
                    std::to_string(s.timeMap->barBeat(position->asDouble()).bar);
    else if (link.find("clip"))
        row.label = "Launcher clip";
    else
        row.label = "Take " + row.take;
    // A take the item does not play is still listed, and refreshes.
    if (!json::flag(link, "active", true)) row.label += " (inactive take)";
    const std::string name = json::text(link, "name");
    if (!name.empty()) row.label += ": " + name;
    // Audio and CV links share the schema (ADR-0156); the build that
    // renders them reads current or stale, and they refresh the same way.
    const std::string kind = json::text(link, "kind");
    if (!kind.empty() && kind != "midi") row.label += " [" + kind + "]";
    if (status == "current") {
        row.detail = "current";
        row.refreshable = true;
    } else if (status == "stale") {
        std::string changed;
        for (const auto& what : json::items(link, "changed"))
            if (what.isString()) changed += (changed.empty() ? "" : ", ") + what.asString();
        row.detail = changed.empty() ? "changed" : changed + " changed";
        row.refreshable = true;
    } else if (status == "edited") {
        row.detail = "edited by hand";  // a refresh would discard the edits
    } else if (status == "missing") {
        row.detail = "missing: " + json::text(link, "missing");
    } else if (status == "unsupported") {
        row.detail = "not supported";
    } else {
        row.detail = status;
    }
    if (link.find("warning")) row.detail += " (another copy plays into rack)";
    return row;
}
}  // namespace

void RackWindow::linksMenu(model::Id rack, ui::Point at) {
    auto args = json::Value::object({{"rack", rack.str()}});
    auto r = exec("rack.capture.links", std::move(args));
    if (!r) return;
    const model::Session& s = app_.head();
    std::vector<ui::MenuItem> items;
    bool edited = false;
    for (const auto& link : json::items(*r, "links")) {
        if (!link.isObject()) continue;
        LinkRow row = linkRow(s, link);
        edited = edited || json::text(link, "status") == "edited";
        items.push_back({row.label, row.detail,
                         [this, take = row.take, hash = row.stateHash, track = row.track] {
                             refreshLink(take, hash, track);
                         },
                         row.refreshable && !capture_ && !row.stateHash.empty()});
    }
    if (items.empty()) items.push_back({"No linked captures of this rack", "", {}, false});
    if (edited) {
        items.push_back(ui::MenuItem::divider());
        items.push_back({"Edited takes stay unchanged", "", {}, false});
    }
    root().openMenu("rack.capture.links", std::move(items), {at.x, at.y, 1, 1});
}

void RackWindow::refreshLink(const std::string& take, const std::string& stateHash,
                             std::optional<model::Id> track) {
    if (capture_) return;
    // Never discard_edits: an edited take is not offered, and one edited
    // since the listing changes its state hash, so the refresh is refused.
    auto args = json::Value::object({{"take", take}, {"expect_hash", stateHash}, {"async", true}});
    auto r = dispatcher_.execute({"rack.capture.refresh", std::move(args), kOrigin});
    if (!r) {
        const std::string& code = r.error().code;
        if (code == "rack.capture_stale")
            report(Error(code,
                         "The capture changed since it was listed; open Linked captures "
                         "again"));
        else if (code == "rack.capture_edited")
            report(Error(code, "The take was edited. Your edits were kept."));
        else
            report(views::modulationRefusal(app_.head(), "rack.capture.refresh", r.error()));
        return;
    }
    const std::string job = json::text(*r, "job");
    if (job.empty()) return;
    capture_ = Capturing{job, track, "Refreshing capture\u2026", true};
    error_.clear();
    notice_.clear();
    showCapture();
}

}  // namespace supple::gui
