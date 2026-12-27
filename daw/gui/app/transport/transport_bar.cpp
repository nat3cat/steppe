// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "transport/transport_bar.h"
#include "transport/transport_deck.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>

#include "supple/base/chars.h"
#include "supple/time/timeline.h"
#include "supple/ui/canvas.h"
#include "supple/ui/controls.h"
#include "supple/ui/dialog.h"
#include "supple/ui/forms.h"
#include "supple/ui/popup.h"
#include "supple/ui/root.h"
#include "supple/ui/text_field.h"
#include "supple/ui/theme.h"
#include "supple/ui/widgets.h"
#include "transport/playrate_range.h"
#include "transport/tap_tempo_button.h"

namespace supple::gui {
namespace {

template <class Base>
class RateMenuControl : public Base {
  public:
    explicit RateMenuControl(std::string id) : Base(std::move(id)) { this->interactive = true; }
    std::function<void()> onMenu;
    bool onPointer(const ui::PointerEvent& e) override {
        if (e.button == 3) {
            if (e.type == ui::PointerEvent::Type::Down && onMenu) onMenu();
            return true;
        }
        return Base::onPointer(e);
    }
};

// The tempo button (ADR-0070): a click edits the tempo, a right click opens
// the sync menu; tinted while external sync runs: green when locked, the
// accent while it acquires or chases, red when no signal arrives.
class TempoButton : public ui::Button {
  public:
    using ui::Button::Button;
    std::function<void()> onMenu;
    void show(std::string bpm, std::string lit) {
        if (lit != lit_) {
            lit_ = std::move(lit);
            invalidate();
        }
        setText(std::move(bpm));
    }
    std::string valueText() const override {
        // Keep the source in the accessible value. The display has a
        // separate caption so the number gets the full width even at 480.
        auto bpm = ui::Button::valueText();
        if (!lit_.empty()) bpm.insert(0, "EXT ");
        return bpm;
    }
    bool onPointer(const ui::PointerEvent& e) override {
        if (e.button == 3) {
            if (e.type == ui::PointerEvent::Type::Down && onMenu) onMenu();
            return true;
        }
        return ui::Button::onPointer(e);
    }
    void paint(ui::Canvas& c) override {
        drawTempoField(c, bounds(), lit_.empty() ? "BPM" : "EXT", ui::Button::valueText(),
                       hovered(), pressed(), focused(), lit_);
    }

  private:
    std::string lit_;
};

std::string rateText(double rate) {
    char buf[32];
    std::snprintf(buf, sizeof buf, "%.4f", rate);
    std::string text(buf);
    while (text.size() > 2 && text.back() == '0' && text[text.size() - 2] != '.') text.pop_back();
    return text;
}

std::string barsText(double beat, const time::TimeMap& tm) {
    const time::BarBeat bb = tm.barBeat(beat);
    char buf[48];
    std::snprintf(buf, sizeof buf, "%d.%d.%03d", bb.bar, bb.beat,
                  static_cast<int>(bb.fraction * 1000.0));
    return buf;
}

std::string bpmText(const time::TimeMap& tm) {
    char buf[24];
    std::snprintf(buf, sizeof buf, "%.4g", tm.bpmAt(0));
    return buf;
}

std::string meterText(const time::TimeMap& tm) {
    const time::MeterChange m = tm.meterAt(1);
    return std::to_string(m.numerator) + "/" + std::to_string(m.denominator);
}

// Setting a label's text damages it (and relays out), so only write when the
// value actually changed: the idle loop must stay at zero work.
void setIfChanged(ui::Label* label, const std::string& text) {
    if (label && label->text() != text) label->setText(text);
}

void setIfChanged(ui::Button* button, const std::string& text) {
    if (button && button->valueText() != text) button->setText(text);
}

// "3 dropouts", "1 dropout": a count with its noun.
std::string counted(std::int64_t n, const char* one, const char* many) {
    return std::to_string(n) + " " + (n == 1 ? one : many);
}

std::string countText(int bars) { return bars > 0 ? "count " + std::to_string(bars) : "count"; }

class ProjectName final : public ui::Label {
  public:
    ProjectName() : Label("transport.project", "Untitled") { interactive = true; }
    ui::Hint hintAt(ui::Point) const override { return {text(), {}}; }
    void paint(ui::Canvas& c) override {
        const auto& t = c.theme();
        const bool paper = t.design() == ui::Design::Linen;
        const auto face = ui::titleFace(t.design());
        const float width = c.textWidth(text(), face, 19);
        const float size =
            paper ? std::clamp(19 * bounds().w / std::max(1.f, width), 14.f, 19.f) : t.type("body");
        c.text(bounds(), text(), face, size, t.color("ink"));
    }
};

class SignatureButton final : public ui::Button {
  public:
    using ui::Button::Button;
    void paint(ui::Canvas& c) override {
        drawTempoField(c, bounds(), "METER", valueText(), hovered(), pressed(), focused());
    }
};

}  // namespace

std::string timeText(double seconds) {
    if (seconds < 0) seconds = 0;
    const auto totalMs = std::llround(seconds * 1000.0);
    const int minutes = static_cast<int>(totalMs / 60000);
    const int rest = static_cast<int>(totalMs % 60000);
    char buf[32];
    std::snprintf(buf, sizeof buf, "%d:%02d.%03d", minutes, rest / 1000, rest % 1000);
    return buf;
}

// A transport button drawn as a symbol. Its text stays the state word ("play",
// "stop", "loop on", "count 2") for tests and the GUI query; only the symbol
// (and the count-in's bar count) is painted. A lit button (playing,
// recording, loop on…) is tinted with its colour token.
class TransportButton : public ui::Button {
  public:
    enum class Symbol {
        Start,
        Play,
        Stop,
        Record,
        CountingIn,
        Waiting,
        Loop,
        Punch,
        Click,
        CountIn,
        FollowPage,
        FollowOff,
        FollowSmooth
    };
    TransportButton(std::string id, Symbol symbol, std::string text, std::function<void()> click)
        : ui::Button(std::move(id), std::move(text), std::move(click)), symbol_(symbol) {}
    std::function<void()> onMenu;  // the right click

    bool onPointer(const ui::PointerEvent& e) override {
        if (e.button == 3 && onMenu) {
            if (e.type == ui::PointerEvent::Type::Down) onMenu();
            return true;
        }
        return ui::Button::onPointer(e);
    }

    // Only a change repaints: the idle loop must stay at zero work.
    void show(Symbol symbol, const std::string& text, std::string lit = {},
              std::string badge = {}) {
        if (symbol != symbol_ || lit != lit_ || badge != badge_) {
            symbol_ = symbol;
            lit_ = std::move(lit);
            badge_ = std::move(badge);
            invalidate();
        }
        if (valueText() != text) setText(text);
    }

    void paint(ui::Canvas& c) override {
        const ui::Theme& t = c.theme();
        const ui::Rect b = bounds();
        const bool main = symbol_ == Symbol::Play || symbol_ == Symbol::Stop;
        const bool rec = symbol_ == Symbol::Record || symbol_ == Symbol::CountingIn ||
                         symbol_ == Symbol::Waiting;
        const bool ion = t.design() == ui::Design::Ion;
        const bool paper = t.design() == ui::Design::Linen;
        const bool active = !lit_.empty();
        const auto tone = t.color(active ? lit_ : "accent");
        ui::KeyState key{enabled, hovered(), pressed(), focused(), !main && !rec};
        if (active || main) key.active = main && paper && !active ? t.color("ink") : tone;
        auto face = b;
        if (ion && (main || rec)) {
            const float d = std::min(b.w, b.h) - 1;
            face = {b.x + (b.w - d) / 2, b.y + (b.h - d) / 2, d, d};
        }
        ui::Color ink;
        if (ion && (main || rec)) {
            const auto accent = t.color(rec ? "armed" : "accent");
            const ui::Point centre{b.x + b.w / 2, b.y + b.h / 2};
            c.fillCircle(centre, face.h / 2,
                         active ? accent : accent.withAlpha(hovered() ? 0.26f : 0.1f));
            c.strokeCircle(centre, face.h / 2 - 1, focused() ? t.color("focus") : accent, 1.5f);
            ink = active ? t.on(accent) : accent;
        } else {
            ink = ui::drawKey(c, face, key);
            if (rec && !active) ink = t.color("armed");
        }
        ui::Icon glyph = ui::Icon::None;
        switch (symbol_) {
            case Symbol::Start:
                glyph = ui::Icon::Start;
                break;
            case Symbol::Play:
                glyph = ui::Icon::Play;
                break;
            case Symbol::Stop:
                glyph = ui::Icon::Stop;
                break;
            case Symbol::Record:
                glyph = ui::Icon::Record;
                break;
            case Symbol::CountingIn:
                c.strokeCircle({b.x + b.w / 2, b.y + b.h / 2}, 6, ink, 2);
                break;
            case Symbol::Waiting: {  // the count-in's ring with a clock's hands
                const ui::Point centre{b.x + b.w / 2, b.y + b.h / 2};
                c.strokeCircle(centre, 7, ink, 2);
                c.line({centre.x, centre.y - 4}, centre, ink, 1.5f);
                c.line(centre, {centre.x + 3, centre.y}, ink, 1.5f);
                break;
            }
            case Symbol::Loop:
                glyph = ui::Icon::Loop;
                break;
            case Symbol::Punch:
                glyph = ui::Icon::Punch;
                break;
            case Symbol::Click:
                glyph = ui::Icon::Click;
                break;
            case Symbol::CountIn:
                glyph = ui::Icon::Count;
                break;
            case Symbol::FollowPage:
                glyph = ui::Icon::Follow;
                break;
            case Symbol::FollowOff:
            case Symbol::FollowSmooth: {
                const float x = std::round(b.x + b.w / 2 - 9), y = std::round(b.y + b.h / 2 - 6);
                const bool off = symbol_ == Symbol::FollowOff;
                c.strokeRound({x, y, off ? 13.f : 18.f, 12}, 2, ink, 1.5f);
                c.fillRect({x + (off ? 16 : 11), y - 2, 2, 16}, ink);
                if (!off) {
                    c.fillRect({x + 3, y + 4, 6, 1.5f}, ink);
                    c.fillRect({x + 5, y + 7, 4, 1.5f}, ink);
                }
                break;
            }
        }
        const float spare = badge_.empty() ? 0.f : 9.f;
        ui::drawIcon(c, glyph, {b.x, b.y, b.w - spare, b.h}, ink, main ? 21 : rec ? 20 : 18);
        if (!badge_.empty())
            c.text({b.right() - spare - 2, b.y, spare + 1, b.h}, badge_, ui::Font::MonoBold,
                   t.type("small"), ink);
    }

  private:
    Symbol symbol_;
    std::string lit_;  // a colour token; empty when not lit
    std::string badge_;
};

EngineReadout engineReadout(const engine::DeviceReadout& st) {
    static constexpr const char* kDot = " \xc2\xb7 ";  // a middle dot between parts
    EngineReadout out;
    if (!st.running) {
        out.problems = "Audio stopped";
        return out;
    }
    if (st.sampleRate > 0) {
        char buf[32];
        std::snprintf(buf, sizeof buf, "%.1f", st.sampleRate / 1000.0);
        std::string rate(buf);
        if (rate.ends_with(".0")) rate.resize(rate.size() - 2);
        out.format = rate + " kHz";
    }
    // The device's period (the JACK quantum) is the buffer the user set; the
    // engine's block only splits it. A backend that reports no period runs in
    // blocks.
    if (const std::int64_t buffer = st.period > 0 ? st.period : st.block; buffer > 0)
        out.format += (out.format.empty() ? "" : kDot) + counted(buffer, "sample", "samples");
    auto problem = [&](std::int64_t n, const char* one, const char* many) {
        if (n > 0) out.problems += (out.problems.empty() ? "" : kDot) + counted(n, one, many);
    };
    problem(st.xruns, "dropout", "dropouts");                     // the device ran dry
    problem(st.anticipationMisses, "render gap", "render gaps");  // nothing rendered in time
    problem(st.diskMisses, "disk gap", "disk gaps");              // nothing read in time
    problem(st.processErrors, "processing error", "processing errors");
    return out;
}

TransportBar::TransportBar(AppActions& actions, ui::Root& root)
    : app_(actions.app()), actions_(actions), commands_(actions.commands()), root_(root) {}

std::unique_ptr<ui::Node> TransportBar::build() {
    auto bar = std::make_unique<TransportDeck>();
    auto actionKey = [&](const char* id, const char* label, const char* action, ui::Icon glyph) {
        auto& b = bar->emplace<ui::Button>(id, label, [this, action] { actions_.invoke(action); });
        b.hint = {{}, action};
        b.icon = glyph;
        b.iconOnly = b.quiet = true;
        return &b;
    };
    bar->open = actionKey("transport.open", "Open project", "ui.file.open", ui::Icon::Folder);
    project_ = bar->project = &bar->emplace<ProjectName>();
    branch_ = bar->branch =
        &bar->emplace<ui::Label>("transport.branch", "", ui::Font::Ui, "small", "ink-quiet");
    project_->layout.width = branch_->layout.width = ui::SizeRule::fraction();
    bar->save = actionKey("transport.save", "Save project", "ui.file.save", ui::Icon::Save);
    using Symbol = TransportButton::Symbol;
    auto symbolButton = [&](const char* id, Symbol symbol, const char* text,
                            std::function<void()> click) {
        auto& b = bar->emplace<TransportButton>(id, symbol, text, std::move(click));
        bar->keys.push_back(&b);
        return &b;
    };
    auto actionButton = [&](const char* id, Symbol symbol, const char* text, const char* action) {
        auto* b = symbolButton(id, symbol, text, [this, action] { actions_.run(action); });
        b->hint = {{}, action};  // the status line says the action's name and keys
        return b;
    };
    actionButton("transport.start", Symbol::Start, "start", "transport.seek:start");  // W, Home
    play_ = actionButton("transport.play", Symbol::Play, "play", "transport.toggle");
    record_ = actionButton("transport.record", Symbol::Record, "rec", "transport.record");
    loop_ = actionButton("transport.loop", Symbol::Loop, "loop", "transport.loop.toggle");
    punch_ = symbolButton("transport.punch", Symbol::Punch, "punch", [this] {
        // No action: the punch range is set elsewhere; the button only toggles
        // it.
        commands_.run("transport.punch",
                      json::Value::object({{"enabled", !app_.transport().punch().enabled}}),
                      "Punch");
    });
    click_ = symbolButton("transport.metronome", Symbol::Click, "click", [this] {
        commands_.run("transport.metronome",
                      json::Value::object({{"enabled", !app_.transport().metronome().enabled}}),
                      "Metronome");
        sync();
    });
    click_->onMenu = [this] { openClickMenu(); };
    // Count-in before recording: none, 1, 2 or 4 bars (transport.metronome).
    count_ = symbolButton("transport.count", Symbol::CountIn, "count", [this] {
        const int now = app_.transport().metronome().countInBars;
        json::Value args = json::Value::object();
        args["count_in_bars"] = static_cast<std::int64_t>(now == 0  ? 1
                                                          : now < 2 ? 2
                                                          : now < 4 ? 4
                                                                    : 0);
        commands_.run("transport.metronome", std::move(args), "Count-in");
        sync();
    });
    // How the view follows the playhead (by page, not at all, or smoothly),
    // and with it where the wheel zooms (the playhead, or the pointer when off).
    if (follow_)
        followButton_ = symbolButton("transport.follow", Symbol::FollowPage, "follow page", [this] {
            actions_.run("ui.follow.cycle");
            sync();
        });
    punch_->hint = {"Punch in and out", {}};
    click_->hint = {"Metronome · Right-click for its level", {}};
    count_->hint = {"Count-in before recording", {}};
    if (followButton_) followButton_->hint = {{}, "ui.follow.cycle"};
    position_ = bar->position =
        &bar->emplace<Counter>("transport.position", "1.1.000", "BARS", true);
    time_ = bar->time = &bar->emplace<Counter>("transport.time", "0:00.000", "TIME", false);
    meter_ = bar->signature =
        &bar->emplace<SignatureButton>("transport.meter", "4/4", [this] { openMeterForm(); });
    auto& tempo = bar->emplace<TempoButton>("transport.tempo", "120", [this] { openTempoForm(); });
    tempo.onMenu = [this] { openSyncMenu(); };
    tempo_ = bar->tempo = &tempo;
    auto& rate = bar->emplace<RateMenuControl<ui::Knob>>("transport.rate");
    rate_ = bar->rate = &rate;
    rate.onMenu = [this] { openRateMenu(); };
    rate.onChange = [this](double position, ui::Gesture g) {
        if (g == ui::Gesture::Begin) ++rateGesture_;
        if (g == ui::Gesture::Begin) return;
        if (g == ui::Gesture::End) {
            sync();
            return;
        }
        const double value = positionRate(position, actions_.controls().playrateRange);
        auto args = json::Value::object({{"rate", value}});
        const std::string gesture =
            g == ui::Gesture::Move ? "transport.rate:" + std::to_string(rateGesture_) : "";
        const auto r = commands_.tryRun("transport.playrate.set", std::move(args),
                                        cmd::Origin::gui("gui", gesture));
        if (!r) commands_.notices().error(r.error(), "Playrate");
        if (r && rateValue_) setIfChanged(rateValue_, rateText(value));
        if (g == ui::Gesture::Set) sync();
    };
    auto& readout = bar->emplace<RateMenuControl<ui::Node>>("transport.rate.readout");
    rateReadout_ = bar->readout = &readout;
    readout.onMenu = [this] { openRateMenu(); };
    readout.layout.dir = ui::Layout::Dir::Column;
    auto& caption = readout.emplace<ui::Label>("transport.rate.label", "RATE", ui::Font::UiBold,
                                               "micro", "ink-quiet");
    rateValue_ =
        &readout.emplace<ui::Label>("transport.rate.value", "1.0", ui::Font::MonoBold, "small");
    caption.layout.width = rateValue_->layout.width = ui::SizeRule::fraction();
    caption.align = rateValue_->align = ui::kCenter | ui::kMiddle;
    master_ = bar->master = &bar->emplace<ui::Meter>("transport.master", false);
    master_->hint = {"Main master · Click to clear peak", {}};
    master_->onPeak = [deck = bar.get()] { deck->invalidatePeak(); };
    bar->render = actionKey("transport.render", "Render", "ui.render", ui::Icon::Export);
    bar->render->quiet = false;
    meter_->hint = {"Time signature", {}};
    tempo_->hint = {"Tempo", {}};
    rate.hint = readout.hint = {"Playrate", {}};
    return bar;
}

ui::Hint TransportBar::recordHint(Press press) {
    switch (press) {
        case Press::ForgetsMachine:
            return {"Recording starts with the other machine. Play: start now. Record: cancel", {}};
        case Press::ForgetsTempo:
            return {"Recording starts once the audio is ready in the new tempo. Record: cancel",
                    {}};
        case Press::PunchesOut:
            return {"Record: end the recording and play on. Stop: end both", {}};
        case Press::Records:
            break;
    }
    return {{}, "transport.record"};
}

void TransportBar::sync(bool event, std::chrono::steady_clock::time_point now) {
    const model::Session& s = app_.head();
    if (project_ && app_.projectPath() != displayedPath_) {
        displayedPath_ = app_.projectPath();
        project_->setText(displayedPath_.empty() ? "Untitled" : displayedPath_.stem().string());
    }
    if (branch_) setIfChanged(branch_, app_.versions().branch());
    engine::TransportInfo info;
    if (auto r = app_.transport().state()) info = *r;
    if (position_) setIfChanged(position_, barsText(info.beat, *s.timeMap));
    if (time_) setIfChanged(time_, timeText(info.seconds));
    if (auto* tempo = static_cast<TempoButton*>(tempo_)) {
        const engine::SyncReport sync = app_.sync().report();
        syncOn_ = sync.source != "off";
        if (sync.source == "off") {
            tempo->show(bpmText(*s.timeMap), {});
        } else {
            // The master's tempo for MIDI clock; for timecode, the tempo heard.
            char text[32];
            const double bpm = sync.source == "midi_clock" && sync.bpm > 0
                                   ? sync.bpm
                                   : s.timeMap->bpmAt(info.beat) *
                                         app_.head().project->playrate.rate * sync.chaseRate;
            std::snprintf(text, sizeof text, "%.1f", bpm);
            tempo->show(text, sync.locked && sync.running ? "meter"
                              : sync.present              ? "accent"
                                                          : "armed");
        }
    }
    if (meter_) setIfChanged(meter_, meterText(*s.timeMap));
    using Symbol = TransportButton::Symbol;
    if (play_)
        play_->show(info.playing ? Symbol::Stop : Symbol::Play, info.playing ? "stop" : "play",
                    info.playing ? "meter" : "");
    if (record_) {
        const bool waits = info.waitingForSync || info.waitingForAudio;
        record_->show(waits             ? Symbol::Waiting
                      : info.countingIn ? Symbol::CountingIn
                                        : Symbol::Record,
                      waits             ? "wait"
                      : info.countingIn ? "count"
                                        : "rec",
                      info.recording || info.countingIn ? "armed" : "");
        const Press press = info.waitingForSync                  ? Press::ForgetsMachine
                            : info.waitingForAudio               ? Press::ForgetsTempo
                            : info.recording && !info.countingIn ? Press::PunchesOut
                                                                 : Press::Records;
        if (std::exchange(press_, press) != press) record_->hint = recordHint(press);
    }
    if (count_) {
        const int bars = app_.transport().metronome().countInBars;
        count_->show(Symbol::CountIn, countText(bars), bars > 0 ? "accent" : "",
                     bars > 0 ? std::to_string(bars) : "");
    }
    if (loop_)
        loop_->show(Symbol::Loop, info.loop.enabled ? "loop on" : "loop",
                    info.loop.enabled ? "accent" : "");
    if (punch_)
        punch_->show(Symbol::Punch, info.punch.enabled ? "punch on" : "punch",
                     info.punch.enabled ? "accent" : "");
    if (click_)
        click_->show(Symbol::Click, app_.transport().metronome().enabled ? "click on" : "click",
                     app_.transport().metronome().enabled ? "accent" : "");
    if (followButton_ && follow_) {  // lit away from the default (page)
        switch (follow_()) {
            case views::Follow::Page:
                followButton_->show(Symbol::FollowPage, "follow page");
                break;
            case views::Follow::Off:
                followButton_->show(Symbol::FollowOff, "follow off", "accent");
                break;
            case views::Follow::Continuous:
                followButton_->show(Symbol::FollowSmooth, "follow smooth", "accent");
                break;
        }
    }
    if (rate_ && !rate_->dragging()) {
        // A curve, while it plays, by what is heard, not by what the renderer has read ahead;
        // and while nothing plays, by what plays from the playhead. The accessor executes no
        // logged command.
        const auto state = app_.transport().playrate();
        const double shown = !state.envelope ? state.requestedRate
                             : info.playing && !info.countingIn
                                 ? state.effectiveRate
                                 : state.envelopeValue.value_or(state.requestedRate);
        rate_->setValue(ratePosition(shown, actions_.controls().playrateRange));
        if (rateValue_) setIfChanged(rateValue_, rateText(shown));
    }
    const bool moving = info.playing || info.recording;
    // The engine readout (shown in the top bar) on the counters' clock: its
    // time also sets nextDeadline, so it is kept with no one listening.
    if (!lastStatus_ || moving != moving_ || (!moving && event) ||
        ((moving || syncOn_) && now - *lastStatus_ >= std::chrono::milliseconds(250))) {
        lastStatus_ = now;
        if (onEngineReadout) onEngineReadout(engineReadout(app_.engineHost().device()));
    }
    moving_ = moving;
}

std::optional<std::chrono::steady_clock::time_point> TransportBar::nextDeadline() const {
    // Moving, or following a master (its state changes while stopped too).
    if ((!moving_ && !syncOn_) || !lastStatus_) return {};
    return *lastStatus_ + std::chrono::milliseconds(250);
}

json::Value TransportBar::saveLayout() const {
    return json::Value::object(
        {{"playrate_range", kRateRanges[actions_.controls().playrateRange].name}});
}

void TransportBar::loadLayout(const json::Value& value) {
    if (rate_ && rate_->dragging()) root_.releaseWithin(rate_);
    actions_.controls().playrateRange = 0;
    if (const auto* name = value.find("playrate_range"); name && name->isString())
        for (std::size_t i = 0; i < kRateRanges.size(); ++i)
            if (name->asString() == kRateRanges[i].name) actions_.controls().playrateRange = i;
    sync();
}

void TransportBar::openRateMenu() {
    std::vector<ui::MenuItem> items;
    auto action = [&](const char* label, const char* id) {
        items.push_back({label, actions_.keysFor(id), [this, id] {
                             actions_.invoke(id);
                             sync();
                         }});
    };
    action("Set to 1.0", "transport.playrate.reset");
    action("Increase by one semitone (~6%)", "transport.playrate.semitone-up");
    action("Decrease by one semitone (~6%)", "transport.playrate.semitone-down");
    action("Increase by ten cents (~0.6%)", "transport.playrate.ten-cents-up");
    action("Decrease by ten cents (~0.6%)", "transport.playrate.ten-cents-down");
    action("Apply playrate to current BPM", "transport.playrate.apply-to-tempo:stretch");
    items.push_back(ui::MenuItem::divider());
    action("Preserve pitch in audio items when changing master playrate",
           "transport.playrate.preserve-pitch");
    items.back().checked = app_.head().project->playrate.preservePitch;
    items.push_back(ui::MenuItem::divider());
    for (std::size_t i = 0; i < kRateRanges.size(); ++i) {
        items.push_back({.label = std::string("Playrate range: ") + kRateRanges[i].name +
                                  (i == 0 ? " (default)" : ""),
                         .run =
                             [this, i] {
                                 actions_.controls().playrateRange = i;
                                 sync();
                             },
                         .checked = i == actions_.controls().playrateRange});
    }
    items.push_back(ui::MenuItem::divider());
    action("Master envelopes...", "ui.master.envelopes");
    root_.openMenu("transport.rate.menu", std::move(items), rateAnchor());
}

ui::Rect TransportBar::rateAnchor() const {
    return rateReadout_ ? rateReadout_->bounds() : ui::Rect{};
}

void TransportBar::openSyncMenu() {
    const std::string source = app_.sync().settings().source;
    std::vector<ui::MenuItem> items;
    for (const auto& [value, label] : std::vector<std::pair<std::string, std::string>>{
             {"off", "External sync: Off"},
             {"midi_clock", "External sync: MIDI clock"},
             {"mtc", "External sync: MTC"},
             {"ltc", "External sync: LTC"}}) {
        items.push_back({.label = label,
                         .shortcut = actions_.keysFor("sync.source:" + value),
                         .run =
                             [this, value] {
                                 actions_.invoke("sync.source:" + value);  // sync.set {source}
                                 sync();
                             },
                         .checked = source == value});
    }
    items.push_back(ui::MenuItem::divider());
    items.push_back({"Sync settings...", actions_.keysFor("ui.sync.settings"),
                     [this] { actions_.invoke("ui.sync.settings"); }});
    root_.openMenu("transport.sync.menu", std::move(items), tempo_ ? tempo_->bounds() : ui::Rect{});
}

void TransportBar::openClickMenu() {
    constexpr double kLowest = -60, kRange = 66;  // transport.metronome's volume_db
    const auto words = [](double db) {
        char text[24];
        std::snprintf(text, sizeof text, "%.1f dB", db);
        return std::string(text);
    };
    auto panel = std::make_unique<ui::Node>("transport.metronome.menu");
    panel->layout.dir = ui::Layout::Dir::Row;
    panel->layout.width = ui::SizeRule::fixed(300);
    panel->layout.height = ui::SizeRule::fixed(44);
    panel->layout.padding = ui::Insets::all(10);
    panel->layout.gap = 8;
    panel
        ->emplace<ui::Label>("transport.metronome.level.label", "Click level", ui::Font::Ui,
                             "small")
        .layout.width = ui::SizeRule::fixed(76);
    auto& slider = panel->emplace<ui::Slider>("transport.metronome.level");
    slider.layout.width = ui::SizeRule::fraction();
    slider.setValue((app_.transport().metronome().volumeDb - kLowest) / kRange);
    slider.setDefault((engine::MetronomeSettings{}.volumeDb - kLowest) / kRange);
    auto& value = panel->emplace<ui::Label>("transport.metronome.level.value",
                                            words(app_.transport().metronome().volumeDb),
                                            ui::Font::Mono, "small", "ink-quiet");
    value.layout.width = ui::SizeRule::fixed(64);
    value.align = ui::kRight | ui::kMiddle;
    slider.onChange = [this, words, &value](double position, ui::Gesture g) {
        const double db = std::round((kLowest + kRange * position) * 10) / 10;
        if (g == ui::Gesture::Move || g == ui::Gesture::Set) {
            value.setText(words(db));
            commands_.run("transport.metronome", json::Value::object({{"volume_db", db}}),
                          "Metronome");
        }
        if ((g == ui::Gesture::End || g == ui::Gesture::Set) && onClickLevel) onClickLevel(db);
    };
    root_.openPopup(std::move(panel), click_ ? click_->bounds() : ui::Rect{});
    root_.focus(&slider);
}

void TransportBar::openTempoForm() {
    auto form =
        std::make_unique<ui::Dialog>("tempo.form", ui::Icon::Click, "Tempo", 368, "tempo.title");
    auto& body = form->body();
    body.emplace<ui::Label>("tempo.info", "At the start of the song", ui::Font::Ui, "small",
                            "ink-quiet");
    auto& row = body.emplace<ui::CommandRow>("tempo.buttons", 38);
    // The exact tempo: Enter on an unchanged field must not round it.
    auto& field =
        row.emplace<ui::TextField>("tempo.field", numberText(app_.head().timeMap->bpmAt(0)));
    field.layout.height = ui::SizeRule::fixed(34);
    field.layout.width = ui::SizeRule::fraction();
    row.emplace<ui::Label>("tempo.unit", "BPM", ui::Font::UiBold, "small", "ink-quiet")
        .layout.width = ui::SizeRule::fixed(48);
    auto& tap = row.emplace<TapTempoButton>("tempo.tap", field, root_);
    tap.icon = ui::Icon::Click;
    tap.layout.height = field.layout.height;
    tap.layout.width = ui::SizeRule::fixed(104);
    tap.hint.name = "Tap in time to set the tempo";
    // Off when the tempo is set to what a recording was played at.
    auto& stretch = body.emplace<ui::Checkbox>("tempo.stretch", "Stretch audio with it", true);
    stretch.hint.name = "Keep audio on its beats; clear this to match the tempo to a recording";
    auto apply = [this, &field, &stretch] {
        const auto bpm = parseNumber(field.text());
        if (!bpm || *bpm < 1.0 || *bpm > 1000.0) {
            commands_.notices().error("Tempo: enter 1 to 1000 BPM");
            return;
        }
        // Keep the map; the session tempo is the first point.
        json::Value points = json::Value::array();
        bool first = true;
        for (const time::TempoPoint& p : app_.head().timeMap->tempo()) {
            auto point = json::Value::object({{"beat", p.beat},
                                              {"bpm", first ? *bpm : p.bpm},
                                              {"ramp", p.shape == time::TempoShape::Ramp}});
            points.push_back(std::move(point));
            first = false;
        }
        auto args = json::Value::object(
            {{"points", std::move(points)}, {"audio", stretch.checked() ? "stretch" : "keep"}});
        if (commands_.run("tempo.set", std::move(args), "Tempo")) root_.closePopup();
    };
    field.onSubmit = [apply](const std::string&) { apply(); };
    form->confirm("tempo", [this] { root_.closePopup(); }, "tempo.set", "Set", apply);
    root_.openPopup(std::move(form), {}, ui::Placement::Center);
    root_.focus(&field);
    field.selectAll();
}

void TransportBar::openMeterForm() {
    auto form = std::make_unique<ui::Dialog>("meter.form", ui::Icon::Count, "Time signature", 368,
                                             "meter.title");
    auto& body = form->body();
    auto& row = body.emplace<ui::CommandRow>("meter.signature", 38);
    row.emplace<ui::Label>("meter.from", "From bar 1", ui::Font::UiBold).layout.width =
        ui::SizeRule::fraction();
    auto& field = row.emplace<ui::TextField>("meter.field", meterText(*app_.head().timeMap), "N/D");
    field.layout.width = ui::SizeRule::fixed(126);
    field.layout.height = ui::SizeRule::fixed(34);
    auto& presets = body.emplace<ui::CommandRow>("meter.presets");
    for (const std::string value : {"3/4", "4/4", "5/4", "6/8", "12/8"}) {
        auto& button =
            presets.emplace<ui::Button>("meter.preset." + value, value, [this, &field, value] {
                field.setText(value);
                root_.focus(&field);
                field.selectAll();
            });
        button.layout.width = ui::SizeRule::fraction();
    }
    auto apply = [this, &field] {
        auto args = json::Value::object({{"bar", 1}, {"meter", field.text()}});
        if (commands_.run("timesig.set", std::move(args), "Time signature")) root_.closePopup();
    };
    field.onSubmit = [apply](const std::string&) { apply(); };
    form->confirm("meter", [this] { root_.closePopup(); }, "meter.set", "Set", apply);
    root_.openPopup(std::move(form), {}, ui::Placement::Center);
    root_.focus(&field);
    field.selectAll();
}

}  // namespace supple::gui
