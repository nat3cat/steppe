// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
//
// An editor's or a face's calls: text, the canvas, and where the controls go.
#include <algorithm>
#include <climits>
#include <cmath>
#include <cstdio>
#include <cstring>

#include "supple/script.h"
#include "supple/script_runtime.h"

namespace supple::script {

namespace {
detail::EditorServices* services() {
    detail::Instance* in = detail::current();
    return in ? in->editor : nullptr;
}

// One printf conversion of `value`, checked: flags, width and precision
// within reason, and only the number conversions, so nothing a script
// writes reaches snprintf unexamined.
int formatOne(char* out, int room, const char* spec, int length, double value) {
    const char conversion = spec[length - 1];
    const bool integer = conversion == 'd' || conversion == 'i';
    const bool hex = conversion == 'x' || conversion == 'X';
    char safe[32];
    int n = 0;
    safe[n++] = '%';
    int i = 1;
    for (; i < length && std::strchr("-+ #0", spec[i]); ++i)
        if (n < 8 && !(spec[i] == '#' && integer) && !((spec[i] == '+' || spec[i] == ' ') && hex))
            safe[n++] = spec[i];
    int width = 0, precision = -1;
    while (i < length && spec[i] >= '0' && spec[i] <= '9')
        width = std::min(64, width * 10 + (spec[i++] - '0'));
    if (i < length && spec[i] == '.') {
        precision = 0;
        ++i;
        while (i < length && spec[i] >= '0' && spec[i] <= '9')
            precision = std::min(32, precision * 10 + (spec[i++] - '0'));
    }
    if (width > 0) n += std::snprintf(safe + n, sizeof(safe) - static_cast<size_t>(n), "%d", width);
    if (precision >= 0)
        n += std::snprintf(safe + n, sizeof(safe) - static_cast<size_t>(n), ".%d", precision);
    if (integer || hex) {
        safe[n++] = 'l';
        safe[n++] = 'l';
        safe[n++] = conversion;
        safe[n] = '\0';
        long long whole = 0;
        if (value >= 9.2e18)
            whole = LLONG_MAX;
        else if (value <= -9.2e18)
            whole = LLONG_MIN;
        else if (value == value)
            whole = static_cast<long long>(value);
        if (hex)
            return std::snprintf(out, static_cast<size_t>(room), safe,
                                 static_cast<unsigned long long>(whole));
        return std::snprintf(out, static_cast<size_t>(room), safe, whole);
    }
    safe[n++] = conversion;
    safe[n] = '\0';
    return std::snprintf(out, static_cast<size_t>(room), safe, value);
}

const char* formatValues(const char* pattern, const double* values, int count) {
    detail::EditorServices* ui = services();
    constexpr int kRoom = 256;
    char* out = ui ? ui->text(kRoom) : nullptr;
    if (!out) return "";
    int used = 0, next = 0;
    for (const char* p = pattern ? pattern : ""; *p && used < kRoom - 1;) {
        if (*p != '%') {
            out[used++] = *p++;
            continue;
        }
        if (p[1] == '%') {
            out[used++] = '%';
            p += 2;
            continue;
        }
        // The conversion's extent: flags, width, precision, length, letter.
        int length = 1;
        while (p[length] && std::strchr("-+ #0123456789.lh", p[length])) ++length;
        if (!p[length] || !std::strchr("dixXfFeEgG", p[length])) {
            out[used++] = *p++;  // not one of ours: as written
            continue;
        }
        ++length;
        if (next < count) {
            const int wrote = formatOne(out + used, kRoom - used, p, length, values[next++]);
            if (wrote > 0) used = std::min(kRoom - 1, used + wrote);
        }
        p += length;
    }
    out[used] = '\0';
    return out;
}
}  // namespace

const char* format(const char* pattern, double a) { return formatValues(pattern, &a, 1); }
const char* format(const char* pattern, double a, double b) {
    const double v[] = {a, b};
    return formatValues(pattern, v, 2);
}
const char* format(const char* pattern, double a, double b, double c) {
    const double v[] = {a, b, c};
    return formatValues(pattern, v, 3);
}
const char* format(const char* pattern, double a, double b, double c, double d) {
    const double v[] = {a, b, c, d};
    return formatValues(pattern, v, 4);
}

const char* Param::text() const {
    detail::EditorServices* ui = services();
    return ui ? ui->paramText(slot_, value_) : "";
}
const char* Param::name() const {
    detail::EditorServices* ui = services();
    return ui ? ui->paramName(slot_) : "";
}
double Param::normalized() const {
    detail::EditorServices* ui = services();
    return ui ? ui->paramNormalized(slot_, value_) : 0.0;
}
void Param::edit(double value) const {
    if (detail::EditorServices* ui = services())
        ui->editParam(slot_, detail::EditorServices::Edit::Value, value);
}
void Param::editNormalized(double position) const {
    if (detail::EditorServices* ui = services())
        ui->editParam(slot_, detail::EditorServices::Edit::Position, position);
}
void Instrument::playNote(int key, double velocity, bool on) const {
    if (detail::EditorServices* ui = services()) ui->playNote(key, velocity, on);
}
void Param::reset() const {
    if (detail::EditorServices* ui = services())
        ui->editParam(slot_, detail::EditorServices::Edit::Default, 0.0);
}

double hzToX(double hz, double lowHz, double highHz, double x, double w) {
    if (!(lowHz > 0.0) || !(highHz > lowHz) || !(hz > 0.0)) return x;
    return x + w * std::log(hz / lowHz) / std::log(highHz / lowHz);
}
double dbToY(double db, double lowDb, double highDb, double y, double h) {
    if (!(highDb > lowDb)) return y + h;
    return y + h * (highDb - db) / (highDb - lowDb);
}
double xToHz(double at, double lowHz, double highHz, double x, double w) {
    if (!(lowHz > 0.0) || !(highHz > lowHz) || !(w > 0.0)) return lowHz;
    return lowHz * std::pow(highHz / lowHz, (at - x) / w);
}
double yToDb(double at, double lowDb, double highDb, double y, double h) {
    if (!(highDb > lowDb) || !(h > 0.0)) return lowDb;
    return highDb - (highDb - lowDb) * (at - y) / h;
}

// Every method draws through the glue's painter; a Canvas without one (none
// is made outside draw()) draws nothing.
double Canvas::width() const { return painter_ ? painter_->width() : 0.0; }
double Canvas::height() const { return painter_ ? painter_->height() : 0.0; }
void Canvas::save() {
    if (painter_) painter_->save();
}
void Canvas::restore() {
    if (painter_) painter_->restore();
}
void Canvas::translate(double x, double y) {
    if (painter_) painter_->translate(x, y);
}
void Canvas::rotate(double radians) {
    if (painter_) painter_->rotate(radians);
}
void Canvas::scale(double x, double y) {
    if (painter_) painter_->scale(x, y);
}
void Canvas::fillStyle(int colour) {
    if (painter_) painter_->fillStyle(colour);
}
void Canvas::strokeStyle(int colour) {
    if (painter_) painter_->strokeStyle(colour);
}
void Canvas::globalAlpha(double alpha) {
    if (painter_) painter_->globalAlpha(alpha);
}
void Canvas::lineWidth(double width) {
    if (painter_) painter_->lineWidth(width);
}
void Canvas::lineCap(LineCap cap) {
    if (painter_) painter_->lineCap(cap);
}
void Canvas::lineJoin(LineJoin join) {
    if (painter_) painter_->lineJoin(join);
}
void Canvas::linearGradient(double x0, double y0, double x1, double y1, int from, int to) {
    if (painter_) painter_->linearGradient(x0, y0, x1, y1, from, to);
}
void Canvas::radialGradient(double x, double y, double innerRadius, double outerRadius, int from,
                            int to) {
    if (painter_) painter_->radialGradient(x, y, innerRadius, outerRadius, from, to);
}
void Canvas::fillRect(double x, double y, double w, double h) {
    if (painter_) painter_->fillRect(x, y, w, h);
}
void Canvas::strokeRect(double x, double y, double w, double h) {
    if (painter_) painter_->strokeRect(x, y, w, h);
}
void Canvas::clearRect(double x, double y, double w, double h) {
    if (painter_) painter_->clearRect(x, y, w, h);
}
void Canvas::beginPath() {
    if (painter_) painter_->beginPath();
}
void Canvas::closePath() {
    if (painter_) painter_->closePath();
}
void Canvas::moveTo(double x, double y) {
    if (painter_) painter_->moveTo(x, y);
}
void Canvas::lineTo(double x, double y) {
    if (painter_) painter_->lineTo(x, y);
}
void Canvas::bezierCurveTo(double c1x, double c1y, double c2x, double c2y, double x, double y) {
    if (painter_) painter_->bezierCurveTo(c1x, c1y, c2x, c2y, x, y);
}
void Canvas::quadraticCurveTo(double cx, double cy, double x, double y) {
    if (painter_) painter_->quadraticCurveTo(cx, cy, x, y);
}
void Canvas::arc(double x, double y, double radius, double startAngle, double endAngle) {
    if (painter_) painter_->arc(x, y, radius, startAngle, endAngle);
}
void Canvas::arcTo(double x1, double y1, double x2, double y2, double radius) {
    if (painter_) painter_->arcTo(x1, y1, x2, y2, radius);
}
void Canvas::rect(double x, double y, double w, double h) {
    if (painter_) painter_->rect(x, y, w, h);
}
void Canvas::roundRect(double x, double y, double w, double h, double radius) {
    if (painter_) painter_->roundRect(x, y, w, h, radius);
}
void Canvas::ellipse(double x, double y, double radiusX, double radiusY) {
    if (painter_) painter_->ellipse(x, y, radiusX, radiusY);
}
void Canvas::circle(double x, double y, double radius) {
    if (painter_) painter_->circle(x, y, radius);
}
void Canvas::fill() {
    if (painter_) painter_->fill();
}
void Canvas::stroke() {
    if (painter_) painter_->stroke();
}
void Canvas::clip(double x, double y, double w, double h) {
    if (painter_) painter_->clip(x, y, w, h);
}
void Canvas::font(double size) {
    if (painter_) painter_->font(detail::Painter::Face::Regular, size);
}
void Canvas::boldFont(double size) {
    if (painter_) painter_->font(detail::Painter::Face::Bold, size);
}
void Canvas::monoFont(double size) {
    if (painter_) painter_->font(detail::Painter::Face::Mono, size);
}
void Canvas::serifFont(double size) {
    if (painter_) painter_->font(detail::Painter::Face::Serif, size);
}
void Canvas::serifItalicFont(double size) {
    if (painter_) painter_->font(detail::Painter::Face::SerifItalic, size);
}
void Canvas::textAlign(TextAlign align) {
    if (painter_) painter_->textAlign(align);
}
void Canvas::textBaseline(TextBaseline baseline) {
    if (painter_) painter_->textBaseline(baseline);
}
void Canvas::fillText(const char* text, double x, double y) {
    if (painter_ && text) painter_->fillText(text, x, y);
}
double Canvas::measureText(const char* text) const {
    return painter_ && text ? painter_->measureText(text) : 0.0;
}
void Canvas::setStroke(int colour, double width) {
    strokeStyle(colour);
    lineWidth(width);
}
void Canvas::align(TextAlign horizontal, TextBaseline vertical) {
    textAlign(horizontal);
    textBaseline(vertical);
}
void Canvas::strokeLine(double x1, double y1, double x2, double y2) {
    beginPath();
    moveTo(x1, y1);
    lineTo(x2, y2);
    stroke();
}
void Canvas::fillRoundRect(double x, double y, double w, double h, double radius) {
    beginPath();
    roundRect(x, y, w, h, radius);
    fill();
}
void Canvas::strokeRoundRect(double x, double y, double w, double h, double radius) {
    beginPath();
    roundRect(x, y, w, h, radius);
    stroke();
}
void Canvas::fillCircle(double x, double y, double radius) {
    beginPath();
    circle(x, y, radius);
    fill();
}
void Canvas::strokeCircle(double x, double y, double radius) {
    beginPath();
    circle(x, y, radius);
    stroke();
}
void Canvas::fillEllipse(double x, double y, double radiusX, double radiusY) {
    beginPath();
    ellipse(x, y, radiusX, radiusY);
    fill();
}
void Canvas::strokeArc(double x, double y, double radius, double startAngle, double endAngle) {
    beginPath();
    arc(x, y, radius, startAngle, endAngle);
    stroke();
}
double Canvas::dialArc(double x, double y, double radius, double norm, double from) {
    const double start = 0.75 * pi, sweep = 1.5 * pi;
    const double at = start + sweep * clamp(norm, 0.0, 1.0);
    const double base = start + sweep * clamp(from, 0.0, 1.0);
    if (std::abs(at - base) > 0.001)
        strokeArc(x, y, radius, std::min(at, base), std::max(at, base));
    return at;
}
void Canvas::shadedPanel(double x, double y, double w, double h, int bottom) {
    linearGradient(0, y, 0, y + h, Theme::surface, bottom);
    fillRoundRect(x, y, w, h, 10);
    setStroke(Theme::line, 1);
    stroke();
    strokeStyle(Theme::lineLit);
    globalAlpha(.5);
    strokeLine(x + 10, y + .5, x + w - 10, y + .5);
    globalAlpha(1);
}
void Canvas::shadedWell(double x, double y, double w, double h, int top, int bottom) {
    linearGradient(0, y, 0, y + h, top, bottom);
    fillRoundRect(x, y, w, h, 6);
    setStroke(Theme::line, 1);
    stroke();
}
void Canvas::heading(const char* text, double x, double y, double size) {
    fillStyle(Theme::text);
    serifFont(size);
    align(TextAlign::Left, TextBaseline::Middle);
    fillText(text, x, y);
}
void Canvas::aside(const char* text, double x, double y, TextAlign edge, double size) {
    fillStyle(Theme::textFaint);
    serifItalicFont(size);
    align(edge, TextBaseline::Middle);
    fillText(text, x, y);
}
void Canvas::label(const char* text, double x, double y, TextAlign edge) {
    fillStyle(Theme::textFaint);
    boldFont(8.5);
    align(edge, TextBaseline::Middle);
    fillText(text, x, y);
}
void Canvas::buttonFace(double x, double y, double w, double h, double radius, int background,
                        bool outline, int ink, double size) {
    fillStyle(background);
    fillRoundRect(x, y, w, h, radius);
    if (outline) {
        setStroke(Theme::line, 1);
        stroke();
    }
    fillStyle(ink);
    boldFont(size);
    align(TextAlign::Center, TextBaseline::Middle);
}
void Canvas::stereoMeter(double x, double y, double w, double leftDb, double rightDb,
                         int background, int low, int high) {
    for (int channel = 0; channel < 2; ++channel) {
        const double db = channel == 0 ? leftDb : rightDb;
        const double row = y + channel * 6;
        fillStyle(background);
        fillRoundRect(x, row, w, 4, 2);
        const double t = clamp((db + 60.) / 60., 0., 1.);
        if (t > 0.) {
            linearGradient(x, 0, x + w, 0, low, db > -.1 ? Theme::alert : high);
            fillRoundRect(x, row, w * t, 4, 2);
        }
    }
}

void Canvas::panel(double x, double y, double w, double h, const char* title) {
    if (painter_) painter_->panel(x, y, w, h, title ? title : "");
}
void Canvas::well(double x, double y, double w, double h) {
    if (painter_) painter_->well(x, y, w, h);
}
void Canvas::meter(double levelDb, double x, double y, double w, double h) {
    if (painter_) painter_->meter(levelDb, x, y, w, h);
}
void Canvas::frequencyGrid(double x, double y, double w, double h, double lowHz, double highHz) {
    if (painter_) painter_->frequencyGrid(x, y, w, h, lowHz, highHz);
}
void Canvas::levelGrid(double x, double y, double w, double h, double lowDb, double highDb,
                       double stepDb) {
    if (painter_) painter_->levelGrid(x, y, w, h, lowDb, highDb, stepDb);
}

namespace {
int slotOf(const Param& p) { return detail::ParamBinding::slot(p); }
}  // namespace

// Match the framework's unmodified keys on every platform. A number pad
// types the same values as the main keyboard.
int detail::normalizeKey(std::uint32_t code) {
    if (code >= 'A' && code <= 'Z') return static_cast<int>(code) + 'a' - 'A';
    if (code >= 0xe060 && code <= 0xe069) return static_cast<int>(code) - 0xe060 + '0';
    if (code >= 0xe071 && code <= 0xe078) return static_cast<int>(code) - 0x40;
    switch (code) {
        case 0xe070:
            return 13;
        case 0xe09f:
            return 127;
        case 0xe0ab:
            return '+';
        case 0xe0ad:
            return '-';
        case 0xe0ac:
        case 0xe0ae:
            return '.';
        default:
            return code <= 0xffff ? static_cast<int>(code) : 0;
    }
}

int detail::editorKey(std::string_view name) {
    if (name.size() == 1 && name.front() >= ' ' && name.front() <= '~')
        return normalizeKey(static_cast<unsigned char>(name.front()));
    if (name == "Backspace") return 8;
    if (name == "Tab") return 9;
    if (name == "Enter") return 13;
    if (name == "Escape") return 27;
    if (name == "Space") return 32;
    if (name == "Delete") return 127;
    constexpr std::string_view navigation[]{"PageUp", "PageDown", "End",   "Home",
                                            "Left",   "Up",       "Right", "Down"};
    for (int i = 0; i < 8; ++i)
        if (name == navigation[i]) return 0xe031 + i;
    return 0;
}

bool Pointer::key(const char* name) const {
    return name && key_ != 0 && key_ == detail::editorKey(name);
}

void Editor::keyInput() {
    if (builder_) builder_->keyInput();
}
void Editor::size(double width, double height) {
    if (builder_) builder_->size(width, height);
}
void Editor::knob(const Param& p, double x, double y, double w, double h) {
    if (builder_) builder_->control(detail::EditorBuilder::Control::Knob, slotOf(p), x, y, w, h);
}
void Editor::slider(const Param& p, double x, double y, double w, double h) {
    if (builder_) builder_->control(detail::EditorBuilder::Control::Slider, slotOf(p), x, y, w, h);
}
void Editor::toggle(const Param& p, double x, double y, double w, double h) {
    if (builder_) builder_->control(detail::EditorBuilder::Control::Toggle, slotOf(p), x, y, w, h);
}
void Editor::choice(const Param& p, double x, double y, double w, double h) {
    if (builder_) builder_->control(detail::EditorBuilder::Control::Choice, slotOf(p), x, y, w, h);
}
void Editor::readout(const Param& p, double x, double y, double w, double h) {
    if (builder_) builder_->control(detail::EditorBuilder::Control::Readout, slotOf(p), x, y, w, h);
}
void Editor::xyPad(const Param& across, const Param& up, double x, double y, double w, double h) {
    if (builder_) builder_->xyPad(slotOf(across), slotOf(up), x, y, w, h);
}
void Editor::envelope(const Param& attack, const Param& decay, const Param& sustain,
                      const Param& release, double x, double y, double w, double h) {
    if (builder_)
        builder_->envelope(slotOf(attack), slotOf(decay), slotOf(sustain), slotOf(release), x, y, w,
                           h);
}
void Editor::file(const AudioFile& f, double x, double y, double w, double h) {
    if (builder_) builder_->file(&f, x, y, w, h);
}
void Editor::file(const Convolver& c, double x, double y, double w, double h) {
    if (builder_) builder_->file(&c, x, y, w, h);
}
void Editor::keyboard(int lowKey, int highKey, double x, double y, double w, double h) {
    if (builder_) builder_->keyboard(lowKey, highKey, x, y, w, h);
}
void Editor::meters(double x, double y, double w, double h) {
    if (builder_) builder_->meters(x, y, w, h);
}

void Editor::routes(double x, double y, double w, double h) {
    if (builder_) builder_->routes(x, y, w, h);
}

void Panel::size(double width, double height) {
    if (builder_) builder_->size(width, height);
}
void Panel::knob(const Param& p, double x, double y) { knob(p, x, y, 36.0); }
void Panel::knob(const Param& p, double x, double y, double size) {
    if (builder_)
        builder_->control(detail::PanelBuilder::Control::Knob, slotOf(p), x, y, size, size);
}
void Panel::slider(const Param& p, double x, double y, double w, double h) {
    if (builder_) builder_->control(detail::PanelBuilder::Control::Slider, slotOf(p), x, y, w, h);
}
void Panel::toggle(const Param& p, double x, double y, double w, double h) {
    if (builder_) builder_->control(detail::PanelBuilder::Control::Toggle, slotOf(p), x, y, w, h);
}
void Panel::choice(const Param& p, double x, double y, double w, double h) {
    if (builder_) builder_->control(detail::PanelBuilder::Control::Choice, slotOf(p), x, y, w, h);
}
void Panel::readout(const Param& p, double x, double y, double w, double h) {
    if (builder_) builder_->control(detail::PanelBuilder::Control::Readout, slotOf(p), x, y, w, h);
}
void Panel::input(const Input& in, double x, double y) {
    if (builder_) builder_->jack(false, detail::PortBinding::slot(in), x, y);
}
void Panel::output(const Output& out, double x, double y) {
    if (builder_) builder_->jack(true, detail::PortBinding::slot(out), x, y);
}
void Panel::display(double x, double y, double w, double h) {
    if (builder_) builder_->display(x, y, w, h);
}

}  // namespace supple::script
