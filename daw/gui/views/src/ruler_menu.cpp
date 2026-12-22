// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// The ruler's menu and fields, and the edits they and its drags make.
#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdlib>

#include "ruler.h"
#include "supple/model/context.h"
#include "supple/ui/popup.h"
#include "supple/ui/root.h"
#include "supple/ui/text_field.h"
#include "supple/views/chord_field.h"
#include "supple/views/launcher.h"
#include "supple/views/modulation_words.h"
#include "supple/views/object_name.h"

namespace supple::views {
namespace {

// The next free "Region n" or "Marker n".
template <typename Map>
std::string nextName(const Map& map, const std::string& stem) {
    for (std::size_t n = map.size() + 1;; ++n) {
        const std::string name = stem + " " + std::to_string(n);
        bool taken = false;
        for (const auto& entry : map) taken = taken || entry.value->name == name;
        if (!taken) return name;
    }
}

// `point` in its place in time; one already there gives way.
void place(std::vector<time::TempoPoint>& points, const time::TempoPoint& point) {
    std::erase_if(points, [&](const auto& p) { return p.beat == point.beat; });
    points.insert(std::ranges::upper_bound(points, point.beat, {}, &time::TempoPoint::beat), point);
}

}  // namespace

bool Ruler::execute(const std::string& command, json::Value args) {
    if (!callbacks.run) return false;
    auto result = callbacks.run(command, std::move(args));
    if (!result && callbacks.onError) callbacks.onError(result.error());
    return static_cast<bool>(result);
}

bool Ruler::contextMenu(ui::Point at) {
    std::vector<ui::MenuItem> items;
    auto add = [&](std::string label, std::function<void()> run, bool allowed = true) {
        items.push_back({.label = std::move(label), .run = std::move(run), .enabled = allowed});
    };
    const Row row = rowAt(at.y);
    if (row == Row::Loop || row == Row::Punch) {
        const Range loop = rangeOf(false), punch = rangeOf(true);
        const bool looped = loop.end > loop.start, punched = punch.end > punch.start;
        add(
            loop.enabled ? "Loop off" : "Loop on",
            [this, on = !loop.enabled] { setRange(false, std::nullopt, on); }, looped);
        add(
            punch.enabled ? "Punch off" : "Punch on",
            [this, on = !punch.enabled] { setRange(true, std::nullopt, on); }, punched);
        add(
            "Punch range = loop range",
            [this, loop] { setRange(true, std::pair{loop.start, loop.end}, true); }, looped);
        add(
            "Loop range = punch range",
            [this, punch] {
                setRange(false, std::pair{punch.start, punch.end}, view_.loopEnabled());
            },
            punched);
        add("Delete loop", [this] { clearRange(false); }, looped);
        add("Delete punch", [this] { clearRange(true); }, punched);
        add(
            "Delete loop and punch",
            [this] {
                clearRange(false);
                clearRange(true);
            },
            looped || punched);
        ui::openMenu(*this, "ruler.menu", std::move(items), {at.x, at.y, 1, 1});
        return true;
    }
    // What the rows that start something leave out: one that what is under
    // the pointer already offers (Change key… on a key flag, Edit chord… on a
    // chord's name). On a chord's name a key change starts at its beat;
    // inside a chord's cell, the chord can end where the pointer is.
    const time::TempoPoint* tempo = row == Row::Tempo ? tempoAt(at.x) : nullptr;
    const KeyFlag* key = row == Row::Meter ? keyFlagAt(at) : nullptr;
    const time::MeterChange* meter = row == Row::Meter && !key ? meterAt(at.x) : nullptr;
    const ChordCell* chord = nullptr;
    if (row == Row::Chord)
        for (const ChordCell& cell : chordCells)
            if (cell.label.x <= at.x) chord = &cell;
    const bool onChord = chord && chord->label.contains(at);
    const double beat = gridBeat(at.x);
    if (tempo) {
        add("Edit tempo\u2026",
            [this, beat = tempo->beat, bpm = tempo->bpm, at] { bpmField(beat, bpm, at); });
        add(
            "Delete tempo change", [this, beat = tempo->beat] { removeTempo(beat); },
            tempo->beat > 0);
    }
    if (key) {
        add("Change key\u2026",
            [this, beat = key->beat, text = key->text, at] { keyField(beat, text, at); });
        add("Delete key change", [this, beat = key->beat] {
            execute("key.remove", json::Value::object({{"at", beat}}));
        });
    }
    if (meter) {
        add("Edit meter\u2026", [this, bar = meter->bar, at] { meterField(bar, at); });
        add(
            "Delete meter change",
            [this, bar = meter->bar] {
                execute("timesig.remove",
                        json::Value::object({{"bar", static_cast<std::int64_t>(bar)}}));
            },
            meter->bar > 1);
    }
    if (onChord) {
        add("Edit chord\u2026", [this, beat = chord->beat, at] { chordField(beat, at); });
        add("Delete chord", [this, beat = chord->beat] {
            execute("chord.remove", json::Value::object({{"at", beat}}));
        });
    }
    if (const Region* hit = row == Row::Region ? regionAt(at.x) : nullptr) {
        add("Rename region\u2026",
            [this, id = hit->id, name = hit->value->name, at] { rename("region", id, name, at); });
        add("Delete region", [this, id = hit->id] { remove("region", id); });
        if (hit->value->section)
            add("Capture as scene", [this, id = hit->id] { captureScene(id); });
    }
    if (const Marker* hit = row == Row::Marker ? markerAt(at.x) : nullptr) {
        add("Rename marker\u2026",
            [this, id = hit->id, name = hit->value->name, at] { rename("marker", id, name, at); });
        add("Delete marker", [this, id = hit->id] { remove("marker", id); });
    }
    if (!items.empty()) items.push_back(ui::MenuItem::divider());
    if (!onChord) add("Add chord here\u2026", [this, beat, at] { chordField(beat, at); });
    if (chord && !onChord && !chord->symbol.empty())
        add("No chord from here", [this, beat] { endChordAt(beat); });
    if (!key)
        add("Key change here\u2026", [this, beat = onChord ? chord->beat : beat, at] {
            keyField(beat, keyTextAt(beat), at);
        });
    if (!tempo)
        add("Tempo change here\u2026",
            [this, beat, at] { bpmField(beat, view_.session().timeMap->bpmAt(beat), at); });
    if (!meter) {
        const auto& tm = *view_.session().timeMap;
        const int bar = tm.barBeat(tm.beatAt(std::max(0.0, view_.timeAt(at.x)))).bar;
        add("Meter change here\u2026", [this, bar, at] { meterField(bar, at); });
    }
    add("Add region here\u2026", [this, at] { regionField(at.x, at); });
    add("Add marker here\u2026", [this, beat, at] { markerField(beat, at); });
    ui::openMenu(*this, "ruler.menu", std::move(items), {at.x, at.y, 1, 1});
    return true;
}

void Ruler::endChordAt(double beat) {
    execute("chord.set", json::Value::object({{"at", beat}, {"symbol", ""}}));
}

// A section's items as a new launcher scene. A refusal names what is in the
// way, as the pane's do; a route the capture cannot copy is a note (ADR-0096).
void Ruler::captureScene(model::Id region) {
    if (!callbacks.run) return;
    const model::Session before = view_.session();
    const auto r = callbacks.run("scene.capture", json::Value::object({{"region", region.str()}}));
    if (!r) {
        if (callbacks.onError)
            callbacks.onError(
                objectNames(before, modulationRefusal(before, "scene.capture", r.error())));
        return;
    }
    const std::string note = modulationNote(before, "scene.capture", *r);
    if (const auto& notice = view_.launcherCallbacks().onNotice; notice && !note.empty())
        notice(note);
}

void Ruler::keyField(double beat, const std::string& text, ui::Point at) {
    if (!root()) return;
    ui::openTextPrompt(
        *root(),
        {.id = "ruler-key",
         .text = text,
         .anchor = {at.x, at.y, 1, 1},
         .submit = [this, beat](const std::string& typed) {
             const auto parts = splitKeyText(typed);
             if (!parts) {
                 if (callbacks.onError)
                     callbacks.onError(Error("key.text", "'" + typed + "' is not a key", "",
                                             "a tonic and a scale: Eb major, F# dorian"));
                 return false;
             }
             return execute("key.set",
                            json::Value::object(
                                {{"at", beat}, {"tonic", parts->first}, {"scale", parts->second}}));
         }});
}

std::string Ruler::keyTextAt(double beat) const {
    const model::Session& s = view_.session();
    if (const auto id = model::keyPointAt(s, beat))
        if (const model::ContextPoint* p = s.context.find(*id)) return model::keyWords(*p);
    return "C major";
}

void Ruler::chordField(double beat, ui::Point at) {
    if (!root()) return;
    openChordField(*root(),
                   {[this]() -> const model::Session& { return view_.session(); },
                    [this](const std::string& command, json::Value args) {
                        return execute(command, std::move(args));
                    },
                    [this](double b) { return view_.xAt(view_.session().timeMap->secondsAt(b)); }},
                   beat, at);
}

void Ruler::nameField(const std::string& id, std::string name, ui::Point at,
                      std::function<bool(const std::string&)> submit) {
    if (!root()) return;
    ui::openTextPrompt(*root(), {.id = id,
                                 .text = std::move(name),
                                 .anchor = {at.x, at.y, 1, 1},
                                 .width = 240,
                                 .submit = std::move(submit)});
}

void Ruler::markerField(double beat, ui::Point at) {
    nameField("ruler-marker-name", nextName(view_.session().markers, "Marker"), at,
              [this, beat](const std::string& name) {
                  auto args = json::Value::object({{"pos", beat}});
                  if (!name.empty()) args["name"] = name;
                  return execute("marker.add", std::move(args));
              });
}

void Ruler::regionField(float x, ui::Point at) {
    const auto& tm = *view_.session().timeMap;
    const double seconds = std::max(0.0, view_.timeAt(x));
    double start = 0, end = 0;
    if (view_.loopEnd() > view_.loopStart() && seconds >= view_.loopStart() &&
        seconds < view_.loopEnd()) {
        start = tm.beatAt(view_.loopStart());
        end = tm.beatAt(view_.loopEnd());
    } else {
        const int bar = tm.barBeat(tm.beatAt(seconds)).bar;
        start = tm.beatOfBar(bar);
        end = tm.beatOfBar(bar + kNewRegionBars);
    }
    nameField("ruler-region-name", nextName(view_.session().regions, "Region"), at,
              [this, start, end](const std::string& name) {
                  auto args = json::Value::object({{"start", start}, {"end", end}});
                  if (!name.empty()) args["name"] = name;
                  return execute("region.add", std::move(args));
              });
}

void Ruler::bpmField(double beat, double bpm, ui::Point at) {
    if (!root()) return;
    auto submit = [this, beat](const std::string& text) {
        char* end = nullptr;
        const double typed = std::strtod(text.c_str(), &end);
        while (end && std::isspace(static_cast<unsigned char>(*end))) ++end;
        if (end == text.c_str() || (end && *end) || !std::isfinite(typed) || typed < 1 ||
            typed > 1000) {
            if (callbacks.onError)
                callbacks.onError(
                    Error("tempo.bpm", "BPM must be between 1 and 1000", "/bpm", "enter a number"));
            return false;
        }
        return tempo(beat, typed);
    };
    ui::openTextPrompt(*root(), {.id = "ruler-bpm",
                                 .text = json::formatDouble(bpm),
                                 .anchor = {at.x, at.y, 1, 1},
                                 .width = 140,
                                 .submit = std::move(submit)});
}

void Ruler::meterField(int bar, ui::Point at) {
    if (!root()) return;
    const time::MeterChange now = view_.session().timeMap->meterAt(bar);
    auto submit = [this, bar](const std::string& text) {
        return execute("timesig.set", json::Value::object({{"bar", static_cast<std::int64_t>(bar)},
                                                           {"meter", text}}));
    };
    ui::openTextPrompt(*root(), {.id = "ruler-meter",
                                 .text = meterText(now),
                                 .anchor = {at.x, at.y, 1, 1},
                                 .width = 100,
                                 .submit = std::move(submit)});
}

void Ruler::setRange(bool punch, std::optional<std::pair<double, double>> range, bool on) {
    json::Value args = json::Value::object();
    if (range) {
        args["start_seconds"] = range->first;
        args["end_seconds"] = range->second;
    }
    args["enabled"] = on;
    if (!execute(punch ? "transport.punch" : "transport.loop", std::move(args))) return;
    const double start = range ? range->first : punch ? view_.punchStart() : view_.loopStart();
    const double end = range ? range->second : punch ? view_.punchEnd() : view_.loopEnd();
    if (punch)
        view_.setPunchRange(start, end, on);
    else
        view_.setLoopRange(start, end, on);
}

void Ruler::clearRange(bool punch) {
    auto args = json::Value::object({{"clear", true}});
    if (!execute(punch ? "transport.punch" : "transport.loop", std::move(args))) return;
    if (punch)
        view_.setPunchRange(0, 0, false);
    else
        view_.setLoopRange(0, 0, false);
}

bool Ruler::setTempo(const std::vector<time::TempoPoint>& points) {
    json::Value list = json::Value::array();
    for (const auto& p : points)
        list.push_back(json::Value::object(
            {{"beat", p.beat}, {"bpm", p.bpm}, {"ramp", p.shape == time::TempoShape::Ramp}}));
    return execute("tempo.set", json::Value::object({{"points", std::move(list)}}));
}

bool Ruler::removeTempo(double beat) {
    auto points = view_.session().timeMap->tempo();
    std::erase_if(points, [&](const auto& p) { return p.beat == beat; });
    return setTempo(points);
}

bool Ruler::setRamp(double beat, bool ramp) {
    auto points = view_.session().timeMap->tempo();
    for (auto& p : points)
        if (p.beat == beat) p.shape = ramp ? time::TempoShape::Ramp : time::TempoShape::Step;
    return setTempo(points);
}

bool Ruler::tempo(double beat, double bpm) {
    auto points = view_.session().timeMap->tempo();
    // Inserting into a ramp splits it without changing its trajectory.
    const auto after = std::ranges::upper_bound(points, beat, {}, &time::TempoPoint::beat);
    time::TempoPoint point;
    if (after != points.begin()) point.shape = std::prev(after)->shape;
    point.beat = beat;
    point.bpm = bpm;
    place(points, point);
    return setTempo(points);
}

bool Ruler::moveTempo(double from, double to) {
    auto points = view_.session().timeMap->tempo();
    const auto held = std::ranges::find(points, from, &time::TempoPoint::beat);
    if (held == points.end() || from <= 0 || to <= 0) return false;
    time::TempoPoint moved = *held;
    points.erase(held);
    moved.beat = to;
    place(points, moved);
    return setTempo(points);
}

bool Ruler::moveMeter(int from, int to) {
    const auto& meters = view_.session().timeMap->meter();
    const auto moved = std::ranges::find(meters, from, &time::MeterChange::bar);
    if (moved == meters.end() || from <= 1 || to <= 1) return false;
    auto step = [](const char* command, json::Value args) {
        return json::Value::object({{"command", command}, {"args", std::move(args)}});
    };
    json::Value steps = json::Value::array();
    steps.push_back(
        step("timesig.remove", json::Value::object({{"bar", static_cast<std::int64_t>(from)}})));
    steps.push_back(step("timesig.set", json::Value::object({{"bar", static_cast<std::int64_t>(to)},
                                                             {"meter", meterText(*moved)}})));
    return execute("batch", json::Value::object(
                                {{"label", "Move meter change"}, {"steps", std::move(steps)}}));
}

}  // namespace supple::views
