// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
#include <supple/script.h>

// A damped mass on a spring gives three related outputs. Radiation
// follows acceleration. The edge of a flexible cone trails its centre,
// so a microphone that hears both gets a position-dependent cancellation.
// Topology-preserving integrators keep sweeps stable.
struct Suspension {
    double speed = 0.0;
    double displacement = 0.0;
    double position = 0.0;
    double velocity = 0.0;
    double step(double force, double g, double damping) {
        velocity = (speed + g * (force - displacement)) / (1.0 + g * (damping + g));
        position = displacement + g * velocity;
        speed = 2.0 * velocity - speed;
        displacement = 2.0 * position - displacement;
        return force - position - damping * velocity;
    }
};
struct Speaker : Module {
    static constexpr ModuleInfo info = {
        .name = "Speaker Cone",
        .id = "com.suppleaudio.rack.speaker",
        .vendor = "Supple Audio",
        .description =
            "Move a virtual mic across a cone and patch the speaker motion back into the amp.",
        .tags = {"circuit", "speaker", "cabinet", "filter"}};

    Param resonance = frequency("Box", 35, 350, 94)
                          .smoothed(12)
                          .in("Suspension")
                          .help("Resonance of the driver in its enclosure.");
    Param damping =
        continuous("Damp", 0.35, 3, 1.18)
            .smoothed(12)
            .in("Suspension")
            .help("Mechanical damping. Lower it for a longer ring and a stronger bass peak.");
    Param travel = percent("Flex", 18)
                       .smoothed(8)
                       .in("Suspension")
                       .help("Compress the driving force at large excursions.");
    Param cutoff = frequency("Cone", 1200, 14000, 4700)
                       .smoothed(12)
                       .in("Radiation")
                       .help("Where the cone stops radiating efficiently.");
    Param edge = percent("Edge", 36)
                     .smoothed(20)
                     .in("Radiation")
                     .help("Move from the bright centre toward the slower, darker rim.");
    Param depth =
        milliseconds("Trail", 0.02, 1, 0.17)
            .smoothed(20)
            .in("Radiation")
            .help("Extra travel time from the rim. Hear the notches move between centre and edge.");
    Param trim =
        decibels("Trim", -24, 12, -3).smoothed(8).in("Radiation").help("Microphone output level.");

    Input in = audioIn("In").help("Drive voltage from a power stage.");
    Output out = audioOut("Mic").help("Pressure at the chosen position between centre and rim.");
    Output motion = cvOut("Travel").help(
        "Signed cone displacement. Try rectifying it to pull down the supply rail.");
    Output emf =
        cvOut("EMF").help("Signed cone velocity. Use a small negative amount in a feedback path.");

    struct Driver {
        Suspension spring, cone, rim;
        DelayLine delay;
    };
    Array<Driver, 16> drivers;
    void prepare() {
        for (auto& d : drivers) d.delay.prepare(ceilToInt(sampleRate() * 0.001) + 4);
    }
    void process(int frames) {
        for (int c = 0; c < channels(); ++c) {
            auto& d = drivers[c];
            for (int i = 0; i < frames; ++i) {
                const double x = clamp(in[c][i], -12.0, 12.0);
                const double flex = travel.at(i, c);
                const double force = x / sqrt(1.0 + flex * 3.0 * x * x);
                const double g = tan(pi * resonance.at(i, c) / sampleRate());
                const double accel = d.spring.step(force, g, damping.at(i, c));
                const double top = min(0.42, cutoff.at(i, c) / sampleRate());
                d.cone.step(accel, tan(pi * top), 1.05);
                d.rim.step(d.cone.position, tan(pi * top * 0.59), 1.42);
                d.delay.push(d.rim.position);
                const double remote = d.delay.read(depth.at(i, c) * sampleRate() * 0.001);
                out[c][i] = dbToGain(trim.at(i, c)) * lerp(d.cone.position, remote, edge.at(i, c));
                motion[c][i] = tanh(d.spring.position);
                emf[c][i] = tanh(d.spring.velocity);
            }
        }
    }
    void factoryPatches(Patches& p) {
        p.add("Open back").set(resonance, 115).set(damping, 1.7).set(cutoff, 5900).set(edge, 20);
        p.add("Closed stack")
            .set(resonance, 82)
            .set(damping, 0.92)
            .set(edge, 55)
            .set(depth, 0.26)
            .set(trim, -5);
        p.add("Small box").set(resonance, 190).set(cutoff, 3400).set(travel, 70).set(edge, 65);
    }
};
