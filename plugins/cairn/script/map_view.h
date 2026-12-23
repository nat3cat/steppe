// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio

int mapArt(int row) const {
    int art = 19 + row;
    if (art >= 39) ++art;
    if (art >= 43) ++art;
    if (art >= 48) ++art;
    if (art >= 58) ++art;
    return art;
}

int mapHit(const Pointer& p) const {
    if (p.over(874, 87, 113, 29)) return kRestore;
    for (int row = 0; row < 37; ++row) {
        const double x = 33 + 243 * (row / 10);
        const double y = 131 + 36 * (row % 10);
        const int art = mapArt(row);
        if (p.over(x, y, 167, 31)) return kPad + art;
        if (p.over(x + 170, y, 58, 31)) return kEdit + art;
    }
    return -1;
}

void mapView(Canvas& g) {
    ledge(g, 20, 78, 984, 438, 9.0, 0x223637, 0x192A2C);
    textAt(g, "Note map", 35, 101, kPaper, 22, 3);
    textAt(g, "Play a name. Drag or type a key, then press Enter. Delete unassigns it.", 181, 102,
           kDust, 12.1);
    button(g, 874, 87, 113, 29, false, hover == kRestore, kFlame);
    textAt(g, "Reset map", 930.5, 101.5, kPaper, 11.9, 1, 1);
    int conflicts = 0;
    for (int row = 0; row < 37; ++row) {
        const double x = 33 + 243 * (row / 10);
        const double y = 131 + 36 * (row % 10);
        const int art = mapArt(row);
        const auto& p = mapping(art);
        const int key = p.index();
        const bool disabled = key < 0;
        const bool blocked = !disabled && articulation(key) != art;
        if (blocked) ++conflicts;
        const bool hot = hover == kPad + art;
        const bool focus = editing == art;
        g.fillStyle(hot ? 0x3C5453 : (row % 2 == 0 ? 0x273C3C : 0x213436));
        g.fillRoundRect(x, y, 167, 31, 4.8);
        const int family = sectionOf(art);
        const int colour = family < 4 ? kFlame : (family == 4 ? kMint : kGold);
        g.fillStyle(disabled || blocked ? kRim : colour);
        g.beginPath();
        g.moveTo(x + 10, y + 11);
        g.lineTo(x + 17.3, y + 15.5);
        g.lineTo(x + 10, y + 20);
        g.closePath();
        g.fill();
        textAt(g, p.name(), x + 26, y + 15.5, disabled || blocked ? kDust : kPaper, 12, 1);
        button(g, x + 170, y, 58, 31, focus, hover == kEdit + art, kMint);
        const char* value = key < 0 ? "off" : format("%d", key);
        if (focus && pending >= 0) value = format("%d_", pending);
        textAt(g, value, x + 199, y + 15.5, focus ? kInk : (blocked ? kFlame : kPaper), 13, 2, 1);
        if (blocked && !focus) textAt(g, "!", x + 177, y + 15.5, kFlame, 12.6, 1);
    }
    if (conflicts > 0) {
        textAt(g, "Shared keys", 763, 409, kFlame, 14.6, 1);
        textAt(g, "The earlier assignment plays.", 763, 432, kPaper, 12);
        textAt(g, "Change a marked key to hear it.", 763, 453, kDust, 12);
    } else {
        textAt(g, "Extra keys", 763, 407, kMint, 13, 1);
        textAt(g, articulation(39) == 27 ? "39    Snare 1 wires off" : "39    No alias", 763, 429,
               kDust, 11.5, 2);
        textAt(g, articulation(43) == 41 ? "43    Floor tom" : "43    No alias", 763, 447, kDust,
               11.5, 2);
        textAt(g, articulation(48) == 47 ? "48    Mid tom" : "48    No alias", 763, 465, kDust,
               11.5, 2);
    }
    textAt(g, "Double-click a number for its factory key. Extra keys follow the factory map only.",
           35, 497, kDust, 11.9);
}

void editMapKey(const Pointer& p) {
    if (editing < 0) return;
    const auto& key = mapping(editing);
    const int digit = p.digit();
    if (digit >= 0) {
        const int next = max(0, pending) * 10 + digit;
        if (next <= 127) pending = next;
        return;
    }
    if (p.key("Backspace")) {
        pending = pending < 10 ? -1 : pending / 10;
        return;
    }
    if (p.key("Delete")) key.edit(-1);
    if (p.key("Home")) key.reset();
    if (p.key("Up") || p.key("Down")) key.edit(key.index() + (p.key("Up") ? 1 : -1));
    if (p.key("Enter") || p.key("Tab")) {
        if (pending >= 0) key.edit(pending);
        if (p.key("Tab")) {
            int row = 0;
            while (row < 37 && mapArt(row) != editing) ++row;
            editing = mapArt((row + (p.shift() ? 36 : 1)) % 37);
        } else
            editing = -1;
    }
    if (p.key("Escape")) editing = -1;
    pending = -1;
}
