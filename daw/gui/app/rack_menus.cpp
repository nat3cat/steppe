// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// The rack window's menus: a cable's, a module's, a knob's, the space's, a tab's
// and the browser's.
#include <cmath>
#include <cstdio>

#include "rack_browser.h"
#include "rack_window_internal.h"
#include "supple/base/ascii.h"
#include "supple/base/chars.h"
#include "supple/engine/music.h"

namespace supple::gui {

using namespace rack_detail;

void RackWindow::cableMenu(model::Id id, ui::Point at) {
    const model::Session& s = app_.head();
    const model::Cable* cable = s.cables.find(id);
    if (!cable || !space_) return;
    const RackScene& scene = space_->scene();
    // What it reaches, as people say it: "Gain on Test Gain".
    std::string what = cable->to.key, where;
    double scale = 1;  // the amount as shown: a plug-in parameter's in percent
    std::string unit;
    if (cable->to.object.kind == model::Kind::Fx) {
        if (const auto* m = scene.moduleOfFx(cable->to.object)) {
            what = m->modName(cable->to.key);
            where = m->title;
        }
        scale = 100;
        unit = " %";
    } else if (const auto* m = scene.module(cable->to.object)) {
        where = m->title;
        if (m->type) {
            if (const int p = m->type->param(cable->to.key); p >= 0)
                what = m->type->params()[static_cast<std::size_t>(p)].name;
            else if (const int in = m->type->input(cable->to.key); in >= 0)
                what = m->type->input(in).name;
        }
    }
    std::vector<ui::MenuItem> items;
    items.push_back({what + (where.empty() ? "" : " on " + where), "", {}, false});
    if (cable->amount) {
        char text[48];
        std::snprintf(text, sizeof text, scale == 100 ? "%+.0f" : "%+.3g", *cable->amount * scale);
        const std::string shown = text + unit;
        items.push_back(
            {"Amount: " + shown + "…", "", [this, id, at, scale, shown] {
                 openPrompt(
                     root(), "rack.cable.amount", shown, {at.x, at.y, 120, 0},
                     [this, id, scale](const std::string& typed) {
                         // The unit may stay: "+35 %".
                         std::string_view number = ascii::trim(typed);
                         if (number.starts_with('+')) number.remove_prefix(1);
                         double v = 0;
                         const auto read =
                             fromChars(number.data(), number.data() + number.size(), v);
                         if (read.ec != std::errc{} || !std::isfinite(v)) {
                             report(Error("cable.amount", "“" + typed + "” is not a number"));
                             return false;
                         }
                         auto args =
                             json::Value::object({{"cable", id.str()}, {"amount", v / scale}});
                         return static_cast<bool>(exec("cable.set", std::move(args)));
                     });
             }});
    }
    if (cable->to.object.kind == model::Kind::Fx)
        if (const auto* m = scene.moduleOfFx(cable->to.object))
            items.push_back(
                {"Change parameter…", "", [this, from = cable->from, module = m->id, id, at] {
                     pickParam(from, module, id, at);
                 }});
    items.push_back(ui::MenuItem::divider());
    items.push_back({"Remove cable", "", [this, id] {
                         auto args = json::Value::object({{"cable", id.str()}});
                         (void)exec("cable.remove", std::move(args));
                     }});
    root().openMenu("rack.cable.menu", std::move(items), {at.x, at.y, 0, 0});
}

void RackWindow::notesInputMenu(model::Id module, ui::Point at) {
    const model::RackModule* m = app_.head().modules.find(module);
    if (!m) return;
    auto set = [this, module](json::Value device) {
        auto args = json::Value::object({{"module", module.str()}, {"device", std::move(device)}});
        (void)exec("module.set", std::move(args));
    };
    const std::optional<std::string> current = m->device;
    std::vector<ui::MenuItem> items;
    items.push_back(
        {"None", "via its channel", [set] { set(json::Value()); }, true, false, !current});
    items.push_back({"Any MIDI input", "", [set] { set(json::Value("")); }, true, false,
                     current && current->empty()});
    // The devices the engine holds open (engine.inputs), as the channel
    // input menu lists them; a saved one it does not list stays shown.
    auto r = dispatcher_.execute({"engine.inputs", json::Value::object(), kOrigin});
    bool listed = !current || current->empty();
    if (r && json::flag(*r, "running")) {
        const auto& midi = json::items(*r, "midi");
        if (!midi.empty()) items.push_back(ui::MenuItem::divider());
        for (const auto& d : midi) {
            if (!d.isString() || d.asString().empty()) continue;
            const std::string name = d.asString();
            listed = listed || name == *current;
            items.push_back({name, "", [set, name] { set(json::Value(name)); }, true, false,
                             current && *current == name});
        }
    } else {
        items.push_back(ui::MenuItem::divider());
        items.push_back({"engine stopped \u2014 start it to list the devices", "", {}, false});
    }
    if (!listed) items.push_back({*current, "not connected", [] {}, true, false, true});
    root().openMenu("rack.notes.input", std::move(items), {at.x, at.y, 1, 1});
}

void RackWindow::notesSourceMenu(model::Id module, ui::Point at) {
    const model::Session& s = app_.head();
    const model::RackModule* m = s.modules.find(module);
    const model::Rack* rack = m ? s.racks.find(m->rack) : nullptr;
    if (!m || !rack) return;
    auto set = [this, module](json::Value source) {
        auto args = json::Value::object({{"module", module.str()}, {"source", std::move(source)}});
        (void)exec("module.set", std::move(args));
    };
    std::vector<ui::MenuItem> items;
    items.push_back({"None", "", [set] { set(json::Value("none")); }, true, false, m->sourceOff});
    items.push_back({"Home", model::trackLabel(s, rack->track), [set] { set(json::Value()); }, true,
                     false, !m->sourceOff && !m->source,
                     root().theme().trackColor(s.tracks.find(rack->track)->color)});
    std::vector<ui::MenuItem> others;
    for (const auto& e : s.tracks) {
        if (e.value->type != model::StripType::Channel || e.id == rack->track) continue;
        others.push_back(
            {model::trackLabel(s, e.id), "", [set, id = e.id] { set(json::Value(id.str())); }, true,
             false, !m->sourceOff && m->source == e.id, root().theme().trackColor(e.value->color)});
    }
    if (!others.empty()) items.push_back(ui::MenuItem::divider());
    for (auto& item : others) items.push_back(std::move(item));
    // Whether it also plays the MIDI sent into that track (ADR-0067).
    items.push_back(ui::MenuItem::divider());
    items.push_back({"Hear MIDI sends", "",
                     [this, module, on = !m->sourceSends] {
                         auto args =
                             json::Value::object({{"module", module.str()}, {"source_sends", on}});
                         (void)exec("module.set", std::move(args));
                     },
                     !m->sourceOff, false, m->sourceSends});
    root().openMenu("rack.notes.source", std::move(items), {at.x, at.y, 1, 1});
}

void RackWindow::moduleMenu(model::Id module, ui::Point at) {
    const model::RackModule* m = app_.head().modules.find(module);
    if (!m || !space_) return;
    const auto selected = space_->selection();
    const bool several = selected.size() > 1;
    std::vector<ui::MenuItem> items;
    auto setOn = [this](model::Id id, const char* field, json::Value v) {
        json::Value args = json::Value::object();
        args["module"] = id.str();
        args[field] = std::move(v);
        (void)exec("module.set", std::move(args));
    };
    // First, for a plug-in this run has disabled: its module is silent until it loads again.
    // A failed one runs dry: Restart takes the place of its editor.
    const model::FxInstance* inst = m->fx ? app_.head().fx.find(*m->fx) : nullptr;
    const auto mark = inst ? attention_.markOf(*m->fx, *inst) : FxAttention::Mark::None;
    if (mark == FxAttention::Mark::Disabled && enableFx)
        items.push_back({"Enable", "", [this, fx = *m->fx] { enableFx(fx); }});
    if (mark == FxAttention::Mark::Failed)
        items.push_back({"Restart", "", [this, fx = *m->fx] {
                             if (exec("fx.restart", json::Value::object({{"fx", fx.str()}}))) {
                                 error_.clear();
                                 (void)reload();
                             }
                         }});
    else if (m->fx && openEditor)
        items.push_back({"Open editor", "", [this, fx = *m->fx] {
                             if (auto r = openEditor(fx); !r) report(r.error());
                         }});
    // A voice generated from music code: its source, inspection and words
    // in the music editor, as the FX window's Code button opens them.
    if (inst && mark != FxAttention::Mark::Failed && editVoice &&
        engine::isMusicInstrument(inst->plugin))
        items.push_back({"Edit in music code", "",
                         [this, fx = *m->fx] {
                             if (auto r = editVoice(fx); !r) report(r.error());
                         },
                         !several});
    // An instrument's per_voice switch (music-rack-voices.md): each held note
    // follows its own pitch, pressure and knob cables. One module.set, one undo step.
    // A generated voice is one, whether or not the scan lists its plug-in.
    const auto* shown = space_->scene().module(module);
    if (inst && ((shown && shown->instrument) || engine::isMusicInstrument(inst->plugin))) {
        const bool on = json::flag(m->params, "per_voice");
        items.push_back({"Per-voice expression", "",
                         [setOn, module, on] {
                             setOn(module, "params", json::Value::object({{"per_voice", !on}}));
                         },
                         !several, false, on});
    }
    items.push_back({"Rename…", "", [this, module] { rename(module); }, !several});
    items.push_back(
        {"Bypass", "",
         [this, module, setOn, bypass = m->bypass, selected] {
             auto r = dispatcher_.transact("Bypass", kOrigin, [&]() -> Result<json::Value> {
                 for (model::Id id : selected) {
                     auto args = json::Value::object({{"module", id.str()}, {"bypass", !bypass}});
                     SUPPLE_TRY(dispatcher_.execute({"module.set", std::move(args), kOrigin}));
                 }
                 return json::Value::object();
             });
             if (!r) report(r.error());
             (void)module;
             (void)setOn;
         },
         true, false, m->bypass});
    items.push_back({"Copy", "Ctrl+C", [this] { copySelected(); }});
    items.push_back({"Cut", "Ctrl+X", [this] {
                         if (copySelected()) deleteSelected();
                     }});
    items.push_back({"Duplicate", "Ctrl+D", [this] { duplicateSelected(); }});
    const auto* type = catalog_ ? catalog_->find(m->type) : nullptr;
    const bool hasKnobs = type && !type->type->params().empty();
    items.push_back({"Randomize", "",
                     [this, module] {
                         auto args = json::Value::object({{"module", module.str()}});
                         (void)exec("module.randomize", std::move(args));
                     },
                     hasKnobs && !several});
    // Presets: the type's factory patches.
    std::vector<std::string> presets;
    if (type && type->type->code())
        for (const auto& patch : type->type->code()->factoryPatches())
            presets.push_back(patch.name);
    if (!presets.empty())
        items.push_back(
            {"Presets…", "",
             [this, module, presets, at] {
                 std::vector<ui::MenuItem> list;
                 for (const auto& name : presets)
                     list.push_back({name, "", [this, module, name] {
                                         auto args = json::Value::object(
                                             {{"module", module.str()}, {"preset", name}});
                                         (void)exec("module.set", std::move(args));
                                     }});
                 root().openMenu("rack.presets.menu", std::move(list), {at.x, at.y, 1, 1});
             },
             !several});
    if (m->type == model::kNotesModule) {
        // What it plays (rack.md §2.2): its own MIDI input, and which track's MIDI.
        const std::string device = !m->device ? "none" : m->device->empty() ? "any" : *m->device;
        items.push_back({"MIDI input\u2026", device,
                         [this, module, at] { notesInputMenu(module, at); }, !several});
        const model::Session& s = app_.head();
        items.push_back({"Plays track\u2026", m->source ? model::trackLabel(s, *m->source) : "home",
                         [this, module, at] { notesSourceMenu(module, at); }, !several});
    }
    if (type && type->type->code())
        items.push_back({"Show source", "", [this, id = m->type] { showSource(id); }, !several});
    if (type && noteOutputs(*type->type))
        items.push_back({"Capture notes to track\u2026", "",
                         [this, module, at] { captureMenu(module, at); }, !several && !capture_});
    else
        items.push_back({"Linked captures\u2026", "",
                         [this, rack = m->rack, at] { linksMenu(rack, at); },
                         !several && !capture_});
    items.push_back({"Save as patch\u2026", "", [this, selected] {
                         savePreset(std::vector<model::Id>(selected.begin(), selected.end()));
                     }});
    items.push_back(ui::MenuItem::divider());
    items.push_back({several ? "Delete modules" : "Delete", "Del", [this] { deleteSelected(); }});
    root().openMenu("rack.module.menu", std::move(items), {at.x, at.y, 1, 1});
}

void RackWindow::spaceMenu(ui::Point at, ui::Point sp) {
    if (!catalog_) return;
    std::vector<ui::MenuItem> items;
    if (!rack_) {
        items.push_back({"Add rack", "", [this] { (void)addRack(); }});
    } else {
        // A search list at the pointer picks the module; it lands here.
        items.push_back({"Add module\u2026", "Type or double-click",
                         [this, at, sp] { quickAdd(at, sp, {}, std::nullopt, true); }});
        items.push_back({"Add plugin\u2026", "",
                         [this, sp] { (void)addModule(std::string(model::kPluginModule), sp); }});
        items.push_back({"Load patch\u2026", "", [this] { showPatches(true); }});
        const bool hasModules = space_ && !space_->scene().modules.empty();
        items.push_back({"Save rack as patch\u2026", "", [this] { savePreset({}); }, hasModules});
        items.push_back(ui::MenuItem::divider());
        items.push_back({"Paste", "Ctrl+V",
                         [this, sp] {
                             if (auto r = paste(sp); !r) report(r.error());
                         },
                         app_.rackClipboard() != nullptr});
        items.push_back(ui::MenuItem::divider());
        // With several modules selected, only they are tidied.
        const bool several = space_ && space_->selection().size() > 1;
        items.push_back({several ? "Tidy up selection" : "Tidy up", "", [this] { tidyUp(); },
                         several || (space_ && space_->scene().modules.size() > 1)});
        items.push_back({"Show everything", "Home", [this] {
                             if (space_) space_->frameAll();
                         }});
        const bool selected = space_ && !space_->selection().empty();
        items.push_back({"Show selection", "Shift+Home",
                         [this] {
                             if (space_) space_->frame(space_->selection());
                         },
                         selected});
    }
    root().openMenu("rack.space.menu", std::move(items), {at.x, at.y, 1, 1});
}

void RackWindow::paramMenu(model::Id module, int index, ui::Point at) {
    const auto* m = space_ ? space_->scene().module(module) : nullptr;
    if (!m || !m->type || index < 0 || static_cast<std::size_t>(index) >= m->type->params().size())
        return;
    const auto& p = m->type->params()[static_cast<std::size_t>(index)];
    const double v = static_cast<std::size_t>(index) < m->values.size()
                         ? m->values[static_cast<std::size_t>(index)]
                         : p.def;
    racks::KnobMenuHooks hooks;
    hooks.exec = [this](const std::string& command, json::Value args) {
        (void)exec(command, std::move(args));
    };
    hooks.set = [this, module, index](double value) {
        param(module, index, value, ui::Gesture::Set);
    };
    hooks.learn = [this, module, index] { learn(module, index); };
    root().openMenu("rack.param.menu", racks::knobMenu(app_.head(), module, p, v, std::move(hooks)),
                    {at.x, at.y, 1, 1});
}

void RackWindow::browserMenu(const std::string& type, ui::Point at) {
    std::vector<ui::MenuItem> items;
    if (type.starts_with(kPresetPrefix)) {
        const std::string name = type.substr(kPresetPrefix.size());
        items.push_back({"Load into rack", "Double-click",
                         [this, name] { (void)loadPreset(name, std::nullopt); },
                         rack_.has_value()});
        // Factory patches stay; deleting a saved one of the same name
        // brings the factory one back.
        bool factory = false;
        for (const auto& p : json::items(presets_, "presets"))
            if (json::text(p, "name") == name) factory = json::flag(p, "factory");
        if (!factory)
            items.push_back({"Delete patch", "", [this, name] {
                                 auto args = json::Value::object({{"name", name}});
                                 (void)exec("rack.preset.delete", std::move(args));
                                 presetsSaved();
                             }});
    } else {
        items.push_back({"Add to rack", "Double-click", [this, type] { (void)addModule(type); }});
        const rack::Catalog::Entry* e = catalog_ ? catalog_->find(type) : nullptr;
        if (e && e->type->code())
            items.push_back({"Show source", "", [this, type] { showSource(type); }});
    }
    root().openMenu("rack.browser.menu", std::move(items), {at.x, at.y, 1, 1});
}

void RackWindow::tabMenu(model::Id rack, ui::Point at) {
    const model::Session& s = app_.head();
    std::vector<ui::MenuItem> items;
    items.push_back({"Rename…", "", [this, rack] { renameRack(rack); }});
    items.push_back(ui::MenuItem::divider());
    const model::Rack* r = s.racks.find(rack);
    for (const auto& e : s.tracks) {
        if (e.value->type != model::StripType::Channel) continue;
        const bool home = r && r->track == e.id;
        items.push_back({"Home: " + model::trackLabel(s, e.id), "",
                         [this, rack, track = e.id] {
                             auto args = json::Value::object(
                                 {{"rack", rack.str()}, {"track", track.str()}});
                             (void)exec("rack.set", std::move(args));
                         },
                         !home, false, home, root().theme().trackColor(e.value->color)});
    }
    items.push_back(ui::MenuItem::divider());
    items.push_back({"Remove rack", "", [this, rack] {
                         auto args = json::Value::object({{"rack", rack.str()}});
                         const model::Session before = app_.head();
                         if (auto removed = exec("rack.remove", std::move(args)))
                             noteRemoved(before, "rack.remove", *removed);
                     }});
    root().openMenu("rack.tab.menu", std::move(items), {at.x, at.y, 1, 1});
}

}  // namespace supple::gui
