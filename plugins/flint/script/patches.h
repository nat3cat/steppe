// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
// Written parts keep the same fingering through changes of mallet.
void factoryPatches(Patches& p) {
    p.add("Marimba · Rosewood").set(instrument, "marimba");
    p.add("Marimba · Soft yarn").set(hardness, 19).set(position, 16).set(hall, 34).set(ring, 118);
    p.add("Marimba · Dead strokes").set(damping, 88).set(hardness, 62).set(ring, 61).set(hall, 10);
    p.add("Marimba · Four mallets")
        .set(stroke, "roll")
        .set(rollRate, 9.7)
        .set(variation, 58)
        .set(position, 19)
        .set(hardness, 28)
        .set(damping, 38)
        .set(hall, 32)
        .set(volume, -12.5);
    p.add("Xylophone · Concert").set(instrument, "xylophone");
    p.add("Xylophone · Ragtime")
        .set(instrument, "xylophone")
        .set(ring, 59)
        .set(hardness, 80)
        .set(variation, 47)
        .set(position, 42)
        .set(hall, 15);
    p.add("Xylophone · Whirling")
        .set(instrument, "xylophone")
        .set(stroke, "roll")
        .set(rollRate, 17.6)
        .set(damping, 77)
        .set(hardness, 42)
        .set(hall, 27);
    p.add("Glockenspiel · Steel").set(instrument, "glockenspiel");
    p.add("Glockenspiel · Rubber tips")
        .set(instrument, "glockenspiel")
        .set(hardness, 17)
        .set(position, 41)
        .set(ring, 76)
        .set(hall, 29);
    p.add("Glockenspiel · Afterglow")
        .set(instrument, "glockenspiel")
        .set(hall, 69)
        .set(width, 126)
        .set(ring, 147)
        .set(hardness, 32)
        .set(volume, -9);
    p.add("Tubular bells · Bronze").set(instrument, "tubular_bells");
    p.add("Tubular bells · Dampers")
        .set(instrument, "tubular_bells")
        .set(damping, 63)
        .set(hardness, 69)
        .set(position, 17)
        .set(hall, 17);
    p.add("Tubular bells · Procession")
        .set(instrument, "tubular_bells")
        .set(hardness, 26)
        .set(ring, 128)
        .set(width, 123)
        .set(hall, 47)
        .set(volume, -8);
    p.add("Timpani · German felt").set(instrument, "timpani").set(hall, 34);
    p.add("Timpani · Wooden sticks")
        .set(instrument, "timpani")
        .set(hardness, 92)
        .set(position, 45)
        .set(ring, 84)
        .set(damping, 29);
    p.add("Timpani · Rolling thunder")
        .set(instrument, "timpani")
        .set(stroke, "roll")
        .set(rollRate, 12.4)
        .set(variation, 44)
        .set(hall, 37)
        .set(damping, 24)
        .route("modwheel>strength", 29)
        .set(strength, 78);
    p.add("Timpani · Overture swell")
        .set(instrument, "timpani")
        .set(stroke, "swell")
        .set(rise, 2610)
        .set(rollRate, 13.3)
        .set(position, 36)
        .set(hall, 38);
    p.add("Section · Concert platform").set(instrument, "section").set(hall, 30);
    p.add("Section · Parade line")
        .set(instrument, "section")
        .set(tension, 83)
        .set(squeeze, 0)
        .set(rollRate, 15.4)
        .set(hardness, 68)
        .set(position, 41)
        .set(hall, 35);
    p.add("Section · Silk and wire")
        .set(instrument, "section")
        .set(tension, 23)
        .set(squeeze, 55)
        .set(rollRate, 11.6)
        .set(hardness, 37)
        .set(hall, 19)
        .route("modwheel>squeeze", 45);
    p.add("Section · Theatre pit")
        .set(instrument, "section")
        .set(damping, 57)
        .set(width, 66)
        .set(hall, 14)
        .set(hardness, 62)
        .set(ring, 82);
    p.add("Section · Suspended shimmer")
        .set(instrument, "section")
        .set(stroke, "swell")
        .set(rollRate, 10.8)
        .set(rise, 3320)
        .set(hardness, 32)
        .set(hall, 52)
        .set(volume, -8);
}
