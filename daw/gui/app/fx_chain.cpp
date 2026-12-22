// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// The FX window's chain page: the racks that feed the track, its input chain
// and its chain, an effect a row (gui.md §4.5).
#include <supple/engine/music.h>

#include <algorithm>
#include <cstdio>

#include "fx_chain_rows.h"
#include "fx_window.h"
#include "supple/views/envelope_lane.h"
#include "supple/views/modulation_words.h"
#include "supple/views/object_name.h"

namespace supple::gui {

using namespace fx_detail;

namespace {

const cmd::Origin kUiOrigin{cmd::Origin::Type::Ui, "gui", {}};

}  // namespace

void FxWindow::buildChain(ui::Node& body) {
    const model::Track* track = app_.head().tracks.find(track_);
    if (!track) return;
    if (take_) {  // a take has one chain, and no input chain
        const auto takeChain = chain();
        body.emplace<ui::Section>("fx.section.take", "Take chain · before the track input",
                                  ui::Icon::Audio);
        if (takeChain.empty()) body.emplace<EmptyFlow>();
        for (std::size_t i = 0; i < takeChain.size(); ++i) buildRow(body, takeChain[i], i, false);
        return;
    }
    // The racks that feed the channel (its input), first: each a Rack device
    // with its Macro modules' knobs.
    for (model::Id rack : racks::racksFeeding(app_.head(), track_)) {
        RackDevice::Hooks rh;
        rh.open = [this](model::Id r) {
            if (hooks_.openRack) hooks_.openRack(r);
        };
        rh.exec = [this](const std::string& command, json::Value args, const std::string& gesture) {
            const cmd::Origin origin{cmd::Origin::Type::Ui, "gui", {}, gesture};
            auto r = dispatcher_.execute({command, std::move(args), origin});
            // In the GUI's words, never the engine's (a refusal changes
            // nothing, so the head is the session it ran on).
            if (!r) setStatus(racks::knobRefusalWords(app_.head(), command, r.error()));
        };
        rh.learn = [this](LearnRequest request) {
            if (hooks_.openLearn) hooks_.openLearn(std::move(request));
        };
        rh.paramName = [this](model::Id fx, const std::string& key) {
            return pluginParams_.name(fx, key);
        };
        rh.menu = [this](std::vector<ui::MenuItem> items, ui::Point at) {
            root().openMenu("fx.rack.menu", std::move(items), {at.x, at.y, 1, 1});
        };
        devices_.push_back(&body.emplace<RackDevice>(app_, rack, std::move(rh)));
    }
    // The input chain (fx.add {chain:"input"}): always shown, so it can be
    // started from here.
    auto& inputHeader = body.emplace<ui::Node>("fx.input.header");
    inputHeader.layout.dir = ui::Layout::Dir::Row;
    inputHeader.layout.height = ui::SizeRule::fixed(28);
    inputHeader.layout.gap = 6;
    inputHeader.layout.align = ui::Layout::Align::Center;
    inputHeader.emplace<ui::Section>("fx.section.input", "Input chain · recorded input",
                                     ui::Icon::Record);
    auto& addInput = inputHeader.emplace<ui::Button>("fx.add.input", "Add input FX",
                                                     [this] { openBrowser(true); });
    addInput.quiet = true;
    addInput.icon = ui::Icon::Plus;
    for (std::size_t i = 0; i < track->inputChain.size(); ++i)
        buildRow(body, track->inputChain[i], i, true);
    body.emplace<EmptyInputSpace>([this] { openBrowser(true); });
    // What the chain does with the track's MIDI (ADR-0068): shown where it
    // matters (a plug-in that sends notes, or two that take them) or where
    // the mode is already set.
    const bool instrumentOnly = track->chainMidi == model::ChainMidi::Instrument;
    bool matters = false;
    if (track->chain.size() >= 2) {
        int accepting = 0;
        for (model::Id fx : track->chain) {
            matters |= outputsNotes(fx);
            accepting += acceptsNotes(fx) ? 1 : 0;
        }
        matters |= accepting >= 2;
    }
    if (matters || instrumentOnly) {
        auto& chainHeader = body.emplace<ui::Node>("fx.chain.header");
        chainHeader.layout.dir = ui::Layout::Dir::Row;
        chainHeader.layout.height = ui::SizeRule::fixed(28);
        chainHeader.layout.gap = 6;
        chainHeader.layout.align = ui::Layout::Align::Center;
        chainHeader.emplace<ui::Section>("fx.section.chain", "Main chain", ui::Icon::Effects);
        auto& midi = chainHeader.emplace<ui::Button>(
            "fx.chain.midi", instrumentOnly ? "MIDI: instrument only" : "MIDI: through the chain");
        midi.onClick = [this, at = &midi] { openChainMidiMenu(at->bounds()); };
    } else {
        body.emplace<ui::Section>("fx.section.chain", "Main chain", ui::Icon::Effects);
    }
    if (track->chain.empty()) body.emplace<EmptyFlow>();
    for (std::size_t i = 0; i < track->chain.size(); ++i) buildRow(body, track->chain[i], i, false);
}

void FxWindow::buildRow(ui::Node& body, model::Id fx, std::size_t index, bool input) {
    const model::FxInstance* inst = app_.head().fx.find(fx);
    if (!inst) return;
    const std::string prefix = input ? "ifx." : "fx.";
    const std::string id = fx.str();
    auto& row = body.emplace<Row>(
        prefix + "row." + id, [this, fx](unsigned mods, int clicks) { press(fx, mods, clicks); });
    row.selected = picked(fx);
    if (!input)  // drag the row to reorder the chain
        row.onDrag = [this, fx](Row::Phase phase, ui::Point p) {
            dragRow(fx, static_cast<int>(phase), p);
        };
    const auto mark = attention_.markOf(fx, *inst);
    const bool isDisabled = mark == FxAttention::Mark::Disabled;
    const bool isFailed = mark == FxAttention::Mark::Failed;
    row.disabledMark = isDisabled;
    row.slot = index + 1;
    row.running = !isDisabled && !isFailed && !inst->bypass && !inst->offline;

    {
        auto& l1 = line(row, prefix + "line1." + id);
        auto& name = l1.emplace<RowName>(prefix + "name." + id, nameOf(fx),
                                         isDisabled ? "ink-quiet" : "ink");
        name.layout.width = ui::SizeRule::fraction();
        const model::Track* owner = app_.head().tracks.find(track_);
        name.setModulation(views::fxModulated(app_.head(), fx),
                           views::fxModulationOn(app_.head(), fx), owner && owner->freeze);
        auto& latency = l1.emplace<ui::Label>(prefix + "latency." + id, latencyOf(fx),
                                              ui::Font::Mono, "caption", "ink-quiet");
        latency.layout.width = ui::SizeRule::fixed(64);
        // A disabled plug-in has nothing to restart: what is wanted is to load it again.
        if (isDisabled && hooks_.enableFx)
            l1.emplace<ui::Button>(prefix + "enable." + id, "Enable",
                                   [this, fx] { hooks_.enableFx(fx); });
        if (isFailed)
            l1.emplace<ui::Button>(prefix + "restart." + id, "Restart", [this, fx] {
                auto args = json::Value::object({{"fx", fx.str()}});
                if (dispatch("fx.restart", std::move(args))) {
                    latency_.erase(fx.str());
                    attention_.poll();
                    setStatus({});
                    refresh();
                }
            });
        // The two answers to a failure side by side: restart it, or read what it left.
        if (isFailed && hooks_.showCrashReport && !attention_.failed().at(fx).incident.empty())
            l1.emplace<ui::Button>(prefix + "report." + id, "Show report",
                                   [this, report = attention_.failed().at(fx).incident] {
                                       hooks_.showCrashReport(report);
                                   })
                .quiet = true;

        // Bypass, offline and remove act on every selected effect when the
        // row is one of several selected (gui.md §4.5).
        // Acting on a plug-in that is not loaded means nothing: those buttons are off, and Enable
        // is the one boxed button the row has.
        auto& bypassButton =
            l1.emplace<ui::Button>(prefix + "bypass." + id, inst->bypass ? "Bypassed" : "Bypass",
                                   [this, fx, bypass = inst->bypass] {
                                       if (setEach(fx, "bypass", !bypass)) refresh();
                                   });
        bypassButton.enabled = !isDisabled;
        bypassButton.quiet = true;
        bypassButton.icon = ui::Icon::Power;
        if (inst->bypass) bypassButton.setTextColor("meter-hot");
        auto& offlineButton =
            l1.emplace<ui::Button>(prefix + "offline." + id, inst->offline ? "Offlined" : "Offline",
                                   [this, fx, offline = inst->offline] {
                                       if (setEach(fx, "offline", !offline)) refresh();
                                   });
        offlineButton.enabled = !isDisabled;
        offlineButton.quiet = true;
        if (inst->offline) offlineButton.setTextColor("meter-hot");
        // A plug-in that is not loaded has no editor to open (the row's second line says why).
        l1.emplace<ui::Button>(prefix + "editor." + id, "Editor", [this, fx] {
              openEditor(fx);
          }).enabled = !isDisabled;
        if (hooks_.editVoice && !input && !take_ && engine::isMusicInstrument(inst->plugin)) {
            auto& code = l1.emplace<ui::Button>(prefix + "code." + id, "Code…", [this, fx] {
                if (auto opened = hooks_.editVoice(fx); !opened) setStatus(opened.error().message);
            });
            code.hint.name = "Edit this instrument in Music code";
        }
        l1.emplace<ui::Button>(prefix + "params." + id, "Controls", [this, fx] {
              selected_ = fx;
              showParamsTab();
          }).enabled = !isDisabled;
        l1.emplace<ui::Button>(prefix + "presets." + id, "Presets", [this, fx] {
              presetMenu(fx);
          }).enabled = !isDisabled;
        auto& remove = l1.emplace<ui::Button>(prefix + "remove." + id, "Remove", [this, fx] {
            const std::vector<model::Id> each = targets(fx);
            const model::Session before = app_.head();  // names a route that goes with it
            json::Value warnings = json::Value::object();
            auto removed = dispatcher_.transact(
                each.size() > 1 ? "Remove effects" : "Remove effect", kUiOrigin,
                [&]() -> Result<json::Value> {
                    for (const model::Id& one : each) {
                        auto args = json::Value::object({{"fx", one.str()}});
                        auto r = dispatcher_.execute({"fx.remove", std::move(args), kUiOrigin});
                        if (!r) return r;
                        views::collectWarnings(warnings, *r);
                    }
                    return json::Value::object();
                });
            if (!removed) {
                setStatus("fx.remove: " + removed.error().message);
                return;
            }
            for (const model::Id& one : each) {
                picked_.erase(one.str());
                if (selected_ == one) selected_ = {};
            }
            refresh();
            if (const std::string note = views::modulationNote(before, "fx.remove", warnings);
                !note.empty())
                setStatus(note);
        });
        remove.symbol(ui::Icon::Trash);
    }
    {
        auto& l2 = line(row, prefix + "line2." + id);
        // A disabled plug-in does not run anywhere: what the badge would say is replaced by why.
        // A failed one says "failed" in red after the mode in quiet ink, and no more red than that.
        ui::Node* badge = nullptr;
        if (isDisabled) {
            badge = &l2.emplace<ui::Label>(prefix + "badge." + id,
                                           "disabled after an unexpected close \u00b7 audio passes "
                                           "through",
                                           ui::Font::Ui, "caption", "ink-quiet");
        } else if (isFailed) {
            badge = &l2.emplace<ui::RichText>(
                prefix + "badge." + id,
                std::vector<ui::TextRun>{{badgeText(*inst, app_.effectiveIsolation(fx), false),
                                          ui::Font::Mono, "ink-quiet"},
                                         {" \u00b7 failed", ui::Font::Mono, "meter-clip"}},
                "caption");
        } else {
            badge = &l2.emplace<ui::Label>(prefix + "badge." + id,
                                           badgeText(*inst, app_.effectiveIsolation(fx), false),
                                           ui::Font::Mono, "caption", "ink-quiet");
        }
        // Room for the longest: "shared bridge (default) · offline · failed".
        badge->layout.width = ui::SizeRule::fraction(isDisabled ? 1.6f : 1.15f);
        auto* wetLabel = &l2.emplace<ui::Label>(prefix + "wetlabel." + id, "", ui::Font::Mono,
                                                "caption", "ink-quiet");
        wetLabel->layout.width = ui::SizeRule::fixed(76);
        auto* wet = &l2.emplace<ui::Slider>(prefix + "wet." + id);
        wet->onChange = [this, fx, wetLabel](double normalized, ui::Gesture g) {
            if (g == ui::Gesture::End) {
                gesture_.clear();
                return;
            }
            if (g == ui::Gesture::Begin) {
                gesture_ = "fx.wet:" + fx.str() + ":" + std::to_string(++gestureSerial_);
                return;
            }
            const double percent = 100.0 * normalized;
            char text[24];
            std::snprintf(text, sizeof text, "wet %3.0f%%", percent);
            wetLabel->setText(text);
            auto args = json::Value::object({{"fx", fx.str()}, {"wet", percent}});
            (void)dispatch("fx.set", std::move(args));
        };
        wet->setValue(inst->wet / 100.0);
        wet->setDefault(1.0);  // a double click returns to fully wet
        wet->layout.width = ui::SizeRule::fraction();
        wetLabel->align = ui::kRight | ui::kMiddle;
        char wetText[24];
        std::snprintf(wetText, sizeof wetText, "wet %3.0f%%", inst->wet);
        wetLabel->setText(wetText);
        // Pins (ADR-0020): shown where there is a choice — a strip with
        // auxiliary channels, or pins already set.
        const auto owner = input ? std::nullopt : model::trackOfFx(app_.head(), fx);
        const model::Track* tr = owner ? app_.head().tracks.find(*owner) : nullptr;
        if (tr && (tr->channels > 2 || !inst->pins.empty())) {
            auto& pins = l2.emplace<ui::Button>(prefix + "pins." + id, pinsText(inst->pins));
            pins.onClick = [this, fx, at = &pins] { openPinsMenu(fx, at->bounds()); };
        }
        // A plug-in that sends notes on a track's chain: what the plug-ins
        // after it, and the post-FX MIDI sends, hear (ADR-0068).
        if (tr && std::find(tr->chain.begin(), tr->chain.end(), fx) != tr->chain.end() &&
            outputsNotes(fx)) {
            auto& midi = l2.emplace<ui::Button>(prefix + "midiout." + id,
                                                inst->midiOutput == model::MidiOutputMode::Merge
                                                    ? "MIDI out: merge"
                                                    : "MIDI out: replace");
            midi.onClick = [this, fx, at = &midi] { openMidiOutputMenu(fx, at->bounds()); };
        }
    }
}

// A chain row dragged among the others: the insertion bar follows the pointer
// (in front of the first row whose middle is below it); the drop is one fx.move.
void FxWindow::dragRow(model::Id fx, int phase, ui::Point p) {
    const std::vector<model::Id> c = chain();
    std::vector<Row*> rows;
    for (model::Id id : c)
        if (auto* row = dynamic_cast<Row*>(root().find("fx.row." + id.str()))) rows.push_back(row);
    if (rows.size() != c.size()) return;
    const auto from = static_cast<std::size_t>(std::find(c.begin(), c.end(), fx) - c.begin());
    std::size_t gap = 0;
    for (Row* row : rows)
        if (row->bounds().y + row->bounds().h / 2 < p.y) ++gap;
    const std::size_t index = gap > from ? gap - 1 : gap;
    const auto shown = static_cast<Row::Phase>(phase);
    for (std::size_t i = 0; i < rows.size(); ++i) {
        const bool moving = shown == Row::Phase::Move && index != from;
        rows[i]->dragged = shown == Row::Phase::Move && i == from;
        rows[i]->markerTop = moving && i == gap;
        rows[i]->markerBottom = moving && gap == rows.size() && i + 1 == rows.size();
    }
    root().damageAll();
    if (shown != Row::Phase::Drop || index == from || from >= c.size()) return;
    auto args =
        json::Value::object({{"fx", fx.str()}, {"index", static_cast<std::int64_t>(index)}});
    if (dispatch("fx.move", std::move(args))) refresh();
}

std::string FxWindow::badgeText(const model::FxInstance& fx, model::Isolation effective,
                                bool failed) {
    std::string text;
    switch (fx.isolation == model::Isolation::Inherit ? effective : fx.isolation) {
        case model::Isolation::Dedicated:
            text = "isolated";
            break;
        case model::Isolation::SharedBridge:
            text = "shared bridge";
            break;
        case model::Isolation::InProcess:
        case model::Isolation::Inherit:
            text = "in-process";
            break;
    }
    if (fx.isolation == model::Isolation::Inherit) text += " (default)";
    if (fx.offline) text += " · offline";
    if (failed) text += " · failed";
    return text;
}

std::string FxWindow::latencyOf(model::Id fx) {
    const auto* model = app_.head().fx.find(fx);
    if (!model) {
        latency_.erase(fx.str());
        return "-";
    }
    auto* live = app_.instanceOf(fx);
    const double rate = app_.head().project->sampleRate;
    const auto observed = live && live->active() ? std::optional(live->latency()) : std::nullopt;
    auto& cached = latency_[fx.str()];
    if (cached.model == model && cached.live == live && cached.rate == rate &&
        (!observed || cached.samples == observed))
        return cached.text;
    cached = {model, live, rate, observed, "-"};
    auto measured = observed ? Result<std::uint32_t>(*observed) : app_.fxLatencySamples(fx, *model);
    if (measured) {
        cached.samples = *measured;
        cached.text = std::to_string(*measured) + " spl";
    }
    return cached.text;
}

bool FxWindow::outputsNotes(model::Id fx) {
    const auto* model = app_.head().fx.find(fx);
    if (!model) {
        notesOut_.erase(fx.str());
        return false;
    }
    auto* live = app_.instanceOf(fx);
    auto& cached = notesOut_[fx.str()];
    if (cached.plugin == model->plugin.id && cached.live == live && !cached.plugin.empty())
        return cached.value;
    auto notes = app_.fxOutputsNotes(fx, *model);
    auto accepts = app_.fxAcceptsNotes(fx, *model);
    cached = {model->plugin.id, live, notes && *notes, accepts && *accepts};
    return cached.value;
}

bool FxWindow::acceptsNotes(model::Id fx) {
    (void)outputsNotes(fx);  // fills the cache
    const auto cached = notesOut_.find(fx.str());
    return cached != notesOut_.end() && cached->second.accepts;
}

}  // namespace supple::gui
