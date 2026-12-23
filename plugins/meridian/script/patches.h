// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio

void factoryPatches(Patches& p) {
    p.add("Open sky");
    p.add("Reference • Side by side").set(average, "s1").set(tilt, "db3").set(span, "db96");
    p.add("Reference • Long average").set(average, "s5").set(tilt, "db4_5").set(span, "db72");
    p.add("Stereo • Check the low end").set(screen, "image").set(average, "s1");
    p.add("Stereo • Watch the attacks").set(screen, "image");
    p.add("Pass • One song").set(run, "play").set(screen, "history").set(scale, "m5");
    p.add("Pass • Dialogue").set(screen, "history").set(aim, -23).set(scale, "m1");
    p.add("Pass • Short clip").set(screen, "history").set(aim, -16).set(scale, "s15");
    p.add("Detail • Below the mix").set(tilt, "flat").set(span, "db120");
}
