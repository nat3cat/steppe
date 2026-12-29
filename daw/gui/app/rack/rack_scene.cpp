// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "rack/rack_scene.h"

#include "supple/engine/racks.h"
#include "supple/views/object_name.h"

#include <algorithm>
#include <cmath>
#include <cstdio>

namespace supple::gui {

namespace sd = script::detail;
using rack::PanelItem;

const char* signalToken(Signal s) {
    switch (s) {
        case Signal::Pitch:
            return "signal-pitch";
        case Signal::Gate:
            return "signal-gate";
        case Signal::Cv:
            return "signal-cv";
        case Signal::Unipolar:
            return "signal-unipolar";
        case Signal::Phase:
            return "signal-phase";
        default:
            return "signal-audio";
    }
}

double paramOrigin(const sd::ParamModel& p) {
    if (p.kind == sd::ParamModel::Kind::Continuous && p.min < 0 && p.max > 0)
        return rack::knobPosition(p, 0.0);
    return 0;
}

std::string paramText(const sd::ParamModel& p, double v) {
    using K = sd::ParamModel::Kind;
    using U = sd::ParamModel::Unit;
    if (p.kind == K::Toggle) return v >= 0.5 ? "On" : "Off";
    if (p.kind == K::Choice) {
        const auto k = static_cast<std::size_t>(
            std::clamp(std::lround(v), 0L, std::max(0L, static_cast<long>(p.choices.size()) - 1)));
        return k < p.choices.size() ? p.choices[k] : std::to_string(std::lround(v));
    }
    char buf[48];
    if (p.kind == K::Integer) {
        std::snprintf(buf, sizeof buf, "%ld", std::lround(v));
        return buf;
    }
    auto fixed = [&](double x, const char* unit) {
        const double a = std::fabs(x);
        const int decimals = a >= 100 ? 0 : a >= 10 ? 1 : 2;
        std::snprintf(buf, sizeof buf, "%.*f%s", decimals, x, unit);
        return std::string(buf);
    };
    switch (p.unit) {
        case U::Decibels:
            if (p.offAtMinimum && v <= p.min) return "-inf dB";
            if (v <= -60 && p.min <= -60) return "-inf dB";
            std::snprintf(buf, sizeof buf, "%.1f dB", v);
            return buf;
        case U::Hertz:
            if (v >= 1000) return fixed(v / 1000, " kHz");
            return fixed(v, " Hz");
        case U::Milliseconds:
            if (v >= 1000) return fixed(v / 1000, " s");
            return fixed(v, " ms");
        case U::Percent:
            std::snprintf(buf, sizeof buf, "%.0f %%", v);
            return buf;
        case U::Ratio:
            return fixed(v, ":1");
        case U::Semitones:
            std::snprintf(buf, sizeof buf, "%+.2f st", v);
            return buf;
        case U::Cents:
            std::snprintf(buf, sizeof buf, "%+.0f ct", v);
            return buf;
        case U::Octaves:
            std::snprintf(buf, sizeof buf, "%+.2f oct", v);
            return buf;
        case U::Degrees:
            std::snprintf(buf, sizeof buf, "%.0f°", v);
            return buf;
        case U::Bpm:
            return fixed(v, " BPM");
        case U::Samples:
            std::snprintf(buf, sizeof buf, "%.0f smp", v);
            return buf;
        case U::Meters:
            return fixed(v, " m");
        default:
            return fixed(v, "");
    }
}

std::string formatLatency(std::int64_t samples, double sampleRate, bool withMs) {
    std::string out = std::to_string(samples) + " smp";
    if (withMs && sampleRate > 0.0) {
        const double ms = static_cast<double>(samples) * 1000.0 / sampleRate;
        char buf[32];
        if (ms > 0.0 && ms < 1.0)
            std::snprintf(buf, sizeof buf, " (%.2f ms)", ms);
        else
            std::snprintf(buf, sizeof buf, " (%.1f ms)", ms);
        out += buf;
    }
    return out;
}

namespace {

constexpr const char *kMoreIn = "in_more", *kMoreOut = "out_more";
constexpr const char *kKeyLeft = "key_l", *kKeyRight = "key_r", *kMoreKey = "key_more";

// A plugin module's face: its name over its jacks, inputs then outputs on
// one row (audio), notes above them for an instrument, and below them what
// it has `beside` the pair: its key, then the channels past the first two.
rack::PanelLayout pluginFace(const rack::ModuleType& t, bool instrument, RackScene::Beside beside) {
    using rack::kJackPitch, rack::kJackRow, rack::kMargin, rack::kJackSize;
    rack::PanelLayout l;
    const double w = 4 * kJackPitch + 2 * kMargin;
    l.width = w;
    double y = 64;  // the name's area
    auto jack = [&](bool output, int index, int col) {
        PanelItem item;
        item.kind = output ? PanelItem::Kind::Output : PanelItem::Kind::Input;
        item.index = index;
        item.x = kMargin + col * kJackPitch + kJackPitch / 2;
        item.y = y + kJackSize / 2 + 4;
        l.items.push_back(item);
    };
    if (instrument) {
        int col = 0;
        for (const char* key : {"pitch", "gate", "velocity", "pressure"})
            jack(false, t.input(key), col++);
        y += kJackRow;
    }
    jack(false, 0, 0);
    jack(false, 1, 1);
    jack(true, 0, 2);
    jack(true, 1, 3);
    y += kJackRow;
    if (beside.key || beside.moreKey) {
        jack(false, t.input(kKeyLeft), 0);
        jack(false, t.input(kKeyRight), 1);
        if (beside.moreKey) jack(false, t.input(kMoreKey), 2);
        y += kJackRow;
    }
    if (beside.more) {
        jack(false, t.input(kMoreIn), 0);
        jack(true, t.output(kMoreOut), 2);
        y += kJackRow;
    }
    l.height = y + kMargin / 2;
    l.custom = true;
    return l;
}

}  // namespace

std::string moduleTitle(const model::Session& s, const rack::Catalog& catalog, model::Id module) {
    const model::RackModule* m = s.modules.find(module);
    if (!m) return views::objectName(s, module);
    if (m->type == model::kPluginModule) {
        const model::FxInstance* fx = m->fx ? s.fx.find(*m->fx) : nullptr;
        return !m->label.empty()                ? m->label
               : fx && !fx->label.empty()       ? fx->label
               : fx && !fx->plugin.name.empty() ? fx->plugin.name
                                                : std::string("Plugin");
    }
    if (const rack::Catalog::Entry* t = catalog.find(m->type)) {
        std::string title = model::moduleLabel(s, module);
        return title.empty() ? t->type->info().name : title;
    }
    const auto dot = m->type.rfind('.');
    return m->label.empty() ? m->type.substr(dot == std::string::npos ? 0 : dot + 1) : m->label;
}

RackScene RackScene::build(const model::Session& s, model::Id rackId, const rack::Catalog& catalog,
                           const FxAttention& attention,
                           const std::function<bool(const model::PluginRef&)>& instrument,
                           const std::function<Beside(model::Id fx)>& beside) {
    RackScene scene;
    scene.rack = rackId;
    if (!s.racks.find(rackId)) return scene;
    const auto wired = [&](model::Id module, Beside of) {
        for (const auto& e : s.cables) {
            const model::Cable& c = *e.value;
            if (c.from.object == module && c.from.key == kMoreOut) of.more = true;
            if (c.to.object != module) continue;
            of.more |= c.to.key == kMoreIn;
            of.key |= c.to.key == kKeyLeft || c.to.key == kKeyRight;
            of.moreKey |= c.to.key == kMoreKey;
        }
        return of;
    };
    for (const auto& e : s.modules) {
        const model::RackModule& m = *e.value;
        if (m.rack != rackId) continue;
        Module v;
        v.id = e.id;
        v.typeId = m.type;
        v.x = m.x;
        v.y = m.y;
        v.bypass = m.bypass;
        for (const auto& l : m.learn) v.learned.insert(l.param);
        v.fx = m.fx;
        v.plugin = m.type == model::kPluginModule;
        v.out = m.type == model::kOutModule;
        v.noteOut = m.type == model::kNotesOutModule;
        v.modOut = m.type == model::kModOutModule;
        v.align = m.type == model::kAlignModule;
        if (v.plugin) {
            const model::FxInstance* fx = m.fx ? s.fx.find(*m.fx) : nullptr;
            v.type = engine::pluginModuleType();
            v.title = moduleTitle(s, catalog, e.id);
            if (fx) {
                v.bypass = v.bypass || fx->bypass;
                v.offline = fx->offline;
                v.instrument = instrument(fx->plugin);
                v.pdcIgnored = fx->pdc == model::PdcMode::Ignore;
                v.mark = attention.markOf(*m.fx, *fx);
                v.subtitle = v.mark == FxAttention::Mark::Disabled ? "disabled"
                             : v.mark == FxAttention::Mark::Failed ? "failed"
                                                                   : fx->plugin.vendor;
            }
        } else if (const rack::Catalog::Entry* t = catalog.find(m.type)) {
            v.type = t->type;
            v.title = moduleTitle(s, catalog, e.id);
        } else {
            v.title = moduleTitle(s, catalog, e.id);
            v.subtitle = "Missing module";
        }
        if (v.out)
            for (const auto& r : s.routes)
                if (r.value->from.module == e.id && r.value->to.track) {
                    v.subtitle = model::trackLabel(s, *r.value->to.track);
                    break;
                }
        if (v.type) {
            const auto& params = v.type->params();
            v.values.reserve(params.size());
            for (const auto& p : params)
                v.values.push_back(engine::moduleParamValue(p, m.params.find(p.key)));
            v.face = v.plugin ? pluginFace(*v.type, v.instrument,
                                           wired(v.id, v.fx ? beside(*v.fx) : Beside{}))
                              : v.type->layout();
            v.w = v.face.width;
            v.h = v.face.height;
        } else {
            v.w = 132;
            v.h = 84;
        }
        scene.index_[v.id] = scene.modules.size();
        scene.modules.push_back(std::move(v));
    }
    for (const auto& e : s.cables) {
        const model::Cable& c = *e.value;
        const Module* from = scene.module(c.from.object);
        if (!from) continue;
        Cable v;
        v.id = e.id;
        v.from = c.from;
        v.to = c.to;
        v.color = c.color;
        v.param = c.amount.has_value();
        v.amount = c.amount.value_or(0);
        v.signal = scene.signalOf(c.from, true);
        if (c.to.object.kind == model::Kind::Fx)
            for (Module& m : scene.modules)
                if (m.fx == c.to.object &&
                    std::find(m.mods.begin(), m.mods.end(), c.to.key) == m.mods.end())
                    m.mods.push_back(c.to.key);
        scene.cables.push_back(std::move(v));
    }
    return scene;
}

void RackScene::applyLatencies(const engine::RackLatencyInfo& info, bool known) {
    if (info.sampleRate > 0.0) sampleRate = info.sampleRate;
    latencySamples = known ? info.latency : 0;
    latencyKnown = known;
    for (Module& m : modules) {
        m.ownLatency = 0;
        m.rawLatency = 0;
        m.outputLatencies.clear();
        m.inputArrival = 0;
        m.outputArrival = 0;
        m.modOutInputs = {};
        m.modOutConnected = {};
        m.alignInfo = {};
        if (const auto raw = info.moduleRawLatencies.find(m.id);
            raw != info.moduleRawLatencies.end())
            m.rawLatency = raw->second;
        if (const auto own = info.moduleLatencies.find(m.id); own != info.moduleLatencies.end())
            m.ownLatency = own->second;
        if (const auto perOut = info.moduleOutputLatencies.find(m.id);
            perOut != info.moduleOutputLatencies.end())
            m.outputLatencies = perOut->second;
        if (const auto arr = info.moduleInputArrivals.find(m.id);
            arr != info.moduleInputArrivals.end())
            m.inputArrival = arr->second;
        if (const auto outArr = info.outputs.find(m.id); outArr != info.outputs.end())
            m.outputArrival = outArr->second;
        if (const auto mi = info.modOutInputs.find(m.id); mi != info.modOutInputs.end())
            m.modOutInputs = mi->second;
        if (const auto mc = info.modOutConnected.find(m.id); mc != info.modOutConnected.end())
            m.modOutConnected = mc->second;
        if (const auto al = info.aligns.find(m.id); al != info.aligns.end())
            m.alignInfo = al->second;
        const auto apart =
            std::ranges::find(info.apart, m.id, &engine::RackLatencyInfo::Apart::module);
        m.apart = known && apart != info.apart.end() ? apart->samples : 0;
    }
}

const script::detail::ParamModel* RackScene::Module::param(int index) const {
    if (!type || index < 0 || static_cast<std::size_t>(index) >= type->params().size())
        return nullptr;
    return &type->params()[static_cast<std::size_t>(index)];
}

double RackScene::Module::value(int index) const {
    const auto* p = param(index);
    const auto i = static_cast<std::size_t>(index);
    return p && i < values.size() ? values[i] : p ? p->def : 0;
}

double RackScene::Module::shown(int index) const {
    const auto at = played.find(index);
    return at == played.end() ? value(index) : at->second;
}

ui::Rect RackScene::apartTag(const Module& m) {
    constexpr float kWidth = 92, kHeight = 14;
    const ui::Rect r = m.rect();
    return {r.x + r.w / 2 - kWidth / 2, r.y - kHeight - (m.mods.empty() ? 4.0f : 12.0f), kWidth,
            kHeight};
}

const RackScene::Cable* RackScene::cable(model::Id id) const {
    const auto it = std::ranges::find(cables, id, &Cable::id);
    return it == cables.end() ? nullptr : &*it;
}

RackScene::Cable* RackScene::cable(model::Id id) {
    const auto it = std::ranges::find(cables, id, &Cable::id);
    return it == cables.end() ? nullptr : &*it;
}

const RackScene::Module* RackScene::module(model::Id id) const {
    const auto it = index_.find(id);
    return it == index_.end() ? nullptr : &modules[it->second];
}

RackScene::Module* RackScene::module(model::Id id) {
    const auto it = index_.find(id);
    return it == index_.end() ? nullptr : &modules[it->second];
}

std::optional<ui::Point> RackScene::endPoint(const model::CableEnd& end, bool output) const {
    if (end.object.kind == model::Kind::Fx) {
        const Module* m = moduleOfFx(end.object);
        if (!m) return std::nullopt;
        const auto it = std::find(m->mods.begin(), m->mods.end(), end.key);
        return modSocket(*m,
                         it == m->mods.end() ? 0 : static_cast<std::size_t>(it - m->mods.begin()));
    }
    const Module* m = module(end.object);
    if (!m) return std::nullopt;
    const rack::PanelLayout* l = m->type ? &m->face : nullptr;
    if (!l)
        return ui::Point{static_cast<float>(m->x + (output ? m->w : 0)),
                         static_cast<float>(m->y + m->h / 2)};
    const rack::ModuleType& t = *m->type;
    const int port = output ? t.output(end.key) : t.input(end.key);
    const int param = port < 0 && !output ? t.param(end.key) : -1;
    for (const PanelItem& item : l->items) {
        const bool hit =
            port >= 0 ? item.index == port &&
                            item.kind == (output ? PanelItem::Kind::Output : PanelItem::Kind::Input)
            : param >= 0
                ? item.index == param && item.kind != PanelItem::Kind::Input &&
                      item.kind != PanelItem::Kind::Output && item.kind != PanelItem::Kind::Display
                : false;
        if (!hit) continue;
        const bool centred = item.kind == PanelItem::Kind::Knob ||
                             item.kind == PanelItem::Kind::Input ||
                             item.kind == PanelItem::Kind::Output;
        double cx = centred ? item.x : item.x + item.w / 2;
        double cy = centred ? item.y : item.y + item.h / 2;
        if (item.kind == PanelItem::Kind::Knob) {  // a modulation cable plugs into its rim
            cx += item.w / 2 * 0.72;
            cy -= item.w / 2 * 0.72;
        }
        return ui::Point{static_cast<float>(m->x + cx), static_cast<float>(m->y + cy)};
    }
    // Not on the face (a hidden parameter): the module's edge.
    return ui::Point{static_cast<float>(m->x + (output ? m->w : 0)),
                     static_cast<float>(m->y + rack::kTitleHeight / 2)};
}

const RackScene::Module* RackScene::moduleOfFx(model::Id fx) const {
    for (const Module& m : modules)
        if (m.fx == fx) return &m;
    return nullptr;
}

// A plug-in parameter's socket: on the top edge, from the left, 16 apart
// (closer when many, so that 16 fit; the editor's mark keeps the right).
ui::Point RackScene::modSocket(const Module& m, std::size_t i) {
    const double room = std::max(0.0, m.w - 46);
    const double step =
        m.mods.size() > 1 ? std::min(16.0, room / static_cast<double>(m.mods.size() - 1)) : 0;
    return {static_cast<float>(m.x + 14 + step * static_cast<double>(i)), static_cast<float>(m.y)};
}

Signal RackScene::signalOf(const model::CableEnd& end, bool output) const {
    const Module* m = module(end.object);
    if (!m || !m->type) return Signal::Audio;
    const int port = output ? m->type->output(end.key) : m->type->input(end.key);
    if (port < 0) return Signal::Cv;  // a parameter
    return (output ? m->type->output(port) : m->type->input(port)).signal;
}

std::vector<const RackScene::Cable*> RackScene::cablesAt(const model::CableEnd& end,
                                                         bool output) const {
    std::vector<const Cable*> out;
    for (const Cable& c : cables)
        if ((output ? c.from : c.to) == end) out.push_back(&c);
    return out;
}

ui::Rect RackScene::bounds() const {
    ui::Rect r;
    for (const Module& m : modules) r = r.unite(m.rect());
    return r;
}

}  // namespace supple::gui
