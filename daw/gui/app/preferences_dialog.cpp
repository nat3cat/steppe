// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "preferences_dialog.h"

#include <algorithm>
#include <utility>

#include "mouse_dialog.h"
#include "supple/ui/dialog.h"
#include "supple/ui/popup.h"
#include "supple/ui/scroll_view.h"
#include "ui_commands.h"
#include "workspace.h"

namespace supple::gui {
namespace {

std::string threadLabel(unsigned limit) {
    return limit == 0 ? "Automatic" : "Limit: " + std::to_string(limit);
}

// Where processing threads run on a CPU with fast and efficient cores.
const char* hybridLabel(bool on) {
    return on ? "Automatic (where supported)" : "Leave to the operating system";
}

// The saved choice may differ from the policy the running device could use.
const char* threadNote(const engine::Engine* running) {
    using Method = engine::CpuPlacement::Method;
    if (!running) return "Both settings apply the next time the audio engine starts.";
    switch (running->scheduling().placement.method) {
        case Method::Hybrid:
            return "Live audio uses performance cores first. Changes apply on audio restart.";
        case Method::Ideal:
            return "Live helpers prefer performance cores. Changes apply on audio restart.";
        case Method::Workgroup:
            return "Core Audio guides the live thread count. Changes apply on audio restart.";
        case Method::System:
            return "The operating system places audio threads. Changes apply on audio restart.";
    }
    return "";
}

// Record over an item: a new take of it (ADR-0103), or laid on top as an item.
const char* stackLabel(bool on) { return on ? "New take" : "Layer on top"; }

std::string isolationLabel(model::Isolation i) {
    switch (i) {
        case model::Isolation::SharedBridge:
            return "In a shared bridge process";
        case model::Isolation::Dedicated:
            return "Each in its own process";
        case model::Isolation::InProcess:
        case model::Isolation::Inherit:
            break;
    }
    return "In the app";
}

std::string monitorLabel(model::Monitor m) {
    switch (m) {
        case model::Monitor::Off:
            return "Off";
        case model::Monitor::On:
            return "On (while armed)";
        case model::Monitor::Auto:
            return "Auto (armed: stopped or recording)";
    }
    return "On";
}

// A row of the form: its name, and room for the control at the right.
ui::Node& row(ui::Node& form, const std::string& id, const std::string& label) {
    auto& r = form.emplace<ui::Node>(id);
    r.layout.dir = ui::Layout::Dir::Row;
    r.layout.height = ui::SizeRule::fixed(29);
    r.layout.gap = 8;
    r.layout.align = ui::Layout::Align::Center;
    r.emplace<ui::Label>(id + ".label", label, ui::Font::Ui, "small", "ink").layout.width =
        ui::SizeRule::fixed(220);
    return r;
}

// A sentence in quiet ink under a row.
ui::Label& note(ui::Node& form, const std::string& id, const std::string& text = {}) {
    auto& label = form.emplace<ui::Label>(id, text, ui::Font::Ui, "small", "ink-quiet");
    label.layout.height = ui::SizeRule::fixed(20);
    return label;
}

template <class Control>
Control& fill(Control& control) {
    control.layout.width = ui::SizeRule::fraction();
    control.layout.height = ui::SizeRule::fixed(26);
    return control;
}

const char* rememberedChoice(const std::string& mode) {
    return mode == "bridge" ? "In a separate process" : mode == "disable" ? "Disabled" : "Normally";
}

// The list of remembered choices is as tall as its rows, up to six; more scroll.
class RememberedScroll : public ui::ScrollView {
  public:
    using ScrollView::ScrollView;
    float maxHeight = 6 * 24 + 5 * 4, contentWidth = 600;
    ui::Size measure(const ui::Canvas& c, ui::Size available) override {
        const auto size =
            content().measure(c, {contentWidth - ui::ScrollBar::kThickness, available.h});
        return {available.w, std::min(size.h, maxHeight)};
    }
};

// Full-width section headings leave room for a trailing command.
ui::Node& section(ui::Node& form, const std::string& id, const std::string& title,
                  ui::Icon icon = ui::Icon::None) {
    auto& r = form.emplace<ui::Node>(id);
    r.layout.dir = ui::Layout::Dir::Row;
    r.layout.height = ui::SizeRule::fixed(27);
    r.layout.gap = 6;
    r.layout.align = ui::Layout::Align::Center;
    r.emplace<ui::Section>(id + ".title", title, icon);
    return r;
}

// The engine's state of a Linux protection, over up to four single-line labels.
void protectionNote(const std::array<ui::Label*, 4>& labels,
                    const engine::RuntimeProtectionStatus& state, const char* activeText) {
    if (!labels[0]) return;
    std::string text = state.error       ? state.error->message + "; " + state.error->hint
                       : state.active    ? activeText
                       : state.requested ? "Applies when the engine starts"
                                         : "";
    // Labels are single-line; split the short diagnostic into readable lines.
    for (auto* label : labels) {
        std::size_t end = text.size();
        if (end > 80) {
            end = text.rfind(' ', 80);
            if (end == std::string::npos || end == 0) end = 80;
        }
        const bool visible = !text.empty();
        if (label->visible != visible) {
            label->visible = visible;
            label->relayout();
        }
        label->setText(text.substr(0, end));
        text.erase(0, end);
        if (!text.empty() && text.front() == ' ') text.erase(0, 1);
    }
}
}  // namespace

PreferencesDialog::PreferencesDialog(ui::Root& root, PreferencesStore& store, MouseDialog& mouse,
                                     const Notices& notices)
    : root_(root), store_(store), mouse_(mouse), notices_(notices) {
    store_.onChange = [this] { refresh(); };
}

PreferencesDialog::~PreferencesDialog() { store_.onChange = {}; }

bool PreferencesDialog::isOpen() const { return root_.find("prefs") != nullptr; }

// Both settings act on Linux only (the engine refuses them elsewhere, and
// says so): the notes there say that instead of naming Linux's files.
std::vector<std::string> PreferencesDialog::memoryNotes(bool onLinux) {
    if (!onLinux) return {"Linux only: on this system it has no effect."};
    return {
        "Uses RAM; large sample libraries or stack growth can fail.",
        "Host process only; turning it off also unlocks plug-in locks.",
        "To allow: set unlimited memlock for your user or group in /etc/security/limits.d/*.conf"};
}

bool PreferencesDialog::showsLinuxOnly(bool onLinux, bool on) { return onLinux || on; }

std::vector<std::string> PreferencesDialog::idleNotes(bool onLinux) {
    if (!onLinux) return {"Linux only: on this system it has no effect."};
    return {"While the engine runs, affects system idle; may increase power, heat and fan noise.",
            "To allow: a udev rule giving your user or group audio rw on /dev/cpu_dma_latency."};
}

void PreferencesDialog::change(const PreferencesStore::Edit& edit) {
    if (auto changed = store_.change(edit); !changed)
        notices_.error(changed.error(), "Preferences");
}

template <class Values, class Label, class Current, class Set>
ui::Button& PreferencesDialog::choiceRow(ui::Node& form, const std::string& id,
                                         const std::string& label, const Values& values, Label name,
                                         Current current, Set set) {
    auto& button = fill(row(form, id, label).emplace<ui::ChoiceButton>(id + ".set", ""));
    button.onClick = [this, id, values, name, current, set, &button] {
        std::vector<ui::MenuItem> items;
        for (const auto& value : values) {
            ui::MenuItem item;
            item.label = name(value);
            item.checked = current() == value;
            item.run = [set, value] { set(value); };
            items.push_back(std::move(item));
        }
        root_.openPopup(
            ui::makeMenu(id + ".menu", std::move(items), [this] { root_.closePopup(); }),
            button.bounds());
    };
    return button;
}

template <class Values, class Label, class T>
ui::Button& PreferencesDialog::choiceRow(ui::Node& form, const std::string& id,
                                         const std::string& label, const Values& values, Label name,
                                         T Preferences::* member) {
    return choiceRow(
        form, id, label, values, name, [this, member] { return store_.values().*member; },
        [this, member](T value) { change([&](Preferences& p) { p.*member = value; }); });
}

ui::SwitchButton& PreferencesDialog::switchRow(ui::Node& form, const std::string& id,
                                               const std::string& label,
                                               bool Preferences::* member) {
    return fill(row(form, id, label).emplace<ui::SwitchButton>(id + ".set", "", [this, member] {
        change([member](Preferences& p) { p.*member = !(p.*member); });
    }));
}

void PreferencesDialog::open(Workspace* workspace) {
    if (root_.popupOpen()) root_.closePopups();
    auto form = std::make_unique<ui::Dialog>("prefs", ui::Icon::Settings, "Preferences", 706);
    form->bodyLimit = bodyLimit;
    form->addClose([this] { root_.closePopups(); });
    auto* body = &form->body();
    body->layout.gap = 4;
    body->layout.padding = {20, 8, 12, 14};
    if (const std::string& unused = notices_.settingsNotice(); !unused.empty())
        body->emplace<ui::TextBlock>("prefs.file.note", unused, ui::Font::Ui, "small", "ink-quiet");
    if (workspace) {
        section(*body, "prefs.section.workspace", "Workspace", ui::Icon::Arrange);
        auto& bar = row(*body, "prefs.transport", "Transport bar");
        auto position = [&](bool bottom) {
            auto& option = bar.emplace<ui::TabButton>(
                bottom ? "prefs.transport.bottom" : "prefs.transport.top",
                bottom ? ui::Icon::TransportBottom : ui::Icon::TransportTop,
                bottom ? "Bottom" : "Top",
                [this, workspace, bottom] {
                    if (workspace->transportAtBottom() == bottom) return;
                    workspace->setTransportAtBottom(bottom);
                    if (onTransportPosition) onTransportPosition(bottom);
                },
                [workspace, bottom] { return workspace->transportAtBottom() == bottom; });
            option.layout.width = ui::SizeRule::fraction();
            option.layout.height = ui::SizeRule::fixed(26);
        };
        position(false);
        position(true);
    }
    section(*body, "prefs.section.audio", "Audio", ui::Icon::Audio);
    auto& audio = row(*body, "prefs.audio", "Audio device");
    auto& device = fill(audio.emplace<ui::ChoiceButton>("prefs.audio.open", "", [this] {
        if (onAudioDevice) onAudioDevice();
    }));
    device.indicator = ui::Icon::Next;
    shown_.audio = &device;

    section(*body, "prefs.section.recording", "Recording and import", ui::Icon::Record);
    shown_.monitor =
        &choiceRow(*body, "prefs.monitor", "Input monitoring on new tracks",
                   std::array{model::Monitor::Off, model::Monitor::On, model::Monitor::Auto},
                   monitorLabel, &Preferences::defaultMonitor);
    shown_.stack = &choiceRow(
        *body, "prefs.stack", "Record over an item", std::array{true, false}, stackLabel,
        [this] { return store_.app().stackRecordedTakes(); },
        [this](bool on) {
            if (auto set = store_.setStackRecordedTakes(on); !set)
                notices_.error(set.error(), "Preferences");
        });
    shown_.imports =
        &switchRow(*body, "prefs.imports", "Copy imported audio", &Preferences::copyImports);
    note(*body, "prefs.imports.note",
         "The project keeps working when the original file is moved or deleted.");

    section(*body, "prefs.section.plugins", "Plug-ins", ui::Icon::Effects);
    shown_.isolation =
        &choiceRow(*body, "prefs.isolation", "Third-party plug-ins run",
                   std::array{model::Isolation::InProcess, model::Isolation::SharedBridge,
                              model::Isolation::Dedicated},
                   isolationLabel, &Preferences::pluginIsolation);
    note(*body, "prefs.isolation.note",
         "Applies when loading. Individual settings take priority. Stock plug-ins always run in "
         "the app.");

    section(*body, "prefs.section.editing", "Editing", ui::Icon::Shortcuts);
    row(*body, "prefs.mouse", "Mouse modifiers")
        .emplace<ui::Button>("prefs.mouse.open", "Edit mouse modifiers…", [this] { mouse_.open(); })
        .layout.height = ui::SizeRule::fixed(26);
    auto& remembered = body->emplace<ui::Node>("prefs.remembered");
    remembered.layout.dir = ui::Layout::Dir::Column;
    remembered.layout.height = ui::SizeRule::content();
    remembered.layout.gap = 6;
    shown_.remembered = &remembered;

    // Low-level tuning sits under Advanced, closed until asked for, or open
    // from the start when one of its settings is not at its default: a
    // setting in force is never out of sight.
    const Preferences& now = store_.values();
    const Preferences defaults;
    advancedOpen_ = advancedOpen_ || now.audioThreads != defaults.audioThreads ||
                    now.hybridScheduling != defaults.hybridScheduling || now.lockMemory ||
                    now.preventDeepIdle;
    auto& fold = section(*body, "prefs.section.advanced", "Advanced", ui::Icon::Mixer);
    shown_.advancedToggle = &fold.emplace<ui::Button>("prefs.advanced.toggle", "", [this] {
        advancedOpen_ = !advancedOpen_;
        refresh();
    });
    shown_.advancedToggle->quiet = true;
    auto& advanced = body->emplace<ui::Node>("prefs.advanced");
    advanced.layout.dir = ui::Layout::Dir::Column;
    advanced.layout.height = ui::SizeRule::content();
    advanced.layout.gap = 6;
    shown_.advanced = &advanced;
    shown_.threads = &choiceRow(advanced, "prefs.threads", "Audio processing threads",
                                std::array{0u, 1u, 2u, 4u, 8u, 16u, 32u, 64u}, threadLabel,
                                &Preferences::audioThreads);
    shown_.hybrid =
        &choiceRow(advanced, "prefs.hybrid", "Hybrid CPU scheduling", std::array{true, false},
                   hybridLabel, &Preferences::hybridScheduling);
    shown_.threadsNote = &note(advanced, "prefs.threads.note");  // for the two rows above it

    // Both act on Linux only. Elsewhere a row shows only while its setting
    // is on, so that it can be turned off.
    auto stateNotes = [&](const std::string& id, std::array<ui::Label*, 4>& labels) {
        for (std::size_t i = 0; i < labels.size(); ++i) {
            labels[i] = &note(advanced, id + ".note." + std::to_string(i));
            labels[i]->layout.width = ui::SizeRule::fraction();
            labels[i]->layout.height = ui::SizeRule::fixed(18);
        }
    };
    if (showsLinuxOnly(onLinux, now.lockMemory)) {
        shown_.memory = &switchRow(advanced, "prefs.memory", "Lock memory (mlockall)",
                                   &Preferences::lockMemory);
        for (const std::string& text : memoryNotes(onLinux))
            note(advanced, "prefs.memory.caution." + std::to_string(advanced.children().size()),
                 text);
        stateNotes("prefs.memory", shown_.memoryNote);
    }
    if (showsLinuxOnly(onLinux, now.preventDeepIdle)) {
        shown_.latency = &switchRow(advanced, "prefs.latency", "Keep CPUs out of deep idle",
                                    &Preferences::preventDeepIdle);
        // On Linux: the caution, then how to allow it. Elsewhere: one line.
        const char* id = "prefs.latency.caution";
        for (const std::string& text : idleNotes(onLinux))
            note(advanced, std::exchange(id, "prefs.latency.permission"), text);
        stateNotes("prefs.latency", shown_.latencyNote);
    }
    root_.openPopup(std::move(form), {}, ui::Placement::Center, [this] { shown_ = {}; });
    refresh();
}

// A section at the end of the form: its heading in bold over a rule, the count quiet after it and
// Forget all at the right; under it one row to a choice on the form's grid: the plug-in (bold) with
// its maker and version in quiet ink, what was chosen, and a quiet Forget at the right edge.
void PreferencesDialog::rebuildRemembered() {
    const auto& loads = store_.values().rememberedLoads;
    if (!shown_.remembered || shown_.loads == loads) return;
    shown_.loads = loads;
    ui::Node& list = *shown_.remembered;
    root_.releaseWithin(&list);
    list.clear();
    // A section like the others: its name and rule, the count and Forget all at the right.
    auto& head = section(list, "prefs.remembered.head", "Plug-in choices", ui::Icon::Favorite);
    head.layout.gap = 8;
    head.emplace<ui::Label>("prefs.remembered.count",
                            loads.empty() ? "none"
                                          : std::to_string(loads.size()) +
                                                (loads.size() == 1 ? " choice" : " choices"),
                            ui::Font::Ui, "caption", "ink-quiet")
        .layout.height = ui::SizeRule::fixed(20);
    if (!loads.empty()) {
        auto& all = head.emplace<ui::Button>("prefs.remembered.forget_all", "Forget all", [this] {
            change([](Preferences& p) { p.rememberedLoads.clear(); });
        });
        all.quiet = true;
        all.layout.width = ui::SizeRule::fixed(90);
        all.layout.height = ui::SizeRule::fixed(22);
    }
    if (loads.empty()) {
        list.emplace<ui::Label>("prefs.remembered.empty",
                                "Nothing is remembered. A choice made when a project opens "
                                "is kept here if you ask for it.",
                                ui::Font::Ui, "caption", "ink-quiet");
        list.relayout();
        return;
    }
    // Up to six rows stand as they are; more scroll (and the bar takes its own strip).
    ui::Node* rows = nullptr;
    if (loads.size() > 6) {
        auto& scroll = list.emplace<RememberedScroll>("prefs.remembered.scroll");
        scroll.layout.width = ui::SizeRule::fraction();
        scroll.layout.height = ui::SizeRule::content();
        scroll.content().layout.dir = ui::Layout::Dir::Column;
        scroll.content().layout.gap = 4;
        rows = &scroll.content();
    } else {
        rows = &list.emplace<ui::Node>("prefs.remembered.rows");
        rows->layout.dir = ui::Layout::Dir::Column;
        rows->layout.height = ui::SizeRule::content();
        rows->layout.gap = 4;
    }
    for (std::size_t i = 0; i < loads.size(); ++i) {
        const RememberedLoad& load = loads[i];
        const std::string at = "prefs.remembered.row." + std::to_string(i);
        auto& line = rows->emplace<ui::Node>(at);
        line.layout.dir = ui::Layout::Dir::Row;
        line.layout.height = ui::SizeRule::fixed(24);
        line.layout.gap = 8;
        line.layout.align = ui::Layout::Align::Center;
        std::string who = load.vendor;
        if (!load.version.empty()) who += (who.empty() ? "" : " \u00b7 ") + load.version;
        // The label column of the form: the plug-in and, quietly, who made it, on one line.
        std::vector<ui::TextRun> runs{
            {load.name.empty() ? "Unknown plug-in" : load.name, ui::Font::UiBold, "ink"}};
        if (!who.empty()) runs.push_back({"  " + who, ui::Font::Ui, "ink-quiet"});
        auto& name = line.emplace<ui::RichText>(at + ".name", std::move(runs), "small");
        name.layout.width = ui::SizeRule::fixed(220);
        line.emplace<ui::Label>(at + ".choice", rememberedChoice(load.mode), ui::Font::Ui, "small",
                                "ink")
            .layout.width = ui::SizeRule::fraction();
        auto& forget = line.emplace<ui::Button>(at + ".forget", "Forget", [this, i] {
            change([i](Preferences& p) {
                if (i < p.rememberedLoads.size())
                    p.rememberedLoads.erase(p.rememberedLoads.begin() +
                                            static_cast<std::ptrdiff_t>(i));
            });
        });
        forget.quiet = true;
        forget.layout.width = ui::SizeRule::fixed(60);
        forget.layout.height = ui::SizeRule::fixed(22);
    }
    list.relayout();
}

void PreferencesDialog::refresh() {
    const Preferences& now = store_.values();
    engine::EngineApp& app = store_.app();
    rebuildRemembered();
    if (shown_.advanced && shown_.advanced->visible != advancedOpen_) {
        shown_.advanced->visible = advancedOpen_;
        root_.relayout();
        root_.damageAll();
    }
    if (shown_.advancedToggle) {
        shown_.advancedToggle->icon = advancedOpen_ ? ui::Icon::Up : ui::Icon::Down;
        shown_.advancedToggle->setText(advancedOpen_ ? "Hide" : "Show");
    }
    if (shown_.latency) shown_.latency->setState(now.preventDeepIdle);
    if (shown_.imports) shown_.imports->setState(now.copyImports);
    // The engine's own setting: an agent's record.set shows here too.
    if (shown_.stack) shown_.stack->setText(stackLabel(app.stackRecordedTakes()));
    if (shown_.isolation) shown_.isolation->setText(isolationLabel(now.pluginIsolation));
    // Held without the option while a bridged plug-in plays live (ADR-0086).
    const auto& latency = app.cpuIdleLatencyStatus();
    protectionNote(
        shown_.latencyNote, latency,
        latency.requested ? "Requested: 20 µs" : "Held while a bridged plug-in plays live: 20 µs");
    if (shown_.memory) shown_.memory->setState(now.lockMemory);
    protectionNote(shown_.memoryNote, app.memoryLockStatus(), "Locked");
    if (shown_.threads) shown_.threads->setText(threadLabel(now.audioThreads));
    if (shown_.hybrid) shown_.hybrid->setText(hybridLabel(now.hybridScheduling));
    if (shown_.threadsNote) shown_.threadsNote->setText(threadNote(app.engine()));
    if (shown_.monitor) shown_.monitor->setText(monitorLabel(now.defaultMonitor));
    if (shown_.audio)
        shown_.audio->setText((audioSummary ? audioSummary() : std::string("Audio device")) + "…");
}

}  // namespace supple::gui
