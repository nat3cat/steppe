// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio

Shared<bool> running;
Cabinet settings;
CabinetModel box;
GainCache master;
void prepare() {
    box.prepare(sampleRate());
    setLatency(box.latency());
    setTail(ceilToInt(.38 * sampleRate()));
}
void update() {
    settings.speed = speed.index();
    settings.direction = direction.index();
    settings.horn.gear = hornGear.index();
    settings.horn.slow = hornSlow;
    settings.horn.fast = hornFast;
    settings.horn.ramp = .001 * hornRamp;
    settings.horn.angle = hornMark;
    settings.drum.gear = drumGear.index();
    settings.drum.slow = drumSlow;
    settings.drum.fast = drumFast;
    settings.drum.ramp = .001 * drumRamp;
    settings.drum.angle = drumMark;
    // Turning rotors are somewhere else after every rest; parked ones come to
    // stand at their marks.
    const bool parked = (hornGear.index() == 0 ? speed.index() == 0 : hornGear.index() == 1) &&
                        (drumGear.index() == 0 ? speed.index() == 0 : drumGear.index() == 1);
    setSettling(parked ? lasting((2.0 + .012 * max(hornRamp, drumRamp)) * sampleRate()) : -1);
}
void setScene(int i) {
    settings.wear = wear.at(i);
    settings.horn.arm = hornArm.at(i);
    settings.drum.arm = drumArm.at(i);
    settings.second = twin.at(i);
    settings.port = port.at(i);
    settings.distance = distance.at(i);
    settings.separation = angle.at(i);
    settings.wall = wall.at(i);
    settings.reflection = reflection.at(i);
    settings.beam = beam.at(i);
    settings.drive = drive.at(i);
}
void process(Block& io) {
    const bool stereo = io.channels == 2;
    for (int i = 0; i < io.frames; ++i) {
        const double l = isFinite(io[0][i]) ? io[0][i] : 0.;
        const double r = !stereo ? l : isFinite(io[1][i]) ? io[1][i] : 0.;
        if (box.next == 0) setScene(i);
        settings.split = split.at(i);
        settings.balance = balance.at(i);
        box.tick(settings, l, r, width.at(i), listen.index());
        const double g = master.get(output.at(i));
        const double a = box.read(box.left, mix.at(i));
        const double b = box.read(box.right, mix.at(i));
        io[0][i] = (stereo ? a : .5 * (a + b)) * g;
        if (stereo) io[1][i] = b * g;
    }
    running.set(true);
    hornHz.set(box.top.measured);
    drumHz.set(box.bottom.measured);
    hornHead.set(box.top.phase * 360.);
    drumHead.set(box.bottom.phase * 360.);
    hornGap.set((box.right.horn.direct.lag - box.left.horn.direct.lag) * 1000. / sampleRate());
    drumGap.set((box.right.drum.direct.lag - box.left.drum.direct.lag) * 1000. / sampleRate());
}
