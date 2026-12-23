// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio

void instructions(Canvas& g) const {
    const Array<const char*, 6> title = {"Shape the registration", "Write it in one pass",
                                         "Pair the manuals",       "Choose the attack",
                                         "Set the motion",         "Change the instrument"};
    const Array<const char*, 18> body = {
        "Pull down for more. Sweep across bars to draw a curve.",
        "Shift locks one bar and Alt moves both sets. The wheels",
        "below light up in green. Shared wheels turn gold.",
        "Press A or B, then type nine digits from 0 to 8. Enter",
        "accepts a shorter edit. Use arrows to move or adjust.",
        "Esc cancels. Shift with A or B lets you hear that set.",
        "Blend the sets or Shift-click the last low key to split.",
        "Channels sends MIDI channel 2 to B, all others to A.",
        "Shift-click To A or To B to exchange both registrations.",
        "In Phrase, release the upper keys to recharge the strike.",
        "Choose Each for a fresh attack on every note. Try the",
        "third harmonic with 888000000 and a short decay.",
        "V steps through vibratos and C through choruses. Space",
        "changes speed and P parks both rotors. The counters",
        "show revolutions per minute in each direction.",
        "W opens Wiring. Type a semitone offset under any bar.",
        "The note below is what middle C plays. Standard restores",
        "the original contacts. Held keys keep their old wiring."};
    plate(g, 15., 76., 1118., 432., 7., green);
    frame(g, 15., 76., 1118., 432., 7., dull);
    for (int i = 0; i < 6; ++i) {
        const double a = i < 3 ? 47. : 604., b = 109. + (i % 3) * 128.;
        g.fillStyle(light(idiv(i, 3)));
        g.serifItalicFont(22.);
        g.align(TextAlign::Left, TextBaseline::Middle);
        g.fillText(title[i], a, b);
        g.fillStyle(cream);
        g.font(15.6);
        for (int j = 0; j < 3; ++j) g.fillText(body[i * 3 + j], a, b + 31. + 22. * j);
    }
    line(g, 574., 105., 574., 451., 1., dull);
    line(g, 45., 463., 1103., 463., 1., dull);
    caption(g,
            "Drag or scroll     ·     Shift for fine control     ·     Click to type     ·     Tab "
            "to move     ·     Arrows to adjust     ·     Double-click to reset",
            574., 485., 13., mint, TextAlign::Center);
}
