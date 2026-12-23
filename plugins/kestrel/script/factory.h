// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio

void factoryPatches(Patches& p) {
    p.add("Safety net");
    p.add("Bus • Just the top")
        .set(drive, 3)
        .set(knee, 2)
        .set(release, 146)
        .set(lead, "ms9")
        .set(weight, 74);
    p.add("Master • Long wave")
        .set(drive, 5.5)
        .set(limitDb, -1.2)
        .set(lead, "ms18")
        .set(release, 128)
        .set(weight, 94)
        .set(knee, 2.8)
        .set(recovery, 85);
    p.add("Master • Close quarters")
        .set(drive, 6)
        .set(limitDb, -.8)
        .set(release, 39)
        .set(weight, 69)
        .set(lead, "ms15")
        .set(knee, .5);
    p.add("Drums • High tide")
        .set(drive, 9)
        .set(limitDb, -3)
        .set(knee, 3)
        .set(release, 18)
        .set(weight, 36)
        .set(lead, "ms05")
        .set(recovery, 23)
        .set(impact, 82);
    p.add("Bass • Hold the low end")
        .set(drive, 4)
        .set(limitDb, -6)
        .set(knee, 6)
        .set(weight, 100)
        .set(release, 67)
        .set(lead, "ms9");
    p.add("Piano • Light touch")
        .set(drive, 2.5)
        .set(limitDb, -3)
        .set(knee, 5)
        .set(release, 178)
        .set(weight, 60)
        .set(recovery, 52);
    p.add("Speech • Open mic").set(limitDb, -3).set(knee, 3).set(lead, "live").set(release, 104);
    p.add("Two mono sources").set(impact, 0).set(recovery, 0).set(weight, 50).set(lead, "ms15");
}
