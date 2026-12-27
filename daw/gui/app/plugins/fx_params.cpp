// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "plugins/fx_params.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <memory>
#include <tuple>
#include <utility>
#include <vector>

#include "plugins/param_menu.h"
#include "rack/rack_controls.h"
#include "supple/engine/midi_control.h"
#include "supple/engine/plugin_library.h"
#include "supple/json/get.h"
#include "supple/model/env_curve.h"
#include "supple/model/schemas.h"
#include "supple/params/params.h"
#include "supple/ui/controls.h"
#include "supple/ui/forms.h"
#include "supple/ui/popup.h"
#include "supple/ui/root.h"
#include "supple/ui/text_field.h"
#include "supple/ui/widgets.h"
#include "supple/views/envelope_lane.h"

namespace supple::gui {
namespace {

// A parameter's row: a right-click anywhere on it (its controls pass
// right-clicks on) opens the parameter menu.
class ParamRow : public ui::Node {
  public:
    ParamRow(std::string id, std::function<void(ui::Point)> menu)
        : Node(std::move(id)), menu_(std::move(menu)) {
        interactive = true;
        layout.padding = ui::Insets::xy(10, 3);
    }
    void paint(ui::Canvas& c) override {
        const auto& theme = c.theme();
        c.fillRound(bounds(), theme.radius("s"), theme.color(hovered() ? "raised" : "panel"));
    }
    bool onPointer(const ui::PointerEvent& e) override {
        if (e.type != ui::PointerEvent::Type::Down || e.button != 3) return false;
        if (menu_) menu_(e.pos);
        return true;
    }

  private:
    std::function<void(ui::Point)> menu_;
};

void inLine(ui::Node& row, float height) {
    row.layout.dir = ui::Layout::Dir::Row;
    row.layout.height = ui::SizeRule::fixed(height);
    row.layout.gap = 6;
    row.layout.align = ui::Layout::Align::Center;
}

std::string shortNumber(double value) {
    char text[32];
    std::snprintf(text, sizeof text, "%.4g", value);
    return text;
}

// fx.describe: a modulation route can take the parameter, directly or through
// its envelope.
bool takesModulation(const json::Value& described) {
    return json::flag(described, "modulatable") || json::flag(described, "modulatable_by_envelope");
}

}  // namespace

struct ParamPanel::Param {
    std::string key, name, group = {};
    double value = 0;  // physical
    bool writable = true, modulatable = false;
    bool hasLane = true;
    std::shared_ptr<params::DescribedParam> described = {};  // a semantic parameter's
};

struct ParamPanel::Travel {
    double value = 0, home = 0;              // physical
    std::function<double(double)> place;     // where a value is on it, 0..1
    std::function<double(double)> physical;  // the value at a place on it
    bool enabled = true, modulatable = false;
};

ParamPanel::ParamPanel(UiCommands& commands, ui::Root& root)
    : app_(commands.app()), commands_(commands), root_(root), liveCurves_(commands) {}

Result<std::size_t> ParamPanel::build(ui::Node& parent, model::Id fx) {
    fx_ = fx;
    gesture_.clear();
    clear();
    const model::FxInstance* effect = app_.head().fx.find(fx);
    plugin_ = effect ? effect->plugin : model::PluginRef{};
    live_ = liveModulation_.read(commands_);
    auto described =
        commands_.tryRun("fx.describe", json::Value::object({{"fx", fx.str()}, {"full", true}}));
    if (!described) return std::move(described).error();
    readLearned();
    std::size_t shown = 0;
    if (const json::Value* params = described->find("params"); params && params->isObject()) {
        shown = semanticRows(parent, *params);
    } else {
        parent.emplace<ui::Label>("fx.params.note",
                                  "This plugin has no semantic parameters (use its own editor).",
                                  ui::Font::Ui, "small", "ink-quiet");
        shown = plainRows(parent, json::items(*described, "params"));
    }
    followCurves();
    return shown;
}

void ParamPanel::clear() {
    rows_.clear();
    modulatable_.clear();
    played_ = false;
}

// The plain CLAP parameters, so the panel is not empty. A modulatable one is
// editable (a slider over its declared range, by CLAP id through
// fx.param.set) and takes Modulate (ADR-0096); the rest are read-only.
std::size_t ParamPanel::plainRows(ui::Node& parent, const json::Array& params) {
    std::size_t shown = 0;
    for (const json::Value& p : params) {
        const std::string n = std::to_string(shown++);
        const json::Value* id = p.find("id");
        const double lo = json::number(p, "min", 0), hi = json::number(p, "max", 1),
                     home = json::number(p, "default", lo);
        Param param{.key = id && id->isNumber()
                               ? std::to_string(static_cast<std::uint32_t>(id->asDouble()))
                               : std::string(),
                    .name = json::text(p, "name"),
                    .value = json::number(p, "value", home),
                    .modulatable = true,
                    .hasLane = false};
        param.writable = !param.key.empty() && !json::flag(p, "read_only");
        const bool editable = param.writable && takesModulation(p) && hi > lo;
        ui::Node& row =
            editable ? parent.emplace<ParamRow>(
                           "fx.plain." + n, [this, param](ui::Point at) { openMenu(param, at); })
                     : parent.emplace<ui::Node>("fx.plain." + n);
        inLine(row, editable ? 34 : 30);
        auto& name = row.emplace<ui::Label>("fx.plain.name." + n, param.name, ui::Font::Ui, "small",
                                            editable ? "ink" : "ink-quiet");
        if (editable) {
            name.layout.width = ui::SizeRule::fixed(150);
            slider(row, param.key,
                   {.value = param.value,
                    .home = home,
                    .place = [lo, hi](double value) { return (value - lo) / (hi - lo); },
                    .physical =
                        [lo, hi, stepped = json::flag(p, "stepped")](double at) {
                            const double value = lo + at * (hi - lo);
                            return stepped ? std::round(value) : value;
                        },
                    .modulatable = true});
        }
        auto& value = row.emplace<ui::Label>(
            "fx.plain.value." + n, p.find("value") || editable ? shortNumber(param.value) : "",
            ui::Font::Mono, "caption", "ink");
        if (editable) value.layout.width = ui::SizeRule::fixed(70);
        if (!param.key.empty() && (p.find("value") || editable)) {
            Shown& shows = rows_[param.key];
            shows.own = shows.now = param.value;
            shows.show = [&value, control = std::move(shows.show)](double now) {
                if (control) control(now);
                value.setText(shortNumber(now));
            };
        }
        if (param.writable) learnButton(row, "fx.plain.learn." + n, param);
    }
    return shown;
}

std::size_t ParamPanel::semanticRows(ui::Node& parent, const json::Value& params) {
    // Current values: the effective patch's flat "params" member.
    json::Value values = json::Value::object();
    if (auto got = commands_.tryRun("fx.patch.get", json::Value::object({{"fx", fx_.str()}})))
        if (const json::Value* patch = got->find("patch"))
            if (const json::Value* now = patch->find("params"); now && now->isObject())
                values = *now;

    std::vector<Param> rows;
    for (const auto& [key, p] : params.asObject()) {
        auto described = params::fromDescription(key, p);
        if (!described || ((*described)->spec.flags & params::kHidden)) continue;
        const params::ParamSpec& spec = (*described)->spec;
        const json::Value* now = values.find(key) ? values.find(key) : p.find("default");
        const auto value = now ? params::fromJson(spec, *now) : Result<double>(spec.def);
        const bool writable = !(spec.flags & params::kReadonly);
        rows.push_back({.key = key,
                        .name = (*described)->name.empty() ? key : (*described)->name,
                        .group = (*described)->group,
                        .value = value ? *value : spec.def,
                        .writable = writable,
                        .modulatable = takesModulation(p),
                        .hasLane = writable,
                        .described = std::move(*described)});
    }
    if (rows.empty()) {
        parent.emplace<ui::Label>("fx.params.note", "No parameters.", ui::Font::Ui, "small",
                                  "ink-quiet");
        return 0;
    }
    std::ranges::stable_sort(rows, [](const Param& a, const Param& b) {
        return std::tie(a.group, a.name) < std::tie(b.group, b.name);
    });
    std::string group;
    for (const Param& param : rows) {
        if (std::exchange(group, param.group) != param.group)
            parent.emplace<ui::Section>("fx.param.group." + param.key, param.group,
                                        ui::Icon::Mixer);
        semanticRow(parent, param);
    }
    return rows.size();
}

void ParamPanel::semanticRow(ui::Node& parent, const Param& param) {
    const std::string& key = param.key;
    const std::string& name = param.name;
    const params::ParamSpec& spec = param.described->spec;
    auto& row = parent.emplace<ParamRow>("fx.param.row." + key,
                                         [this, param](ui::Point at) { openMenu(param, at); });
    inLine(row, 34);
    row.emplace<ui::Label>("fx.param.name." + key, name, ui::Font::Ui, "small").layout.width =
        ui::SizeRule::fixed(150);
    auto& control = row.emplace<ui::Node>("fx.param.control." + key);
    control.layout.width = ui::SizeRule::fraction();
    control.layout.height = ui::SizeRule::fraction();
    control.layout.dir = ui::Layout::Dir::Row;
    control.layout.align = ui::Layout::Align::Center;
    if (spec.type == params::Type::Bool) {
        const auto word = [](double value) { return value >= 0.5 ? "on" : "off"; };
        auto& button = control.emplace<ui::Button>("fx.param." + key, word(param.value));
        button.onClick = [this, key] {  // the other of what it shows
            setValue(key, json::Value(rows_.at(key).now >= 0.5 ? 0.0 : 1.0));
        };
        button.enabled = param.writable;
        button.layout.width = ui::SizeRule::fixed(180);
        rows_[key].show = [&button, word](double value) { button.setText(word(value)); };
    } else if (spec.type == params::Type::Enum) {
        std::vector<ui::Choice> choices;
        for (const params::Choice& c : spec.choices)
            choices.push_back({std::to_string(choices.size()), std::string(c.label)});
        auto& list = control.emplace<ui::Dropdown>("fx.param." + key, std::move(choices),
                                                   std::to_string(std::lround(param.value)));
        list.onChange = [this, key](const std::string& index) {
            setValue(key, json::Value(static_cast<double>(std::stoi(index))));
        };
        list.enabled = param.writable;
        list.layout.width = ui::SizeRule::fixed(180);
        rows_[key].show = [&list](double value) {
            list.setValue(std::to_string(std::lround(value)));
        };
    } else {
        slider(control, key,
               {.value = param.value,
                .home = spec.def,
                .place = [described = param.described](
                             double value) { return params::toNormalized(described->spec, value); },
                .physical =
                    [described = param.described](double at) {
                        return params::clampPhysical(described->spec,
                                                     params::fromNormalized(described->spec, at));
                    },
                .enabled = param.writable,
                .modulatable = param.modulatable});
    }
    auto& field =
        row.emplace<ui::TextField>("fx.param.text." + key, params::format(spec, param.value));
    field.layout.width = ui::SizeRule::fixed(120);
    field.enabled = param.writable;
    field.onSubmit = [this, key](const std::string& text) { setValue(key, json::Value(text)); };
    // Leaving it applies what was typed, unless the effect holds another plug-in by now.
    field.onBlur = [this, key](const std::string& text, bool typed) {
        const model::FxInstance* effect = app_.head().fx.find(fx_);
        if (typed && effect && effect->plugin == plugin_) setValue(key, json::Value(text));
    };
    Shown& shown = rows_[key];
    shown.own = shown.now = param.value;
    shown.show = [&field, control = std::move(shown.show),
                  described = param.described](double value) {
        if (control) control(value);
        field.showText(params::format(described->spec, value));
    };
    if (!param.writable) return;
    learnButton(row, "fx.param.learn." + key, param);
    if (spec.type != params::Type::Enum) {
        auto& lane =
            row.emplace<ui::Button>("fx.param.automate." + key, "env",
                                    [this, key, value = param.value] { automate(key, value); });
        lane.layout.width = ui::SizeRule::fixed(34);
        lane.symbol(ui::Icon::Automation);
        lane.hint.name = "Show automation lane";
    } else if (openLearn) {  // keep the MIDI buttons in one column
        row.emplace<ui::Node>("fx.param.nolane." + key).layout.width = ui::SizeRule::fixed(34);
    }
}

void ParamPanel::slider(ui::Node& row, const std::string& key, Travel travel) {
    auto& slider = row.emplace<ui::Slider>("fx.param." + key);
    slider.layout.width = ui::SizeRule::fraction();
    slider.setValue(travel.place(travel.value));
    slider.setDefault(travel.place(travel.home));
    slider.enabled = travel.enabled;
    rows_[key].show = [&slider, place = std::move(travel.place)](double value) {
        slider.setValue(place(value));
    };
    slider.onChange = [this, key, physical = std::move(travel.physical)](double at, ui::Gesture g) {
        if (!edits(g, "fx.param:" + fx_.str() + ":" + key)) return;
        const double value = physical(at);
        Shown& shown = rows_.at(key);
        shown.own = shown.now = value;
        shown.show(value);
        setValue(key, json::Value(value));
    };
    // Its travel is the parameter's CLAP range, and a route's depth is a share
    // of that range: the bar's span is on the travel as it is.
    if (!travel.modulatable) return;
    modulatable_.push_back(key);
    slider.setModulation(modulationView(key));
    slider.onDepth = [this, key](double depth, ui::Gesture g) {
        if (edits(g, "fx.depth:" + fx_.str() + ":" + key)) setDepth(key, depth);
    };
}

// --- modulation ----------------------------------------------------------------------

std::optional<ui::ModulationView> ParamPanel::modulationView(const std::string& key) {
    const auto mod = racks::controlModulation(app_, {fx_, key}, &live_);
    return mod ? std::optional(mod->view) : std::nullopt;
}

// A control in the hand shows what the hand does; it takes the curve's value up again when it is
// let go.
void ParamPanel::followCurves() {
    const auto all = liveCurves_.read({fx_});
    const auto played = all.find(fx_);
    const bool some = played != all.end();
    if (!std::exchange(played_, some) && !some) return;
    for (auto& [key, row] : rows_) {
        double value = row.own;
        if (some)
            if (const auto at = played->second.find(key); at != played->second.end())
                value = at->second;
        if (value == row.now) continue;
        if (const auto* slider = dynamic_cast<ui::Slider*>(root_.find("fx.param." + key));
            slider && slider->dragging()) {
            played_ = true;  // to be shown yet
            continue;
        }
        row.now = value;
        row.show(value);
    }
}

void ParamPanel::tickLive() {
    followCurves();
    if (modulatable_.empty()) return;
    auto live = liveModulation_.read(commands_);
    if (live == live_) return;
    live_ = std::move(live);
    for (const std::string& key : modulatable_)
        if (auto* slider = dynamic_cast<ui::Slider*>(root_.find("fx.param." + key)))
            slider->setModulation(modulationView(key));
}

void ParamPanel::setDepth(const std::string& key, double depth) {
    const auto mod = racks::controlModulation(app_, {fx_, key});
    if (!mod) return;
    run("modulation.set",
        json::Value::object({{"modulation", mod->route.str()}, {"depth", depth}}));
    // The window holds its rows still while a bar is dragged: the bar shows
    // the new depth from here.
    if (auto* slider = dynamic_cast<ui::Slider*>(root_.find("fx.param." + key)))
        slider->setModulation(modulationView(key));
}

// --- edits ---------------------------------------------------------------------------

bool ParamPanel::edits(ui::Gesture g, const std::string& control) {
    if (g == ui::Gesture::Begin) gesture_ = control + ":" + std::to_string(++gestureSerial_);
    if (g == ui::Gesture::End) gesture_.clear();
    return g == ui::Gesture::Move || g == ui::Gesture::Set;
}

void ParamPanel::run(const char* command, json::Value args) {
    auto done = commands_.tryRun(command, std::move(args), cmd::Origin::gui("gui", gesture_));
    if (!done) commands_.notices().error(done.error());
}

void ParamPanel::setValue(const std::string& key, json::Value value) {
    json::Value values = json::Value::object();
    values[key] = std::move(value);
    run("fx.param.set", json::Value::object({{"fx", fx_.str()}, {"values", std::move(values)}}));
}

void ParamPanel::showLane(const model::EnvTarget& target, bool shown, double value) {
    const auto set = setLaneShown(commands_, target, shown,
                                  json::Value::object({{"fx", target.object.str()}}), value);
    if (!set) commands_.notices().error(set.error());
}

void ParamPanel::automate(const std::string& key, double value) {
    const model::EnvTarget target{fx_, key};
    if (std::ranges::any_of(app_.head().envelopes,
                            [&](const auto& e) { return e.value->target == target; }))
        return showLane(target, true, value);
    const auto added =
        addEnvelope(commands_, target, json::Value::object({{"fx", fx_.str()}}), value);
    if (!added) commands_.notices().error(added.error());
}

void ParamPanel::openMenu(const Param& param, ui::Point at) {
    const model::Session s = app_.head();
    const std::string& key = param.key;
    const std::string& name = param.name;
    const model::EnvTarget target{fx_, key};
    const ui::Rect anchor{at.x, at.y, 1, 1};
    std::vector<ui::MenuItem> items;
    if (param.writable && openLearn)
        items.push_back({"MIDI learn: " + name + "…", "", [this, key, name] { learn(key, name); }});
    // The track that applies the effect: the one whose chain or input chain
    // holds it, or for a take's FX the track of the take's item or clip. A
    // follower cannot hear it, and its freeze holds it.
    std::optional<model::Id> owner = model::trackOfChainFx(s, fx_);
    if (!owner) owner = model::trackOfTakeFx(s, fx_);
    items.push_back(modulateItem(
        root_, commands_, name, json::Value::object({{"fx", fx_.str()}, {"param", key}}), owner,
        param.writable && param.modulatable && !(owner && s.tracks.find(*owner)->freeze), anchor));
    if (auto idle = inertItem(commands_, target)) items.push_back(std::move(*idle));
    if (sourceItems)
        for (auto& item : sourceItems(target)) items.push_back(std::move(item));
    if (param.hasLane) {
        const bool shown = laneShown(s, target);
        items.push_back(
            {(shown ? "Hide lane: " : "Show lane: ") + name, "",
             [this, target, shown, value = param.value] { showLane(target, !shown, value); }});
    }
    root_.openMenu("fx.param.menu", std::move(items), anchor);
}

void ParamPanel::openHostMenu(model::Id fx, const std::string& param, ui::Point at) {
    const model::Session s = app_.head();
    const model::FxInstance* effect = s.fx.find(fx);
    if (!effect) return;
    fx_ = fx;
    const model::EnvTarget target{fx, param};
    const std::string name = views::fxParamTitle(target);
    std::vector<ui::MenuItem> items;
    if (openLearn) {
        readLearned();
        const auto bound = learned_.find(param);
        items.push_back(
            {"MIDI learn: " + name + "…" +
                 (bound == learned_.end() ? ""
                                          : " (" + engine::describe(bound->second.control) + ")"),
             "", [this, param, name] { learn(param, name); }});
    }
    const bool shown = laneShown(s, target);
    items.push_back({(shown ? "Hide lane: " : "Show lane: ") + name, "",
                     [this, target, shown, value = model::mixerValue(s, target)] {
                         showLane(target, !shown, value);
                     }});
    if (param == model::kWetParam)
        items.push_back({"Reset to 100 %", "Double-click", [this, fx] {
                             run("fx.set", json::Value::object({{"fx", fx.str()}, {"wet", 100.0}}));
                         }});
    root_.openMenu("fx.host.menu", std::move(items), {at.x, at.y, 1, 1});
}

// --- MIDI learn ----------------------------------------------------------------------

void ParamPanel::readLearned() {
    learned_.clear();
    auto listed = commands_.tryRun("fx.learn.list", json::Value::object({{"fx", fx_.str()}}));
    if (!listed) return;
    schema::DecodeOptions options;  // the list adds fx and control
    options.unknownMembers = schema::UnknownMembers::Ignore;
    for (const json::Value& b : json::items(*listed, "learn")) {
        const auto learn = model::paramLearnSchema().decode(b, options);
        if (!learn) continue;
        LearnChoice choice(*learn);
        choice.whenSelected = learn->whenSelected;
        choice.whenFocused = learn->whenFocused;
        choice.whenVisible = learn->whenVisible;
        learned_[learn->param] = choice;
    }
}

void ParamPanel::learnButton(ui::Node& row, const std::string& id, const Param& param) {
    if (!openLearn) return;
    const auto bound = learned_.find(param.key);
    std::string text = "MIDI";
    if (bound != learned_.end()) {
        text = engine::describe(bound->second.control);
        text = text.substr(0, text.find(" · "));  // "CC 21": the channel is in the dialog
    }
    auto& button = row.emplace<ui::Button>(
        id, text, [this, key = param.key, name = param.name] { learn(key, name); });
    button.layout.width = ui::SizeRule::fixed(80);
    button.icon = ui::Icon::Midi;
    button.quiet = true;
    button.hint.name = "MIDI learn";
    if (bound != learned_.end()) button.setTextColor("accent");
}

void ParamPanel::learn(const std::string& key, const std::string& name) {
    if (!openLearn) return;
    LearnRequest request;
    request.title = name;
    request.takeover = request.conditions = true;
    if (auto it = learned_.find(key); it != learned_.end()) request.current = it->second;
    // The dialog can outlive this effect's rows.
    request.of = {fx_};
    request.onOk = [this, key](const LearnChoice& choice, const std::vector<model::Id>& of) {
        json::Value args = learnArgs(choice, true);
        args["fx"] = of.front().str();
        args["param"] = key;
        run("fx.learn.set", std::move(args));
    };
    request.onRemove = [this, key](const std::vector<model::Id>& of) {
        run("fx.learn.remove", json::Value::object({{"fx", of.front().str()}, {"param", key}}));
    };
    openLearn(std::move(request));
}

}  // namespace supple::gui
