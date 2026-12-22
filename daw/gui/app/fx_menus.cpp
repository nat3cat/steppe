// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// The FX window's menus: an effect's pins and MIDI out, the chain's MIDI, the
// tracks, the saved chains and an effect's presets.
#include <algorithm>

#include "fx_preset_menus.h"
#include "fx_window.h"
#include "supple/ui/popup.h"
#include "supple/ui/root.h"
#include "supple/views/track_layout.h"

namespace supple::gui {

using namespace fx_detail;

namespace {

const cmd::Origin kUiOrigin{cmd::Origin::Type::Ui, "gui", {}};

}  // namespace

void FxWindow::openMidiOutputMenu(model::Id fx, const ui::Rect& anchor) {
    const model::FxInstance* inst = app_.head().fx.find(fx);
    if (!inst) return;
    auto set = [this, fx](const char* mode) {
        auto args = json::Value::object({{"fx", fx.str()}, {"midi_output", mode}});
        if (dispatch("fx.set", std::move(args))) refresh();
    };
    const bool merge = inst->midiOutput == model::MidiOutputMode::Merge;
    std::vector<ui::MenuItem> items;
    items.push_back(
        {"Replace the MIDI it hears", "", [set] { set("replace"); }, true, false, !merge});
    items.push_back(
        {"Merge with the MIDI it hears", "", [set] { set("merge"); }, true, false, merge});
    menuFx_ = fx;
    root().openMenu("fx.midiout.menu", std::move(items), anchor, ui::Placement::Below,
                    [this] { menuFx_ = {}; });
}

void FxWindow::openChainMidiMenu(const ui::Rect& anchor) {
    const model::Track* track = app_.head().tracks.find(track_);
    if (!track) return;
    auto set = [this](const char* mode) {
        auto args = json::Value::object({{"track", track_.str()}, {"chain_midi", mode}});
        if (dispatch("track.set", std::move(args))) refresh();
    };
    const bool instrument = track->chainMidi == model::ChainMidi::Instrument;
    std::vector<ui::MenuItem> items;
    items.push_back({"MIDI through the chain: each plug-in hears it", "", [set] { set("bus"); },
                     true, false, !instrument});
    items.push_back({"Only the instrument hears MIDI (before 2.10)", "",
                     [set] { set("instrument"); }, true, false, instrument});
    root().openMenu("fx.chainmidi.menu", std::move(items), anchor);
}

std::string FxWindow::pinsText(const model::PinMap& pins) {
    auto pair = [](const std::vector<int>& p) {
        if (p.empty()) return std::string("1/2");
        std::string s = std::to_string(p[0]);
        for (std::size_t i = 1; i < p.size(); ++i) s += "/" + std::to_string(p[i]);
        return s;
    };
    // out: the main pair, then the auxiliary outputs' channels (ADR-0021).
    const std::vector<int> mainOut(
        pins.out.begin(),
        pins.out.begin() + static_cast<std::ptrdiff_t>(std::min<std::size_t>(2, pins.out.size())));
    const bool defaultOut = mainOut.empty() || mainOut == std::vector<int>{1, 2};
    std::string text =
        pins.in.empty() && defaultOut ? "pins 1/2" : pair(pins.in) + " \u2192 " + pair(mainOut);
    const auto outs = std::count_if(pins.out.begin() + static_cast<std::ptrdiff_t>(mainOut.size()),
                                    pins.out.end(), [](int c) { return c > 0; });
    if (outs > 0) text += " \u00b7 +" + std::to_string(outs) + " outs";
    if (!pins.key.empty()) text += " \u00b7 key " + pair(pins.key);
    return text;
}

void FxWindow::openPinsMenu(model::Id fx, const ui::Rect& anchor) {
    const model::Session& s = app_.head();
    const model::FxInstance* inst = s.fx.find(fx);
    const auto owner = model::trackOfFx(s, fx);
    if (!inst || !owner) return;
    const int channels = std::max(2, s.tracks.find(*owner)->channels);
    const model::PinMap now = inst->pins;
    auto set = [this, fx](model::PinMap pins) {
        json::Value args = json::Value::object(), p = json::Value::object();
        args["fx"] = fx.str();
        for (auto [list, name] :
             {std::pair{&pins.in, "in"}, {&pins.out, "out"}, {&pins.key, "key"}}) {
            if (list->empty()) continue;
            json::Value a = json::Value::array();
            for (int c : *list) a.push_back(static_cast<std::int64_t>(c));
            p[name] = std::move(a);
        }
        args["pins"] = std::move(p);
        if (dispatch("fx.set", std::move(args))) refresh();
    };
    // A pair as stored: 1/2 is the default (empty).
    auto pairOf = [](int first) {
        return first == 1 ? std::vector<int>{} : std::vector<int>{first, first + 1};
    };
    std::vector<ui::MenuItem> items;
    auto label = [](const char* what, int first) {
        return std::string(what) + " " + std::to_string(first) + "/" + std::to_string(first + 1);
    };
    // Out sets the main pair; the auxiliary outputs' channels after it stay
    // (ADR-0021).
    const std::vector<int> auxOut(now.out.size() > 2 ? now.out.begin() + 2 : now.out.end(),
                                  now.out.end());
    auto mainOf = [](const std::vector<int>& out) {
        return out.size() >= 2 && out[0] == 1 && out[1] == 2
                   ? std::vector<int>{}
                   : std::vector<int>(out.begin(),
                                      out.begin() + static_cast<std::ptrdiff_t>(
                                                        std::min<std::size_t>(2, out.size())));
    };
    for (const char* part : {"In", "Out"}) {
        const bool in = part[0] == 'I';
        for (int first = 1; first + 1 <= channels; first += 2) {
            ui::MenuItem m;
            m.label = label(part, first);
            m.checked = (in ? now.in : mainOf(now.out)) == pairOf(first);
            m.run = [set, now, first, pairOf, in, auxOut] {
                model::PinMap p = now;
                if (in) {
                    p.in = pairOf(first);
                } else if (auxOut.empty()) {
                    p.out = pairOf(first);
                } else {
                    p.out = {first, first + 1};
                    p.out.insert(p.out.end(), auxOut.begin(), auxOut.end());
                }
                set(p);
            };
            items.push_back(std::move(m));
        }
        items.push_back(ui::MenuItem::divider());
    }
    // Key pins need a sidechain input (when the engine runs it, it knows).
    const host::Instance* running = app_.instanceOf(fx);
    const bool keyable = !running || running->sidechainChannels() > 0;
    ui::MenuItem routes;
    routes.label = "Key: from key routes only";
    routes.checked = now.key.empty();
    routes.run = [set, now] {
        model::PinMap p = now;
        p.key.clear();
        set(p);
    };
    items.push_back(std::move(routes));
    for (int first = 1; first + 1 <= channels; first += 2) {
        ui::MenuItem m;
        m.label = label("Key", first);
        m.checked = now.key == std::vector<int>{first, first + 1};
        m.enabled = keyable;
        m.run = [set, now, first] {
            model::PinMap p = now;
            p.key = {first, first + 1};
            set(p);
        };
        items.push_back(std::move(m));
    }
    menuFx_ = fx;
    root().openMenu("fx.pins.menu", std::move(items), anchor, ui::Placement::Below,
                    [this] { menuFx_ = {}; });
}

void FxWindow::trackMenu() {
    if (trackMenuOpen_) {  // the title toggles its menu
        while (trackMenuOpen_ && root().popupOpen()) root().closePopup();
        return;
    }
    const model::Session& s = app_.head();
    std::vector<ui::MenuItem> items;
    std::optional<model::StripType> type;
    for (model::Id id : views::stripOrder(s)) {
        const model::StripType t = s.tracks.find(id)->type;
        if (type && *type != t && t == model::StripType::Master)
            items.push_back(ui::MenuItem::divider());
        type = t;
        ui::MenuItem m;
        m.label = model::trackLabel(s, id);
        m.checked = id == track_ && !take_;
        m.run = [this, id] { showTrack(id); };
        items.push_back(std::move(m));
    }
    trackMenuOpen_ = true;
    root().openMenu("fx.track.menu", std::move(items), title_ ? title_->bounds() : ui::Rect{},
                    ui::Placement::Below, [this] { trackMenuOpen_ = false; });
}

void FxWindow::loadChainMenu(bool replace) {
    if (chainMenuOpen_) {  // the button toggles its menu (and closes a menu above it)
        while (chainMenuOpen_ && root().popupOpen()) root().closePopup();
        return;
    }
    auto listed = dispatcher_.execute({"fx.chain.list", json::Value::object(), kUiOrigin});
    if (!listed) {
        setStatus(listed.error().message);
        return;
    }
    if ((*listed)["chains"].asArray().empty()) {
        setStatus("No saved chains yet");
        return;
    }
    setStatus("Load into " + presetChain_ + " (Shift = replace)");
    const auto track = track_;
    const auto chain = presetChain_;
    auto menu = std::make_unique<ChainMenu>(
        root(), (*listed)["chains"], replace,
        [this, track, chain](const std::string& path, bool replacing) {
            auto args = json::Value::object({{"track", track.str()},
                                             {"path", path},
                                             {"chain", chain},
                                             {"mode", replacing ? "replace" : "append"}});
            if (dispatch("fx.chain.load", std::move(args))) {
                setStatus("Loaded chain");
                refresh();
            }
        },
        [this](const std::string& name) {
            auto args = json::Value::object({{"name", name}});
            if (!dispatch("fx.chain.delete", std::move(args))) return false;
            setStatus("Deleted " + name);
            return true;
        });
    const auto* button = root().find("fx.chain.load");
    chainMenuOpen_ = true;
    root().openPopup(std::move(menu), button ? button->bounds() : ui::Rect{}, ui::Placement::Below,
                     [this] { chainMenuOpen_ = false; });
}

void FxWindow::presetMenu(model::Id fx) {
    if (presetMenuOpen_) {  // the button toggles its menu (and closes a menu above it)
        while (presetMenuOpen_ && root().popupOpen()) root().closePopup();
        return;
    }
    auto args = json::Value::object({{"fx", fx.str()}});
    auto listed = dispatcher_.execute({"fx.preset.list", std::move(args), kUiOrigin});
    if (!listed) {
        setStatus(listed.error().message);
        return;
    }
    PresetMenu::Hooks hooks;
    hooks.load = [this, fx](const std::string& name, const std::string& source) {
        auto load = json::Value::object({{"fx", fx.str()}, {"name", name}, {"source", source}});
        if (dispatch("fx.preset.load", std::move(load))) {
            setStatus("Loaded " + name);
            refresh();
        }
    };
    hooks.remove = [this, fx](const std::string& name) {
        auto remove = json::Value::object({{"fx", fx.str()}, {"name", name}});
        if (!dispatch("fx.preset.delete", std::move(remove))) return false;
        setStatus("Deleted " + name);
        return true;
    };
    hooks.save = [this, fx] { promptSavePreset(fx); };
    auto menu = std::make_unique<PresetMenu>(root(), (*listed)["presets"], std::move(hooks));
    const auto input = inputChain();
    const std::string prefix =
        std::find(input.begin(), input.end(), fx) != input.end() ? "ifx." : "fx.";
    const auto* button = root().find(prefix + "presets." + fx.str());
    presetMenuOpen_ = true;
    menuFx_ = fx;
    root().openPopup(std::move(menu), button ? button->bounds() : ui::Rect{}, ui::Placement::Below,
                     [this] {
                         presetMenuOpen_ = false;
                         menuFx_ = {};
                     });
}

}  // namespace supple::gui
