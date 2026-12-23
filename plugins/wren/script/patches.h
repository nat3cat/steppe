// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio

void factoryPatches(Patches& p) {
    p.add("Chromatic");
    p.add("Work bench • Piano strings").set(window, .5).set(response, 135);
    p.add("Work bench • Voice and slides").set(window, 6).set(response, 18).set(gate, -48);
    p.add("Work bench • Wind quartet").set(concert, 442).set(response, 100);
    p.add("Bowed • Open fifths").set(course, "violin").set(tuning, "fifths").set(tonic, "a");
    p.add("Bowed • Baroque cello")
        .set(course, "cello")
        .set(concert, 415)
        .set(tuning, "fifths")
        .set(tonic, "d");
    p.add("Open strings • Concert guitar").set(course, "guitar").set(window, 1);
    p.add("Open strings • Drop D").set(course, "drop_d").set(fixed, 38);
    p.add("Open strings • DADGAD").set(course, "dadgad").set(fixed, 38);
    p.add("Open strings • Seven string").set(course, "seven").set(fixed, 35);
    p.add("Open strings • Five string bass").set(course, "bass").set(fixed, 23).set(response, 144);
    p.add("Intervals • Pure D").set(tuning, "pure").set(tonic, "d").set(fixed, 62);
    p.add("Intervals • Meantone in C").set(tuning, "meantone").set(fixed, 60);
}
