// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// session.describe: the whole session as compact text.
#include <algorithm>
#include <cmath>
#include <map>

#include "launcher/clip_context.h"
#include "launcher/launcher_args.h"
#include "launcher/scene_launch.h"
#include "supple/engine/app.h"
#include "supple/model/active_take.h"
#include "supple/model/context.h"
#include "supple/model/env_curve.h"
#include "supple/model/launcher.h"
#include "supple/model/schemas.h"

namespace supple::engine {
namespace {

// Whole numbers without a decimal point.
std::string number(double x) {
    if (std::isfinite(x) && x == std::round(x) && std::abs(x) < 1e15)
        return std::to_string(static_cast<long long>(x));
    return json::formatDouble(x);
}

template <class... Args>
std::string text(const char* format, Args... args) {
    char buffer[256];
    std::snprintf(buffer, sizeof buffer, format, args...);
    return buffer;
}

std::string count(std::size_t n, const char* one) {
    return std::to_string(n) + " " + one + (n == 1 ? "" : "s");
}

std::string pointWords(const model::ContextPoint& p) {
    if (p.type == model::ContextType::Key) return model::keyWords(p);
    if (p.symbol.empty()) return "(no chord)";
    return p.symbol + (model::parseChordPoint(p) ? "" : "?");
}

std::string routeEnd(const model::RouteEnd& end, const char* fallback) {
    if (end.module) return end.module->str();
    if (end.fx) return end.fx->str();
    return end.track ? end.track->str() : fallback;
}

// Writes each part of the session that is there, one method a part.
class SessionText {
  public:
    explicit SessionText(const model::Session& s) : s_(s) {}

    std::string write() {
        header();
        console();
        tempoChanges();
        meterChanges();
        for (Id master : s_.project->masters) track(master, 0);
        racks();
        musicAutomation();
        routes();
        markers();
        regions();
        context();
        scenes();
        return std::move(out_);
    }

  private:
    // --- the project ---

    void header() {
        const auto meter = s_.timeMap->meterAt(1);
        const double seconds = s_.timeMap->secondsAt(model::lastItemBeat(s_));
        // A project with a rack also sounds without items: the length is the
        // arrangement's.
        out_ += "Project \"" + s_.project->name + "\"" +
                text(" · %g kHz · %g BPM %d/%d · %s%.1f s", s_.project->sampleRate / 1000.0,
                     s_.timeMap->bpmAt(0), meter.numerator, meter.denominator,
                     s_.racks.empty() ? "" : "arrangement ", seconds);
        if (const auto key = model::keyPointAt(s_, 0))
            out_ += " · " + model::keyWords(*s_.context.find(*key));
        out_ += "\n";
    }

    // Console summing (ADR-0019), when it is not Console 9 both ways.
    void console() {
        const auto encode = s_.project->consoleEncode, decode = s_.project->consoleDecode;
        if (encode == model::ConsoleAlgorithm::Console9 &&
            decode == model::ConsoleAlgorithm::Console9)
            return;
        const auto name = [](model::ConsoleAlgorithm a) {
            return model::consoleAlgorithmSchema().encode(a).asString();
        };
        out_ += "console: encode " + name(encode) + " · decode " + name(decode) + "\n";
    }

    std::string bar(double beat) const {
        const auto at = s_.timeMap->barBeat(beat);
        if (at.beat == 1 && at.fraction == 0) return text("bar %d", at.bar);
        return text("bar %d.%d", at.bar, at.beat);
    }

    // The changes after the first point, which the header gives.
    void tempoChanges() {
        if (s_.tempo.size() < 2) return;
        std::vector<model::TempoPointObj> points;
        for (const auto& e : s_.tempo) points.push_back(*e.value);
        std::sort(points.begin(), points.end(),
                  [](const auto& a, const auto& b) { return a.beat < b.beat; });
        out_ += "tempo:";
        for (std::size_t i = 1; i < points.size(); ++i)
            out_ += (i > 1 ? " · " : " ") + bar(points[i].beat) +
                    text(" %g BPM%s", points[i].bpm, points[i].ramp ? " (ramps on)" : "");
        out_ += "\n";
    }
    void meterChanges() {
        if (s_.meters.size() < 2) return;
        std::vector<model::MeterObj> meters;
        for (const auto& e : s_.meters) meters.push_back(*e.value);
        std::sort(meters.begin(), meters.end(),
                  [](const auto& a, const auto& b) { return a.bar < b.bar; });
        out_ += "meters:";
        for (std::size_t i = 1; i < meters.size(); ++i)
            out_ += text("%sbar %d %d/%d", i > 1 ? " · " : " ", meters[i].bar, meters[i].numerator,
                         meters[i].denominator);
        out_ += "\n";
    }

    // --- tracks and their items ---

    std::string effect(Id id) const {
        const auto& fx = *s_.fx.find(id);
        return id.str() + " " + (fx.plugin.name.empty() ? fx.plugin.id : fx.plugin.name) +
               (fx.offline                     ? " (offline)"
                : model::staysBypassed(s_, id) ? " (bypassed)"
                                               : "");
    }
    std::string effects(const char* label, const std::vector<Id>& chain) const {
        if (chain.empty()) return {};
        std::string out = std::string(" · ") + label + ":";
        for (Id fx : chain) out += " " + effect(fx);
        return out;
    }
    void line(int depth, const std::string& what) {
        out_ += std::string(static_cast<std::size_t>(2 * depth), ' ') + what + "\n";
    }

    void track(Id id, int depth) {
        const model::Track& t = *s_.tracks.find(id);
        std::string row = id.str() + " " + (t.name.empty() ? "(unnamed)" : t.name) + " [" +
                          std::string(model::stripTypeName(t.type)) + "]";
        if (t.freeze) row += " [Frozen " + t.freeze->source.str() + "]";
        if (t.volumeDb != 0) row += text(" · vol %+.1f dB", t.volumeDb);
        if (t.pan != 0) row += " · pan " + std::to_string(static_cast<int>(t.pan));
        if (t.mute) row += " · muted";
        if (t.solo == model::Solo::On || t.solo == model::Solo::InPlace) row += " · solo";
        row += effects("input fx", t.inputChain) + effects("fx", t.chain);
        line(depth, row);
        for (const auto& e : s_.items)
            if (e.value->track == id) line(depth + 1, item(e.id, *e.value));
        if (const auto routes = modulation(id); !routes.empty())
            line(depth + 1, "modulation:" + routes);
        for (Id child : t.children) track(child, depth + 1);
    }

    std::string item(Id id, const model::Item& it) const {
        const double start = model::itemSpan(s_, it).startBeat;
        const model::Take* take = model::activeTake(s_, &it);
        std::string row = id.str() +
                          (take && !take->name.empty() ? " \"" + take->name + "\"" : "") + " " +
                          bar(start) + "–" + bar(start + model::itemLengthBeats(s_, it));
        switch (model::itemTimebase(s_, it)) {
            case model::Timebase::Beats:
                break;
            case model::Timebase::Time:
                row += " [time]";
                break;
            default:
                row += " [beats position]";
        }
        if (take) row += itemTake(*it.activeTake, *take);
        if (it.mute) row += " muted";
        return row;
    }

    std::string itemTake(Id id, const model::Take& take) const {
        std::string out;
        if (take.source && take.source->kind == model::Kind::Midi) {
            out +=
                " (MIDI " + take.source->str() + ", " + std::to_string(noteCount(take)) + " notes)";
        } else if (take.source) {
            // A Music Code render's file is named after a hash: its take says more.
            out += " (audio " + take.source->str() +
                   (take.music ? "" : " " + fileName(*take.source)) + ")";
        }
        if (take.music) out += " · Music Code " + id.str();
        if (take.rackCapture) out += " · linked capture " + take.rackCapture->rack.str();
        out += effects("take fx", take.chain);
        if (take.follow != model::ClipFollow::None) out += follow(take);
        if (take.transients)
            out += " · " + std::to_string(take.transients->positions.size()) + " hits";
        if (!take.stretchMarkers.empty())
            out += " · " + std::to_string(take.stretchMarkers.size()) + " warp anchors";
        return out;
    }
    std::size_t noteCount(const model::Take& take) const {
        const auto* midi = s_.midi.find(*take.source);
        return midi ? midi->sequence.notes.size() : 0;
    }
    std::string fileName(Id source) const {
        const auto* media = s_.media.find(source);
        return media ? fs::path(media->path).filename().string() : "";
    }
    // How a take follows, and the first key it was written against (ADR-0098).
    static std::string follow(const model::Take& take) {
        const std::string out =
            take.follow == model::ClipFollow::Chords ? " · follows chords" : " · follows key";
        const auto key = std::find_if(take.context.begin(), take.context.end(), [](const auto& p) {
            return p.type == model::ContextType::Key;
        });
        if (key == take.context.end()) return out;
        std::string scale = key->scale;
        std::replace(scale.begin(), scale.end(), '_', ' ');
        return out + " " + key->tonic + " " + scale;
    }

    // The modulation routes into the track's effects or mix (ADR-0096).
    std::string modulation(Id track) const {
        std::string out;
        for (const auto& e : s_.modulations) {
            const model::Modulation& m = *e.value;
            if (nodes_.of(m.target) != track) continue;
            out += " " + e.id.str() + " " + m.source.module.str() + "." + m.source.input + "→" +
                   m.target.object.str() + " " + m.target.param + text(" %+g", m.depth) +
                   (m.enabled ? "" : " (off)");
        }
        return out;
    }

    // --- racks ---

    // The saved patch, so it is the same while playback is stopped or a module is
    // missing; rack.get has the graph. One pass over the cables covers every
    // rack.
    void racks() {
        if (s_.racks.empty()) return;
        constexpr std::size_t kShown = 10;
        struct Overview {
            std::size_t modules = 0, cables = 0;
            std::string names;
        };
        std::map<Id, Overview> racks;
        for (const auto& e : s_.cables)
            if (const auto rack = model::rackOfEnd(s_, e.value->from)) ++racks[*rack].cables;
        for (const auto& e : s_.modules) {
            Overview& row = racks[e.value->rack];
            if (++row.modules <= kShown) row.names += " · " + e.id.str() + " " + module(*e.value);
        }
        for (const auto& e : s_.racks) {
            const Overview& row = racks[e.id];
            out_ += "rack " + e.id.str() + " " + model::rackLabel(s_, e.id) + " on " +
                    e.value->track.str() + " · " + count(row.modules, "module") + " · " +
                    count(row.cables, "cable") + row.names;
            if (row.modules > kShown)
                out_ += " · +" + std::to_string(row.modules - kShown) + " more (rack.get)";
            out_ += "\n";
        }
    }
    std::string module(const model::RackModule& m) const {
        std::string type = m.type;
        constexpr std::string_view kPrefix = "com.suppleaudio.rack.";
        if (type.starts_with(kPrefix)) type.erase(0, kPrefix.size());
        const std::string name = m.fx                                 ? effect(*m.fx)
                                 : m.label.empty() || m.label == type ? type
                                                                      : m.label + " (" + type + ")";
        return name + (m.bypass ? " (bypassed)" : "");
    }

    // --- automation, routes, ruler ---

    void musicAutomation() {
        for (const auto& e : s_.autoItems) {
            if (!e.value->music) continue;
            const auto& target = s_.envelopes.find(e.value->envelope)->target;
            out_ += "Music Code automation " + e.id.str() + " " + e.value->envelope.str() + " " +
                    target.object.str() + "." + target.param + " " + bar(e.value->position) + "\n";
        }
    }

    void routes() {
        if (s_.routes.empty()) return;
        out_ += "routes:";
        for (const auto& e : s_.routes)
            out_ += " " + e.id.str() + " " + routeEnd(e.value->from, "in") + "→" +
                    routeEnd(e.value->to, "out");
        out_ += "\n";
    }

    // The bar of a marker's or region's place, which its timebase counts in.
    std::string rulerBar(double pos, model::Timebase timebase) const {
        return bar(timebase == model::Timebase::Time ? s_.timeMap->beatAt(pos) : pos);
    }
    void markers() {
        if (s_.markers.empty()) return;
        out_ += "markers:";
        for (const auto& e : s_.markers)
            out_ += " " + e.id.str() + " \"" + e.value->name + "\" " +
                    rulerBar(e.value->pos, e.value->timebase);
        out_ += "\n";
    }
    void regions() {
        if (s_.regions.empty()) return;
        out_ += "regions:";
        for (const auto& e : s_.regions)
            out_ += " " + e.id.str() + " \"" + e.value->name + "\" " +
                    rulerBar(e.value->start, e.value->timebase) + "–" +
                    rulerBar(e.value->end, e.value->timebase) +
                    (e.value->section ? "" : " (not a section)");
        out_ += "\n";
    }

    // --- the song's keys and chords ---

    void context() {
        if (s_.context.empty()) return;
        out_ += "context:\n";
        contextPoints(model::ContextType::Key, "keys");
        contextPoints(model::ContextType::Chord, "chords");
    }
    void contextPoints(model::ContextType type, const char* label) {
        constexpr std::size_t kShown = 64;
        std::vector<std::pair<double, Id>> points;  // by beat: the session has them by id
        for (const auto& e : s_.context)
            if (e.value->type == type) points.push_back({e.value->beat, e.id});
        if (points.empty()) return;
        std::sort(points.begin(), points.end());
        out_ += std::string("  ") + label + ":";
        for (std::size_t i = 0; i < std::min(points.size(), kShown); ++i)
            out_ += std::string(i ? " ·" : "") + " " + bar(points[i].first) + " " +
                    pointWords(*s_.context.find(points[i].second));
        if (points.size() > kShown)
            out_ += " · … " + std::to_string(points.size() - kShown) + " more";
        out_ += "\n";
    }

    // --- the launcher ---

    void scenes() {
        if (s_.scenes.empty()) return;
        const auto order = scenesInOrder(s_);
        const auto tracks = tracksInDisplayOrder(s_);
        out_ += "Scenes (" + std::to_string(order.size()) + "):\n";
        for (Id id : order) {
            const model::Scene& scene = *s_.scenes.find(id);
            std::string clips;
            for (Id track : tracks)
                if (const auto held = model::clipAt(s_, track, id)) clips += clip(track, *held);
            out_ += "  " + id.str() + (scene.name.empty() ? "" : " " + scene.name) +
                    (clips.empty() ? " (no clips)\n" : "\n" + clips);
        }
    }
    std::string clip(Id trackId, Id id) const {
        const model::Clip& c = *s_.clips.find(id);
        const model::Track& on = *s_.tracks.find(trackId);
        const bool midi = c.kind == model::ClipKind::Midi;
        const auto key = detail::clipKeyWords(c);
        std::string row = "    " + trackId.str() + (on.name.empty() ? "" : " " + on.name) + ": " +
                          id.str() + (c.name.empty() ? "" : " \"" + c.name + "\"") +
                          (key ? " in " + *key : "") + " " +
                          (midi ? number(c.length) + " beats" : text("%.1f s", c.length));
        if (c.mode == model::ClipMode::Once) row += " once";
        if (c.loop.on)
            row += " · loop " + number(c.loop.start) + "–" + number(c.loop.start + c.loop.length);
        row += midi ? " · MIDI" : " · audio";
        const model::Take* take = model::activeTake(s_, &c);
        if (!take || !take->source)
            row += ", empty";
        else if (take->source->kind == model::Kind::Midi)
            row += " " + take->source->str() + ", " + std::to_string(noteCount(*take)) + " notes";
        else
            row += " " + take->source->str() + " " + fileName(*take->source);
        if (take && take->music) row += " · Music Code " + c.activeTake->str();
        if (c.takes.size() > 1) row += " · " + std::to_string(c.takes.size()) + " takes";
        if (c.quantize) row += " · quantize " + std::string(model::launchQuantizeName(*c.quantize));
        if (c.gainDb != 0.0) row += " · " + number(c.gainDb) + " dB";
        if (c.fadeIn.length > 0) row += " · fade in " + number(c.fadeIn.length) + " s";
        if (c.fadeOut.length > 0) row += " · fade out " + number(c.fadeOut.length) + " s";
        if (c.mute) row += " · muted";
        if (c.follow != model::ClipFollow::None)
            row +=
                c.follow == model::ClipFollow::Key ? " · follows the key" : " · follows the chords";
        return row + "\n";
    }

    const model::Session& s_;
    mutable model::ModulationNodes nodes_{s_};
    std::string out_;
};

}  // namespace

std::string describeSession(const model::Session& s) { return SessionText(s).write(); }

}  // namespace supple::engine
