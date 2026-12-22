// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "shell/app_actions.h"

#include <algorithm>
#include <cassert>
#include <utility>

#include "shell/base_actions.h"
#include "supple/json/parse.h"
#include "supple/schema/schema.h"
#include "supple/ui/node.h"
#include "supple/ui/root.h"

namespace supple::gui {

std::vector<std::string> keySections(const ui::Root& root) {
    const bool typing = root.focused() && root.focused()->role() == ui::Role::TextField;
    std::vector<std::string> sections;
    if (typing) sections.push_back("text");
    const ui::Node* context = root.focused();
    if (const auto at = root.lastPointer(); at && !typing)
        for (const char* panel : {"midi.editor", "mixer", "fx", "arrange"})
            if (const ui::Node* n = root.find(panel);
                n && n->visibleInTree() && n->bounds().contains(*at)) {
                context = n;
                break;
            }
    for (const ui::Node* n = context; n; n = n->parent())
        if (n->id() == "midi.editor" || n->id() == "mixer" || n->id() == "fx") {
            sections.push_back(n->id() == "midi.editor" ? "midi" : n->id());
            break;
        }
    sections.push_back("arrange");
    sections.push_back("global");
    return sections;
}

namespace {

// gui.selection's answer.
struct Selected {
    std::vector<std::string> tracks, items;
};

std::vector<std::string> texts(const std::vector<model::Id>& ids) {
    std::vector<std::string> out;
    for (model::Id id : ids) out.push_back(id.str());
    return out;
}

}  // namespace

void registerGuiCommands(cmd::Registry& registry, const views::Selection& selection) {
    registry.describeGroup("gui", "The running app's own state, such as the selection.");
    cmd::Command<cmd::NoArgs, Selected> c("gui.selection", cmd::Kind::Query,
                                          cmd::Exposure::McpTool);
    c.summary = "The GUI's selected tracks and items (context only).";
    c.description =
        "Useful context for requests like \"the selected items\"; never rely on it for "
        "correctness.";
    c.tags = {"gui"};
    c.result = schema::object<Selected>("selection")
                   .field("tracks", &Selected::tracks)
                   .field("items", &Selected::items)
                   .build();
    c.examples = {{"Read the selection", json::Value::object(),
                   *json::parse(R"({"tracks": [], "items": []})"), "empty"}};
    c.run = [&selection](const cmd::NoArgs&, cmd::Context&) -> Result<Selected> {
        return Selected{texts(selection.tracks()), texts(selection.items())};
    };
    registry.add(std::move(c));
}

AppActions::AppActions(const cmd::Registry& registry, UiCommands& commands,
                       views::Selection& selection, std::filesystem::path keymapFile,
                       std::filesystem::path controlsFile)
    : keymapFile_(std::move(keymapFile)),
      keymap_(commands.notices().settings(actions::Keymap::load(keymapFile_))),
      commands_(commands),
      app_(commands.app()),
      selection_(selection),
      runner_(registry_, {[this](const std::string& command, json::Value args) {
                              return commands_.tryRun(command, std::move(args));
                          },
                          [this](const std::string& label, const std::function<Status()>& body) {
                              return commands_.tryTransact(label, body);
                          }}),
      controls_(*this, std::move(controlsFile)) {
    registry_.addCommands(registry);
    addBaseActions(*this);
}

void AppActions::addBuiltin(std::string id, std::string name, std::function<Status()> run) {
    actions::Action a;
    a.id = std::move(id);
    a.name = std::move(name);
    a.builtin = [run = std::move(run)](const actions::Context&) -> Result<json::Value> {
        SUPPLE_TRY(run());
        return json::Value::object();
    };
    registry_.add(std::move(a));
}

void AppActions::setChecked(std::string_view id,
                            std::function<bool(const actions::Context&)> when) {
    const actions::Action* found = registry_.find(id);
    assert(found);  // added first, or its menus would never tick it
    if (!found) return;
    actions::Action a = *found;
    a.checked = std::move(when);
    registry_.add(std::move(a));
}

void AppActions::setEnabled(std::string_view id,
                            std::function<bool(const actions::Context&)> when) {
    const actions::Action* found = registry_.find(id);
    assert(found);  // added first, or its menus would never grey it
    if (!found) return;
    actions::Action a = *found;
    a.enabled = std::move(when);
    registry_.add(std::move(a));
}

void AppActions::addUi(std::string id, std::string name, std::string prompt,
                       std::function<Status(const json::Value& value)> run) {
    actions::Action a;
    a.id = std::move(id);
    a.name = std::move(name);
    a.prompts = {{prompt}};
    a.builtin = [prompt, run = std::move(run)](const actions::Context& c) -> Result<json::Value> {
        const json::Value* v = c.prompted.find(prompt);
        auto r = run(v ? *v : json::Value());
        if (!r) return std::move(r).error();
        return json::Value::object();
    };
    registry_.add(std::move(a));
}

void AppActions::addUiFor(std::string id, std::string name, std::string key,
                          std::function<Status(const json::Value& value)> run) {
    actions::Action a;
    a.id = std::move(id);
    a.name = std::move(name);
    a.builtin = [key, run = std::move(run)](const actions::Context& c) -> Result<json::Value> {
        const json::Value* v = c.prompted.isObject() ? c.prompted.find(key) : nullptr;
        auto r = run(v ? *v : json::Value());
        if (!r) return std::move(r).error();
        return json::Value::object();
    };
    registry_.add(std::move(a));
}

actions::Context AppActions::context(std::vector<std::string> sections) const {
    actions::Context c;
    c.selectedTracks = texts(selection_.tracks());
    c.selectedItems = texts(selection_.items());
    c.sections = std::move(sections);
    // The engine's published position, read without transport().state(): that
    // services the engine (plug-in timers, failures), and context() runs from
    // paint (a toolbar toggle's checked). A plug-in editor drawing there
    // leaves another GL context current mid-frame.
    if (const engine::Engine* engine = app_.engine()) {
        const engine::TransportState t = engine->transport();
        c.playheadSeconds = t.seconds;
    } else if (stoppedPlayhead) {
        c.playheadSeconds = stoppedPlayhead();
    }
    c.playheadBeats = app_.view().timeMap->beatAt(c.playheadSeconds);
    return c;
}

bool AppActions::run(const actions::Action& action, const json::Value& args) {
    auto r = runner_.run(action, context(), args);
    if (!r) commands_.notices().error(r.error(), action.name);
    return r.ok();
}

bool AppActions::run(std::string_view id, const json::Value& args) {
    if (const actions::Action* a = registry_.find(id)) return run(*a, args);
    commands_.notices().error("There is no action " + std::string(id));
    return false;
}

Result<json::Value> AppActions::tryRun(std::string_view id, const json::Value& args) {
    if (const actions::Action* a = registry_.find(id)) return runner_.run(*a, context(), args);
    return Error("action.unknown", "no action " + std::string(id));
}

void AppActions::invoke(const actions::Action& action) {
    auto r = runner_.run(action, context());
    if (r) return;
    if (r.error().code == "action.prompt" && onPrompt) return onPrompt(action);
    commands_.notices().error(r.error(), action.name);
}

void AppActions::invoke(std::string_view id) {
    if (const actions::Action* a = registry_.find(id))
        invoke(*a);
    else
        commands_.notices().error("There is no action " + std::string(id));
}

bool AppActions::key(int keycode, unsigned mods, bool typing,
                     const std::vector<std::string>& sections) {
    if (typing && !(mods & (2u | 4u | 8u)) && !keymap_.pending()) return false;  // plain keys type
    const bool wasPending = keymap_.pending();
    const auto action = keymap_.press({keycode, mods}, sections);
    if (action) {
        if (const actions::Action* a = registry_.find(*action))
            invoke(*a);
        else
            commands_.notices().error("The key is bound to " + *action +
                                      ", which is not an action");
        return true;
    }
    return keymap_.pending() || wasPending;
}

Status AppActions::resetKeymap() {
    keymap_ = actions::Keymap::defaults();
    keymap_.clearPending();
    return keymapFile_.empty() ? Status{} : keymap_.save(keymapFile_);
}

std::string AppActions::keysFor(std::string_view action, bool all) const {
    std::vector<std::string> shown;
    for (const actions::Binding& b : keymap_.bindingsFor(action)) {
        std::string keys;
        for (const actions::Chord& c : b.keys)
            keys += (keys.empty() ? "" : " ") + actions::describe(c);
        // The same keys bound in another section show once.
        if (std::find(shown.begin(), shown.end(), keys) == shown.end()) shown.push_back(keys);
        if (!all) break;
    }
    std::string out;
    for (const std::string& keys : shown) out += (out.empty() ? "" : ", ") + keys;
    return out;
}

}  // namespace supple::gui
