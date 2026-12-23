// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio

void factoryPatches(Patches& p) {
    p.add("Brine · Broken beat");
    p.add("Jetty · Loose wires").set(scatter, 9).set(output, -10.5);
    p.file(sound1, "factory:swamp.flac").set(zones[0].cut, 3);
    p.file(sound2, "factory:beech.flac").set(zones[1].pitch, -4);
    p.file(sound3, "factory:wire.flac").set(zones[2].pan, 0);
    p.file(sound4, "factory:palms.flac").set(zones[3].level, -1.5);
    p.file(sound5, "factory:tap.flac").set(zones[4].pitch, -5);
    p.file(sound6, "factory:rim.flac").set(zones[5].pitch, 2);
    p.file(sound7, "factory:lift.flac").set(zones[6].level, 1);
    p.file(sound8, "factory:open.flac").set(zones[7].pan, -4);
    p.file(sound9, "factory:can.flac").set(zones[8].pitch, -3);
    p.file(sound10, "factory:ferry.flac");
    p.file(sound11, "factory:pips.flac");
    p.file(sound12, "factory:shake.flac");
    p.file(sound13, "factory:pool.flac").set(zones[12].pitch, -3);
    p.file(sound14, "factory:tide.flac").set(zones[13].level, -6);
    p.file(sound15, "factory:copper.flac").set(zones[14].pitch, 4);
    p.file(sound16, "factory:weld.flac").set(zones[15].level, -10);
    p.add("Brine · Main and eight pairs").set(mirror, 1);
    p.set(zones[0].bus, 1);
    p.set(zones[1].bus, 3);
    p.set(zones[2].bus, 2);
    p.set(zones[3].bus, 2);
    p.set(zones[4].bus, 4);
    p.set(zones[5].bus, 3);
    p.set(zones[6].bus, 5);
    p.set(zones[7].bus, 5);
    p.set(zones[8].bus, 4);
    p.set(zones[9].bus, 3);
    p.set(zones[10].bus, 6);
    p.set(zones[11].bus, 6);
    p.set(zones[12].bus, 7);
    p.set(zones[13].bus, 7);
    p.set(zones[14].bus, 8);
    p.set(zones[15].bus, 8);
    p.add("Breakwater · Small radio")
        .set(brightness, -2.27)
        .set(scatter, 31)
        .set(transpose, -2)
        .set(output, -6);
    p.set(zones[0].pitch, 2);
    p.set(zones[1].pan, 0);
    p.set(zones[2].pitch, 6).set(zones[2].decay, 156);
    p.set(zones[3].pitch, -4).set(zones[3].offset, 18);
    p.set(zones[4].decay, 115);
    p.set(zones[5].pan, 0);
    p.set(zones[6].pitch, -6);
    p.set(zones[7].decay, 302);
    p.set(zones[8].decay, 117);
    p.set(zones[11].pan, 0);
    p.set(zones[12].pitch, -19);
    p.set(zones[13].pitch, -19);
    p.set(zones[14].pitch, 2).set(zones[14].decay, 162);
    p.set(zones[15].decay, 271);
    p.add("Turnstones · Two hands").set(scatter, 18);
    p.set(zones[0].take, 1);
    p.set(zones[1].take, 1);
    p.set(zones[2].take, 1);
    p.set(zones[3].take, 1);
    p.set(zones[4].take, 1);
    p.set(zones[5].take, 1);
    p.set(zones[6].take, 1);
    p.set(zones[7].take, 1);
    p.file(sound9, "factory:swamp.flac")
        .set(zones[8].take, 1)
        .set(zones[8].root, 36)
        .set(zones[8].role, 1)
        .set(zones[8].low, 36)
        .set(zones[8].high, 36)
        .set(zones[8].pan, 0)
        .set(zones[8].level, 0)
        .set(zones[8].cut, 0);
    p.file(sound10, "factory:beech.flac")
        .set(zones[9].take, 1)
        .set(zones[9].root, 37)
        .set(zones[9].role, 2)
        .set(zones[9].low, 37)
        .set(zones[9].high, 37)
        .set(zones[9].pan, 13)
        .set(zones[9].level, -1)
        .set(zones[9].cut, 0);
    p.file(sound11, "factory:wire.flac")
        .set(zones[10].take, 1)
        .set(zones[10].root, 38)
        .set(zones[10].role, 3)
        .set(zones[10].low, 38)
        .set(zones[10].high, 38)
        .set(zones[10].pan, -5)
        .set(zones[10].level, -3)
        .set(zones[10].cut, 0);
    p.file(sound12, "factory:palms.flac")
        .set(zones[11].take, 1)
        .set(zones[11].root, 39)
        .set(zones[11].role, 4)
        .set(zones[11].low, 39)
        .set(zones[11].high, 39)
        .set(zones[11].pan, 8)
        .set(zones[11].level, 0)
        .set(zones[11].cut, 0);
    p.file(sound13, "factory:tap.flac")
        .set(zones[12].take, 1)
        .set(zones[12].root, 40)
        .set(zones[12].role, 5)
        .set(zones[12].low, 40)
        .set(zones[12].high, 40)
        .set(zones[12].pan, -13)
        .set(zones[12].level, -4)
        .set(zones[12].cut, 0);
    p.file(sound14, "factory:rim.flac")
        .set(zones[13].take, 1)
        .set(zones[13].root, 41)
        .set(zones[13].role, 6)
        .set(zones[13].low, 41)
        .set(zones[13].high, 41)
        .set(zones[13].pan, 8)
        .set(zones[13].level, -2)
        .set(zones[13].cut, 0);
    p.file(sound15, "factory:lift.flac")
        .set(zones[14].take, 1)
        .set(zones[14].root, 42)
        .set(zones[14].role, 7)
        .set(zones[14].low, 42)
        .set(zones[14].high, 42)
        .set(zones[14].pan, -9)
        .set(zones[14].level, -2)
        .set(zones[14].cut, 1);
    p.file(sound16, "factory:open.flac")
        .set(zones[15].take, 1)
        .set(zones[15].root, 43)
        .set(zones[15].role, 8)
        .set(zones[15].low, 43)
        .set(zones[15].high, 43)
        .set(zones[15].pan, -10)
        .set(zones[15].level, -5)
        .set(zones[15].cut, 1);
    p.add("Two tides · Layers").set(output, -9.5);
    p.set(zones[0].loud, 82).set(zones[0].blend, 14);
    p.set(zones[1].loud, 82).set(zones[1].blend, 14);
    p.set(zones[2].loud, 82).set(zones[2].blend, 14);
    p.set(zones[3].loud, 82).set(zones[3].blend, 14);
    p.set(zones[4].loud, 82).set(zones[4].blend, 14);
    p.set(zones[5].loud, 82).set(zones[5].blend, 14);
    p.set(zones[6].loud, 82).set(zones[6].blend, 14);
    p.set(zones[7].loud, 82).set(zones[7].blend, 14);
    p.file(sound9, "factory:swamp.flac")
        .set(zones[8].soft, 83)
        .set(zones[8].blend, 14)
        .set(zones[8].root, 36)
        .set(zones[8].role, 1)
        .set(zones[8].low, 36)
        .set(zones[8].high, 36)
        .set(zones[8].pan, 0)
        .set(zones[8].level, 0)
        .set(zones[8].cut, 0);
    p.file(sound10, "factory:beech.flac")
        .set(zones[9].soft, 83)
        .set(zones[9].blend, 14)
        .set(zones[9].root, 37)
        .set(zones[9].role, 2)
        .set(zones[9].low, 37)
        .set(zones[9].high, 37)
        .set(zones[9].pan, 13)
        .set(zones[9].level, -1)
        .set(zones[9].cut, 0);
    p.file(sound11, "factory:wire.flac")
        .set(zones[10].soft, 83)
        .set(zones[10].blend, 14)
        .set(zones[10].root, 38)
        .set(zones[10].role, 3)
        .set(zones[10].low, 38)
        .set(zones[10].high, 38)
        .set(zones[10].pan, 0)
        .set(zones[10].level, -3)
        .set(zones[10].cut, 0);
    p.file(sound12, "factory:palms.flac")
        .set(zones[11].soft, 83)
        .set(zones[11].blend, 14)
        .set(zones[11].root, 39)
        .set(zones[11].role, 4)
        .set(zones[11].low, 39)
        .set(zones[11].high, 39)
        .set(zones[11].pan, 8)
        .set(zones[11].level, 0)
        .set(zones[11].cut, 0);
    p.file(sound13, "factory:tap.flac")
        .set(zones[12].soft, 83)
        .set(zones[12].blend, 14)
        .set(zones[12].root, 40)
        .set(zones[12].role, 5)
        .set(zones[12].low, 40)
        .set(zones[12].high, 40)
        .set(zones[12].pan, -13)
        .set(zones[12].level, -4)
        .set(zones[12].cut, 0);
    p.file(sound14, "factory:rim.flac")
        .set(zones[13].soft, 83)
        .set(zones[13].blend, 14)
        .set(zones[13].root, 41)
        .set(zones[13].role, 6)
        .set(zones[13].low, 41)
        .set(zones[13].high, 41)
        .set(zones[13].pan, 8)
        .set(zones[13].level, -2)
        .set(zones[13].cut, 0);
    p.file(sound15, "factory:lift.flac")
        .set(zones[14].soft, 83)
        .set(zones[14].blend, 14)
        .set(zones[14].root, 42)
        .set(zones[14].role, 7)
        .set(zones[14].low, 42)
        .set(zones[14].high, 42)
        .set(zones[14].pan, -9)
        .set(zones[14].level, -2)
        .set(zones[14].cut, 1);
    p.file(sound16, "factory:open.flac")
        .set(zones[15].soft, 83)
        .set(zones[15].blend, 14)
        .set(zones[15].root, 43)
        .set(zones[15].role, 8)
        .set(zones[15].low, 43)
        .set(zones[15].high, 43)
        .set(zones[15].pan, -10)
        .set(zones[15].level, -5)
        .set(zones[15].cut, 1);
    p.add("Ocean drums · Tin pan").set(scatter, 1.2).set(bend, 4).set(output, -12);
    p.file(sound1, "factory:pan-43a.flac")
        .set(zones[0].role, "pan")
        .set(zones[0].low, 0)
        .set(zones[0].high, 48)
        .set(zones[0].root, 43)
        .set(zones[0].mode, "gate")
        .set(zones[0].release, 497)
        .set(zones[0].velocity, 74)
        .set(zones[0].loud, 77)
        .set(zones[0].blend, 11)
        .set(zones[0].take, 1)
        .set(zones[0].cut, 0)
        .set(zones[0].pan, -21)
        .set(zones[0].level, 0);
    p.file(sound2, "factory:pan-43b.flac")
        .set(zones[1].role, "pan")
        .set(zones[1].low, 0)
        .set(zones[1].high, 48)
        .set(zones[1].root, 43)
        .set(zones[1].mode, "gate")
        .set(zones[1].release, 497)
        .set(zones[1].velocity, 74)
        .set(zones[1].loud, 77)
        .set(zones[1].blend, 11)
        .set(zones[1].take, 1)
        .set(zones[1].cut, 0)
        .set(zones[1].pan, -21)
        .set(zones[1].level, 0);
    p.file(sound3, "factory:pan-43c.flac")
        .set(zones[2].role, "pan")
        .set(zones[2].low, 0)
        .set(zones[2].high, 48)
        .set(zones[2].root, 43)
        .set(zones[2].mode, "gate")
        .set(zones[2].release, 497)
        .set(zones[2].velocity, 74)
        .set(zones[2].soft, 78)
        .set(zones[2].blend, 11)
        .set(zones[2].take, 2)
        .set(zones[2].cut, 0)
        .set(zones[2].pan, -21)
        .set(zones[2].level, 0);
    p.file(sound4, "factory:pan-43d.flac")
        .set(zones[3].role, "pan")
        .set(zones[3].low, 0)
        .set(zones[3].high, 48)
        .set(zones[3].root, 43)
        .set(zones[3].mode, "gate")
        .set(zones[3].release, 497)
        .set(zones[3].velocity, 74)
        .set(zones[3].soft, 78)
        .set(zones[3].blend, 11)
        .set(zones[3].take, 2)
        .set(zones[3].cut, 0)
        .set(zones[3].pan, -21)
        .set(zones[3].level, 0);
    p.file(sound5, "factory:pan-53a.flac")
        .set(zones[4].role, "pan")
        .set(zones[4].low, 49)
        .set(zones[4].high, 58)
        .set(zones[4].root, 53)
        .set(zones[4].mode, "gate")
        .set(zones[4].release, 497)
        .set(zones[4].velocity, 74)
        .set(zones[4].loud, 77)
        .set(zones[4].blend, 11)
        .set(zones[4].take, 1)
        .set(zones[4].cut, 0)
        .set(zones[4].pan, -6)
        .set(zones[4].level, 0.17);
    p.file(sound6, "factory:pan-53b.flac")
        .set(zones[5].role, "pan")
        .set(zones[5].low, 49)
        .set(zones[5].high, 58)
        .set(zones[5].root, 53)
        .set(zones[5].mode, "gate")
        .set(zones[5].release, 497)
        .set(zones[5].velocity, 74)
        .set(zones[5].loud, 77)
        .set(zones[5].blend, 11)
        .set(zones[5].take, 1)
        .set(zones[5].cut, 0)
        .set(zones[5].pan, -6)
        .set(zones[5].level, 0);
    p.file(sound7, "factory:pan-53c.flac")
        .set(zones[6].role, "pan")
        .set(zones[6].low, 49)
        .set(zones[6].high, 58)
        .set(zones[6].root, 53)
        .set(zones[6].mode, "gate")
        .set(zones[6].release, 497)
        .set(zones[6].velocity, 74)
        .set(zones[6].soft, 78)
        .set(zones[6].blend, 11)
        .set(zones[6].take, 2)
        .set(zones[6].cut, 0)
        .set(zones[6].pan, -6)
        .set(zones[6].level, -0.4);
    p.file(sound8, "factory:pan-53d.flac")
        .set(zones[7].role, "pan")
        .set(zones[7].low, 49)
        .set(zones[7].high, 58)
        .set(zones[7].root, 53)
        .set(zones[7].mode, "gate")
        .set(zones[7].release, 497)
        .set(zones[7].velocity, 74)
        .set(zones[7].soft, 78)
        .set(zones[7].blend, 11)
        .set(zones[7].take, 2)
        .set(zones[7].cut, 0)
        .set(zones[7].pan, -6)
        .set(zones[7].level, -1);
    p.file(sound9, "factory:pan-63a.flac")
        .set(zones[8].role, "pan")
        .set(zones[8].low, 59)
        .set(zones[8].high, 68)
        .set(zones[8].root, 63)
        .set(zones[8].mode, "gate")
        .set(zones[8].release, 497)
        .set(zones[8].velocity, 74)
        .set(zones[8].loud, 77)
        .set(zones[8].blend, 11)
        .set(zones[8].take, 1)
        .set(zones[8].cut, 0)
        .set(zones[8].pan, 8)
        .set(zones[8].level, 0.52);
    p.file(sound10, "factory:pan-63b.flac")
        .set(zones[9].role, "pan")
        .set(zones[9].low, 59)
        .set(zones[9].high, 68)
        .set(zones[9].root, 63)
        .set(zones[9].mode, "gate")
        .set(zones[9].release, 497)
        .set(zones[9].velocity, 74)
        .set(zones[9].loud, 77)
        .set(zones[9].blend, 11)
        .set(zones[9].take, 1)
        .set(zones[9].cut, 0)
        .set(zones[9].pan, 8)
        .set(zones[9].level, 0);
    p.file(sound11, "factory:pan-63c.flac")
        .set(zones[10].role, "pan")
        .set(zones[10].low, 59)
        .set(zones[10].high, 68)
        .set(zones[10].root, 63)
        .set(zones[10].mode, "gate")
        .set(zones[10].release, 497)
        .set(zones[10].velocity, 74)
        .set(zones[10].soft, 78)
        .set(zones[10].blend, 11)
        .set(zones[10].take, 2)
        .set(zones[10].cut, 0)
        .set(zones[10].pan, 8)
        .set(zones[10].level, 0.2);
    p.file(sound12, "factory:pan-63d.flac")
        .set(zones[11].role, "pan")
        .set(zones[11].low, 59)
        .set(zones[11].high, 68)
        .set(zones[11].root, 63)
        .set(zones[11].mode, "gate")
        .set(zones[11].release, 497)
        .set(zones[11].velocity, 74)
        .set(zones[11].soft, 78)
        .set(zones[11].blend, 11)
        .set(zones[11].take, 2)
        .set(zones[11].cut, 0)
        .set(zones[11].pan, 8)
        .set(zones[11].level, -0.68);
    p.file(sound13, "factory:pan-73a.flac")
        .set(zones[12].role, "pan")
        .set(zones[12].low, 69)
        .set(zones[12].high, 127)
        .set(zones[12].root, 73)
        .set(zones[12].mode, "gate")
        .set(zones[12].release, 497)
        .set(zones[12].velocity, 74)
        .set(zones[12].loud, 77)
        .set(zones[12].blend, 11)
        .set(zones[12].take, 1)
        .set(zones[12].cut, 0)
        .set(zones[12].pan, 19)
        .set(zones[12].level, 0);
    p.file(sound14, "factory:pan-73b.flac")
        .set(zones[13].role, "pan")
        .set(zones[13].low, 69)
        .set(zones[13].high, 127)
        .set(zones[13].root, 73)
        .set(zones[13].mode, "gate")
        .set(zones[13].release, 497)
        .set(zones[13].velocity, 74)
        .set(zones[13].loud, 77)
        .set(zones[13].blend, 11)
        .set(zones[13].take, 1)
        .set(zones[13].cut, 0)
        .set(zones[13].pan, 19)
        .set(zones[13].level, 0.3);
    p.file(sound15, "factory:pan-73c.flac")
        .set(zones[14].role, "pan")
        .set(zones[14].low, 69)
        .set(zones[14].high, 127)
        .set(zones[14].root, 73)
        .set(zones[14].mode, "gate")
        .set(zones[14].release, 497)
        .set(zones[14].velocity, 74)
        .set(zones[14].soft, 78)
        .set(zones[14].blend, 11)
        .set(zones[14].take, 2)
        .set(zones[14].cut, 0)
        .set(zones[14].pan, 19)
        .set(zones[14].level, -0.2);
    p.file(sound16, "factory:pan-73d.flac")
        .set(zones[15].role, "pan")
        .set(zones[15].low, 69)
        .set(zones[15].high, 127)
        .set(zones[15].root, 73)
        .set(zones[15].mode, "gate")
        .set(zones[15].release, 497)
        .set(zones[15].velocity, 74)
        .set(zones[15].soft, 78)
        .set(zones[15].blend, 11)
        .set(zones[15].take, 2)
        .set(zones[15].cut, 0)
        .set(zones[15].pan, 19)
        .set(zones[15].level, 0);
    p.add("Low water · Tuned sub").set(scatter, 0.23).set(output, -10);
    p.file(sound1, "factory:swamp.flac")
        .set(zones[0].low, 0)
        .set(zones[0].high, 127)
        .set(zones[0].cut, 2)
        .set(zones[0].pan, 0)
        .set(zones[0].root, 29)
        .set(zones[0].role, "bass")
        .set(zones[0].pitch, -0.75)
        .set(zones[0].release, 200)
        .set(zones[0].mode, "gate")
        .set(zones[0].tone, 1100);
    p.set(zones[1].monitor, "mute").set(zones[1].role, "slot");
    p.set(zones[2].monitor, "mute").set(zones[2].role, "slot");
    p.set(zones[3].monitor, "mute").set(zones[3].role, "slot");
    p.set(zones[4].monitor, "mute").set(zones[4].role, "slot");
    p.set(zones[5].monitor, "mute").set(zones[5].role, "slot");
    p.set(zones[6].monitor, "mute").set(zones[6].role, "slot");
    p.set(zones[7].monitor, "mute").set(zones[7].role, "slot");
    p.set(zones[8].monitor, "mute").set(zones[8].role, "slot");
    p.set(zones[9].monitor, "mute").set(zones[9].role, "slot");
    p.set(zones[10].monitor, "mute").set(zones[10].role, "slot");
    p.set(zones[11].monitor, "mute").set(zones[11].role, "slot");
    p.set(zones[12].monitor, "mute").set(zones[12].role, "slot");
    p.set(zones[13].monitor, "mute").set(zones[13].role, "slot");
    p.set(zones[14].monitor, "mute").set(zones[14].role, "slot");
    p.set(zones[15].monitor, "mute").set(zones[15].role, "slot");
    p.add("Tide clock · Drops").set(scatter, 21).set(output, -14.5).set(brightness, -0.5);
    p.set(zones[0].monitor, "mute").set(zones[0].role, "slot");
    p.set(zones[1].monitor, "mute").set(zones[1].role, "slot");
    p.set(zones[2].monitor, "mute").set(zones[2].role, "slot");
    p.set(zones[3].monitor, "mute").set(zones[3].role, "slot");
    p.set(zones[4].monitor, "mute").set(zones[4].role, "slot");
    p.set(zones[5].monitor, "mute").set(zones[5].role, "slot");
    p.set(zones[6].monitor, "mute").set(zones[6].role, "slot");
    p.set(zones[7].monitor, "mute").set(zones[7].role, "slot");
    p.set(zones[8].monitor, "mute").set(zones[8].role, "slot");
    p.set(zones[9].monitor, "mute").set(zones[9].role, "slot");
    p.set(zones[10].monitor, "mute").set(zones[10].role, "slot");
    p.set(zones[11].monitor, "mute").set(zones[11].role, "slot");
    p.set(zones[12].low, 0)
        .set(zones[12].high, 127)
        .set(zones[12].cut, 0)
        .set(zones[12].pan, 0)
        .set(zones[12].role, "drop")
        .set(zones[12].root, 81)
        .set(zones[12].pitch, -0.49)
        .set(zones[12].mode, "gate")
        .set(zones[12].level, 2)
        .set(zones[12].release, 240);
    p.set(zones[13].monitor, "mute").set(zones[13].role, "slot");
    p.set(zones[14].monitor, "mute").set(zones[14].role, "slot");
    p.set(zones[15].monitor, "mute").set(zones[15].role, "slot");
    p.add("Slow inlet · Wash").set(scatter, 31).set(output, -10);
    p.set(zones[0].monitor, "mute").set(zones[0].role, "slot");
    p.set(zones[1].monitor, "mute").set(zones[1].role, "slot");
    p.set(zones[2].monitor, "mute").set(zones[2].role, "slot");
    p.set(zones[3].monitor, "mute").set(zones[3].role, "slot");
    p.set(zones[4].monitor, "mute").set(zones[4].role, "slot");
    p.set(zones[5].monitor, "mute").set(zones[5].role, "slot");
    p.set(zones[6].monitor, "mute").set(zones[6].role, "slot");
    p.set(zones[7].monitor, "mute").set(zones[7].role, "slot");
    p.set(zones[8].monitor, "mute").set(zones[8].role, "slot");
    p.set(zones[9].monitor, "mute").set(zones[9].role, "slot");
    p.set(zones[10].monitor, "mute").set(zones[10].role, "slot");
    p.set(zones[11].monitor, "mute").set(zones[11].role, "slot");
    p.set(zones[12].monitor, "mute").set(zones[12].role, "slot");
    p.file(sound14, "factory:tide.flac")
        .set(zones[13].low, 0)
        .set(zones[13].high, 127)
        .set(zones[13].cut, 0)
        .set(zones[13].pan, 0)
        .set(zones[13].role, "wash")
        .set(zones[13].root, 70)
        .set(zones[13].mode, "return")
        .set(zones[13].level, 0)
        .set(zones[13].attack, 180)
        .set(zones[13].release, 1280)
        .set(zones[13].tone, 4300);
    p.set(zones[14].monitor, "mute").set(zones[14].role, "slot");
    p.set(zones[15].monitor, "mute").set(zones[15].role, "slot");
    p.add("Start · One recording").set(output, -12).set(scatter, 0);
    p.file(sound1, "factory:pan-63b.flac")
        .set(zones[0].low, 0)
        .set(zones[0].high, 127)
        .set(zones[0].cut, 0)
        .set(zones[0].pan, 0)
        .set(zones[0].root, 63)
        .set(zones[0].mode, "gate")
        .set(zones[0].role, "keys")
        .set(zones[0].release, 230);
    p.set(zones[1].monitor, "mute").set(zones[1].role, "slot");
    p.set(zones[2].monitor, "mute").set(zones[2].role, "slot");
    p.set(zones[3].monitor, "mute").set(zones[3].role, "slot");
    p.set(zones[4].monitor, "mute").set(zones[4].role, "slot");
    p.set(zones[5].monitor, "mute").set(zones[5].role, "slot");
    p.set(zones[6].monitor, "mute").set(zones[6].role, "slot");
    p.set(zones[7].monitor, "mute").set(zones[7].role, "slot");
    p.set(zones[8].monitor, "mute").set(zones[8].role, "slot");
    p.set(zones[9].monitor, "mute").set(zones[9].role, "slot");
    p.set(zones[10].monitor, "mute").set(zones[10].role, "slot");
    p.set(zones[11].monitor, "mute").set(zones[11].role, "slot");
    p.set(zones[12].monitor, "mute").set(zones[12].role, "slot");
    p.set(zones[13].monitor, "mute").set(zones[13].role, "slot");
    p.set(zones[14].monitor, "mute").set(zones[14].role, "slot");
    p.set(zones[15].monitor, "mute").set(zones[15].role, "slot");
}
