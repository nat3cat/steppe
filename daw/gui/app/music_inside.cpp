// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "music_inside.h"

#include <SDL3/SDL_keycode.h>
#include <algorithm>
#include <cmath>

#include "music_harmonics.h"
#include "music_keyboard.h"
#include "music_signals.h"
#include "music_widgets.h"
#include "supple/ui/root.h"
#include "supple/ui/text_area.h"

namespace supple::gui {
namespace {
using namespace music_ui;
constexpr float kRuler = 26, kRow = 29;
constexpr int kPage = 64;
void show(ui::Node& node, bool visible) {
    if (node.visible == visible) return;
    node.visible = visible;
    node.relayout();
}
}  // namespace

// A single time axis for the whole page. Waveforms are scaled independently
// so that quiet details stay visible. The numbers are the unscaled peaks.
struct MusicInside::Stages final : ui::Node {
    MusicInside& pane;
    std::vector<Stage> rows, trial;
    WireView map;
    struct Place {
        std::string id;
        int step;
    };
    std::vector<Place> trail;
    std::string destination;
    bool wiring = false;
    void follow(int index);
    void back();
    void reach(Place target);
    int selected = -1, first = 1, total = 0, top = 0, hover = -1;
    bool pending = false, detail = false;
    float wheel = 0;
    double seconds = 0, cursor = -1, head = -1;
    // The requested window can move while the old bins are still on screen.
    double at = 0, zoomSeconds = 0, cycle = 0;
    double rate = 0, centre = 0;
    std::int64_t firstFrame = 0, frames = 0;
    bool close = false;
    double start() const { return firstFrame / rate; }
    double duration() const { return frames / rate; }
    double headHere() const { return head < 0 ? -1. : (head * seconds - start()) / duration(); }
    std::string message;
    explicit Stages(MusicInside& parent)
        : Node("music.trace.rows", ui::Role::Custom), pane(parent) {
        focusable = interactive = true;
    }
    const Stage* current() const {
        return selected >= 0 && selected < static_cast<int>(rows.size()) ? &rows[selected]
                                                                         : nullptr;
    }
    const std::vector<std::string>& knobs() const {
        const auto& s = painted();
        const auto input = map.highlighted();
        if (input >= 0 && input < static_cast<int>(s.incoming.size()))
            return s.incoming[input].controls;
        return s.controls;
    }
    const Stage& painted() const { return (trial.empty() ? rows : trial)[selected]; }
    int shown() const { return std::max(1, static_cast<int>((bounds().h - kRuler) / kRow)); }
    int lastTop() const { return std::max(0, static_cast<int>(rows.size()) - shown()); }
    void select(int index) {
        if (rows.empty()) return;
        index = std::clamp(index, 0, static_cast<int>(rows.size()) - 1);
        if (selected != index) pane.leave();
        selected = index;
        top = std::clamp(top, std::max(0, selected - shown() + 1), selected);
        pane.update();
        invalidate();
    }
    ui::Rect axis() const {
        const auto b = bounds();
        const float l = b.w < 610 ? 195 : 248;
        return {b.x + l, b.y, std::max(1.f, b.w - l - 83), b.h};
    }
    void paint(ui::Canvas& canvas) override;
    bool onPointer(const ui::PointerEvent& e) override;
    bool key(const ui::KeyEvent& e);
    std::string valueText() const override;
    void onHover(bool on) override {
        if (!on) {
            hover = map.hover = -1;
            cursor = -1;
            pane.update();
            invalidate();
        }
    }
};

std::string MusicInside::Stages::valueText() const {
    const auto* s = current();
    if (!s) return message;
    s = &painted();
    if (wiring) {
        std::string result = s->name + "    ·    ";
        if (const auto* w = WireView::wire(*s, map.highlighted())) return result + w->description();
        if (!s->inputs.empty()) return result + s->inputs;
        return result + std::to_string(s->incoming.size()) +
               (s->incoming.size() == 1 ? " input" : " inputs") + "    ·    " +
               std::to_string(s->outgoing.size()) + (s->outgoing.size() == 1 ? " use" : " uses") +
               "    ·    Follow a wire with the arrows and Enter";
    }
    const double now = headHere();
    const bool atCursor = close && cursor < 0 && (now < 0 || now > 1);
    const double t = cursor >= 0 ? cursor : std::clamp(now, 0., 1.);
    std::string info = s->name;
    if (s->component) info += "    ·    " + s->component->summary();
    if (!s->inputs.empty()) info += "    " + s->inputs;
    if (s->uses > 1) info += "    ·    Used " + std::to_string(s->uses) + " times";
    if (!s->bins.empty()) {
        const auto n = s->bins.size();
        const auto i = std::min(n - 1, static_cast<std::size_t>(t * static_cast<double>(n)));
        const auto& bin = s->bins[i];
        const auto frame = firstFrame + (frames * static_cast<std::int64_t>(i) +
                                         static_cast<std::int64_t>(n) - 1) /
                                            static_cast<std::int64_t>(n);
        const auto when = atCursor ? centre : frame / rate;
        info += "    ·    " + (close ? number(when * 1000, 7) + " ms" : timeLabel(when));
        info += "    " + number(atCursor ? s->value : bin.first, 5);
        if (!s->unit.empty()) info += " " + s->unit;
    }
    if (s->sound)
        info += "    ·    RMS " + db(s->rms) + " dB";
    else
        info += "    ·    Reading only";
    return info;
}

void MusicInside::Stages::paint(ui::Canvas& c) {
    const auto b = bounds();
    if (b.empty()) return;
    c.save();
    c.clip(b);
    const auto& theme = c.theme();
    const auto ink = theme.color("ink"), quiet = theme.color("ink-quiet"),
               accent = theme.color("accent");
    const auto rule = theme.color("rule"), paper = theme.color("lane");
    const float corner = theme.radius("s");
    c.fillRound(b, corner, paper);
    if (rows.empty()) {
        c.text(b, message, ui::Font::Ui, 13, quiet, ui::kMiddle | ui::kCenter);
        c.restore();
        return;
    }
    if (wiring && current()) {
        map.paint(c, b, painted(), centre, duration(), headHere(), close, pending);
        if (focused()) c.strokeRound(b.inset(.5f), corner, accent.withAlpha(.58f));
        c.restore();
        return;
    }
    using ui::Font;
    constexpr int right = ui::kMiddle | ui::kRight;
    const auto wave = axis();
    c.fillRect({b.x, b.y, b.w, kRuler}, theme.color("deck"));
    c.fillRect({wave.x, b.y + kRuler, wave.w, std::max(0.f, b.h - kRuler)}, theme.color("field"));
    c.text({b.x + 10, b.y, 40, kRuler}, "Line", Font::Ui, 11, quiet);
    c.text({b.x + 54, b.y, 115, kRuler}, "Signal", Font::Ui, 11, quiet);
    c.text({wave.right() + 5, b.y, 65, kRuler}, "Peak dB", Font::Ui, 11, quiet, right);
    for (int i = 0; i <= 4; ++i) {
        const auto x = wave.x + wave.w * .25f * i;
        const float pos = i == 0 ? x : i == 4 ? x - 70 : x - 35;
        if (wave.w >= (close ? 370 : 285) || i % 2 == 0) {
            const auto label = !close   ? timeLabel(seconds * i * .25)
                               : i == 0 ? number(start() * 1000, 6) + " ms"
                                        : "+" + timeLabel(duration() * i * .25);
            c.text({pos, b.y, 70, kRuler}, label, Font::Ui, 11, close ? accent : quiet,
                   ui::kMiddle | (i == 0   ? ui::kLeft
                                  : i == 4 ? ui::kRight
                                           : ui::kCenter));
        }
        c.line({x, b.y + kRuler}, {x, b.bottom()}, rule.withAlpha(.58f));
    }
    c.line({b.x, b.y + kRuler}, {b.right(), b.y + kRuler}, rule);
    if (close) {
        const auto x = wave.x + static_cast<float>(start() / seconds) * wave.w;
        const auto w = std::max(3.f, static_cast<float>(duration() / seconds) * wave.w);
        c.fillRect({std::min(x, wave.right() - w), b.y + kRuler - 3, w, 3}, accent);
    }
    top = std::clamp(top, 0, lastTop());
    const auto& page = trial.empty() ? rows : trial;
    const auto* active = current() ? &painted() : nullptr;
    const float opacity = pending ? .4f : 1.f;
    const int end = std::min(static_cast<int>(rows.size()), top + shown());
    for (int i = top; i < end; ++i) {
        const auto& s = page[i];
        const float y = b.y + kRuler + kRow * (i - top), mid = y + kRow * .5f;
        const bool chosen = i == selected;
        const auto tone = chosen ? accent : theme.color(s.sound ? "track-blue" : "track-violet");
        const auto text = (chosen ? accent : ink).withAlpha(opacity);
        if (!chosen && i != hover && i % 2 != 0)
            c.fillRect({b.x, y, b.w, kRow}, theme.color("ink").withAlpha(0.026f));
        if (chosen || i == hover)
            c.fillRect({b.x + 1, y, b.w - 2, kRow},
                       chosen ? accent.withAlpha(.105f) : ink.withAlpha(.055f));
        if (chosen) c.fillRound({b.x + 2, y + 3, 3, kRow - 6}, 1.5f, accent);
        if (s.line)
            c.text({b.x + 4, y, 30, kRow}, std::to_string(s.line), Font::Mono, 11,
                   chosen ? accent : quiet, right);
        const bool a = active && !active->a.empty() && s.id == active->a;
        const bool d = active && !active->b.empty() && s.id == active->b;
        if (a || d)
            c.text({b.x + 38, y, 16, kRow},
                   a && d ? "AB"
                   : a    ? "A"
                          : "B",
                   Font::UiBold, 11, accent, ui::kCenter | ui::kMiddle);
        else if (s.sound)
            c.fillCircle({b.x + 45, mid}, 3, tone.withAlpha(opacity));
        else
            c.strokeCircle({b.x + 45, mid}, 2.5f, tone.withAlpha(opacity));
        const float labelWidth = b.w < 610 ? 77 : 111;
        c.text({b.x + 55, y, labelWidth, kRow}, s.name, chosen ? Font::UiBold : Font::Ui, 12, text);
        const float x = b.x + 57 + labelWidth;
        std::string context = s.context;
        if (context.empty() && s.uses > 1) context = "×" + std::to_string(s.uses);
        if (context.empty() && !s.bins.empty() && !s.sound)
            context = reading(s.bins.front().first) + (s.unit.empty() ? "" : " " + s.unit);
        c.text({x, y, wave.x - x - 8, kRow}, context, Font::Ui, 11, quiet, right);
        c.line({wave.x, mid}, {wave.right(), mid}, rule.withAlpha(.75f));
        drawWave(c, s, {wave.x, y, wave.w, kRow}, tone, close, chosen, opacity);
        c.text({wave.right() + 6, y, 64, kRow}, s.sound ? db(s.peak) : "–", Font::Mono, 11,
               s.sound ? text : quiet, right);
    }
    auto marker = [&](double position, ui::Color color) {
        if (position < 0 || position > 1) return;
        const auto x = wave.x + static_cast<float>(position) * wave.w;
        c.line({x, b.y + kRuler}, {x, b.bottom()}, color);
    };
    marker(headHere(), theme.color("playing"));
    marker(cursor, ink.withAlpha(.79f));
    if (lastTop()) {
        const auto height = b.h - kRuler;
        const float size = height * shown() / static_cast<float>(rows.size());
        const float y = b.y + kRuler + (height - size) * top / lastTop();
        c.fillRound({b.right() - 6, y, 4, size}, 2, quiet.withAlpha(.6f));
    }
    if (focused()) c.strokeRound(b.inset(.5f), corner, accent.withAlpha(.58f));
    c.restore();
}

bool MusicInside::Stages::onPointer(const ui::PointerEvent& e) {
    using Type = ui::PointerEvent::Type;
    if (rows.empty()) return false;
    if (wiring && current()) {
        if (pending) return true;
        if (e.type == Type::Wheel)
            map.scroll(painted(), bounds(), e.pos, e.wheelY);
        else if (e.type == Type::Move || e.type == Type::Down)
            map.hover = map.hit(painted(), bounds(), e.pos);
        if (e.type == Type::Down && map.hover >= 0) {
            if (e.button == 1)
                follow(map.hover);
            else if (e.button == 3) {
                map.picked = map.hover;
                pane.showKnobs();
            }
        }
        pane.update();
        invalidate();
        return true;
    }
    if (e.type == Type::Wheel) {
        wheel += std::clamp(e.wheelY, -12.f, 12.f) * 2;
        const int move = static_cast<int>(wheel);
        wheel -= static_cast<float>(move);
        top = std::clamp(top - move, 0, lastTop());
        hover = -1;
        invalidate();
        return true;
    }
    const auto b = bounds(), wave = axis();
    const auto pos = e.pos;
    const auto index = top + static_cast<int>(std::floor((pos.y - b.y - kRuler) / kRow));
    hover =
        index >= top && index < static_cast<int>(rows.size()) && index < top + shown() ? index : -1;
    cursor = pos.x >= wave.x && pos.x <= wave.right()
                 ? static_cast<double>((pos.x - wave.x) / wave.w)
                 : -1.;
    if (cursor >= 0 && pos.y < b.y + kRuler && !pending && e.type == Type::Down && e.button == 1) {
        pane.zoom(start() + cursor * duration());
    } else if (hover >= 0 && !pending && e.type == Type::Down && e.button == 1) {
        select(hover);
        if (pos.x <= b.x + 36)
            pane.jump();
        else if (e.clicks >= 2)
            pane.choices_->visible ? pane.hear(pane.selected_) : pane.play(Listen::Tap);
    } else
        pane.update();
    invalidate();
    return true;
}

// Handle the path's shortcuts even with a footer button focused. While
// measuring they stay here instead of reaching transport and project actions.
bool MusicInside::onKey(const ui::KeyEvent& e) {
    if (component_->visible) return sourceKey(e);
    if (!drawing_->visible) return stages_->key(e);
    if (e.mods) return false;
    switch (e.key) {
        case SDLK_D:
        case SDLK_SPACE:
            if (!e.repeat) hear(e.key == SDLK_D ? 0 : 1);
            return true;
        case SDLK_RETURN:
        case SDLK_KP_ENTER:
            if (!e.repeat) use();
            return true;
        case SDLK_ESCAPE:
        case SDLK_F:
            if (!e.repeat) leave();
            return true;
        default:
            return false;
    }
}

bool MusicInside::Stages::key(const ui::KeyEvent& e) {
    if (e.mods) return false;
    if (wiring && e.key == SDLK_K) {
        if (!e.repeat) pane.showKnobs();
        return true;
    }
    if (e.key == SDLK_W) {
        if (!e.repeat) pane.wiring();
        return true;
    }
    if (e.key == SDLK_Z) {
        if (!e.repeat) pane.zoom();
        return true;
    }
    if (close && (e.key == SDLK_LEFTBRACKET || e.key == SDLK_RIGHTBRACKET)) {
        if (!e.repeat) {
            const auto next =
                firstFrame + frames / 2 + (e.key == SDLK_LEFTBRACKET ? -frames : frames);
            pane.zoom(std::max(0., next / rate));
        }
        return true;
    }
    if (pane.choices_->visible) {
        switch (e.key) {
            case SDLK_LEFT:
            case SDLK_RIGHT:
                pane.hear(pane.selected_ + (e.key == SDLK_LEFT ? -1 : 1));
                return true;
            case SDLK_D:
            case SDLK_SPACE:
                if (!e.repeat) pane.hear(e.key == SDLK_D ? 0 : pane.selected_);
                return true;
            case SDLK_RETURN:
            case SDLK_KP_ENTER:
                if (!e.repeat) pane.use();
                return true;
            case SDLK_ESCAPE:
            case SDLK_F:
                if (!e.repeat) pane.leave();
                return true;
            case SDLK_B:
            case SDLK_A:
                return true;
        }
    }
    if (e.key == SDLK_F) {
        if (!e.repeat) pane.choose();
        return true;
    }
    if (e.key == SDLK_C) {
        if (!e.repeat) pane.openSource();
        return true;
    }
    if (wiring) {
        if (e.key == SDLK_ESCAPE) {
            if (!e.repeat) pane.wiring();
            return true;
        }
        if (pending || !current()) return true;
        if (e.key == SDLK_BACKSPACE) {
            if (!e.repeat) back();
            return true;
        }
        if ((e.key == SDLK_RETURN || e.key == SDLK_KP_ENTER) && map.highlighted() >= 0) {
            if (!e.repeat) follow(map.highlighted());
            return true;
        }
        if (map.navigate(painted(), bounds(), e.key)) {
            pane.update();
            invalidate();
            return true;
        }
    }
    if (e.key == SDLK_ESCAPE) {
        if (pane.onSource) pane.onSource(0);
        return true;
    }
    const bool ready = !pending && current();
    if (!ready) {
        return e.key == SDLK_UP || e.key == SDLK_DOWN || e.key == SDLK_PAGEUP ||
               e.key == SDLK_PAGEDOWN || e.key == SDLK_HOME || e.key == SDLK_END ||
               e.key == SDLK_SPACE || e.key == SDLK_A || e.key == SDLK_B || e.key == SDLK_D ||
               e.key == SDLK_RETURN || e.key == SDLK_KP_ENTER;
    }
    switch (e.key) {
        case SDLK_UP:
            select(selected - 1);
            break;
        case SDLK_DOWN:
            select(selected + 1);
            break;
        case SDLK_PAGEUP:
            select(selected - shown());
            break;
        case SDLK_PAGEDOWN:
            select(selected + shown());
            break;
        case SDLK_HOME:
            select(0);
            break;
        case SDLK_END:
            select(static_cast<int>(rows.size()) - 1);
            break;
        case SDLK_SPACE:
            if (!e.repeat) pane.play(Listen::Tap);
            break;
        case SDLK_D:
            if (!e.repeat) pane.play(Listen::Dry);
            break;
        case SDLK_B:
            if (!e.repeat) pane.play(Listen::Without, current()->muteB.empty() ? 0 : 1);
            break;
        case SDLK_A:
            if (!e.repeat && !current()->muteA.empty()) pane.play(Listen::Without, 0);
            break;
        case SDLK_RETURN:
        case SDLK_KP_ENTER:
            if (!e.repeat) pane.jump();
            break;
        default:
            return false;
    }
    return true;
}

MusicInside::MusicInside() : Node("music.trace") {
    layout.dir = Dir::Column;
    layout.gap = 5;
    auto& header = emplace<ui::CommandRow>("music.trace.header", 29);
    header.layout.gap = 4;
    title_ = &label(header, "music.trace.title", "", true);
    title_->layout.width = SizeRule::fraction();
    title_->layout.minWidth = 154;
    count_ = &label(header, "music.trace.count", "");
    count_->layout.width = SizeRule::content();
    back_ = &button(header, "music.trace.prev", "←", [this] { move(stages_->first - kPage); }, 28);
    next_ = &button(header, "music.trace.next", "→", [this] { move(stages_->first + kPage); }, 28);
    previous_ = &button(header, "music.trace.previous", "← Back", [this] { stages_->back(); }, 72);
    previous_->hint.name = "Backspace    Go back along the wire";
    knobs_ = &button(header, "music.trace.knobs", "Knobs…", [this] { showKnobs(); }, 76);
    knobs_->hint.name = "K    Find the controls behind the selected input or the whole signal";
    wires_ = &button(header, "music.trace.wires", "Wires", [this] { wiring(); }, 66);
    zoom_ = &button(header, "music.trace.zoom", "Zoom", [this] { zoom(); }, 82);
    details_ = &button(
        header, "music.trace.detail", "All steps",
        [this] {
            stages_->detail = !stages_->detail;
            move(1);
        },
        104);
    back_->symbol(ui::Icon::Previous);
    next_->symbol(ui::Icon::Next);
    previous_->setText("Back");
    previous_->icon = ui::Icon::Previous;
    wires_->icon = ui::Icon::Cable;
    zoom_->icon = ui::Icon::ZoomIn;
    knobs_->icon = ui::Icon::Mixer;
    details_->icon = ui::Icon::Grid;
    for (auto* control : {previous_, knobs_, zoom_, details_, wires_}) {
        control->quiet = true;
        control->layout.width = SizeRule::content();
        header.compact(*control);
    }
    back_->hint.name = "Previous page of signals";
    next_->hint.name = "Next page of signals";
    details_->hint.name = "Include control signals and every calculation in this strike";
    stages_ = &emplace<Stages>(*this);
    drawing_ = &emplace<HarmonicDrawing>();
    drawing_->onStart = [this] {
        // A finished trial may be waiting on the next tick. Retire it
        // before the new stroke can change what the player sees.
        if (onLeave) onLeave();
        interrupted();
    };
    drawing_->onFinish = [this] {
        interrupted();
        hear(drawing_->changed() ? 1 : 0);
    };
    component_ = &emplace<ui::Node>("music.trace.component");
    component_->layout.dir = Dir::Column;
    component_->layout.gap = 3;
    component_->visible = false;
    componentTitle_ = &label(*component_, "music.trace.component.title", "", true);
    componentStats_ = &label(*component_, "music.trace.component.stats", "");
    componentInputs_ = &label(*component_, "music.trace.component.inputs", "");
    for (auto* l : {componentTitle_, componentStats_, componentInputs_})
        l->layout.height = SizeRule::fixed(18);
    code_ = &component_->emplace<ui::TextArea>("music.trace.component.source");
    code_->readOnly = true;
    code_->layout.minHeight = 40;
    code_->hint.name = "Read only    ·    C or Escape returns to the signals";
    code_->onCancel = [this] {
        closeSource();
        update();
    };
    info_ = &label(*this, "music.trace.info", "");
    info_->layout.height = SizeRule::fixed(18);
    auto& footer = emplace<ui::CommandRow>("music.trace.controls", 29);
    footer.layout.gap = 5;
    dry_ = &button(footer, "music.trace.dry", "Dry note", [this] { play(Listen::Dry); }, 88);
    dry_->hint.name = "D    The whole strike without echo or room";
    tap_ = &button(footer, "music.trace.tap", "Listen here", [this] { play(Listen::Tap); }, 108);
    tap_->icon = ui::Icon::Listen;
    tap_->primary = true;
    tap_->hint.name = "Space    Listen to this point at the strike's level or quieter";
    without_ =
        &button(footer, "music.trace.without", "Bypass", [this] { play(Listen::Without); }, 84);
    second_ =
        &button(footer, "music.trace.second", "Mute B", [this] { play(Listen::Without, 1); }, 84);
    second_->hint.name = "B    Listen to the whole note with only this use of B muted";
    change_ = &button(footer, "music.trace.change", "Try wave…", [this] { choose(); }, 112);
    change_->hint.name = "F    Compare sounds on this strike. Use one in the draft if you like it.";
    source_ = &button(
        footer, "music.trace.source", "C++ source",
        [this] {
            component_->visible ? closeSource() : openSource();
            update();
        },
        104);
    source_->hint.name = "C    Read this component's C++ source";
    controls_ = &footer;
    choices_ = &row(*this, "music.trace.choices", 28, 5);
    choices_->visible = false;
    for (std::size_t i = 0; i < options_.size(); ++i) {
        options_[i] = &button(*choices_, "music.trace.option." + std::to_string(i), "",
                              [this, i] { hear(static_cast<int>(i)); });
        options_[i]->layout.width = SizeRule::fraction();
    }
    use_ = &button(*choices_, "music.trace.use", "Use in draft", [this] { use(); }, 109);
    use_->primary = true;
    button(
        *choices_, "music.trace.back", "Back", [this] { leave(); }, 64)
        .hint.name = "Escape    Leave the written sound alone";
    footer.emplace<ui::Node>("music.trace.space").layout.width = SizeRule::fraction();
    line_ = &button(footer, "music.trace.line", "Source", [this] { jump(); }, 92);
    line_->hint.name = "Enter    Go to the operation in the code";
    line_->icon = ui::Icon::Code;
    dry_->icon = ui::Icon::Play;
    source_->icon = ui::Icon::File;
    change_->icon = ui::Icon::Filter;
    for (auto* control : {source_, dry_, change_, line_, tap_}) {
        control->layout.width = SizeRule::content();
        footer.compact(*control);
    }
    visible = false;
    reset();
}

ui::Node* MusicInside::list() const {
    if (drawing_->visible) return drawing_;
    if (component_->visible) return code_;
    return stages_;
}
bool MusicInside::detail() const { return stages_->detail; }
bool MusicInside::readingSource() const { return component_->visible; }
int MusicInside::first() const { return stages_->first; }

void MusicInside::reset() {
    leave();
    closeSource();
    auto& v = *stages_;
    v.selected = v.hover = -1;
    v.wiring = false;
    v.map = {};
    v.trail.clear();
    v.destination.clear();
    v.first = 1;
    v.top = v.total = 0;
    v.wheel = 0;
    v.cursor = v.head = -1;
    v.seconds = v.zoomSeconds = 0;
    v.close = false;
    v.pending = false;
    v.rows.clear();
    v.message.clear();
    title_->setText("Inside a note");
    title_->setMark({});
    update();
    v.invalidate();
}

void MusicInside::showKnobs() {
    auto& v = *stages_;
    if (!v.wiring || v.pending || !v.current() || !onKnobs || v.knobs().empty()) return;
    v.map.picked = v.map.highlighted();
    onKnobs(*knobs_, v.knobs());
}

void MusicInside::wiring() {
    auto& v = *stages_;
    if (v.pending || !v.current()) return;
    closeSource();
    v.wiring = !v.wiring;
    v.map = {};
    v.trail.clear();
    v.hover = -1;
    v.cursor = -1;
    if (root()) root()->focus(&v);
    update();
    v.invalidate();
}

void MusicInside::Stages::follow(int index) {
    const auto* s = current();
    if (!s || pending) return;
    // The displayed trial has different addresses. Always navigate the
    // corresponding port on the written stage, never a trial address.
    const auto* wire = WireView::wire(*s, index);
    if (!wire) return;
    if (trail.size() == 128) trail.erase(trail.begin());
    trail.push_back({s->id, s->step});
    reach({wire->id, wire->step});
}

void MusicInside::Stages::back() {
    if (pending || trail.empty()) return;
    auto target = std::move(trail.back());
    trail.pop_back();
    reach(std::move(target));
}

void MusicInside::Stages::reach(Place target) {
    map = {};
    if (root()) root()->focus(this);
    for (std::size_t i = 0; i < rows.size(); ++i)
        if (rows[i].id == target.id) {
            select(static_cast<int>(i));
            return;
        }
    // Arithmetic and other control signals can be absent from the
    // short path. Ask for exactly one page including the destination.
    destination = std::move(target.id);
    detail = true;
    pane.move(1 + (target.step - 1) / kPage * kPage);
}

void MusicInside::zoom(double at) {
    auto& v = *stages_;
    if (v.pending || !v.current() || !onWindow || !zoom_->enabled) return;
    if (at < 0 && v.zoomSeconds > 0) {
        v.zoomSeconds = 0;
    } else {
        if (at < 0) {
            if (v.cursor >= 0)
                at = v.cursor * v.seconds;
            else if (v.head >= 0)
                at = v.head * v.seconds;
            else
                at = std::min(.15, v.seconds / 3);
        }
        v.at = std::clamp(at, 0., v.seconds);
        v.zoomSeconds = std::min(v.seconds * .25, 3 * v.cycle);
    }
    if (root()) root()->focus(stages_);
    update();
    onWindow();
}

void MusicInside::setWindow(Value& args) const {
    if (stages_->zoomSeconds <= 0) return;
    args["seconds"] = stages_->at;
    args["window_seconds"] = stages_->zoomSeconds;
}

const Value* MusicInside::trialPatch() const {
    return choices_->visible && edit_.isObject() ? edit_.find("patch") : nullptr;
}

bool MusicInside::resetWindow() { return std::exchange(stages_->zoomSeconds, 0.) > 0; }

void MusicInside::pending(bool sameStrike) {
    leave();
    if (!sameStrike) {
        stages_->zoomSeconds = 0;
        stages_->map = {};
        stages_->trail.clear();
        stages_->destination.clear();
    }
    stages_->pending = true;
    stages_->message = "Measuring the strike…";
    stages_->head = -1;
    stages_->invalidate();
    update();
}

void MusicInside::failed(std::string message) {
    reset();
    stages_->message = std::move(message);
    stages_->invalidate();
    update();
}

void MusicInside::display(const Value& path) {
    auto trace = music_results::readTrace(path);
    if (!trace) return failed("Unexpected measurement: " + trace.error().message);
    display(*trace);
}

void MusicInside::display(const music_results::Trace& path) {
    auto& v = *stages_;
    // A trace measures a written strike or a test key. Without either there
    // is no pitch to draw against.
    if (!path.solo && !path.key) return failed("The measurement names no strike");
    const auto old = !v.destination.empty() ? std::exchange(v.destination, {})
                     : v.current()          ? v.current()->id
                                            : std::string();
    v.seconds = path.seconds;
    v.rate = path.sampleRate;
    v.centre = path.cursor;
    v.close = path.window.has_value();
    v.firstFrame = path.window ? path.window->firstFrame : 0;
    v.frames = path.window ? path.window->frames : path.frames;
    v.trial.clear();
    v.total = path.total;
    v.first = path.first;
    v.pending = false;
    v.message.clear();
    std::string title = path.instrument;
    if (title.empty()) title = "Voice";
    if (path.solo) {
        title += "    " + MusicKeyboard::pitchName(path.solo->pitch) + "    ·    Beat " +
                 number(path.solo->beat, 5);
        title_->setMark({});
    } else {
        title += "    " + MusicKeyboard::pitchName(*path.key);
        title_->setMark("Test key", "accent");
    }
    const auto pitch = path.solo ? path.solo->pitch : *path.key;
    v.cycle = std::exp2((69. - pitch) / 12.) / 440.;
    const auto word = (path.solo ? path.solo->word : path.word).value_or("");
    if (!word.empty()) title += "    (" + word + ")";
    title_->setText(title + "    ·    " + timeLabel(v.seconds));
    v.rows.clear();
    v.selected = -1;
    int preferred = -1;
    for (const auto& row : path.stages) {
        const auto i = static_cast<int>(v.rows.size());
        const auto& s = v.rows.emplace_back(readStage(row));
        if (s.id == old) v.selected = i;
        if (s.listen && (preferred < 0 || (s.bypass && !v.rows[preferred].bypass))) preferred = i;
    }
    // A mute should still identify the part when a short window has
    // scrolled its row off the top. An operand can also be on an earlier page.
    const auto describe = [&](const std::string& id) {
        for (const auto& s : v.rows)
            if (s.id == id) return s.name + (s.line ? "  L" + std::to_string(s.line) : "");
        return std::string("earlier page");
    };
    for (auto& s : v.rows)
        if (!s.muteA.empty()) s.inputs = "A   " + describe(s.a) + "     B   " + describe(s.b);
    if (v.rows.empty()) {
        if (v.first != 1) {
            move(1);
            return;
        }
        failed("No stages found for this strike");
        return;
    }
    if (v.selected < 0) {
        v.trail.clear();
        v.map = {};
        v.top = 0;
        v.selected = std::max(0, preferred);
    }
    v.select(v.selected);
}

void MusicInside::playhead(double fraction) {
    if (stages_->head == fraction) return;
    stages_->head = fraction;
    stages_->invalidate();
    if (!choices_->visible && stages_->cursor < 0 && !stages_->pending)
        info_->setText(stages_->valueText());
}

void MusicInside::move(int page) {
    stages_->first = std::max(1, page);
    stages_->top = 0;
    pending(true);
    if (onPage) onPage();
}

void MusicInside::choose() {
    const auto* row = stages_->current();
    if (!row || stages_->pending) return;
    closeSource();
    if (!row->levels.empty()) {
        drawing_->begin(*row);
        show(*stages_, false);
        show(*drawing_, true);
        show(*controls_, false);
        show(*choices_, true);
        for (std::size_t i = 0; i < options_.size(); ++i)
            show(*options_[i], i == 0 || i == 2 || (i == 1 && drawing_->writable()));
        options_[0]->setText("Original");
        options_[0]->hint.name = "D    Hear the whole note as written";
        options_[1]->setText("Drawing");
        options_[1]->hint.name = "Space    Hear the whole note with the new levels";
        options_[2]->setText(drawing_->writable() ? "Reset all" : "Go to code");
        options_[2]->hint.name = drawing_->writable() ? "Restore all the original levels"
                                                      : "Go to the call that builds this sound";
        show(*use_, drawing_->writable());
        if (root()) root()->focus(drawing_);
        interrupted();
        return;
    }
    if (row->options.size() < 2 || row->options.size() > options_.size()) return;
    if (root()) root()->focus(stages_);
    show(*controls_, false);
    show(*choices_, true);
    for (std::size_t i = 0; i < options_.size(); ++i) {
        auto& button = *options_[i];
        show(button, i < row->options.size());
        if (!button.visible) continue;
        button.setText(operationName(row->options[i]));
        button.hint.name = i ? "Try " + button.valueText() + " on the same strike"
                             : "D    Hear the original strike as written";
    }
    interrupted();
}

bool MusicInside::comparing(std::string_view stage) const {
    const auto* s = stages_->current();
    return choices_->visible && !stages_->pending && s && s->id == stage;
}

bool MusicInside::matches(const Value& levels) const {
    return drawing_->visible && !drawing_->drawing() && levels.isArray() && levels.size() &&
           levels == drawing_->changes();
}

bool MusicInside::onChoice(const ui::Node* node) const {
    return choices_->visible &&
           (node == options_[selected_] || (drawing_->visible && node == drawing_));
}

void MusicInside::leave() {
    if (!choices_->visible) return;
    show(*drawing_, false);
    show(*stages_, true);
    show(*use_, true);
    for (auto* option : options_) enable(*option, true);
    if (root() && root()->focused() &&
        (root()->focused()->parent() == choices_ || root()->focused() == drawing_))
        root()->focus(stages_);
    show(*choices_, false);
    show(*controls_, true);
    enable(*use_, false);
    stages_->trial.clear();
    stages_->invalidate();
    edit_ = {};
    comparison_.clear();
    update();
    if (onLeave) onLeave();
}

void MusicInside::hear(int index) {
    const auto* s = stages_->current();
    if (!choices_->visible || !s || stages_->pending || !onTry) return;
    if (drawing_->visible) {
        if (drawing_->drawing()) return;
        if (index == 2) {
            if (drawing_->writable())
                drawing_->reset();
            else
                jump();
            return;
        }
        if (root()) root()->focus(drawing_);
        if (index && drawing_->changed())
            onTry(s->id, "harmonics", drawing_->changes());
        else
            onTry(s->id, {}, {});
        return;
    }
    auto n = static_cast<int>(s->options.size());
    if (!n) return;
    index = (index + n) % n;
    if (root()) root()->focus(stages_);
    onTry(s->id, index ? s->options[index] : std::string{}, {});
}

void MusicInside::use() {
    if (choices_->visible && use_->enabled && edit_.isObject() && onUse) onUse(edit_);
}

void MusicInside::interrupted(std::string message) {
    if (!choices_->visible) return;
    edit_ = {};
    selected_ = 0;
    enable(*use_, false);
    use_->setText("Use in draft");
    use_->hint.name = "Choose a different sound first";
    stages_->trial.clear();
    stages_->invalidate();
    if (message.empty() && drawing_->visible) message = drawing_->advice();
    comparison_ = message.empty() ? "As written    ·    " + options_[0]->valueText() +
                                        "    ·    Choose a sound to hear it"
                                  : std::move(message);
    update();
}

void MusicInside::rendering(std::string_view operation) {
    if (!choices_->visible) return;
    interrupted("Preparing the note…");
    if (drawing_->visible && !operation.empty()) selected_ = 1;
    const auto& choices = stages_->current()->options;
    for (std::size_t i = 1; i < choices.size(); ++i)
        if (choices[i] == operation) selected_ = static_cast<int>(i);
    update();
}

void MusicInside::heard(const music_results::StageEdit* edit, const Value* raw,
                        bool temporaryWord) {
    if (!choices_->visible) return;
    if ((!edit || !raw) && drawing_->visible)
        return interrupted(drawing_->changed() ? "As written    ·    Space to hear the drawing"
                                               : drawing_->advice());
    if (!edit || !raw) return interrupted("As written    ·    " + options_[0]->valueText());
    edit_ = *raw;
    const auto count = edit->events;
    const auto& voices = edit->instruments;
    std::string scope;
    if (count) scope = std::to_string(count) + (count == 1 ? " note" : " notes");
    if (voices.size() > 1)
        scope += (count ? "    ·    " : "") + std::to_string(voices.size()) + " instruments";
    std::string names;
    for (const auto& name : voices) {
        if (!names.empty()) names += ", ";
        names += name;
    }
    if (!names.empty()) scope += (scope.empty() ? "" : "    ·    ") + names;
    if (drawing_->visible) {
        const auto n = drawing_->changes().size();
        comparison_ = std::to_string(n) + (n == 1 ? " harmonic changed" : " harmonics changed");
        if (!scope.empty()) comparison_ += "    ·    " + scope;
    } else {
        comparison_ = "Trial    ·    " + options_[0]->valueText() + " → " +
                      options_[selected_]->valueText() + "    ·    " + scope;
    }
    if (temporaryWord) comparison_ = "Sound only    ·    " + comparison_;
    use_->hint.name =
        "Change the sound in the draft. " + scope +
        (temporaryWord ? ". The trial word stays unwritten." : ". Undo restores the original.");
    enable(*use_, true);
    update();
}

// Keep the written rows and their addresses. A trial's paths belong to
// different source text. Use them for display alone, never for a request.
void MusicInside::measured(const music_results::Trace* path) {
    if (!choices_->visible || !edit_.isObject()) return;
    if (!path || path->first != stages_->first || path->stages.size() != stages_->rows.size()) {
        comparison_ = "Original waveforms    ·    " + comparison_;
    } else {
        for (const auto& s : path->stages) stages_->trial.push_back(readStage(s));
        stages_->invalidate();
    }
    update();
}

void MusicInside::play(Listen how, int slot) {
    const auto* s = stages_->current();
    if (!s || stages_->pending || !onListen) return;
    std::string address;
    if (how == Listen::Tap) {
        if (!s->listen) return;
        address = s->id;
    } else if (how == Listen::Without) {
        address = s->bypass ? s->id : (slot == 0 ? s->muteA : s->muteB);
        if (address.empty()) return;
    }
    onListen(how, std::move(address));
}

void MusicInside::jump() {
    const auto* s = stages_->current();
    if (s && s->line && !stages_->pending && onSource) onSource(s->line);
}

void MusicInside::update() {
    syncSource();
    const auto& v = *stages_;
    const auto* s = v.current();
    const bool ready = s && !v.pending;
    const bool shaping = drawing_->visible;
    const bool reading = component_->visible;
    show(*source_, reading || (s && s->component));
    enable(*source_, reading || ready);
    source_->setText(reading ? "Signals" : "C++ source");
    source_->hint.name =
        reading ? "C    Return to the signals" : "C    Read this component's C++ source";
    show(*knobs_, v.wiring && !shaping && !reading);
    show(*wires_, !shaping);
    show(*zoom_, !shaping && !reading);
    enable(*knobs_, v.wiring && ready && !v.knobs().empty());
    show(*previous_, v.wiring && !v.trail.empty() && !shaping && !reading);
    enable(*previous_, ready && !v.trail.empty());
    show(*count_, !v.wiring || shaping);
    show(*details_, !v.wiring && !shaping && !reading);
    enable(*wires_, ready);
    wires_->icon = v.wiring ? ui::Icon::Arrange : ui::Icon::Cable;
    zoom_->icon = v.zoomSeconds > 0 ? ui::Icon::ZoomOut : ui::Icon::ZoomIn;
    wires_->setText(v.wiring ? "List" : "Wires");
    wires_->hint.name = v.wiring ? "W    Show this signal in the list"
                                 : "W    See what feeds this signal and where it goes";
    enable(*zoom_, ready && v.seconds * v.rate >= 8);
    zoom_->setText(v.zoomSeconds > 0 ? "Full note" : "Zoom");
    zoom_->hint.name =
        v.zoomSeconds > 0
            ? "Z    See the full note again. [ and ] move to the previous and next window."
        : v.wiring ? "Z    Zoom closer to see a few cycles"
                   : "Z    See a few cycles. Click the time ruler to choose the moment.";
    enable(*details_, !v.pending && s);
    details_->setText(v.detail ? "Sound path" : "All steps");
    const bool paged = v.total > kPage;
    show(*back_, paged && !v.wiring && !shaping && !reading);
    show(*next_, paged && !v.wiring && !shaping && !reading);
    enable(*back_, !v.pending && v.first > 1);
    enable(*next_, !v.pending && v.first + kPage <= v.total);
    std::string count;
    if (paged)
        count = std::to_string(v.first) + "–" +
                std::to_string(std::min(v.first + kPage - 1, v.total)) + " of ";
    if (v.total)
        count += std::to_string(v.total) + (paged ? "" : v.total == 1 ? " step" : " steps");
    if (shaping && s) {
        count =
            std::to_string(s->levels.size()) + (s->levels.size() == 1 ? " harmonic" : " harmonics");
        if (s->line) count += "    ·    Line " + std::to_string(s->line);
        enable(*options_[1], drawing_->changed() && !drawing_->drawing());
        enable(*options_[2],
               drawing_->writable() ? drawing_->changed() && !drawing_->drawing() : s->line > 0);
    }
    count_->setText(std::move(count));
    enable(*dry_, ready);
    enable(*tap_, ready && s->listen);
    enable(*line_, ready && s->line);
    line_->setText(s && s->line ? "Line " + std::to_string(s->line) : "Source");
    const bool sum = s && !s->muteA.empty();
    show(*without_, s && (sum || s->bypass));
    show(*second_, sum);
    enable(*without_, ready);
    enable(*second_, ready);
    without_->setText(sum ? "Mute A" : "Bypass");
    without_->hint.name = sum ? "A    Listen to the whole note with only this use of A muted"
                              : "B    Listen to the note with this operation bypassed";
    const bool bank = s && !s->levels.empty();
    show(*change_, bank || (s && !s->options.empty()));
    enable(*change_, ready);
    change_->setText(bank                                                          ? "Harmonics…"
                     : s && !s->options.empty() && s->options[0].ends_with("pass") ? "Try filter…"
                                                                                   : "Try wave…");
    if (choices_->visible) {
        for (std::size_t i = 0; i < options_.size(); ++i)
            options_[i]->setTextColor(static_cast<int>(i) == selected_ ? "accent" : "");
    }
    info_->setText(choices_->visible ? comparison_ : v.pending ? v.message : v.valueText());
    info_->hint.name = comparison_;
}

void MusicInside::openSource() {
    const auto* s = stages_->current();
    if (!s || !s->component || stages_->pending || drawing_->visible) return;
    leave();
    show(*stages_, false);
    show(*component_, true);
    sourceId_.clear();  // a fresh look starts at the top
    update();
    if (root()) root()->focus(code_);
}

void MusicInside::closeSource() {
    if (!component_->visible) return;
    const bool owned =
        root() && root()->focused() && (root()->focused() == code_ || root()->focused() == source_);
    show(*component_, false);
    show(*stages_, true);
    code_->setText({});
    sourceId_.clear();
    sourceText_.clear();
    sourceCaret_ = 0;
    if (owned) root()->focus(stages_);
    stages_->invalidate();
}

// Never leave one stage's text under another's name. While measuring the text
// is cleared; the same stage with the same source gets its caret back.
void MusicInside::syncSource() {
    if (!component_->visible) return;
    const auto& v = *stages_;
    const auto* s = v.current();
    if (v.pending) {
        if (!code_->text().empty()) sourceCaret_ = code_->caret();
        code_->setText({});
        componentTitle_->setText(v.message.empty() ? "Measuring the strike…" : v.message);
        componentStats_->setText({});
        componentInputs_->setText({});
        componentInputs_->hint.name.clear();
        return;
    }
    if (!s || !s->component) {
        closeSource();
        return;
    }
    const auto& c = *s->component;
    const bool same = s->id == sourceId_ && c.source == sourceText_;
    if (!same || code_->text() != c.source) {
        code_->setText(c.source);
        code_->setCaret(same ? std::min(sourceCaret_, c.source.size()) : 0);
        sourceId_ = s->id;
        sourceText_ = c.source;
        sourceCaret_ = code_->caret();
    }
    std::string title = c.name + "    ·    C++ component";
    if (s->line) title += "    ·    Called on line " + std::to_string(s->line);
    componentTitle_->setText(std::move(title));
    componentStats_->setText(c.stats());
    std::string inputs;
    for (const auto& connection : c.connections) {
        if (!inputs.empty()) inputs += "    ·    ";
        inputs += connection;
    }
    if (inputs.empty()) inputs = "No inputs";
    componentInputs_->hint.name = inputs;
    componentInputs_->setText(std::move(inputs));
    code_->hint.name = c.name + " C++ source, read only    ·    C or Escape returns to the signals";
}

// Reading keeps the strike's listening keys. Keys that would change a hidden
// view stay here; W shows the component's wires.
bool MusicInside::sourceKey(const ui::KeyEvent& e) {
    if (e.mods) return false;
    switch (e.key) {
        case SDLK_C:
        case SDLK_ESCAPE:
            if (!e.repeat) closeSource();
            update();
            return true;
        case SDLK_W:
            if (!e.repeat) {
                closeSource();
                if (!stages_->wiring) wiring();
                update();
            }
            return true;
        case SDLK_Z:
        case SDLK_F:
        case SDLK_K:
        case SDLK_LEFTBRACKET:
        case SDLK_RIGHTBRACKET:
        case SDLK_BACKSPACE:
            return true;
        default:
            return stages_->key(e);
    }
}

}  // namespace supple::gui
