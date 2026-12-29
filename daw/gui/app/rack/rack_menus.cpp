// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// The rack window's menus: a cable's, a module's, a knob's, the space's, a tab's
// and the browser's.
#include <algorithm>
#include <cmath>
#include <cstdio>

#include "rack/rack_browser.h"
#include "rack/rack_window_internal.h"
#include "supple/base/ascii.h"
#include "supple/base/chars.h"
#include "supple/engine/music.h"

namespace supple::gui {

using namespace rack_detail;

void RackWindow::cableMenu(model::Id id, ui::Point at) {
    const model::Cable* cable = app_.head().cables.find(id);
    if (!cable || !space_) return;
    const RackScene& scene = space_->scene();
    // What it reaches, as people say it: "Gain on Test Gain".
    const bool plugin = cable->to.object.kind == model::Kind::Fx;
    const auto* m = plugin ? scene.moduleOfFx(cable->to.object) : scene.module(cable->to.object);
    std::string what = cable->to.key;
    if (m && plugin) {
        what = m->modName(what);
    } else if (m && m->type) {
        if (const auto* p = m->param(m->type->param(what)))
            what = p->name;
        else if (const int in = m->type->input(what); in >= 0)
            what = m->type->input(in).name;
    }
    // The amount as shown: a plug-in parameter's in percent.
    const double scale = plugin ? 100 : 1;
    std::vector<ui::MenuItem> items;
    items.push_back({.label = what + (m ? " on " + m->title : ""), .enabled = false});
    if (cable->amount) {
        char text[48];
        std::snprintf(text, sizeof text, plugin ? "%+.0f %%" : "%+.3g", *cable->amount * scale);
        items.push_back({.label = "Amount: " + std::string(text) + "…",
                         .run = [this, id, at, scale, shown = std::string(text)] {
                             askAmount(id, shown, scale, at);
                         }});
    }
    if (plugin && m)
        items.push_back({.label = "Change parameter…",
                         .run = [this, from = cable->from, module = m->id, id, at] {
                             pickParam(from, module, id, at);
                         }});
    items.push_back(ui::MenuItem::divider());
    items.push_back({.label = "Remove cable", .run = [this, id] { disconnect(id); }});
    root().openMenu("rack.cable.menu", std::move(items), {at.x, at.y, 0, 0});
}

// A cable's amount typed over the menu's place; the unit may stay ("+35 %").
void RackWindow::askAmount(model::Id cable, const std::string& shown, double scale, ui::Point at) {
    openPrompt(
        root(), "rack.cable.amount", shown, {at.x, at.y, 120, 0},
        about(commands_, cable, [this, scale](model::Id to, const std::string& typed) {
            std::string_view number = ascii::trim(typed);
            if (number.starts_with('+')) number.remove_prefix(1);
            double v = 0;
            const auto read = fromChars(number.data(), number.data() + number.size(), v);
            if (read.ec != std::errc{} || !std::isfinite(v)) {
                report(Error("cable.amount", "“" + typed + "” is not a number"));
                return false;
            }
            return static_cast<bool>(exec(
                "cable.set", json::Value::object({{"cable", to.str()}, {"amount", v / scale}})));
        }));
}

void RackWindow::setModule(model::Id module, const char* field, json::Value value) {
    auto args = json::Value::object({{"module", module.str()}});
    args[field] = std::move(value);
    (void)exec("module.set", std::move(args));
}

void RackWindow::notesInputMenu(model::Id module, ui::Point at) {
    const model::RackModule* m = app_.head().modules.find(module);
    if (!m) return;
    const std::optional<std::string> current = m->device;
    std::vector<ui::MenuItem> items;
    auto add = [&](const std::string& label, const std::string& note, json::Value device,
                   bool checked) {
        items.push_back({.label = label,
                         .shortcut = note,
                         .run = [this, module, device] { setModule(module, "device", device); },
                         .checked = checked});
    };
    add("None", "via its channel", {}, !current);
    add("Any MIDI input", "", "", current == "");
    // The devices the engine holds open (engine.inputs), as the channel
    // input menu lists them; a saved one it does not list stays shown.
    auto r = commands_.tryRun("engine.inputs");
    bool listed = !current || current->empty();
    if (r && json::flag(*r, "running")) {
        const auto& midi = json::items(*r, "midi");
        if (!midi.empty()) items.push_back(ui::MenuItem::divider());
        for (const auto& d : midi) {
            if (!d.isString() || d.asString().empty()) continue;
            listed = listed || d.asString() == *current;
            add(d.asString(), "", d, current == d.asString());
        }
    } else {
        items.push_back(ui::MenuItem::divider());
        items.push_back(
            {.label = "engine stopped — start it to list the devices", .enabled = false});
    }
    if (!listed)
        items.push_back(
            {.label = *current, .shortcut = "not connected", .run = [] {}, .checked = true});
    root().openMenu("rack.notes.input", std::move(items), {at.x, at.y, 1, 1});
}

void RackWindow::notesSourceMenu(model::Id module, ui::Point at) {
    const model::Session& s = app_.head();
    const model::RackModule* m = s.modules.find(module);
    const model::Rack* rack = m ? s.racks.find(m->rack) : nullptr;
    if (!rack) return;
    std::vector<ui::MenuItem> items;
    auto add = [&](const std::string& label, const std::string& note, json::Value source,
                   bool checked) -> ui::MenuItem& {
        items.push_back({.label = label,
                         .shortcut = note,
                         .run = [this, module, source] { setModule(module, "source", source); },
                         .checked = checked});
        return items.back();
    };
    auto swatch = [&](model::Id track) {
        const model::Track* t = s.tracks.find(track);
        return t ? root().theme().trackColor(t->color) : std::nullopt;
    };
    add("None", "", "none", m->sourceOff);
    add("Home", model::trackLabel(s, rack->track), {}, !m->sourceOff && !m->source).swatch =
        swatch(rack->track);
    bool others = false;
    for (const auto& e : s.tracks) {
        if (e.value->type != model::StripType::Channel || e.id == rack->track) continue;
        if (!std::exchange(others, true)) items.push_back(ui::MenuItem::divider());
        add(model::trackLabel(s, e.id), "", e.id.str(), !m->sourceOff && m->source == e.id).swatch =
            swatch(e.id);
    }
    // Whether it also plays the MIDI sent into that track (ADR-0068).
    items.push_back(ui::MenuItem::divider());
    items.push_back(
        {.label = "Hear MIDI sends",
         .run = [this, module, on = !m->sourceSends] { setModule(module, "source_sends", on); },
         .enabled = !m->sourceOff,
         .checked = m->sourceSends});
    root().openMenu("rack.notes.source", std::move(items), {at.x, at.y, 1, 1});
}

ui::MenuItem RackWindow::alignItem(model::Id module) {
    return {.label = "Insert Align module", .run = [this, module] {
                (void)exec("module.align", json::Value::object({{"module", module.str()}}));
            }};
}

void RackWindow::apartMenu(model::Id module, ui::Point at) {
    const auto* m = space_ ? space_->scene().module(module) : nullptr;
    if (!m || !m->apart) return;
    std::vector<ui::MenuItem> items;
    items.push_back({.label = formatLatency(m->apart, space_->scene().sampleRate, true) +
                              " apart at " + m->title,
                     .enabled = false});
    items.push_back(alignItem(module));
    root().openMenu("rack.apart.menu", std::move(items), {at.x, at.y, 1, 1});
}

void RackWindow::moduleMenu(model::Id module, ui::Point at) {
    const model::RackModule* m = app_.head().modules.find(module);
    if (!m || !space_) return;
    const auto selected = space_->selection();
    const bool several = selected.size() > 1, one = !several;
    const auto* entry = catalog_->find(m->type);
    const rack::ModuleType* type = entry ? entry->type.get() : nullptr;
    std::vector<ui::MenuItem> items;
    if (m->fx) addPluginItems(items, module, *m, one);
    items.push_back(
        {.label = "Rename…", .run = [this, module] { rename(module); }, .enabled = one});
    const model::FxInstance* plugin = m->fx ? app_.head().fx.find(*m->fx) : nullptr;
    const bool bypassed = m->bypass || (plugin && plugin->bypass);
    if (const auto* shown = space_->scene().module(module); shown && shown->apart && one)
        items.push_back(alignItem(module));
    items.push_back({.label = "Bypass",
                     .run = [this, selected, on = !bypassed] { bypass(selected, on); },
                     .checked = bypassed});
    if (plugin && plugin->offline)
        items.push_back({.label = "Offline",
                         .run =
                             [this, fx = *m->fx] {
                                 if (exec("fx.set", json::Value::object(
                                                        {{"fx", fx.str()}, {"offline", false}})))
                                     refresh();
                             },
                         .enabled = one,
                         .checked = true});
    items.push_back({.label = "Copy", .shortcut = "Ctrl+C", .run = [this] { copySelected(); }});
    items.push_back({.label = "Cut", .shortcut = "Ctrl+X", .run = [this] { cutSelected(); }});
    items.push_back(
        {.label = "Duplicate", .shortcut = "Ctrl+D", .run = [this] { duplicateSelected(); }});
    items.push_back({.label = "Randomize",
                     .run =
                         [this, module] {
                             (void)exec("module.randomize",
                                        json::Value::object({{"module", module.str()}}));
                         },
                     .enabled = one && type && !type->params().empty()});
    // The type's factory patches.
    if (type && type->code() && !type->code()->factoryPatches().empty())
        items.push_back({.label = "Presets…",
                         .run = [this, module, at] { presetsMenu(module, at); },
                         .enabled = one});
    if (m->type == model::kNotesModule) {
        // What it plays (rack.md#in-the-project): its own MIDI input, and which track's MIDI.
        const std::string device = !m->device ? "none" : m->device->empty() ? "any" : *m->device;
        items.push_back({.label = "MIDI input…",
                         .shortcut = device,
                         .run = [this, module, at] { notesInputMenu(module, at); },
                         .enabled = one});
        items.push_back(
            {.label = "Plays track…",
             .shortcut = m->source ? model::trackLabel(app_.head(), *m->source) : "home",
             .run = [this, module, at] { notesSourceMenu(module, at); },
             .enabled = one});
    }
    if (type && type->code())
        items.push_back({.label = "Show source",
                         .run = [this, id = m->type] { showSource(id); },
                         .enabled = one});
    if (type && noteOutputs(*type))
        items.push_back({.label = "Capture notes to track…",
                         .run = [this, module, at] { captureMenu(module, at); },
                         .enabled = one && !capture_});
    else
        items.push_back({.label = "Linked captures…",
                         .run = [this, rack = m->rack, at] { linksMenu(rack, at); },
                         .enabled = one && !capture_});
    items.push_back({.label = "Save as patch…", .run = [this, selected] {
                         savePreset(std::vector<model::Id>(selected.begin(), selected.end()));
                     }});
    items.push_back(ui::MenuItem::divider());
    items.push_back({.label = several ? "Delete modules" : "Delete",
                     .shortcut = "Del",
                     .run = [this] { deleteSelected(); }});
    root().openMenu("rack.module.menu", std::move(items), {at.x, at.y, 1, 1});
}

// A plugin module's own items, first in its menu.
void RackWindow::addPluginItems(std::vector<ui::MenuItem>& items, model::Id module,
                                const model::RackModule& m, bool one) {
    const model::Id fx = *m.fx;
    const model::FxInstance* inst = app_.head().fx.find(fx);
    if (!inst) return;
    // A disabled plug-in's module is silent until it loads again; a failed one
    // runs dry, and Restart takes the place of its editor.
    const auto mark = attention_.markOf(fx, *inst);
    const bool failed = mark == FxAttention::Mark::Failed;
    if (mark == FxAttention::Mark::Disabled && enableFx)
        items.push_back({.label = "Enable", .run = [this, fx] { enableFx(fx); }});
    if (failed)
        items.push_back({.label = "Restart", .run = [this, fx] {
                             if (exec("fx.restart", json::Value::object({{"fx", fx.str()}})))
                                 refresh();
                         }});
    else if (openEditor)
        items.push_back({.label = "Open editor", .run = [this, fx] {
                             if (auto r = openEditor(fx); !r) report(r.error());
                         }});
    // A voice generated from music code: its source, inspection and words in
    // the music editor, as the FX window's Code button opens them.
    const bool generated = engine::isMusicInstrument(inst->plugin);
    if (generated && !failed && editVoice)
        items.push_back({.label = "Edit in music code",
                         .run =
                             [this, fx] {
                                 if (auto r = editVoice(fx); !r) report(r.error());
                             },
                         .enabled = one});
    // An instrument's per_voice switch (music-racks.md#play-a-voice-note-by-note): each held note
    // follows its own pitch, pressure and knob cables. A generated voice is an
    // instrument whether or not the scan lists its plug-in.
    const auto* shown = moduleShown(module);
    if (generated || (shown && shown->instrument)) {
        const bool on = json::flag(m.params, "per_voice");
        items.push_back({.label = "Per-voice expression",
                         .run =
                             [this, module, on] {
                                 setModule(module, "params",
                                           json::Value::object({{"per_voice", !on}}));
                             },
                         .enabled = one,
                         .checked = on});
    }
}

void RackWindow::bypass(const std::set<model::Id>& modules, bool on) {
    const Status done = commands_.tryTransact("Bypass", [&]() -> Status {
        for (model::Id id : modules) {
            SUPPLE_TRY(commands_.tryRun(
                "module.set", json::Value::object({{"module", id.str()}, {"bypass", on}})));
            // Its plug-in has one too, which fx.set moves.
            const model::RackModule* m = app_.head().modules.find(id);
            const model::FxInstance* fx = m && m->fx ? app_.head().fx.find(*m->fx) : nullptr;
            if (!on && fx && fx->bypass)
                SUPPLE_TRY(commands_.tryRun(
                    "fx.set", json::Value::object({{"fx", m->fx->str()}, {"bypass", false}})));
        }
        return {};
    });
    if (!done) report(done.error());
}

void RackWindow::presetsMenu(model::Id module, ui::Point at) {
    const auto* m = app_.head().modules.find(module);
    const auto* entry = m ? catalog_->find(m->type) : nullptr;
    if (!entry || !entry->type->code()) return;
    std::vector<ui::MenuItem> items;
    for (const auto& patch : entry->type->code()->factoryPatches())
        items.push_back({.label = patch.name, .run = [this, module, name = patch.name] {
                             setModule(module, "preset", name);
                         }});
    root().openMenu("rack.presets.menu", std::move(items), {at.x, at.y, 1, 1});
}

void RackWindow::spaceMenu(ui::Point at, ui::Point sp) {
    std::vector<ui::MenuItem> items;
    if (!rack_) {
        items.push_back({.label = "Add rack", .run = [this] { (void)addRack(); }});
        root().openMenu("rack.space.menu", std::move(items), {at.x, at.y, 1, 1});
        return;
    }
    const std::size_t modules = space_->scene().modules.size(),
                      selected = space_->selection().size();
    // A search list at the pointer picks the module; it lands here.
    items.push_back({.label = "Add module…",
                     .shortcut = "Type or double-click",
                     .run = [this, at, sp] { quickAdd(at, sp, {}, std::nullopt); }});
    items.push_back({.label = "Add plugin…", .run = [this, sp] {
                         (void)addModule(std::string(model::kPluginModule), sp);
                     }});
    items.push_back({.label = "Load patch…", .run = [this] { showPatches(true); }});
    items.push_back({.label = "Save rack as patch…",
                     .run = [this] { savePreset({}); },
                     .enabled = modules > 0});
    items.push_back(ui::MenuItem::divider());
    items.push_back({.label = "Paste",
                     .shortcut = "Ctrl+V",
                     .run = [this, sp] { pasteAt(sp); },
                     .enabled = app_.rackClipboard() != nullptr});
    items.push_back(ui::MenuItem::divider());
    // With several modules selected, only they are tidied.
    items.push_back({.label = selected > 1 ? "Tidy up selection" : "Tidy up",
                     .run = [this] { tidyUp(); },
                     .enabled = modules > 1});
    items.push_back(
        {.label = "Show everything", .shortcut = "Home", .run = [this] { space_->frameAll(); }});
    items.push_back({.label = "Show selection",
                     .shortcut = "Shift+Home",
                     .run = [this] { space_->frame(space_->selection()); },
                     .enabled = selected > 0});
    items.push_back(ui::MenuItem::divider());
    root().openMenu("rack.space.menu", std::move(items), {at.x, at.y, 1, 1});
}

void RackWindow::paramMenu(model::Id module, int index, ui::Point at) {
    const auto* m = moduleShown(module);
    const auto* p = m ? m->param(index) : nullptr;
    if (!p) return;
    racks::KnobMenuHooks hooks;
    hooks.exec = [this](const std::string& command, json::Value args) {
        (void)exec(command, std::move(args));
    };
    hooks.set = [this, module, index](double value) { setParams(module, {{index, value}}, {}); };
    hooks.learn = [this, module, index] { learn(module, index); };
    root().openMenu("rack.param.menu",
                    racks::knobMenu(app_.head(), module, *p, m->value(index), std::move(hooks)),
                    {at.x, at.y, 1, 1});
}

void RackWindow::browserMenu(const std::string& type, ui::Point at) {
    std::vector<ui::MenuItem> items;
    if (type.starts_with(kPresetPrefix)) {
        const std::string name = type.substr(kPresetPrefix.size());
        items.push_back({.label = "Load into rack",
                         .shortcut = "Double-click",
                         .run = [this, name] { (void)loadPreset(name); },
                         .enabled = rack_.has_value()});
        // Factory patches stay; deleting a saved one of the same name brings
        // the factory one back.
        const auto& saved = json::items(presets_, "presets");
        if (std::ranges::none_of(saved, [&](const auto& p) {
                return json::text(p, "name") == name && json::flag(p, "factory");
            }))
            items.push_back(
                {.label = "Delete patch", .run = [this, name] {
                     if (exec("rack.preset.delete", json::Value::object({{"name", name}})))
                         presetsSaved();
                 }});
    } else {
        items.push_back({.label = "Add to rack", .shortcut = "Double-click", .run = [this, type] {
                             (void)addModule(type);
                         }});
        const rack::Catalog::Entry* e = catalog_->find(type);
        if (e && e->type->code())
            items.push_back({.label = "Show source", .run = [this, type] { showSource(type); }});
    }
    root().openMenu("rack.browser.menu", std::move(items), {at.x, at.y, 1, 1});
}

void RackWindow::tabMenu(model::Id rack, ui::Point at) {
    const model::Session& s = app_.head();
    const model::Rack* r = s.racks.find(rack);
    if (!r) return;
    std::vector<ui::MenuItem> items;
    items.push_back({.label = "Rename…", .run = [this, rack] { renameRack(rack); }});
    items.push_back(ui::MenuItem::divider());
    for (const auto& e : s.tracks) {
        if (e.value->type != model::StripType::Channel) continue;
        const bool home = r->track == e.id;
        items.push_back({.label = "Home: " + model::trackLabel(s, e.id),
                         .run =
                             [this, rack, track = e.id] {
                                 (void)exec("rack.set",
                                            json::Value::object(
                                                {{"rack", rack.str()}, {"track", track.str()}}));
                             },
                         .enabled = !home,
                         .checked = home,
                         .swatch = root().theme().trackColor(e.value->color)});
    }
    items.push_back(ui::MenuItem::divider());
    items.push_back({.label = "Remove rack", .run = [this, rack] {
                         (void)exec("rack.remove", json::Value::object({{"rack", rack.str()}}));
                     }});
    root().openMenu("rack.tab.menu", std::move(items), {at.x, at.y, 1, 1});
}

}  // namespace supple::gui
