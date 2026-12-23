// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio

int bankAt(double x, double y) const {
    if (y < 442 || y > 477 || x < 46 || x >= 590) return -1;
    return floorToInt((x - 46) / 34);
}
int menuAt(double x, double y) const {
    if (x < 15 || x >= 207 || y < 222 || y >= 510) return -1;
    return floorToInt((y - 222) / 32);
}
void clearGesture() {
    dragBand = -1;
    field = 0;
    reach = false;
    thresholdBar = false;
    box = false;
    dragged = false;
    clickEdit = false;
    toggling = false;
    anchor = 0;
}
void toggleMark(int i) {
    selected[i] = !selected[i];
    if (selected[i])
        focus = i;
    else if (focus == i) {
        for (int j = 0; j < kBands; ++j)
            if (selected[j] && bands[j].enabled.on()) {
                focus = j;
                return;
            }
        selected[i] = true;
    }
}
void press(const Pointer& p) {
    clearGesture();
    finishEntry();
    if (help || p.over(1006, 7, 48, 43) || p.over(945, 608, 110, 32)) {
        help = !help;
        return;
    }
    if (menu) {
        const int picked = menuAt(mouseX, mouseY);
        if (picked >= 0) changeShape(picked);
        menu = false;
        return;
    }
    const bool createdHere = fresh && abs(mouseX - startX) < 5 && abs(mouseY - startY) < 5;
    fresh = false;
    startX = mouseX;
    startY = mouseY;
    const int active = current();
    field = hitField(p);
    if (field > 0) {
        if (p.doubleClick()) {
            control(max(0, active), field).reset();
            field = 0;
        } else
            clickEdit = true;
        return;
    }
    if (p.y() < 58) {
        if (p.over(213, 10, 213, 36)) {
            const int m = floorToInt((p.x() - 213.0) / 71.0);
            monitor.edit(m == 0 ? 0 : 3 - m);
            solo.reset();
        }
        if (p.over(439, 10, 80, 36)) match.edit(match.on() ? 0.0 : 1.0);
        if (p.over(735, 7, 111, 43)) {
            source.edit(wrap(source.index() + (p.shift() ? -1 : 1), 4));
            pin = false;
        }
        if (p.over(849, 7, 43, 43)) pin = !pin;
        if (p.over(897, 7, 102, 43)) zoom = wrap(zoom + (p.shift() ? -1 : 1), 4);
        return;
    }
    const int slot = bankAt(p.x(), p.y());
    if (slot >= 0) {
        if (!bands[slot].enabled.on())
            create(slot, freqAt(kX + kW * (slot + 1) / 17.0), 0.0, kBell);
        else if (p.ctrl())
            toggleMark(slot);
        else {
            selectOne(slot);
            if (p.doubleClick() || p.alt()) bypassNodes();
        }
        if (pointX(slot) < kX || pointX(slot) > kX + kW) fullView();
        return;
    }
    if (p.over(10, 442, 34, 35)) {
        create(freeSlot(), freqAt(kX + 0.5 * kW), 0.0, kBell);
        return;
    }
    if (p.over(771, 442, 155, 35)) {
        tilt = tilt == 0.0 ? 3.0 : tilt == 3.0 ? 4.5 : 0.0;
        return;
    }
    if (p.over(936, 442, 117, 35)) {
        fullView();
        return;
    }
    const int hit = nearest(mouseX, mouseY);
    const int extent = rangeAt(mouseX, mouseY);
    if (extent >= 0 && hit < 0) {
        if (!chosen(extent)) selectOne(extent);
        focus = extent;
        dragBand = extent;
        reach = true;
        return;
    }
    if (hit >= 0 || p.over(kX, kY, kW, kH)) {
        if (hit >= 0) {
            if (p.ctrl()) {
                if (focus < 0 && active >= 0) selectOne(active);
                toggleMark(hit);
                return;
            }
            if (!chosen(hit)) selectOne(hit);
            focus = hit;
            selected[hit] = true;
            if (p.doubleClick()) {
                if (!createdHere) removeSelection();
                return;
            }
            dragBand = hit;
            toggling = p.alt();
        } else if (p.ctrl()) {
            box = true;
            selectOne(-1);
        } else {
            int type = kBell;
            const double f = freqAt(mouseX);
            if (p.alt())
                type = p.shift() ? (f < 1000.0 ? kLowCut : kHighCut)
                                 : (f < 1000.0 ? kLowShelf : kHighShelf);
            dragBand = freeSlot();
            create(dragBand, f, gainAt(mouseY), type);
            fresh = true;
        }
        return;
    }
    if (active < 0) {
        if (p.over(22, 526, 1016, 60)) {
            const int choice = clamp(floorToInt((mouseX - 22) / 169.33), 0, 5);
            const Array<int, 6> types = {kLowCut, kLowShelf, kBell, kNotch, kHighShelf, kHighCut};
            const Array<double, 6> corners = {70.0, 130.0, 1000.0, 50.0, 8000.0, 15000.0};
            create(0, corners[choice], 0.0, types[choice]);
        }
        return;
    }
    const auto& b = bands[active];
    if (p.over(14, 489, 86, 30)) bypassNodes();
    if (p.over(101, 489, 62, 30)) auditionNode(active);
    if (p.over(164, 489, 35, 30)) removeSelection();
    if (p.over(16, 522, 182, 38)) menu = true;
    if (p.over(16, 566, 180, 30)) {
        const int where = floorToInt((mouseX - 16.0) / 36.0);
        for (int i = 0; i < kBands; ++i)
            if (chosen(i)) bands[i].channel.edit(where);
    }
    if (p.over(339, 503, 124, 88) && isEdge(b.shape.index()))
        b.slope.edit(wrap(b.slope.index() + (p.shift() ? -1 : 1), 8));
    if (p.over(612, 487, 132, 36)) dynamics();
    if (p.over(748, 487, 117, 36) && b.dynamic.on() && hasGain(b.shape.index())) {
        thresholdBar = true;
        b.threshold.edit((mouseX - 857.0) * 90.0 / 101.0);
    }
    if (p.over(922, 487, 123, 36) && b.dynamic.on() && hasGain(b.shape.index()))
        b.key.edit(1 - b.key.index());
}
void drag(const Pointer& p) {
    dragged = dragged || hypot(mouseX - startX, mouseY - startY) >= 2.0;
    if (box) {
        focus = -1;
        for (int j = 0; j < kBands; ++j) {
            selected[j] = bands[j].enabled.on() && pointX(j) >= min(mouseX, startX) &&
                          pointX(j) <= max(mouseX, startX) && pointY(j) >= min(mouseY, startY) &&
                          pointY(j) <= max(mouseY, startY);
            if (selected[j]) focus = j;
        }
        return;
    }
    if (thresholdBar) {
        if (current() >= 0) bands[current()].threshold.edit((mouseX - 857.0) * 90.0 / 101.0);
        return;
    }
    const double fine = p.shift() ? 0.12 : 1.0;
    if (reach) {
        adjust(kRange, -p.dy() * (2.0 * span() / kH) * fine);
        return;
    }
    if (field) {
        if (!dragged) return;
        shiftField(max(current(), 0), field, (p.dx() - p.dy()) * fine * 0.004);
        return;
    }
    if (dragBand < 0 || (!dragged && toggling)) return;
    if (p.alt() && !fresh && anchor == 0 && dragged)
        anchor = abs(mouseX - startX) > abs(mouseY - startY) ? 1 : 2;
    if (!p.alt()) anchor = 0;
    if (anchor != 2 && p.dx() != 0.0)
        adjust(kFrequency, p.dx() * log2(hiHz() / loHz()) / kW * fine);
    if (anchor != 1 && p.dy() != 0.0) {
        if (hasGain(bands[dragBand].shape.index()))
            adjust(kGain, -p.dy() * (2 * span() / kH) * fine);
        else
            adjust(kWidthQ, -p.dy() * 0.017 * fine);
    }
}
void wheel(const Pointer& p) {
    if (help || menu || entry.field) return;
    const int active = current();
    const int hit = nearest(p.x(), p.y());
    const int f = hitField(p);
    const double n = p.wheel() * (p.shift() ? 0.15 : 1.0);
    if (f > 0) {
        shiftField(max(0, active), f, n * 0.015);
    } else if (hit >= 0 && !p.ctrl()) {
        if (!chosen(hit)) selectOne(hit);
        if (isEdge(bands[hit].shape.index()) && !p.alt()) {
            const int step = p.wheel() > 0.0 ? 1 : -1;
            bands[hit].slope.edit(clamp(bands[hit].slope.index() + step, 0, 7));
        } else
            adjust(kWidthQ, n * 0.15);
    } else if (p.over(kX, kY, kW, kH)) {
        if (p.ctrl())
            zoom = clamp(zoom + (n > 0.0 ? -1 : 1), 0, 3);
        else
            zoomAround(p.x(), n);
    } else if (active >= 0 && p.over(16, 522, 182, 38)) {
        changeShape(wrap(bands[active].shape.index() + (p.wheel() < 0.0 ? 1 : -1), 9));
    } else if (active >= 0 && p.over(339, 503, 124, 88) && isEdge(bands[active].shape.index())) {
        bands[active].slope.edit(clamp(bands[active].slope.index() + (n > 0.0 ? 1 : -1), 0, 7));
    }
}
void pointer(const Pointer& p) {
    if (p.action() == PointerAction::Blur) {
        clearGesture();
        menu = false;
        entry.start(0);
        return;
    }
    if (p.action() == PointerAction::Key) {
        keyboard(p);
        return;
    }
    hovering = p.action() != PointerAction::Leave;
    mouseX = p.x();
    mouseY = p.y();
    if (p.action() == PointerAction::Press) press(p);
    if (p.action() == PointerAction::Drag) drag(p);
    if (p.action() == PointerAction::Wheel) wheel(p);
    if (p.action() == PointerAction::Release) {
        if (toggling && !dragged) bypassNodes();
        if (clickEdit && !dragged) entry.start(field);
        clearGesture();
    }
}
