// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
#include <supple/script.h>

// A pair of weakly coupled pendulums in the small-angle approximation.
// In-phase and opposing motion rotate independently, so no solver steps
// are needed. Velocity is expressed in units of each mode's own frequency.
struct Swing {
    double position = 0.0;
    double velocity = 0.0;

    void place(double x) {
        position = x;
        velocity = 0.0;
    }

    void advance(double angle, double loss, double impulse) {
        if (impulse != 0.0) {
            // Cap the energy added by a push without jumping the position.
            const double room = sqrt(max(0.0, 1.0 - position * position));
            velocity = clamp(velocity + impulse, -room, room);
        }
        const double cs = cos(angle);
        const double sn = sin(angle);
        const double x = position * cs + velocity * sn;
        velocity = loss * (velocity * cs - position * sn);
        position = loss * x;
    }

    double energy() { return position * position + velocity * velocity; }
};

struct Pendulum : Module {
    static constexpr ModuleInfo info = {
        .name = "Pendulum",
        .id = "com.suppleaudio.rack.pendulum",
        .vendor = "Supple Audio",
        .description =
            "Pull and release two linked pendulums to trade motion between a pair of controls.",
        .tags = {"modulation", "physics", "spring", "lfo"}};

    Param rate = frequency("Rate", 0.02, 15, 0.8)
                     .in("Swing")
                     .help("Swings per second when both pendulums move together.");
    Param link =
        percent("Link", 18)
            .in("Swing")
            .help(
                "How much faster opposite motion swings. At 50% energy crosses in one base cycle.");
    Param decay =
        milliseconds("Decay", 0, 60000, 0)
            .in("Swing")
            .help("Time in ms for the swing amplitude to halve. Zero coasts indefinitely.");
    Param pull =
        percent("Pull", 85, -100, 100)
            .in("Play")
            .help(
                "Signed starting displacement and kick strength. Drag a bob sideways to pull it.");
    Param side =
        percent("Side", -100, -100, 100)
            .in("Play")
            .help("Send the pull or push to the left at -100%, equally at zero or right at 100%.");
    Param grab = toggle("Hold", false)
                     .in("Play")
                     .help("Hold both bobs at the chosen positions. Release to let them swing.");

    Input reset = gateIn("Reset").help(
        "Release from Pull on a rising edge. The pair also starts there if Kick is unplugged.");
    Input kick = gateIn("Kick").help(
        "A rising edge adds velocity. With this connected the pair starts at rest.");
    Input push =
        cvIn("Push").help("Apply a continuous force from -1 to 1. Try feeding one bob back here.");
    Output left = cvOut("Left").help("Left bob position from -1 to 1.");
    Output right = cvOut("Right").help("Right bob position from -1 to 1.");
    Output speed =
        cvOut("Speed").help("Signed speed of the left bob, normalized to a range of -1 to 1.");
    Output energy = unipolarOut("Energy").help(
        "Motion and stored energy together, 0 at rest and 1 for a full pull on one side.");

    struct Pair {
        Swing together;
        Swing opposed;
        Trigger strike;
        Trigger restart;
        bool ready = false;
    };
    Array<Pair, 16> pair;
    Shared<double> seenLeft;
    Shared<double> seenRight;
    Shared<double> power;
    Shared<bool> played;

    void process(int frames) {
        for (int c = 0; c < channels(); ++c) {
            Pair& p = pair[c];
            for (int i = 0; i < frames; ++i) {
                const bool hit = p.strike.rose(kick[c][i]);
                const bool restart = p.restart.rose(reset[c][i]);
                const double amount = pull.at(i, c);
                const double balance = -side.at(i, c);
                if (restart || grab.on() || (!p.ready && !kick.connected())) {
                    p.together.place(amount);
                    p.opposed.place(amount * balance);
                }
                p.ready = true;
                const double ratio = 1.0 + link.at(i, c);
                left[c][i] = clamp(0.5 * (p.together.position + p.opposed.position), -1.0, 1.0);
                right[c][i] = clamp(0.5 * (p.together.position - p.opposed.position), -1.0, 1.0);
                speed[c][i] = clamp(
                    (p.together.velocity + ratio * p.opposed.velocity) / (1.0 + ratio), -1.0, 1.0);
                energy[c][i] = min(1.0, 0.5 * (p.together.energy() + p.opposed.energy()));
                if (!grab.on()) {
                    const double angle = twoPi * rate.at(i, c) / sampleRate();
                    const double ms = decay.at(i, c);
                    const double loss = ms > 0.0 ? exp2(-1000.0 / (ms * sampleRate())) : 1.0;
                    const double impulse =
                        (hit && !restart ? amount : 0.0) + angle * clamp(push[c][i], -1.0, 1.0);
                    p.together.advance(angle, loss, impulse);
                    p.opposed.advance(angle * ratio, loss, impulse * balance);
                }
            }
        }
        seenLeft.set(left[0][frames - 1]);
        seenRight.set(right[0][frames - 1]);
        power.set(energy[0][frames - 1]);
        played.set(true);
    }

    void factoryPatches(Patches& p) {
        p.add("Hand to Hand").set(rate, 1).set(link, 50).set(pull, 100);
        p.add("Clockwork").set(rate, 2.5).set(link, 0).set(side, 0).set(pull, 100);
        p.add("Struck Chime").set(rate, 6.4).set(link, 23).set(decay, 860).set(side, 100);
    }

    void panel(Panel& p) {
        p.size(244, 398);
        p.display(8, 32, 228, 136);
        p.knob(rate, 42, 194);
        p.knob(link, 122, 194);
        p.knob(decay, 202, 194);
        p.knob(pull, 42, 260);
        p.knob(side, 122, 260);
        p.toggle(grab, 170, 249, 64, 22);
        p.input(reset, 42, 318);
        p.input(kick, 122, 318);
        p.input(push, 202, 318);
        p.output(left, 32, 362);
        p.output(right, 92, 362);
        p.output(speed, 152, 362);
        p.output(energy, 212, 362);
    }

    void bob(Canvas& g, double centre, double offset, int colour) {
        const double angle = 0.50 * offset;
        const double px = centre + 91 * sin(angle);
        const double py = 48 + 91 * cos(angle);
        g.setStroke(Theme::lineLit, 1);
        g.strokeArc(centre, 48, 91, pi * 0.5 - 0.50, pi * 0.5 + 0.50);
        g.setStroke(Theme::textMuted, 1.6);
        g.strokeLine(centre, 48, px, py);
        g.fillStyle(Theme::text);
        g.fillCircle(centre, 48, 3);
        g.fillStyle(colour);
        g.fillCircle(px, py, 9.5);
        g.fillStyle(Theme::text);
        g.globalAlpha(0.5);
        g.fillCircle(px - 3, py - 3, 2);
        g.globalAlpha(1);
    }

    void draw(Canvas& g) {
        g.shadedWell(8, 32, 228, 136, Theme::ground, Theme::recess);
        const bool manual = grab.on() || !played.get();
        const double a = manual ? pull.value() * (1.0 - side.value()) * 0.5 : seenLeft.get();
        const double b = manual ? pull.value() * (1.0 + side.value()) * 0.5 : seenRight.get();
        const double strength = manual ? a * a + b * b : power.get();
        g.setStroke(Theme::lineLit, 2);
        g.strokeLine(24, 48, 220, 48);
        const double x0 = 66.0 + 38 * sin(0.5 * a);
        const double y0 = 48.0 + 38 * cos(0.5 * a);
        const double x1 = 178.0 + 38 * sin(0.5 * b);
        const double y1 = 48.0 + 38 * cos(0.5 * b);
        g.setStroke(Theme::textFaint, 1.4);
        g.beginPath();
        g.moveTo(x0, y0);
        for (int j = 1; j < 24; ++j) {
            const double f = j / 24.0;
            const double amount = j % 2 == 0 ? -1.0 : 1.0;
            g.lineTo(lerp(x0, x1, f), lerp(y0, y1, f) + amount * link.value() * 6);
        }
        g.lineTo(x1, y1);
        g.stroke();
        bob(g, 66, a, Theme::accent);
        bob(g, 178, b, Theme::modulation);
        g.fillStyle(Theme::raised);
        g.fillRoundRect(22, 156, 200, 4, 2);
        g.fillStyle(Theme::accent2);
        g.fillRect(22, 156, 200 * strength, 4);
    }

    int held = 0;
    void pointer(const Pointer& p) {
        if (p.action() == PointerAction::Press && p.over(8, 32, 228, 136)) {
            held = p.x() < 122.0 ? 1 : 2;
            side.editNormalized(held == 1 ? 0.0 : 1.0);
            grab.edit(1);
        }
        if (held == 0) return;
        if (p.action() == PointerAction::Release) {
            grab.edit(0);
            held = 0;
        } else if (p.action() == PointerAction::Press || p.action() == PointerAction::Drag) {
            const double pivot = held == 1 ? 66.0 : 178.0;
            const double angle = asin(clamp((p.x() - pivot) / 91.0, -1.0, 1.0));
            pull.editNormalized(clamp(0.5 + angle, 0.0, 1.0));
        }
    }
};
