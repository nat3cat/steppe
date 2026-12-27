// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// The FX window's menus: an effect's pins and MIDI out, the chain's MIDI, the
// tracks, the saved chains and an effect's presets.
#include <algorithm>
#include <numeric>

#include "plugins/fx_preset_menus.h"
#include "plugins/fx_window.h"
#include "plugins/isolation_words.h"
#include "shell/warning_words.h"
#include "supple/engine/plugin_layout.h"
#include "supple/host/bridge.h"
#include "supple/model/schemas.h"
#include "supple/model/session_edits.h"
#include "supple/ui/popup.h"
#include "supple/ui/root.h"
#include "supple/ui/text_field.h"
#include "supple/views/track_layout.h"

namespace supple::gui {

using namespace fx_detail;

namespace {

// Channels are paired from 1: 1/2, 3/4 …
using Pair = std::vector<int>;

std::string pairText(const Pair& pair) {
    if (pair.empty()) return "1/2";
    std::string text;
    for (int c : pair) text += (text.empty() ? "" : "/") + std::to_string(c);
    return text;
}

// The first pair of a plug-in's inputs or outputs; the channels after it are
// its further ones' (ADR-0020).
Pair mainPair(const std::vector<int>& pins) {
    return {pins.begin(), pins.begin() + std::min<std::ptrdiff_t>(2, std::ssize(pins))};
}

// A pair as stored: 1/2 is the default (empty).
Pair stored(const Pair& pair) { return pair == Pair{1, 2} ? Pair{} : pair; }

// `pins` with another first pair; what comes after it stays.
std::vector<int> withPair(const std::vector<int>& pins, const Pair& pair) {
    std::vector<int> out = std::ssize(pins) > 2 ? pair : stored(pair);
    if (std::ssize(pins) > 2) out.insert(out.end(), pins.begin() + 2, pins.end());
    return out;
}

json::Value pinsJson(const model::PinMap& pins) {
    auto out = json::Value::object();
    for (auto [list, name] : {std::pair{&pins.in, "in"}, {&pins.out, "out"}, {&pins.key, "key"}}) {
        if (list->empty()) continue;
        json::Value channels = json::Value::array();
        for (int c : *list) channels.push_back(static_cast<std::int64_t>(c));
        out[name] = std::move(channels);
    }
    return out;
}

ui::MenuItem choice(std::string label, bool checked, std::function<void()> run) {
    ui::MenuItem m;
    m.label = std::move(label);
    m.checked = checked;
    m.run = std::move(run);
    return m;
}

}  // namespace

void FxWindow::openMidiOutputMenu(model::Id fx, const ui::Rect& anchor) {
    const model::FxInstance* inst = app_.head().fx.find(fx);
    if (!inst) return;
    const auto mode = [this, fx](const char* name) {
        return [this, fx, name] {
            change("fx.set", json::Value::object({{"fx", fx.str()}, {"midi_output", name}}));
        };
    };
    const bool merge = inst->midiOutput == model::MidiOutputMode::Merge;
    std::vector<ui::MenuItem> items;
    items.push_back(choice("Replace the MIDI it hears", !merge, mode("replace")));
    items.push_back(choice("Merge with the MIDI it hears", merge, mode("merge")));
    menuFx_ = fx;
    root().openMenu("fx.midiout.menu", std::move(items), anchor, ui::Placement::Below,
                    [this] { menuFx_ = {}; });
}

void FxWindow::openIsolationMenu(model::Id fx, const ui::Rect& anchor) {
    const model::FxInstance* inst = app_.head().fx.find(fx);
    if (!inst) return;
    using model::Isolation;
    const auto item = [&](std::string label, Isolation where) {
        return choice(std::move(label), inst->isolation == where, [this, fx, where] {
            change("fx.set", json::Value::object(
                                 {{"fx", fx.str()},
                                  {"isolation", model::schemaOf<Isolation>().encode(where)}}));
        });
    };
    std::string preference = isolationWords(app_.inheritedIsolation(fx));
    preference.front() = 'i';
    std::vector<ui::MenuItem> items;
    items.push_back(item("As in Preferences (" + preference + ")", Isolation::Inherit));
    items.push_back(ui::MenuItem::divider());
    items.push_back(item(isolationWords(Isolation::InProcess), Isolation::InProcess));
    const bool bridges = !host::bridgeExecutable().empty();
    for (const Isolation where : {Isolation::SharedBridge, Isolation::Dedicated}) {
        items.push_back(item(isolationWords(where), where));
        items.back().enabled = bridges;
        if (!bridges) items.back().label += " (the bridge is not installed)";
    }
    // Beside where it runs, how: these are on or off.
    items.push_back(ui::MenuItem::divider());
    for (const int factor : {2, 4, 8}) {
        const bool on = inst->oversampling == factor;
        items.push_back(
            choice("Oversample " + std::to_string(factor) + "×", on, [this, fx, on, factor] {
                change("fx.set",
                       json::Value::object(
                           {{"fx", fx.str()}, {"oversampling", std::int64_t{on ? 1 : factor}}}));
            }));
    }
    // Only a CLAP plug-in can say when it may rest, and ours don't.
    const auto info = app_.plugins().find(inst->plugin.id);
    if (info && info->format == "clap" && !app_.instances().isStock(*info)) {
        const bool on = inst->autoBypassOnSilence;
        items.push_back(ui::MenuItem::divider());
        items.push_back(choice("Rest while it hears nothing", on, [this, fx, on] {
            change("fx.set",
                   json::Value::object({{"fx", fx.str()}, {"auto_bypass_on_silence", !on}}));
        }));
    }
    const auto leads = [fx](const std::vector<model::Id>& chain) {
        return !chain.empty() && chain.front() == fx;
    };
    if (!leads(chain()) && !leads(inputChain())) {
        const bool on = inst->parallel;
        items.push_back(ui::MenuItem::divider());
        items.push_back(choice("In parallel with the one above", on, [this, fx, on] {
            change("fx.set", json::Value::object({{"fx", fx.str()}, {"parallel", !on}}));
        }));
    }
    menuFx_ = fx;
    root().openMenu("fx.isolation.menu", std::move(items), anchor, ui::Placement::Below,
                    [this] { menuFx_ = {}; });
}

void FxWindow::openChainMidiMenu(const ui::Rect& anchor) {
    const model::Track* track = app_.head().tracks.find(track_);
    if (!track) return;
    const auto mode = [this](const char* name) {
        return [this, name] {
            change("track.set",
                   json::Value::object({{"track", track_.str()}, {"chain_midi", name}}));
        };
    };
    const bool instrument = track->chainMidi == model::ChainMidi::Instrument;
    std::vector<ui::MenuItem> items;
    items.push_back(
        choice("MIDI through the chain: each plug-in hears it", !instrument, mode("bus")));
    items.push_back(choice("Only the instrument hears MIDI", instrument, mode("instrument")));
    root().openMenu("fx.chainmidi.menu", std::move(items), anchor);
}

std::string FxWindow::pinsText(const model::PinMap& pins) {
    const Pair in = stored(mainPair(pins.in)), out = stored(mainPair(pins.out));
    std::string text =
        in.empty() && out.empty() ? "pins 1/2" : pairText(in) + " → " + pairText(out);
    const auto more = [&](const std::vector<int>& list, const char* before, const char* what) {
        const auto count = std::ranges::count_if(list.begin() + std::ssize(mainPair(list)),
                                                 list.end(), [](int c) { return c > 0; });
        if (count > 0) text += before + std::to_string(count) + what;
    };
    more(pins.in, " · +", " ins");
    more(pins.out, " · +", " outs");
    if (!pins.key.empty()) text += " · key " + pairText(mainPair(pins.key));
    more(pins.key, " +", "");
    return text;
}

void FxWindow::openPinsMenu(model::Id fx, const ui::Rect& anchor) {
    const model::Session& s = app_.head();
    const model::FxInstance* inst = s.fx.find(fx);
    const auto chain = model::chainOf(s, fx);
    if (!inst || !chain) return;
    const model::PinPlace place = model::pinPlace(s, *chain);
    const int channels = place.channels;
    const model::PinMap& now = inst->pins;
    std::vector<ui::MenuItem> items;
    const auto add = [&](std::string label, bool checked, model::PinMap pins) -> ui::MenuItem& {
        items.push_back(choice(std::move(label), checked, [this, fx, pins = std::move(pins)] {
            change("fx.set", json::Value::object({{"fx", fx.str()}, {"pins", pinsJson(pins)}}));
        }));
        return items.back();
    };
    // A plug-in wider than a pair: every channel of it on its place's channel of the same number. A
    // strip is given what it lacks; a take and an input have what they have.
    const bool grows = place.kind == model::PinPlace::Kind::Track;
    const auto main = engine::mainChannels(ports_.of(fx), now.in.size(), now.out.size());
    if (const auto wide = static_cast<int>(std::max(main.in, main.out));
        wide > 2 && (grows || channels > 2)) {
        const int there = grows ? std::max(wide, channels) : channels;
        model::PinMap all = now;
        const auto connect = [there](std::vector<int>& pins, std::size_t count) {
            if (count <= 2) return;
            pins.resize(std::max(pins.size(), count));  // auxiliary outputs behind them keep theirs
            for (std::size_t c = 0; c < count; ++c) {
                const int channel = static_cast<int>(c) + 1;
                pins[c] = channel <= there ? channel : 0;
            }
        };
        connect(all.in, main.in);
        connect(all.out, main.out);
        const std::string label = there >= wide ? "All " + std::to_string(wide) + " channels"
                                                : "The " + std::string(place.what()) + "'s " +
                                                      std::to_string(there) + " channels";
        const bool connected = now.in == all.in && now.out == all.out;
        if (grows)
            items.push_back(choice(label, connected, [this, fx, owner = chain->owner, there, all] {
                connectAll(fx, owner, there, all);
            }));
        else
            add(label, connected, all);
        items.push_back(ui::MenuItem::divider());
    }
    for (int first = 1; first + 1 <= channels; first += 2) {
        const Pair pair{first, first + 1};
        model::PinMap pins = now;
        pins.in = withPair(now.in, pair);
        add("In " + pairText(pair), stored(mainPair(now.in)) == stored(pair), std::move(pins));
    }
    items.push_back(ui::MenuItem::divider());
    for (int first = 1; first + 1 <= channels; first += 2) {
        const Pair pair{first, first + 1};
        model::PinMap pins = now;
        pins.out = withPair(now.out, pair);
        add("Out " + pairText(pair), stored(mainPair(now.out)) == stored(pair), std::move(pins));
    }
    items.push_back(ui::MenuItem::divider());
    // Key pins need a sidechain input (when the engine runs it, it knows).
    const host::Instance* running = app_.instanceOf(fx);
    const bool keyable = !running || running->sidechainChannels() > 0;
    model::PinMap routed = now;
    routed.key.clear();
    add("Key: from key routes only", now.key.empty(), std::move(routed));
    for (int first = 1; first + 1 <= channels; first += 2) {
        model::PinMap pins = now;
        pins.key = {first, first + 1};
        add("Key " + pairText(pins.key), now.key == pins.key, pins).enabled = keyable;
    }
    // A key wider than a pair: as many channels of the place as it has, in a row.
    if (const int wide = static_cast<int>(ports_.of(fx).key); wide > 2)
        for (int first = 1; first + 2 <= channels; first += wide) {
            model::PinMap pins = now;
            pins.key.assign(static_cast<std::size_t>(wide), 0);
            const int last = std::min(first + wide - 1, channels);
            std::iota(pins.key.begin(), pins.key.begin() + (last - first + 1), first);
            add("Key " + std::to_string(first) + "–" + std::to_string(last), now.key == pins.key,
                pins);
        }
    menuFx_ = fx;
    root().openMenu("fx.pins.menu", std::move(items), anchor, ui::Placement::Below,
                    [this] { menuFx_ = {}; });
}

void FxWindow::connectAll(model::Id fx, model::Id track, int channels, const model::PinMap& pins) {
    if (commands_.transact("Connect every channel", [&]() -> Status {
            SUPPLE_TRY(commands_.tryRun(
                "track.set",
                json::Value::object(
                    {{"track", track.str()}, {"channels", static_cast<std::int64_t>(channels)}})));
            SUPPLE_TRY(commands_.tryRun(
                "fx.set", json::Value::object({{"fx", fx.str()}, {"pins", pinsJson(pins)}})));
            return {};
        }))
        refresh();
}

bool FxWindow::closed(bool& isOpen) {
    if (!isOpen) return false;
    while (isOpen && root().popupOpen()) root().closePopup();  // with a menu above it
    return true;
}

void FxWindow::trackMenu() {
    if (closed(trackMenuOpen_)) return;
    const model::Session& s = app_.head();
    std::vector<ui::MenuItem> items;
    bool masters = false;  // they come last, under one divider
    for (model::Id id : views::stripOrder(s)) {
        if (s.tracks.find(id)->type == model::StripType::Master && !std::exchange(masters, true) &&
            !items.empty())
            items.push_back(ui::MenuItem::divider());
        items.push_back(choice(model::trackLabel(s, id), id == track_ && !take_,
                               [this, id] { showTrack(id); }));
    }
    trackMenuOpen_ = true;
    root().openMenu("fx.track.menu", std::move(items), title_ ? title_->bounds() : ui::Rect{},
                    ui::Placement::Below, [this] { trackMenuOpen_ = false; });
}

void FxWindow::loadChainMenu(bool replace) {
    if (closed(chainMenuOpen_)) return;
    auto listed = commands_.run("fx.chain.list");
    if (!listed) return;
    if ((*listed)["chains"].asArray().empty()) return setStatus("No saved chains yet");
    const std::string chain = presetChain();
    setStatus("Load into " + chain + " (Shift = replace)");
    auto menu = std::make_unique<ChainMenu>(
        root(), (*listed)["chains"], replace,
        [this, track = track_, chain](const std::string& path, bool replacing) {
            if (!run("fx.chain.load",
                     json::Value::object({{"track", track.str()},
                                          {"path", path},
                                          {"chain", chain},
                                          {"mode", replacing ? "replace" : "append"}})))
                return;
            setStatus("Loaded chain");
            refresh();
        },
        [this](const std::string& name) {
            if (!run("fx.chain.delete", json::Value::object({{"name", name}}))) return false;
            setStatus("Deleted " + name);
            return true;
        });
    const auto* button = root().find("fx.chain.load");
    chainMenuOpen_ = true;
    root().openPopup(std::move(menu), button ? button->bounds() : ui::Rect{}, ui::Placement::Below,
                     [this] { chainMenuOpen_ = false; });
}

void FxWindow::presetMenu(model::Id fx) {
    if (closed(presetMenuOpen_)) return;
    // What is known now; a plug-in's own library is searched again meanwhile (followPresets()).
    auto listed =
        commands_.run("fx.preset.list",
                      json::Value::object({{"fx", fx.str()}, {"refresh", true}, {"wait", false}}));
    if (!listed) return;
    PresetMenu::Hooks hooks;
    hooks.load = [this, fx](const std::string& name, const std::string& source,
                            const std::string& id) {
        auto args = json::Value::object({{"fx", fx.str()}, {"source", source}});
        if (id.empty())
            args["name"] = name;
        else
            args["id"] = id;
        const auto loaded = commands_.tryRun("fx.preset.load", std::move(args));
        if (!loaded) return notices_.error(loaded.error());
        const int played = warningsOf(*loaded, "automation.overrides");
        setStatus("Loaded " + name +
                  (played == 0 ? ""
                   : played == 1
                       ? "; automation plays one of its settings"
                       : "; automation plays " + std::to_string(played) + " of its settings"));
        refresh();
    };
    hooks.remove = [this, fx](const std::string& name) {
        if (!run("fx.preset.delete", json::Value::object({{"fx", fx.str()}, {"name", name}})))
            return false;
        setStatus("Deleted " + name);
        return true;
    };
    hooks.save = [this, fx] { promptSavePreset(fx); };
    const auto* button = root().find((isInput(fx) ? "ifx.presets." : "fx.presets.") + fx.str());
    std::unique_ptr<ui::Node> menu;
    if (const auto* job = listed->find("job")) {
        auto picker = std::make_unique<PresetPicker>(root(), *listed, std::move(hooks));
        presetPicker_ = picker.get();
        presetJob_ = job->asString();
        menu = std::move(picker);
    } else {
        menu = std::make_unique<PresetMenu>(root(), (*listed)["presets"], std::move(hooks));
    }
    presetMenuOpen_ = true;
    menuFx_ = fx;
    root().openPopup(std::move(menu), button ? button->bounds() : ui::Rect{}, ui::Placement::Below,
                     [this] {
                         presetMenuOpen_ = false;
                         presetPicker_ = nullptr;
                         presetJob_.clear();
                         menuFx_ = {};
                     });
    if (presetPicker_) root().focus(&presetPicker_->search());
}

void FxWindow::followPresets() {
    if (presetJob_.empty()) return;
    const auto state = commands_.tryRun("job.status", json::Value::object({{"job", presetJob_}}));
    if (state && state->find("status")->asString() == "running") return;
    presetJob_.clear();
    auto listed = commands_.tryRun("fx.preset.list",
                                   json::Value::object({{"fx", menuFx_.str()}, {"wait", false}}));
    if (!listed) return;
    if (const auto* job = listed->find("job")) presetJob_ = job->asString();
    presetPicker_->show(*listed);
    root().relayout();
    root().damageAll();
}

}  // namespace supple::gui
