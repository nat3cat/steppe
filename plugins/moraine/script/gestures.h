// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio

void pressField(int id, const Pointer& p) {
    if (!lit(id)) return;
    const Field& b = ui.box[id];
    if (b.count > 0) {
        control(id).edit(b.choiceAt(p.x()));
        if (id == 2) target = -1;
        return;
    }
    if (id == 3)
        guide = !guide;
    else if (id == 4)
        zoom.set(0.0, source.frames());
    else if (id == 5 || id == 10 || id == 18 || id == 19 || id == 30)
        control(id).edit(control(id).on() ? 0.0 : 1.0);
    else if (id == 6)
        findHits();
    else if (id == 7)
        divide(parts.index());
    else if (id == 11)
        autoKey();
    else if (id == 12)
        join();
    else if (id == 28) {
        held = id;
        audition(root.index() + (map.index() == 1 ? selected : 0), .93);
    } else if (id == 29 || id == 31) {
        menu = id;
        row = control(id).index();
    } else if (id == 26 || id == 27) {
        held = id;
        target = id - 26;
        previous = edge(target);
    } else if (numeric(id)) {
        focus = id;
        if (p.doubleClick()) {
            if (id == 8)
                divide(16);
            else
                control(id).reset();
            return;
        }
        held = id;
        if (id >= 13 && id <= 16) target = id - 13;
        previous = control(id).normalized();
        if (slider(id) && abs(p.y() - b.middle()) < 10.0 && !p.shift()) {
            previous = clamp((p.x() - (b.x + 9)) / (b.w - 18), 0.0, 1.0);
            setNorm(id, previous);
        }
    }
}

void graphPress(const Pointer& p) {
    const double x = p.x(), y = p.y();
    const int point = roundToInt(zoom.frame(x));
    if (p.doubleClick()) {
        if (map.index() == 1)
            insertCut(point, p.shift());
        else if (flag >= 0 && flag < 4)
            control(13 + flag).reset();
        else
            zoom.scale(4.0, x);
        return;
    }
    if (flag >= 0) {
        if (flag > 4 && p.alt()) {
            removeCut(flag - 4);
            return;
        }
        target = flag;
        held = 52;
        previous = edge(flag);
        return;
    }
    if (p.ctrl()) {
        pan = true;
        held = 51;
        origin = zoom.a;
        return;
    }
    if (map.index() == 1) {
        const int part = pieceAt(point);
        if (part >= 0) {
            selected = part;
            held = 55;
            audition(root.index() + selected, .93);
        }
        return;
    }
    if (holding() && abs(y - 179) < 15 && !p.alt()) {
        target = 4;
        held = 52;
        moveEdge(4, point, true);
        previous = point;
        return;
    }
    held = 53;
    pairLoop = p.alt();
    anchor = point;
}

void pointer(const Pointer& p) {
    zoom.reset(source);
    ui.set(map.index() == 1, engine.index());
    const double x = p.x(), y = p.y();
    if (p.action() == PointerAction::Key) {
        feedback = 0;
        keyPress(p);
        return;
    }
    if (p.action() == PointerAction::Leave || p.action() == PointerAction::Blur) {
        hover = 0;
        flag = -1;
        mouse = -100.0;
        if (p.action() == PointerAction::Blur) {
            menu = 0;
            entry.start(0);
            focus = 0;
            held = 0;
            audition(-1, 0.0);
        }
        return;
    }
    mouse = x;
    heightAt = y;
    const bool graph = !guide && source.loaded() && p.over(west - 4, 86, spanX + 8, 189);
    hover = ui.at(x, y);
    flag = graph ? nearestFlag(x, y) : -1;
    if (menu > 0) {
        const Field& b = ui.box[menu];
        const int n = menu == 29 ? 8 : 6;
        row = p.over(b.x, b.y - n * 25, b.w, n * 25)
                  ? clamp(floorToInt((y - b.y) / 25.0) + n, 0, n - 1)
                  : -1;
        if (p.action() == PointerAction::Press) {
            if (row >= 0) control(menu).edit(row);
            menu = 0;
        }
        return;
    }
    if (p.action() == PointerAction::Wheel) {
        feedback = 0;
        if (graph || (!guide && p.over(west, 278, spanX, 30))) {
            if (p.shift())
                zoom.set(zoom.a - .08 * p.wheel() * (zoom.b - zoom.a), zoom.b - zoom.a);
            else
                zoom.scale(p.wheel(), x);
        } else if (hover > 0 && numeric(hover))
            adjust(hover, p.wheel(), p.shift(), true);
        else if (hover == 29 || hover == 31 || hover == 1 || hover == 2 || hover == 20 ||
                 hover == 42)
            if (lit(hover)) control(hover).edit(control(hover).index() + p.wheel());
        return;
    }
    if (p.action() == PointerAction::Press) {
        accept();
        held = 0;
        focus = 0;
        target = -1;
        feedback = 0;
        oldX = x;
        oldY = y;
        pan = false;
        if (guide && p.over(0, 60, 1104, 250))
            guide = false;
        else if (graph)
            graphPress(p);
        else if (!guide && source.loaded() && p.over(west, 278, spanX, 30)) {
            if (p.doubleClick())
                zoom.set(0.0, source.frames());
            else {
                held = 51;
                if (x < zoom.bar(zoom.a) || x > zoom.bar(zoom.b))
                    zoom.set((x - west) * source.frames() / spanX - .5 * (zoom.b - zoom.a),
                             zoom.b - zoom.a);
                origin = zoom.a;
            }
        } else if (hover > 0)
            pressField(hover, p);
        else if (p.over(21, 641, 1062, 49)) {
            held = 54;
            pianoPress(x, y, p.shift());
        } else if (p.over(403, 440, 292, 58)) {
            held = 56;
            const double a = 411 + 70 * attack.normalized();
            const double b = a + 7 + 75 * decay.normalized();
            const double c = 615 + 70 * release.normalized();
            focus = x < (a + b) * .5 ? 38 : x < (b + 608) * .5 ? 39 : x < (608 + c) * .5 ? 40 : 41;
            previous = control(focus).normalized();
        }
        return;
    }
    if (p.action() == PointerAction::Drag) {
        const double dx = x - oldX, dy = y - oldY;
        const double fineScale = p.shift() ? .1 : 1.0;
        const double timeMove = dx * (zoom.b - zoom.a) / spanX;
        if (held == 51)
            zoom.set(origin + (pan ? -timeMove : dx * source.frames() / spanX), zoom.b - zoom.a);
        else if (held == 52)
            moveEdge(target, previous + timeMove * fineScale, p.shift());
        else if (held == 53 && abs(dx) > 1.0) {
            int a = clamp(roundToInt(min(anchor, zoom.frame(x))), 0, source.frames() - 1);
            int b = clamp(roundToInt(max(anchor, zoom.frame(x))), a + 1, source.frames());
            const double size = source.frames();
            if (snap.on() && !p.shift()) {
                const int nearBy =
                    min(roundToInt((zoom.b - zoom.a) * .0065), roundToInt(sampleRate() * .003));
                a = crossing(source, a, nearBy);
                b = max(a + 1, crossing(source, b, nearBy));
            }
            if (pairLoop && outFrame() - inFrame() >= 2) {
                once.edit(0);
                loop.edit(1);
                a = clamp(a, inFrame(), outFrame() - 2);
                b = clamp(b, a + 2, outFrame());
                loopIn.edit(a / size);
                loopOut.edit(b / size);
            } else {
                begin.edit(a / size);
                end.edit(b / size);
            }
            target = (pairLoop ? 2 : 0) + (dx > 0.0 ? 1 : 0);
        } else if (held == 54 && p.over(21, 641, 1062, 49))
            pianoPress(x, y, p.shift());
        else if (held == 55) {
            const int piece = pieceAt(roundToInt(zoom.frame(x)));
            if (piece >= 0) {
                selected = piece;
                audition(root.index() + piece, .93);
            }
        } else if (held == 56) {
            if (focus == 38) attack.editNormalized(previous + fineScale * dx / 70.0);
            if (focus == 39) decay.editNormalized(previous + fineScale * dx / 75.0);
            if (focus == 39 || focus == 40) sustain.edit((490 - y) / 44);
            if (focus == 41) release.editNormalized(previous + fineScale * dx / 70.0);
        } else if (held == 26 || held == 27)
            moveEdge(held - 26, previous + (dx - dy) * .0025 * source.frames() * fineScale,
                     p.shift());
        else if (held > 0 && held <= 47 && numeric(held)) {
            const double delta =
                slider(held) ? dx / (ui.box[held].w - 18) - dy / 212.0 : (dx - dy) / 196.0;
            setNorm(held, clamp(previous + fineScale * delta, 0.0, 1.0));
        }
        return;
    }
    if (p.action() == PointerAction::Release) {
        audition(-1, 0.0);
        held = 0;
    }
}
