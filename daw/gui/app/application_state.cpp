// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// The sections of the project's UI file (gui.md §1.2, UiPersistence).
#include <string>
#include <vector>

#include "application.h"

namespace supple::gui {
namespace {

json::Value idList(const std::vector<model::Id>& ids) {
    json::Value list = json::Value::array();
    for (model::Id id : ids) list.push_back(id.str());
    return list;
}

std::vector<model::Id> idsFrom(const json::Value* list) {
    std::vector<model::Id> out;
    if (list && list->isArray())
        for (const json::Value& text : list->asArray())
            if (const auto id = text.isString() ? model::Id::parse(text.asString()) : std::nullopt)
                out.push_back(*id);
    return out;
}

json::Value memberOf(const json::Value& v, const char* key) {
    const json::Value* member = v.isObject() ? v.find(key) : nullptr;
    return member ? *member : json::Value();
}

}  // namespace

json::Value Application::savePanels() {
    auto v = json::Value::object(
        {{"mixer", mixer.visible()}, {"history", history.visible()}, {"side", side.save()}});
    v["side"]["browser"] = browser.kind();
    return v;
}

void Application::loadPanels(const json::Value& saved) {
    if (const json::Value* m = saved.find("mixer"); m && m->isBool()) mixer.setVisible(m->asBool());
    if (const json::Value* panel = saved.find("side")) {
        // The browser's kind first, so that the tab reads one list when it shows.
        if (const json::Value kind = memberOf(*panel, "browser"); kind.isString())
            browser.show(kind.asString());
        side.load(*panel);
    } else if (const json::Value* h = saved.find("history"); h && h->isBool()) {
        // A file from before the side panel: the history dock was its own.
        if (h->asBool())
            side.show("history");
        else
            side.hide();
    }
}

json::Value Application::saveWindows() {
    auto v = json::Value::object({{"fx", fxPanel.saveLayout()},
                                  {"routing", routingPanel.saveLayout()},
                                  {"rack", rackPanel.saveLayout()},
                                  {"music", musicPanel.saveLayout()}});
    v["routing"]["audio_splits"] = routing.saveAudioSplits();
    v["routing"]["mode"] = routing.hardwareAudioMode()  ? "hardware_audio"
                           : routing.hardwareMidiMode() ? "hardware_midi"
                           : routing.midiMode()         ? "midi"
                                                        : "audio";
    return v;
}

void Application::loadWindows(const json::Value& saved) {
    fxPanel.loadLayout(memberOf(saved, "fx"));
    rackPanel.loadLayout(memberOf(saved, "rack"));
    musicPanel.loadLayout(memberOf(saved, "music"));
    const json::Value matrix = memberOf(saved, "routing");
    routingPanel.loadLayout(matrix);
    if (const json::Value mode = memberOf(matrix, "mode"); mode.isString()) {
        routing.setMidiMode(mode.asString() == "midi");
        if (mode.asString() == "hardware_midi") routing.setHardwareMidiMode();
        if (mode.asString() == "hardware_audio") routing.setHardwareAudioMode();
    }
    routing.loadAudioSplits(memberOf(matrix, "audio_splits"));
}

void Application::addStateSections() {
    state.add(
        "selection",
        [this] {
            return json::Value::object(
                {{"tracks", idList(selection.tracks())}, {"items", idList(selection.items())}});
        },
        [this](const json::Value& v) {
            selection.restore(app->projectGeneration(), idsFrom(v.find("tracks")),
                              idsFrom(v.find("items")));
        });
    state.add(
        "panels", [this] { return savePanels(); }, [this](const json::Value& v) { loadPanels(v); });
    state.add(
        "transport", [this] { return shell.saveTransportLayout(); },
        [this](const json::Value& v) { shell.loadTransportLayout(v); });
    state.add(
        "midi", [this] { return midi.saveLayout(); },
        [this](const json::Value& v) { midi.loadLayout(v); });
    state.add(
        "mixer", [this] { return mixer.saveLayout(); },
        [this](const json::Value& v) { mixer.loadLayout(v); });
    state.add(
        "plugin_windows", [this] { return editors.saveLayout(); },
        [this](const json::Value& v) { editors.loadLayout(v); });
    state.add(
        "windows", [this] { return saveWindows(); },
        [this](const json::Value& v) { loadWindows(v); });
    state.add(
        "racks", [this] { return racks.saveLayout(); },
        [this](const json::Value& v) { racks.loadLayout(v); });
    state.add(
        "window",
        [this] {
            const Window& window = *mainWindow.window;
            return json::Value::object({{"width", static_cast<int>(window.width())},
                                        {"height", static_cast<int>(window.height())}});
        },
        [this](const json::Value& v) {
            const json::Value w = memberOf(v, "width"), h = memberOf(v, "height");
            if (!options.offscreen && w.isInt() && h.isInt())
                mainWindow.window->setSize(static_cast<int>(w.asInt()),
                                           static_cast<int>(h.asInt()));
        });
    state.add(
        "arrange", [this] { return arrange().saveLayout(); },
        [this](const json::Value& v) { arrange().loadLayout(v); });
    state.add(
        "screensets", [this] { return screensets.toJson(); },
        [this](const json::Value& v) { screensets.fromJson(v); });
}

}  // namespace supple::gui
