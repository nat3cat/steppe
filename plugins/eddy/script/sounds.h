// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio

void factoryPatches(Patches& p) {
    p.add("Two lights");
    p.add("Chorus · Salt spray")
        .set(voices, 3)
        .set(time, 17.2)
        .set(fan, 54)
        .set(depth, 3.8)
        .set(drift, 22)
        .set(rate, 0.41)
        .set(mix, 51)
        .set(feedback, -12)
        .set(twist, 29);
    p.add("Chorus · Silk voices")
        .set(voices, 5)
        .set(time, 21.8)
        .set(fan, 72)
        .set(depth, 4.6)
        .set(drift, 52)
        .set(rate, 0.27)
        .set(mix, 39)
        .set(low, 155)
        .set(feedback, 9)
        .set(twist, -21);
    p.set(path[0].left, 32).set(path[0].right, 82.02);
    p.set(path[1].left, 34).set(path[1].right, 91.15);
    p.set(path[2].left, 26.89).set(path[2].right, 44.63);
    p.set(path[3].left, 68).set(path[3].right, -26.02);
    p.set(path[4].left, 90.89).set(path[4].right, -70.66);
    p.set(path[5].left, 34).set(path[5].right, -65.13);
    p.set(path[6].left, -32).set(path[6].right, -29.98);
    p.set(path[7].left, -34).set(path[7].right, -5.84);
    p.set(path[8].left, -26.89).set(path[8].right, -11.37);
    p.set(path[9].left, -68).set(path[9].right, -26.02);
    p.set(path[10].left, -90.89).set(path[10].right, -14.66);
    p.set(path[11].left, -34).set(path[11].right, 31.86);
    p.add("Chorus · Lamplight")
        .set(voices, 3)
        .set(time, 10.5)
        .set(fan, 38)
        .set(depth, 3.55)
        .set(drift, 33)
        .set(rate, 0.52)
        .set(mix, 53)
        .set(feedback, 15)
        .set(twist, -18);
    p.add("Chorus · Slow wow")
        .set(voices, 1)
        .set(time, 7.8)
        .set(depth, 1.85)
        .set(drift, 27)
        .set(rate, 0.636)
        .set(spread, 0)
        .set(mix, 100);
    p.set(path[0].left, 32).set(path[0].right, 82.02);
    p.set(path[1].left, 34).set(path[1].right, 91.15);
    p.set(path[2].left, 26.89).set(path[2].right, 44.63);
    p.set(path[3].left, 68).set(path[3].right, -26.02);
    p.set(path[4].left, 90.89).set(path[4].right, -70.66);
    p.set(path[5].left, 34).set(path[5].right, -65.13);
    p.set(path[6].left, -32).set(path[6].right, -29.98);
    p.set(path[7].left, -34).set(path[7].right, -5.84);
    p.set(path[8].left, -26.89).set(path[8].right, -11.37);
    p.set(path[9].left, -68).set(path[9].right, -26.02);
    p.set(path[10].left, -90.89).set(path[10].right, -14.66);
    p.set(path[11].left, -34).set(path[11].right, 31.86);
    p.add("Chorus · Touch vibrato")
        .set(voices, 1)
        .set(time, 8.36)
        .set(depth, 0.361)
        .set(drift, 14)
        .set(rate, 5.25)
        .set(spread, 0)
        .set(source, "input")
        .set(push, 25)
        .set(release, 337)
        .set(mix, 98);
    p.add("Flange · Jetty")
        .set(mode, "flange")
        .set(feedback, 63)
        .set(rate, 0.227)
        .set(span, 2.2)
        .set(offset, 2.45)
        .set(drift, 0)
        .set(low, 105)
        .set(output, -2.6);
    p.add("Flange · Cross zero")
        .set(mode, "flange")
        .set(through, true)
        .set(offset, 0)
        .set(span, 3.8)
        .set(invert, true)
        .set(rate, 0.135)
        .set(drift, 0)
        .set(spread, 0);
    p.add("Flange · Herringbone")
        .set(mode, "flange")
        .set(grid, "bar2")
        .set(offset, 3.4)
        .set(span, 2.65)
        .set(feedback, -64)
        .set(twist, 66)
        .set(shade, 6800)
        .set(drift, 0)
        .set(output, -2.6);
    p.set(path[0].left, 0).set(path[0].right, 0);
    p.set(path[1].left, 50).set(path[1].right, 73.61);
    p.set(path[2].left, 86.6).set(path[2].right, 73.61);
    p.set(path[3].left, 100).set(path[3].right, 0);
    p.set(path[4].left, 86.6).set(path[4].right, -73.61);
    p.set(path[5].left, 50).set(path[5].right, -73.61);
    p.set(path[6].left, 0).set(path[6].right, 0);
    p.set(path[7].left, -50).set(path[7].right, 73.61);
    p.set(path[8].left, -86.6).set(path[8].right, 73.61);
    p.set(path[9].left, -100).set(path[9].right, 0);
    p.set(path[10].left, -86.6).set(path[10].right, -73.61);
    p.set(path[11].left, -50).set(path[11].right, -73.61);
    p.add("Flange · Footfall")
        .set(mode, "flange")
        .set(grid, "park")
        .set(offset, 3.45)
        .set(span, 3)
        .set(feedback, 47)
        .set(source, "input")
        .set(push, 170)
        .set(release, 420)
        .set(start, 219)
        .set(twist, -24)
        .set(output, -2);
    p.add("Phase · Two stones")
        .set(mode, "phase")
        .set(centre, 570)
        .set(notches, 2)
        .set(spacing, 1.3)
        .set(sweep, 1.7)
        .set(feedback, 31)
        .set(rate, 0.312)
        .set(mix, 53)
        .set(spread, 47)
        .set(output, -1);
    p.add("Phase · Undercurrent")
        .set(mode, "phase")
        .set(centre, 1230)
        .set(notches, 5)
        .set(spacing, 4.6)
        .set(sweep, 2.5)
        .set(feedback, -48)
        .set(rate, 0.118)
        .set(mix, 57)
        .set(drift, 35)
        .set(twist, -41)
        .set(low, 120)
        .set(output, -1.4);
    p.set(path[0].left, 32).set(path[0].right, 82.02);
    p.set(path[1].left, 34).set(path[1].right, 91.15);
    p.set(path[2].left, 26.89).set(path[2].right, 44.63);
    p.set(path[3].left, 68).set(path[3].right, -26.02);
    p.set(path[4].left, 90.89).set(path[4].right, -70.66);
    p.set(path[5].left, 34).set(path[5].right, -65.13);
    p.set(path[6].left, -32).set(path[6].right, -29.98);
    p.set(path[7].left, -34).set(path[7].right, -5.84);
    p.set(path[8].left, -26.89).set(path[8].right, -11.37);
    p.set(path[9].left, -68).set(path[9].right, -26.02);
    p.set(path[10].left, -90.89).set(path[10].right, -14.66);
    p.set(path[11].left, -34).set(path[11].right, 31.86);
    p.add("Phase · Floating key")
        .set(mode, "phase")
        .set(source, "key")
        .set(grid, "park")
        .set(push, 161)
        .set(start, 250)
        .set(centre, 640)
        .set(notches, 3)
        .set(sweep, 2.17)
        .set(spread, 39)
        .set(mix, 62)
        .set(feedback, 33);
    p.add("Pulse · Reed bed")
        .set(mode, "pulse")
        .set(rate, 4.7)
        .set(action, "gain")
        .set(amount, 51)
        .set(drift, 9)
        .set(spread, 0)
        .set(mix, 100);
    p.add("Pulse · Left and right")
        .set(mode, "pulse")
        .set(rate, 0.495)
        .set(action, "pan")
        .set(amount, 85)
        .set(drift, 0)
        .set(mix, 100);
    p.set(path[0].left, 0).set(path[0].right, 0);
    p.set(path[1].left, 50).set(path[1].right, -50);
    p.set(path[2].left, 86.6).set(path[2].right, -86.6);
    p.set(path[3].left, 100).set(path[3].right, -100);
    p.set(path[4].left, 86.6).set(path[4].right, -86.6);
    p.set(path[5].left, 50).set(path[5].right, -50);
    p.set(path[6].left, 0).set(path[6].right, 0);
    p.set(path[7].left, -50).set(path[7].right, 50);
    p.set(path[8].left, -86.6).set(path[8].right, 86.6);
    p.set(path[9].left, -100).set(path[9].right, 100);
    p.set(path[10].left, -86.6).set(path[10].right, 86.6);
    p.set(path[11].left, -50).set(path[11].right, 50);
    p.add("Pulse · Six over four")
        .set(mode, "pulse")
        .set(grid, "bar")
        .set(action, "gain")
        .set(amount, 100)
        .set(mix, 100)
        .set(drift, 0);
    p.set(path[0].left, 100).set(path[0].right, -100);
    p.set(path[1].left, 100).set(path[1].right, -100);
    p.set(path[2].left, 100).set(path[2].right, 100);
    p.set(path[3].left, -100).set(path[3].right, 100);
    p.set(path[4].left, -100).set(path[4].right, -100);
    p.set(path[5].left, -100).set(path[5].right, -100);
    p.set(path[6].left, 100).set(path[6].right, 100);
    p.set(path[7].left, 100).set(path[7].right, -100);
    p.set(path[8].left, -100).set(path[8].right, 100);
    p.set(path[9].left, -100).set(path[9].right, 100);
    p.set(path[10].left, 100).set(path[10].right, 100);
    p.set(path[11].left, -100).set(path[11].right, -100);
    p.add("Pulse · Cross rhythm")
        .set(mode, "pulse")
        .set(grid, "n2")
        .set(action, "bipolar")
        .set(amount, 100)
        .set(mix, 100)
        .set(drift, 0)
        .set(low, 72);
    p.set(path[0].left, 0).set(path[0].right, 0);
    p.set(path[1].left, 50).set(path[1].right, 73.61);
    p.set(path[2].left, 86.6).set(path[2].right, 73.61);
    p.set(path[3].left, 100).set(path[3].right, 0);
    p.set(path[4].left, 86.6).set(path[4].right, -73.61);
    p.set(path[5].left, 50).set(path[5].right, -73.61);
    p.set(path[6].left, 0).set(path[6].right, 0);
    p.set(path[7].left, -50).set(path[7].right, 73.61);
    p.set(path[8].left, -86.6).set(path[8].right, 73.61);
    p.set(path[9].left, -100).set(path[9].right, 0);
    p.set(path[10].left, -86.6).set(path[10].right, -73.61);
    p.set(path[11].left, -50).set(path[11].right, -73.61);
}
