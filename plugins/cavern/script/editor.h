// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
// Editor members of Cavern. Only controls, meters and the stereo scope
// cross from the playing instance to the one drawing the window.

Ribs ribs;
Entry typing;
Array<Place, kHandles> place;
int hover = -1, dragging = -1, focus = -1;
int endpoint = 0;
bool sliding = false, overPeaks = false, overScope = false;

const Param& control(int i) const {
    if (i == kMix) return mix;
    if (i == kSize) return size;
    if (i == kDecay) return decay;
    if (i == kGap || i == kArrival) return preDelay;
    if (i == kLate) return late;
    if (i == kWidth) return width;
    if (i == kTrim) return trim;
    if (i == kBassTime) return bassTime;
    if (i == kBassCorner) return bassCorner;
    if (i == kAirTime) return airTime;
    if (i == kAirCorner) return airCorner;
    if (i == kLowCut) return lowCut;
    if (i == kHighCut) return highCut;
    if (i == kDiffusion) return diffusion;
    if (i == kRise) return rise;
    if (i == kMotion) return motion;
    if (i == kSpeed) return speed;
    if (i == kDuck) return duck;
    if (i == kRecovery) return recovery;
    return hold;
}

void editor(Editor& e) {
    e.size(960, 642);
    e.keyInput();
    place[kHold].box(852, 15, 90, 32);
    place[kMix].box(644, 78, 146, 146);
    place[kDecay].box(32, 343, 167, 35);
    place[kSize].box(216, 343, 155, 35);
    place[kArrival].box(410, 343, 198, 35);
    for (int i = 0; i < 4; ++i) place[kGap + i].bar(651, 248 + 35 * i, 272, 78, 79);
    place[kBassTime].box(221, 400, 99, 33);
    place[kBassCorner].box(320, 400, 80, 33);
    place[kAirTime].box(422, 400, 83, 33);
    place[kAirCorner].box(505, 400, 98, 33);
    place[kLowCut].bar(34, 581, 267, 70, 81);
    place[kHighCut].bar(334, 581, 267, 70, 81);
    for (int i = 0; i < 6; ++i)
        place[kDiffusion + i].stack(652 + (i % 2) * 145, 413 + (i / 2) * 63);
}

bool hot(int i) const {
    if (dragging >= 0) return dragging == i;
    return hover == i || (hover < 0 && focus == i);
}

double drawingRate() const {
    // The host knows the rate when this window opens. A restart can
    // change it while the same window stays open.
    const double rateHz = displayRate.get();
    return rateHz > 0.0 ? rateHz : sampleRate();
}

int arrivalFrames() const {
    return roundToInt((preDelay + firstArrival(size)) * (drawingRate() * 0.001));
}

void header(Canvas& g) {
    logo(g);
    lettering(g, 9.5, kAsh, TextAlign::Right);
    g.fillText("EARLY", 350, 23);
    g.fillText("LATE", 350, 38);
    levelBar(g, 362, 21, 102, earlyPeak, kAmber);
    levelBar(g, 362, 36, 102, latePeak, kIce);
    pairMeter(g, "WET", 523, wetLeft, wetRight);
    pairMeter(g, "OUT", 700, outputLeft, outputRight);
    holdSwitch(g, place[kHold], hold.on(), hot(kHold));
}

void scope(Canvas& g) {
    const double cx = 863, cy = 146, r = 45;
    const int pos = newest.get();
    const double level = dbToGain(max(-53.0, max(wetLeft.value(), wetRight.value())));
    g.fillStyle(0x0c1a23);
    g.fillCircle(cx, cy, r + 1);
    g.setStroke(kShale, 1.0);
    g.stroke();
    g.strokeCircle(cx, cy, r * 0.52);
    for (int i = 0; i < 4; ++i) {
        const double dx = r * cos(pi * 0.25 * i), dy = r * sin(pi * 0.25 * i);
        g.strokeLine(cx - dx, cy - dy, cx + dx, cy + dy);
    }
    for (int j = 0; j < 160; ++j) {
        const int i = 2 * ((j + pos) % 160);
        const double l = points[i], b = points[i + 1];
        const double x = b - l, y = -l - b;
        const double scale = r / max(1.25 * level, sqrt(x * x + y * y));
        g.fillStyle(kIce);
        g.globalAlpha(0.14 + 0.76 * j / 160.0);
        if (abs(x) + abs(y) > 0.00001) g.fillCircle(cx + scale * x, cy + scale * y, 1.25);
    }
    g.globalAlpha(1.0);
    lettering(g, 9.5, kAsh, TextAlign::Center);
    g.fillText("L", cx - 39, cy - 39);
    g.fillText("R", cx + 39, cy - 39);
    g.fillText("WET FIELD", cx, 85);
    digits(g, 11.0, correlation < -0.1 ? kAmber : kIce, TextAlign::Center);
    if (max(wetLeft.value(), wetRight.value()) > -90.0)
        g.fillText(format("%+.2f", correlation.value()), cx, 208);
    else
        g.fillText("--", cx, 208);
}

void roomValue(Canvas& g, int id, const char* label) {
    const auto& p = place[id];
    const double y = p.y + p.h * 0.5;
    lettering(g, 10.5, hot(id) ? kParchment : kAsh, TextAlign::Left);
    g.fillText(label, p.x + 7.0, y);
    digits(g, 17.5, hot(id) ? kParchment : kAmber, TextAlign::Right);
    g.fillText(control(id).text(), p.x + p.w - 6.0, y);
}

void map(Canvas& g) {
    stone(g, kViewX, kViewY, kViewWidth, 322);
    const double cx = lerp(kWest, kEast, decay.normalized());
    const double cy = lerp(kSouth, kNorth, size.normalized());
    const double energy = clamp((latePeak + 56.0) / 48.0, 0.0, 1.0);
    g.save();
    g.translate(kViewX, kViewY);
    ribs.scene(g, cx - kViewX, cy - kViewY, diffusion, motion, energy, hold.on());
    g.restore();
    g.setStroke(0x344d57, 1.0);
    g.strokeRect(kViewX, kViewY, kViewWidth, kViewHeight);
    digits(g, 10.5, 0xc0d0d0, TextAlign::Right);
    for (int i = 0; i < 5; ++i) {
        const double extent = 2.0 * exp2(i);
        const double py = lerp(kSouth, kNorth, log(extent / 2.0) / log(kMaxSpan / 2.0));
        g.fillText(format("%.0f m", extent), kWest - 14, py);
        g.setStroke(0x7799a3, 1.0);
        g.strokeLine(kWest - 10, py, kWest - 5, py);
    }
    digits(g, 10.5, 0xc0d0d0, TextAlign::Center);
    for (int i = 0; i < 7; ++i) {
        const double sec = 0.25 * exp2(i);
        const double px = lerp(kWest, kEast, log(sec / 0.18) / log(24.0 / 0.18));
        if (i == 0)
            g.fillText("0.25 s", px, kSouth + 24.0);
        else if (i == 1)
            g.fillText("0.5 s", px, kSouth + 24.0);
        else
            g.fillText(format("%.0f s", sec), px, kSouth + 24.0);
        g.setStroke(0x7799a3, 1.0);
        g.strokeLine(px, kSouth + 9, px, kSouth + 13);
    }
    marker(g, cx, cy, hot(kLight), hold.on());
    roomValue(g, kDecay, "DECAY");
    roomValue(g, kSize, "SIZE");
    g.setStroke(kAsh, 1.2);
    g.strokeLine(86, 360, 96, 360);
    g.strokeLine(92.5, 356.5, 96, 360);
    g.strokeLine(92.5, 363.5, 96, 360);
    g.strokeLine(260, 365, 260, 355);
    g.strokeLine(256.5, 358.5, 260, 355);
    g.strokeLine(263.5, 358.5, 260, 355);
    g.setStroke(kShale, 1.0);
    g.strokeLine(207, 350, 207, 373);
    g.strokeLine(393, 350, 393, 373);
    lettering(g, 10.0, hot(kGap) || hot(kArrival) ? kAmber : kAsh, TextAlign::Left);
    g.fillText("FIRST ARRIVAL", 418, 361);
    digits(g, 13.5, kParchment, TextAlign::Right);
    const double nearest = 1000.0 * arrivalFrames() / drawingRate();
    g.fillText(format("%.2f ms", nearest), 595, 361);
}

void strips(Canvas& g) {
    stone(g, 632, 64, 310, 322);
    mixDial(g, place[kMix], mix, hot(kMix), endpoint);
    scope(g);
    g.setStroke(kShale, 1.0);
    g.strokeLine(650, 226, 924, 226);
    for (int i = kGap; i <= kTrim; ++i) {
        const double pivot = i == kWidth ? 0.625 : (i == kTrim ? 2.0 / 3.0 : 0.0);
        fader(g, place[i], control(i), pivot, i == kGap || i == kLate ? kAmber : kIce, hot(i),
              false, false);
    }

    stone(g, 632, 398, 310, 206);
    g.setStroke(kShale, 1.0);
    g.strokeLine(650, 464, 924, 464);
    g.strokeLine(650, 527, 924, 527);
    for (int i = kDiffusion; i <= kRecovery; ++i) {
        const bool dim = (i == kSpeed && motion == 0.0) || (i == kRecovery && duck == 0.0);
        fader(g, place[i], control(i), 0.0, i >= kDuck ? kAmber : kIce, hot(i), dim, i == kSpeed);
    }
    if (reduction > 0.01) {
        g.setStroke(kAmber, 2);
        g.strokeLine(655, 586, 655 + 119.0 * reduction / 18.0, 586);
    }
}

double plotX(double hz) const { return hzToX(hz, 20, 20000, kPlotX, kPlotW); }
double plotY(double factor) const { return kPlotY + kPlotH * (1.0 - 0.5 * factor); }

// The magnitude of the two complementary shelf pairs on a typical flight.
// The points show the asymptotes, and the curve shows what overlaps.
double relativeTime(double w, double bassW, double airW, double exponent,
                    const BendLoss& loss) const {
    const double f2 = w * w, l2 = bassW * bassW, h2 = airW * airW;
    const double body = (l2 * exp(exponent / bassTime) + f2 * exp(exponent)) / (l2 + f2);
    const double top = (h2 + f2 * exp(exponent * (1.0 / airTime - 1.0))) / (h2 + f2);
    return exponent / log(body * top * loss.power(w));
}

void colourReadout(Canvas& g, int i, int colour, const char* title) {
    const auto& p = place[i];
    const double y = p.y + 0.5 * p.h;
    g.font(12.0);
    g.align(TextAlign::Left, TextBaseline::Middle);
    g.fillStyle(kParchment);
    g.fillText(title, p.x + 5, y);
    digits(g, 12, hot(i) ? kParchment : colour, TextAlign::Right);
    g.fillText(control(i).text(), p.x + p.w - 6, y);
    const auto& f = place[i + 1];
    g.fillStyle(hot(i + 1) ? kParchment : colour);
    g.fillText(control(i + 1).text(), f.x + f.w - 5, y);
}

void chart(Canvas& g) {
    stone(g, 18, 398, 600, 206);
    lettering(g, 11.5, kParchment, TextAlign::Left);
    if (hold.on())
        g.fillText("DECAY ON RELEASE", 35, 417);
    else
        g.fillText("DECAY BY FREQUENCY", 35, 417);
    colourReadout(g, kBassTime, kAmber, "Bass");
    colourReadout(g, kAirTime, kIce, "Air");
    g.setStroke(kShale, 1);
    g.strokeLine(410, 410, 410, 425);
    g.fillStyle(0x0a1920);
    g.fillRoundRect(kPlotX - 5, kPlotY - 5, kPlotW + 10, kPlotH + 10, 4);

    const double bottom = kPlotY + kPlotH;
    const double sr = drawingRate();
    const double end = plotX(min(20000.0, sr * 0.49999));
    const double span = end - kPlotX;
    Array<int, 10> labels = {20, 50, 100, 200, 500, 1000, 2000, 5000, 10000, 20000};
    digits(g, 10.0, kAsh, TextAlign::Center);
    for (int i = 0; i < 10; ++i) {
        const int hz = labels[i];
        const double px = plotX(hz);
        g.fillStyle(px <= end ? kAsh : 0x576e77);
        g.setStroke(0x20323c, 0.85);
        g.strokeLine(px, kPlotY, px, bottom);
        if (hz < 1000)
            g.fillText(format("%d", hz), px, bottom + 17.0);
        else
            g.fillText(format("%dk", hz / 1000), px, bottom + 17.0);
    }
    digits(g, 10.0, kAsh, TextAlign::Right);
    for (int i = 0; i < 4; ++i) {
        const double t = 0.25 * exp2(i);
        const double py = plotY(t);
        g.setStroke(i == 2 ? 0x3b5058 : 0x23343b, 0.85);
        g.strokeLine(kPlotX, py, kPlotX + kPlotW, py);
        g.fillText(format("%.2fs", decay * t * 0.001), kPlotX - 12.0, py);
    }

    const double b = warp(bassCorner, sr), a = warp(airCorner, sr);
    const double exponent = -2.0 * kLogThousand * nominalFlight(size) / decay;
    BendLoss loss;
    loss.estimate(sr * 0.001 * kBendMs * motion * motion);
    Array<double, 141> curve;
    g.beginPath();
    g.moveTo(kPlotX, bottom + 4);
    for (int i = 0; i <= 140; ++i) {
        const double px = kPlotX + span * i / 140.0;
        const double freq = xToHz(px, 20, 20000, kPlotX, kPlotW);
        curve[i] = plotY(relativeTime(tan(pi * freq / sr), b, a, exponent, loss));
        g.lineTo(px, curve[i]);
    }
    g.lineTo(end, bottom + 4);
    g.closePath();
    g.globalAlpha(0.42);
    g.linearGradient(0, kPlotY, 0, bottom, 0x65f0d9, 0x193643);
    g.fill();
    g.globalAlpha(1.0);
    g.beginPath();
    g.moveTo(kPlotX, curve[0]);
    for (int i = 1; i <= 140; ++i) g.lineTo(kPlotX + span * i / 140.0, curve[i]);
    g.setStroke(0xc1ebde, 1.9);
    g.stroke();
    for (int i = 0; i < 2; ++i) {
        const bool low = i == 0;
        const int colour = low ? kAmber : kIce;
        const double px = plotX(low ? bassCorner.value() : airCorner.value());
        const double py = plotY(low ? bassTime.value() : airTime.value());
        const double edge = low ? kPlotX : kPlotX + kPlotW;
        guide(g, px, py, 0, bottom - py, colour);
        guide(g, edge, py, px - edge, 0, colour);
        crosshair(g, px, py, colour, hot(low ? kBassPoint : kAirPoint));
    }
    fader(g, place[kLowCut], lowCut, 0.0, kAmber, hot(kLowCut), false, false);
    fader(g, place[kHighCut], highCut, 1.0, kIce, hot(kHighCut), false, false);
}

void footer(Canvas& g) {
    if (typing.id >= 0) {
        if (typing.id == kArrival)
            typing.display(g, arrival);
        else
            typing.display(g, control(typing.id));
        return;
    }
    if (overPeaks && dragging < 0) {
        digits(g, 12, kParchment, TextAlign::Left);
        g.fillText(format("Early %5.1f    Late %5.1f", earlyPeak, latePeak), 24, 623);
        g.fillText(format("Wet L %5.1f  R %5.1f", wetLeft, wetRight), 274, 623);
        g.fillText(format("Out L %5.1f  R %5.1f dBFS", outputLeft, outputRight), 486, 623);
        g.fillStyle(kAmber);
        g.fillText(format("Ducking %.1f dB", reduction), 780, 623);
        return;
    }
    const int id = dragging >= 0 ? dragging : (hover >= 0 ? hover : focus);
    g.font(12);
    g.fillStyle(kAsh);
    g.align(TextAlign::Left, TextBaseline::Middle);
    if (overScope && dragging < 0) {
        g.fillText("Wet stereo field. Mono runs vertically. A horizontal line cancels in mono.", 24,
                   623);
        return;
    }
    if (id == kBassPoint || id == kAirPoint || (id >= kBassTime && id <= kAirCorner))
        g.fillText("Drag a point across to change the corner, up to lengthen that band.", 24, 623);
    else if (id == kMix)
        g.fillText("Click Dry or Wet to hear it alone. Use Wet on a return.", 24, 623);
    else if (id == kHold)
        g.fillText("Catch the tail. Release to let fresh sound into the galleries.", 24, 623);
    else if (hold.on() &&
             (id == kGap || id == kArrival || id == kRise || id == kSize || id == kLight))
        g.fillText("Held. Changes to Size, Pre-delay and Rise wait for release.", 24, 623);
    else if (id == kArrival && focus == kArrival)
        g.fillText(
            format("First echo at %d frames. Arrows move 1 ms. Shift + arrows move one frame.",
                   arrivalFrames()),
            24, 623);
    else if (id == kArrival)
        g.fillText(format("Place the first echo with Pre-delay. Travel alone takes %.2f ms.",
                          firstArrival(size)),
                   24, 623);
    else if (id == kGap)
        g.fillText("First arrival combines the travel time with Pre-delay.", 24, 623);
    else if (id == kLate)
        g.fillText("Move from the first reflections alone to the diffuse tail alone.", 24, 623);
    else if (id == kRise)
        g.fillText("Let the tail build gradually behind the first reflections.", 24, 623);
    else if (id == kDiffusion)
        g.fillText("Scatter the first reflections. Higher settings soften sharp edges.", 24, 623);
    else if (id == kLowCut || id == kHighCut)
        g.fillText("Filter the sound going into the chamber. The dry path stays clear.", 24, 623);
    else if (id == kDuck || id == kRecovery)
        g.fillText("Duck the return while the source plays. Recovery opens it between phrases.", 24,
                   623);
    else if (id == kSpeed || id == kMotion)
        g.fillText("Motion bends the tail and softens the top. Zero keeps the space still.", 24,
                   623);
    else if (id == kWidth)
        g.fillText("Adjust the wet stereo field while keeping the mono sum intact.", 24, 623);
    else if (id == kTrim)
        g.fillText("Adjust the level of the return before Mix.", 24, 623);
    else
        g.fillText(
            "Drag the light across for decay, up for size. Drag the points to shape the tail.", 24,
            623);
    g.align(TextAlign::Right, TextBaseline::Middle);
    if (focus >= 0 && focus < kHold)
        g.fillText("Type a value      Shift for fine control      Double-click to reset", 936, 623);
    else
        g.fillText("Shift for fine control      Double-click to reset", 936, 623);
}

void draw(Canvas& g) {
    g.linearGradient(0, 0, 0, 642, 0x0f1d24, 0x0a131a);
    g.fillRect(0, 0, 960, 642);
    g.lineCap(LineCap::Round);
    g.lineJoin(LineJoin::Round);
    header(g);
    map(g);
    strips(g);
    chart(g);
    footer(g);
}

int locate(const Pointer& p) const {
    if (p.over(kViewX, kViewY, kViewWidth, kViewHeight)) {
        if (p.x() < kWest - 10.0) return kSize;
        if (p.y() > kSouth + 10.0) return kDecay;
        return kLight;
    }
    if (p.over(kPlotX - 8, kPlotY - 9, kPlotW + 16, kPlotH + 20)) {
        const double splitAt = 0.5 * (plotX(bassCorner) + plotX(airCorner));
        return p.x() < splitAt ? kBassPoint : kAirPoint;
    }
    for (int i = 0; i < kHandles; ++i)
        if (place[i].over(p)) return i;
    return -1;
}

void nudge(int id, double by) {
    const auto& knob = control(id);
    knob.editNormalized(clamp(knob.normalized() + by, 0.0, 1.0));
}

void resetPoint(int id) {
    if (id == kLight) {
        decay.reset();
        size.reset();
    } else if (id == kBassPoint) {
        bassCorner.reset();
        bassTime.reset();
    } else if (id == kAirPoint) {
        airCorner.reset();
        airTime.reset();
    } else
        control(id).reset();
}

void aimPoint(const Pointer& p, int id) {
    if (id == kLight) {
        decay.editNormalized((p.x() - kWest) / (kEast - kWest));
        size.editNormalized((kSouth - p.y()) / (kSouth - kNorth));
    } else {
        const double hz = xToHz(p.x(), 20, 20000, kPlotX, kPlotW);
        const double factor = 2.0 - 2.0 * (p.y() - kPlotY) / kPlotH;
        if (id == kBassPoint) {
            bassCorner.edit(hz);
            bassTime.edit(factor);
        } else {
            airCorner.edit(hz);
            airTime.edit(factor);
        }
    }
}

void movePoint(const Pointer& p, int id, double strength) {
    if (id == kLight) {
        nudge(kDecay, p.dx() * strength / (kEast - kWest));
        nudge(kSize, -p.dy() * strength / (kSouth - kNorth));
    } else {
        const double hz = exp(log(1000.0) * p.dx() * strength / kPlotW);
        const double delta = 2.0 * p.dy() * strength / kPlotH;
        if (id == kBassPoint) {
            bassCorner.edit(bassCorner * hz);
            bassTime.edit(bassTime - delta);
        } else {
            airCorner.edit(airCorner * hz);
            airTime.edit(airTime - delta);
        }
    }
}

int part(int id, bool across) const {
    if (id == kLight) return across ? kDecay : kSize;
    if (id == kBassPoint) return across ? kBassCorner : kBassTime;
    if (id == kAirPoint) return across ? kAirCorner : kAirTime;
    return id;
}

void keyboard(const Pointer& p) {
    if (typing.id >= 0) {
        if (p.key("Enter") || p.key("Tab") || p.key("Escape")) {
            if (!p.key("Escape") && typing.count > 0) {
                // The arrival readout includes the distance to the wall.
                // Align a reflection to a beat without resizing the room.
                if (typing.id == kArrival)
                    preDelay.edit(clamp(typing.plain() - firstArrival(size), 0.0, kMaxGap));
                else
                    control(typing.id).edit(typing.plain());
            }
            typing.id = -1;
            if (!p.key("Tab")) return;
        } else {
            typing.key(p);
            return;
        }
    }
    if (focus >= 0 && focus < kHold &&
        (p.digit() >= 0 || p.key(".") || p.key(",") || (p.key("-") && focus == kTrim))) {
        typing.begin(focus);
        typing.key(p);
        return;
    }
    if (p.key("Tab")) {
        const int was = focus >= 0 ? part(focus, true) : (p.shift() ? 0 : -1);
        focus = wrap(was + (p.shift() ? -1 : 1), kHandles);
        hover = -1;
        return;
    }
    if (p.key("Escape")) focus = -1;
    if (focus < 0) return;
    if (focus == kHold && (p.key("Enter") || p.key("Space"))) hold.edit(hold.on() ? 0.0 : 1.0);
    if (p.key("Backspace")) resetPoint(focus);
    const int index = part(focus, p.key("Left") || p.key("Right"));
    if (p.key("Home")) control(index).editNormalized(0);
    if (p.key("End")) control(index).editNormalized(1);
    const bool up = p.key("Right") || p.key("Up");
    if (!up && !p.key("Left") && !p.key("Down")) return;
    const double direction = up ? 1.0 : -1.0;
    if (index == kArrival) {
        const double fineMs = 1000.0 / drawingRate();
        preDelay.edit(clamp(preDelay + direction * (p.shift() ? fineMs : 1.0), 0.0, kMaxGap));
    } else
        nudge(index, direction * (p.shift() ? 0.001 : 0.01));
}

void pointer(const Pointer& p) {
    const auto action = p.action();
    if (action == PointerAction::Key) {
        overScope = overPeaks = false;
        endpoint = 0;
        hover = -1;
        keyboard(p);
        return;
    }
    if (action == PointerAction::Leave || action == PointerAction::Blur) {
        hover = -1;
        overScope = overPeaks = false;
        endpoint = 0;
        if (action == PointerAction::Blur) {
            focus = -1;
            dragging = -1;
            typing.id = -1;
        }
        return;
    }
    hover = locate(p);
    overPeaks = p.over(305, 8, 518, 46);
    overScope = p.over(806, 78, 119, 141);
    endpoint = place[kMix].endpoint(p);
    const double fine = p.shift() ? 0.12 : 1.0;
    if (action == PointerAction::Release) dragging = -1;
    if (action == PointerAction::Wheel && hover >= 0 && hover != kHold) {
        typing.id = -1;
        nudge(part(hover, hover == kLight ? !p.alt() : p.alt()), p.wheel() * 0.018 * fine);
    }
    if (action == PointerAction::Press) {
        focus = hover;
        typing.id = -1;
        dragging = -1;
        if (hover < 0) return;
        if (p.doubleClick()) {
            resetPoint(hover);
            return;
        }
        if (hover == kHold) {
            hold.edit(hold.on() ? 0.0 : 1.0);
            return;
        }
        if (hover == kMix && endpoint != 0) {
            mix.edit(endpoint < 0 ? 0.0 : 1.0);
            return;
        }
        dragging = hover;
        if (hover >= kLight) {
            const double x = hover == kLight ? lerp(kWest, kEast, decay.normalized())
                                             : plotX(control(part(hover, true)));
            const double y = hover == kLight ? lerp(kSouth, kNorth, size.normalized())
                                             : plotY(control(part(hover, false)));
            if (!p.shift() && !p.within(x, y, hover == kLight ? 16.0 : 8.0)) aimPoint(p, hover);
        } else if (hover == kSize && p.y() < kViewY + kViewHeight) {
            sliding = true;
            if (!p.shift()) size.editNormalized((kSouth - p.y()) / (kSouth - kNorth));
        } else if (hover == kDecay && p.y() < kViewY + kViewHeight) {
            sliding = true;
            if (!p.shift()) decay.editNormalized((p.x() - kWest) / (kEast - kWest));
        } else {
            const auto& area = place[hover];
            sliding = area.onTrack(p);
            if (sliding && !p.shift())
                control(hover).editNormalized((p.x() - area.start) / area.width);
        }
    }
    if (action == PointerAction::Drag && dragging >= 0) {
        if (dragging >= kLight)
            movePoint(p, dragging, fine);
        else if (sliding && dragging == kSize)
            nudge(kSize, -fine * p.dy() / (kSouth - kNorth));
        else if (sliding && dragging == kDecay)
            nudge(kDecay, fine * p.dx() / (kEast - kWest));
        else if (sliding)
            nudge(dragging, fine * p.dx() / place[dragging].width);
        else
            nudge(dragging, -fine * p.dy() / 145.0);
    }
}
