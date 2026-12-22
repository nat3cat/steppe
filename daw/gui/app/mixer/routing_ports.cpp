// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// A hardware MIDI port's menu in the routing matrix: what it sends, and its
// timing offset (docs/specs/gui-arrange.md#routing-matrix).
#include <cmath>
#include <cstdio>

#include "mixer/routing_matrix.h"
#include "supple/base/chars.h"
#include "supple/ui/dialog.h"
#include "supple/ui/text_field.h"
#include "supple/ui/widgets.h"

namespace supple::gui {
namespace {

std::string fmt(double v, int decimals) {
    char buf[32];
    std::snprintf(buf, sizeof buf, "%.*f", decimals, v);
    return buf;
}

}  // namespace

std::vector<ui::MenuItem> RoutingMatrix::midiPortMenu(bool output, const std::string& port) {
    const auto settings = engine::midiPortSettings(
        output ? app_.midiOutputsPreferences() : app_.midiInputsPreferences(), port);
    std::vector<ui::MenuItem> items;
    auto flag = [&](const char* label, const char* field, bool on, bool usable = true) {
        items.push_back({.label = label,
                         .run =
                             [this, output, port, field, on] {
                                 auto args = json::Value::object({{"port", port}, {field, !on}});
                                 (void)exec(output ? "midi.outputs.set" : "midi.inputs.set",
                                            std::move(args));
                                 (void)reload();
                             },
                         .enabled = usable,
                         .checked = on});
    };
    flag("Enabled", "enabled", settings.enabled);
    if (output) {
        // What the port sends to a device that follows Steppe (ADR-0073);
        // each is one midi.outputs.set.
        items.push_back(ui::MenuItem::divider());
        flag("Send clock", "clock", settings.clock);
        flag("Send transport", "transport", settings.transport);
        flag("Song Position Pointer", "spp", settings.spp);
        flag("MTC", "mtc", settings.mtc);
        flag("Clock while stopped", "clock_while_stopped", settings.clockWhileStopped,
             settings.clock);
        items.push_back(ui::MenuItem::divider());
        flag("Reset notes on stop", "reset_on_stop", settings.resetOnStop);
    }
    items.push_back(
        {.label = "Timing offset…", .run = [this, output, port] { portOffset(output, port); }});
    return items;
}

void RoutingMatrix::portContext(bool output, const std::string& port, ui::Point at) {
    root().openMenu("routing.port.menu", midiPortMenu(output, port), {at.x, at.y, 1, 1});
}

void RoutingMatrix::portOffset(bool output, const std::string& port) {
    const auto settings = engine::midiPortSettings(
        output ? app_.midiOutputsPreferences() : app_.midiInputsPreferences(), port);
    auto form =
        std::make_unique<ui::Dialog>("routing.port.offset", ui::Icon::Clock, "Timing offset", 396);
    auto& body = form->body();
    auto& row = body.emplace<ui::CommandRow>("routing.port.offset.row", 38);
    auto& name = row.emplace<ui::Label>("routing.port.offset.port", port, ui::Font::UiBold);
    name.layout.width = ui::SizeRule::fraction();
    name.hint.name = port;
    auto& field =
        row.emplace<ui::TextField>("routing.port.offset.value", fmt(settings.offsetMs, 3));
    field.layout.width = ui::SizeRule::fixed(108);
    field.layout.height = ui::SizeRule::fixed(34);
    row.emplace<ui::Label>("routing.port.offset.unit", "ms", ui::Font::UiBold, "small",
                           "ink-quiet");
    if (output) {
        auto& lead = body.emplace<ui::Label>("routing.port.offset.lead", "", ui::Font::Ui, "small",
                                             "ink-quiet");
        auto preview = [this, port, &lead](const std::string& text) {
            const auto value = parseNumber(text);
            if (!value || std::abs(*value) > 1000) {
                lead.setText("Use an offset from -1000 to 1000 ms");
                return;
            }
            double milliseconds = 0;
            if (auto* engine = app_.engine()) {
                auto ports = app_.midiPortsState(true);
                for (const auto& entry : ports.asArray())
                    if (entry.find("name")->asString() == port) {
                        const auto index = entry.find("index")->asInt();
                        milliseconds =
                            engine->midiLeadForOffset(
                                index < 0 ? std::size_t(-1) : static_cast<std::size_t>(index),
                                *value) *
                            1000. / engine->config().sampleRate;
                        break;
                    }
            }
            lead.setText("adds " + fmt(milliseconds, 1) + " ms latency to all audio");
        };
        field.onChange = preview;
        preview(field.text());
    }
    auto apply = [this, output, port](const std::string& value) {
        const auto number = parseNumber(value);
        if (!number) return;
        auto args = json::Value::object({{"port", port}, {"offset_ms", *number}});
        if (exec(output ? "midi.outputs.set" : "midi.inputs.set", std::move(args))) {
            root().closePopup();
            (void)reload();
        }
    };
    field.onSubmit = apply;
    form->confirm(
        "routing.port.offset", [this] { root().closePopup(); }, "routing.port.offset.apply",
        "Apply", [apply, &field] { apply(field.text()); });
    root().openPopup(std::move(form), {0, 0, 1, 1}, ui::Placement::Center);
    root().focus(&field);
    field.selectAll();
}

}  // namespace supple::gui
