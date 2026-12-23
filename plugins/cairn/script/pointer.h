// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio

int kitHit(const Pointer& p) {
    if (p.over(607, 480, 80, 28)) return kKeys;
    if (p.over(920, 95, 28, 28)) return kPrevious;
    if (p.over(956, 95, 28, 28)) return kNext;
    for (int i = 0; i < 6; ++i) {
        if (p.over(725 + 89 * (i % 3), 292 + 103 * (i / 3), 82, 99)) return kDetail + i;
        if (pad(i) < 0) continue;
        const double x = 724 + 133 * (i % 2);
        const double w = i == 4 && pad(5) < 0 ? 260.0 : 127.0;
        const double y = 157 + (padHeight() + 6.0) * (i / 2);
        if (p.over(x, y, w, padHeight())) {
            velocity = clamp(0.24 + 1.12 * (p.y() - y) / padHeight(), 0.1, 1.0);
            return kPad + pad(i);
        }
    }
    if (p.over(20, 78, 668, 391)) {
        const double x = p.x() - 20, y = p.y() - 78;
        if (badges && !p.shift() && !p.alt() && !p.ctrl()) {
            for (int art : labels) {
                if (abs(x - labelX(art)) <= 14.5 && abs(y - labelY(art)) <= 9.5) {
                    velocity = stage.speed(bodyOf(art), y);
                    return kPad + art;
                }
            }
        }
        const int i = stage.hit(x, y);
        if (i >= 0) {
            velocity = stage.speed(i, y);
            return kPad + stage.playing(i, x, y, p.shift(), p.alt() || p.ctrl());
        }
    }
    return -1;
}

int hitTest(const Pointer& p) {
    if (p.over(880, 7, 124, 60)) return kMain;
    for (int i = 0; i < 3; ++i) {
        if (p.over(354 + i * 92, 19, 92, 37)) return kPage + i;
    }
    for (int i = 0; i < 10; ++i) {
        if (p.over(wheelX[i] - 44, 562, 88, 94)) return kPlayer + i;
    }
    if (page == 0) return kitHit(p);
    if (page == 1) return consoleHit(p);
    velocity = p.shift() ? 0.33 : 0.81;
    return mapHit(p);
}

void cycle(int delta) {
    section = (section + 8 + delta) % 8;
    activeArt = pad(0);
}

void playArt(int art) {
    if (art == heldArt) return;
    if (heldKey >= 0) playNote(heldKey, 0.0, false);
    heldKey = -1;
    heldArt = art;
    if (art < 0) return;
    section = sectionOf(art);
    activeArt = art;
    const int key = mapping(art).index();
    if (key < 0 || articulation(key) != art) return;
    playNote(key, velocity, true);
    heldKey = key;
}

void turn(const Pointer& p, int id) {
    const auto& param = control(id);
    if (p.action() == PointerAction::Wheel) {
        const double perStep = p.shift() ? 0.1 : 1.0;
        if (id >= kFader)
            param.edit(param.value() + perStep * p.wheel());
        else
            param.editNormalized(param.normalized() + 0.013 * perStep * p.wheel());
        return;
    }
    if (p.action() == PointerAction::Press) {
        if (p.doubleClick()) {
            param.reset();
            return;
        }
        dragging = id;
        norm = param.normalized();
        if (id >= kFader) {
            norm = faderY(param.value());
            if (!p.shift() && abs(p.y() - norm) > 12.0 && p.y() <= 421.0) {
                norm = clamp(p.y(), 248.0, 414.0);
                param.edit(faderDb(norm));
            }
        }
        return;
    }
    if (id >= kFader) {
        norm = clamp(norm + p.dy() * (p.shift() ? 0.18 : 1.0), 248.0, 414.0);
        param.edit(faderDb(norm));
    } else {
        norm = clamp(norm + (p.dx() - p.dy()) * (p.shift() ? 0.00073 : 0.0056), 0.0, 1.0);
        param.editNormalized(norm);
    }
}

void keyNumber(const Pointer& p, int art) {
    const auto& entry = mapping(art);
    pending = -1;
    if (p.action() == PointerAction::Wheel) {
        entry.edit(entry.index() + roundToInt(p.wheel()));
    } else if (p.action() == PointerAction::Press) {
        editing = art;
        if (p.doubleClick())
            entry.reset();
        else {
            dragging = kEdit + art;
            norm = entry.value();
        }
    } else {
        norm = clamp(norm + (p.dx() - p.dy()) * (p.shift() ? 0.083 : 0.25), -1.0, 127.0);
        entry.edit(roundToInt(norm));
    }
}

void pressButton(const Pointer& p, int id) {
    if (id >= kListen && id < kOutput) {
        const int strip = (id - kListen) / 2;
        const int state = 2 - (id - kListen) % 2;
        const auto& monitor = channelMonitor(strip);
        monitor.edit(monitor.index() == state ? 0 : state);
    } else if (id >= kOutput && id < kPage) {
        for (int i = 0; i < 8; ++i) {
            if (p.shift() || i == (id - kOutput) / 3) channelOut(i).edit((id - kOutput) % 3);
        }
    } else if (id >= kPage && id < kPrevious)
        page = id - kPage;
    else if (id == kNext || id == kPrevious)
        cycle(id == kNext ? 1 : -1);
    else if (id == kKeys)
        badges = !badges;
    else if (id == kRestore) {
        for (int i = 0; i < 37; ++i) mapping(mapArt(i)).reset();
    }
}

void pointer(const Pointer& p) {
    if (p.action() == PointerAction::Key) {
        if (editing >= 0)
            editMapKey(p);
        else if (p.key("PageUp") || p.key("PageDown"))
            page = (page + (p.key("PageUp") ? 2 : 1)) % 3;
        else if (page == 0 && (p.key("Left") || p.key("Right")))
            cycle(p.key("Left") ? -1 : 1);
        return;
    }
    if (p.action() == PointerAction::Leave || p.action() == PointerAction::Blur) {
        overArt = -1;
        hover = -1;
        if (p.action() == PointerAction::Blur) {
            editing = -1;
            pending = -1;
        }
        return;
    }
    hover = hitTest(p);
    overArt = hover >= kPad && hover < kEdit ? hover - kPad : -1;
    if (p.action() == PointerAction::Release) {
        playArt(-1);
        dragging = -1;
        return;
    }
    if (p.action() == PointerAction::Move) return;
    if (p.action() == PointerAction::Press) {
        editing = -1;
        pending = -1;
    }
    const int id = p.action() == PointerAction::Drag ? dragging : hover;
    if (id < 0) return;
    if (id < kListen)
        turn(p, id);
    else if (id >= kEdit)
        keyNumber(p, id - kEdit);
    else if (id >= kPad && p.action() != PointerAction::Wheel) {
        dragging = id;
        playArt(overArt);
    } else if (p.action() == PointerAction::Press)
        pressButton(p, id);
}
