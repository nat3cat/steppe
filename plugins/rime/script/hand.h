// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio

// Pressure and speed are distinct. Friction falls as the tip slips, so
// a sufficiently slow, firm stroke puts energy into the moving plate.
struct Touch {
    bool repeat = false;
    double point = 0.47, press = 0.53, speed = 0.51, ribbon = 0.61;
    double grain = 0.48, drift = 0.43, colour = 0.70, duration = 0.34;
    double bend = 0.28, ring = 1.0, catchAt = 0.36;
};

#include "anchor.h"
#include "hinge.h"
#include "radiation.h"

struct Hand {
    Surface material;
    Anchor anchor;
    Hinge swing, twist;
    double scatterAt = 0.0;
    Edge edge;
    Radiation sound;
    Random motion, dust, ridges;
    Tooth scrape;
    int body = 0, tool = 0;
    double dt = 0.0, white = 0.0, velocity = 0.0, initial = 1.0;
    double biteRate = 0.0, biteLow = 0.0, squeak = 0.0, contactBias = 0.0;
    Scatter hairs, whisker;
    double extension = 0.0;
    double agitate = 0.0, change = 0.0, heat = 0.0;
    double yieldRate = 0.0, crush = 0.0, rock = 0.0;
    double imprint = 0.0, settle = 0.0;
    double direction = 1.0;
    double t = 0.0, drawn = 0.0, stamp = 0.0, mark = 0.0, track = 0.0;
    double blur = 0.0, current = 0.0;
    double arc = 0.0, nod = 0.0, rough = 0.0, pull = 0.0;
    double travel = 0.0, tension = 0.0, pad = 0.0, shape = 0.0;
    double force = 0.0, pace = 0.0, tilt = 0.0, dirt = 0.0;
    double stepForce = 0.0, stepPace = 0.0, stepTilt = 0.0, stepDirt = 0.0;
    double abrasion = 0.0;
    double stroke = 0.0, width = 0.0, rasp = 0.0;
    double middle = 0.0, side = 0.0, fading = 1.0, catchLoss = 0.0;
    double hollow = 0.0, lastRing = 0.0, bite = 0.0;
    bool lifted = false;
    int count = 0;

    void prepare(double rate) {
        dt = 1.0 / rate;
        white = sqrt(48000.0 * dt);
        edge.prepare(rate);
        change = 1.0 - exp(-kHop * dt / 0.053);
        blur = 1.0 - exp(-twoPi * min(0.44, 9750.0 * dt));
        yieldRate = 1.0 - exp(-twoPi * 24.0 * dt);
        agitate = 1.0 - exp(-dt / 0.018);
        biteRate = 1.0 - exp(-twoPi * min(0.434, 6400.0 * dt));
    }

    void begin(int surface, int action, double hit, int seed) {
        body = surface;
        tool = action;
        velocity = hit;
        initial = 0.0;
        anchor.reset();
        material.open(body, 1.0 / dt);
        edge.clear(dt, body);
        motion.seed(seed);
        dust.seed(seed + 77);
        ridges.seed(seed + 307);
        scrape.reset();
        extension = 0.0;
        if (body == 0 && tool == 0) {
            hairs.set(dt, 3470.0, 0.79);
            whisker.set(dt, 3320.0, 0.36);
        }
        imprint = 0.0;
        settle = 0.0;
        crush = 0.0;
        rock = 0.0;
        heat = 0.0;
        squeak = 0.0;
        contactBias = 0.0;
        biteLow = 0.0;
        t = 0.0;
        direction = 1.0;
        track = 0.0;
        drawn = 0.0;
        stamp = 0.0;
        mark = 0.0;

        current = 0.0;
        nod = 0.0;
        arc = 0.0;
        rough = 0.0;
        pull = 0.0;
        travel = 0.0;
        tension = 0.0;
        force = 0.0;
        pace = 0.0;
        tilt = 0.5;
        dirt = 0.0;
        stroke = 0.0;
        rasp = 0.0;
        middle = 0.0;
        side = 0.0;
        fading = 1.0;
        lifted = false;
        lastRing = 0.0;
        bite = 0.0;
        hollow = 0.0;
        count = 0;
    }

    void aim(const Touch& a, double ratio) {
        const double step = kHop * dt;
        const bool first = count == 0;
        const double j = motion.bipolar();
        const double k = motion.bipolar();
        const double weight = 1.0 - exp(-step / 0.139);
        nod += weight * (j * sqrt(6.0 / weight) - nod);
        rough += change * (k * sqrt(6.0 / change) - rough);
        arc += change * (nod - arc);
        bite = a.bend;
        const double strain = material.energy();
        tension += change * (min(4.0, strain) - tension);
        // A thin gong flattens when driven hard. A bent skin stretches.
        material.strain = min(1.0, 2.48 * strain);
        const double stress = body == 3 && tool == 3 ? min(1.0, strain) : tension / (1.0 + tension);
        const double flex =
            body == 1 ? -0.038
                      : (body == 2 ? 0.135 : (body == 3 ? (tool == 3 ? 0.119 : 0.019) : 0.004));
        if (first && tool == 3) {
            material.impact(velocity * a.press);
            const double load = sq(sq(velocity * a.press));
            // The shallow bowl gives under the hammer. On a very
            // hard blow the stretched edge takes some load off it.
            hollow = 0.263 * load * (1.0 - 0.35 * load) / (0.069 + load);
        }
        if (body == 1 && tool == 3) {
            material.buckle = hollow * bite;
            hollow *= exp(-step / 0.78);
        }
        // The hand loads the membrane at the contact. The partial
        // recovery as the rubber slips competes with the rising
        // tension in the stretching head.
        const double softness = body == 2 && tool == 1 ? 0.062 : 0.0;
        const double sink = softness * force / (84.0 + force);
        contactBias += change * (sink - contactBias);
        const bool tuned = material.anchored && tool < 2;
        const double frequency = material.base * ratio;
        const double bend = a.bend * (flex * stress - 3.03 * contactBias);
        const double tune = ratio * (tuned ? anchor.follow(material.waves[0], frequency, step,
                                                           bend * 0.039, !lifted)
                                           : 1.0 + bend);
        const double ring = clamp(a.ring, 0.1, 2.5);
        const bool hair = !tuned && body == 0 && tool == 0;
        if (first && hair) material.hair();
        material.retune(tune, ring);
        if (ring != lastRing) {
            double length = body == 0 ? 6.29 : (body == 1 ? 6.63 : (body == 2 ? 0.58 : 0.39));
            edge.decay(length * sqrt(ring));
            lastRing = ring;
        }
        const bool rubber = tool == 1;
        const double dose = clamp(a.press, 0.0, 1.0);
        const double mass = 0.19 + 0.81 * velocity;
        const double elapsed = step / max(0.025, a.duration);
        const double gesture = clamp(stroke, 0.0, 1.0);
        // The scraper retraces its path. Its first pass should be
        // identical whether or not another one will follow.
        double ramp = a.repeat && tool < 2 ? min(1.0, 6.0 * gesture) : gesture;
        if (tool == 2 && direction < 0.0) ramp = 1.0 - gesture;
        const double onset = 1.0 - sq(1.0 - ramp);
        // At the end of a stroke let the pressure off before
        // changing direction. The plate continues ringing underneath.
        const double returnAt = a.repeat ? clamp(8.0 * (1.0 - gesture), 0.0, 1.0) : 1.0;
        const double release = 1.0 - sq(1.0 - returnAt);
        double path = tool == 2 ? direction * (gesture - 0.5) * a.ribbon * 0.78 : 0.0;
        if (hair) {
            // As the arm extends, a moving bow rolls gradually
            // onto its other edge. Recover on a return stroke.
            extension = clamp(extension + step * pace * pull, -1.83, 1.83);
            path = a.drift * (0.041 * sin(3.09 * extension) - 0.126 * clamp(extension, -1.0, 1.0));
        }
        if (rubber && body == 2) {
            // Across a long rub the tip follows an arc. Its speed
            // sets the distance travelled, its starting point the
            // radius. The tip crosses new nodal lines as it turns.
            track += 1.84 * step * pace * pull;
            if (track > pi) track -= twoPi;
            if (track < -pi) track += twoPi;
            path = (0.93 - a.point) * a.drift * (1.0 - cos(track)) * (tuned ? 0.14 : 0.59);
        }
        if (first) {
            const double push = tool == 3 ? velocity * dose : 0.0;
            swing.set(step, body == 1 ? 0.69 : 1.24, body == 1 ? 0.426 : 0.87, push);
            twist.set(step, body == 1 ? 0.314 : 0.561, body == 1 ? 0.38 : 0.641,
                      push * (1.36 - a.point));
            scatterAt = j * a.drift * (body == 2 ? 0.062 : (body == 3 ? 0.05 : 0.0));
        }
        double sway =
            tool == 3 ? scatterAt : (0.144 * arc + 0.031 * rough + 0.26 * (1.0 - onset)) * a.drift;
        if (hair) sway *= 0.49;
        if (rubber && body == 2 && !tuned) {
            // A compliant patch spans a part of the head. Short,
            // random movements rock the tip in place.
            sway = 0.42 * sway + (1.0 - onset) * (0.42 - a.point) * 0.89;
            if (first) {
                // Setting the tip down pushes the skin inwards
                // before the full sideways pull.
                imprint = 0.26 * mass * dose * (0.17 + sq(a.point)) / (0.13 + a.duration);
                settle = 0.0046 + 0.0082 * a.ribbon;
            }
        }
        travel = clamp(a.point + sway + path, 0.0, 1.0);
        const double harder =
            tool == 3 ? a.colour : clamp(a.colour + 0.073 * a.drift * rough, 0.0, 1.0);
        // A mallet compresses further on a hard blow. Even at one
        // colour setting the contact gets shorter as velocity rises.
        double grade = rubber ? harder * 0.46 : harder;
        if (hair) grade *= 1.03 - 0.19 * gesture;
        if (tool == 3) grade *= body == 1 ? 0.23 + 0.73 * velocity : 0.55 + 0.45 * velocity;
        if (tool == 2 && body == 1) grade *= 0.62 + 0.38 * velocity;
        // Catching the rim at a steep angle favours short waves
        // before the hair settles flat.
        material.catchLight =
            tool == 0 ? sq(a.grain) * clamp(5.3 * (a.colour - 0.76), 0.0, 1.0) * (1.0 - gesture)
                      : 0.0;
        const double bearing = tool == 2 ? 4.0 * gesture * (1.0 - gesture) : onset * release;
        const double torque = tool == 3 ? 0.0 : direction * dose * mass * pull * bearing;
        const double turn = swing.step((tool == 2 ? 0.91 : 0.31) * torque);
        const double shift = twist.step((travel - 0.47) * torque * 1.9);
        const double free = body == 2 ? 0.0 : (body == 1 ? 1.0 : (body == 3 ? 0.24 : 0.52));
        const double size = free * a.drift * (tuned ? 0.29 : 1.0);
        material.distance = 0.238 * turn * size;
        material.yaw = 0.563 * shift * size;
        material.location(travel, grade, a.ribbon, 1.0 / kHop, first, tool);
        const double bow = 0.25 + 0.75 * onset;
        const double tremor = rubber && body == 2 && !tuned ? 0.46 : 1.0;
        const double shake =
            clamp(1.0 + tremor * a.drift * (0.64 * arc + 0.167 * rough), 0.074, 1.68);
        const double handSpeed = (0.087 + 0.68 * a.speed) * (0.28 + 0.79 * mass);
        // Lifting the rubber slows it before the two patches
        // separate. It still brakes the membrane over the last
        // few periods of a rub.
        const bool brake = lifted && rubber && body == 2;
        const double velocityTarget =
            direction * handSpeed * shake * bow * release * (brake ? sqrt(pull) : 1.0);
        // The bow acts for longer per cycle in the low register. Scale
        // the force and compliance together to retain the same grip.
        const double centre = rubber ? (body == 2 ? 103.0 : 149.0) : (body == 2 ? 295.0 : 475.0);
        const double reach = tuned ? clamp(frequency / centre, 0.017, 1.0) : 1.0;
        const double normal = reach * (rubber ? 384.0 : 1110.0) * mass * sq(dose);
        const double resist = clamp(1.0 + a.drift * (0.20 * rough - 0.26 * arc), 0.48, 1.49);
        pad = (rubber ? 0.00161 : 0.00058) / reach;
        shape = rubber ? 0.273 : 0.158;
        const double fade = lifted ? 0.0 : 1.0;
        pull += min(1.0, step / (brake ? 0.047 : (lifted ? 0.009 : 0.013))) * (fade - pull);
        if (pull < 0.000001) pull = 0.0;
        double pressureTarget = normal * onset * pull * resist;
        const double glint = clamp((a.colour - 0.46) * 1.89, 0.0, 1.0);
        const double sweep = tool == 0 ? sq(glint) * a.grain * (hair ? 8.4 : 4.8) : 0.0;
        squeak = 1.0 + sweep * sq(1.0 - gesture);
        if (tool < 2) pressureTarget *= (0.057 + 0.943 * onset) * release;
        if (tool == 2) {
            // Crossing the turning marks on a plate gives a short
            // swell. Each asperity falls at a distance along the path.
            const double rub = gesture * (1.0 - gesture);
            const double attack = sq(clamp(4.34 * rub, 0.0, 1.0));
            abrasion = body == 0 ? 0.73 : (body == 1 ? 0.091 + 1.63 * sq(sq(grade * dose)) : 0.27);
            pressureTarget = mass * dose * attack * sq(1.0 - sq(gesture)) * pull;
            rasp = dt * (2940.0 + 9860.0 * a.speed) * min(1.21, 0.55 + 1.8 * rub);
            scrape.set(dt, 1820.0 + 12280.0 * sq(grade));
        }
        if (rubber && body == 2) scrape.set(dt, 1560.0 + 3350.0 * sq(harder));
        const double balance = clamp(0.393 + 0.23 * a.drift * nod, 0.136, 0.71);
        stepTilt = (balance - tilt) / kHop;
        stepPace = (velocityTarget - pace) / kHop;
        stepForce = (pressureTarget - force) / kHop;
        stepDirt = (a.grain - dirt) / kHop;
        stroke += elapsed;
        if (stroke >= 1.0) {
            if (a.repeat && tool < 3 && !lifted) {
                stroke -= 1.0;
                direction = -direction;
            } else
                stroke = 1.0;
        }
        catchLoss = exp(-dt * kSixtyDb * sq(a.catchAt) / 0.088);
        if (first) {
            const double contact = body == 1 ? 0.00245 : (body == 2 ? 0.0041 : 0.00062);
            width = max(dt * 1.9,
                        0.000047 + contact * (body == 1 ? 1.0 - 0.87 * grade : sq(1.0 - grade)));
            initial = mass * dose;
            if (tool == 3) sound.start(dt, body, initial, grade, ratio, a.grain, ring);
            dirt = a.grain;
            stepDirt = 0.0;
        }
    }

    void next() {
        force += stepForce;
        pace += stepPace;
        tilt += stepTilt;
        dirt += stepDirt;
        const double raw = dust.bipolar();
        const double air = dust.bipolar();
        const double edgeMotion = material.contact.power + material.second.power;
        heat += agitate * (edgeMotion - heat);
        const double effort = sqrt(max(0.0, heat));
        const bool bow = tool < 2;
        double tap = 0.0;
        double hiss = 0.0;
        if (bow) {
            // Slip across the hair adds short normal impulses. The
            // surfaces still rub when the tangential force is quiet.
            const double bristles = material.bowed ? 0.000103 : 0.000216;
            const double grain = (body == 0 ? bristles : 0.000113) * dirt * effort;
            tap = grain * raw * white;
            biteLow += biteRate * (raw - biteLow);
            hiss = (body == 2 ? 0.0146 : 0.00439) * (0.72 * biteLow + 0.28 * air) * effort * dirt *
                   squeak;
            if (material.bowed) {
                // The two ends of the hair ribbon may release at
                // different instants. The difference in their drag
                // twists the lip and radiates a short bright ripple.
                const double twist = (material.forceA - material.forceB) / dt;
                const double catching = material.catchLight;
                // Upright bristles skate across the grooves before
                // the whole ribbon comes to rest against the edge.
                const double grit = dirt * (0.029 + 0.72 * sq(catching));
                const double rasping = min(9.0, effort) * grit * whisker.filter(air / white);
                hiss = 0.35 * hiss + rasping + (0.0011 + 0.00186 * dirt) * hairs.filter(twist);
            }
            if (body == 2 && tool == 1) {
                // Slip rubs the raised coating. The resonant band
                // follows the tip angle. Leaning into the stroke
                // presses the grain harder into the head.
                if (t < settle) {
                    const double at = min(1.0, (t + 0.5 * dt) / settle);
                    tap += imprint * (1.0 - cos(twoPi * at)) * dt / settle;
                }
                const double relief = 1.0 + 5.3 * min(0.23, abs(crush - rock));
                hiss += (material.anchored ? 0.013 : 0.028) * effort * sq(dirt) * relief *
                        scrape.rub(air);
            }
        } else if (tool == 2 && force > 0.000001) {
            // Work in distance. Never quantise the next ridge to the
            // sample on which we happened to reach the previous one.
            drawn += min(0.92, rasp);
            if (drawn >= stamp) {
                const double space = ridges.bipolar();
                stamp += max(min(0.92, rasp), 0.98 + 0.79 * space);
                mark = ridges.bipolar() * (1.0 + 2.9 * dirt * sq(space));
            }
            const double scratch = force * scrape.rub(0.26 * mark + raw);
            const double bodyGain = body == 0 ? 0.000859 : (body == 1 ? 0.00231 : 0.0034);
            // The marked ridges last for a distance. Independent grain
            // impulses add in power and take a square-root correction.
            tap = bodyGain * white * force * (0.64 * min(white, 1.22) * mark + 0.37 * raw);
            hiss = abrasion * scratch;
        } else if (tool == 3) {
            hiss = sound.scatter(raw, air, tension);
            if (t < width) {
                const double at = min(1.0, (t + 0.5 * dt) / width);
                tap = (body == 3 ? 0.295 : (body == 2 ? 0.43 : 0.186)) * initial *
                      (1.0 - cos(twoPi * at)) * dt / width;
            }
        }
        current += blur * (tap - current);
        material.step(current);
        material.flex(bite);
        // A rubber stroke can transfer energy between the lowest
        // air-loaded mode and the skin about an octave above it.
        if (body == 2 && tool == 1 && !material.anchored) material.exchange(1, 0, 1, 7.9 * bite);
        if (bow && force > 0.000001) {
            const double hot = heat / (24.0 + heat);
            const double grip = tool == 1 ? 0.11 : 0.184;
            const double drift = 0.083 * air * sq(dirt) * squeak;
            const double local = pace * (1.0 + drift);
            double nose = 1.0 - tilt, heel = tilt;
            if (body == 2 && tool == 1) {
                // The tip rides a moving head. Integrate the local
                // velocities with a leak for the yield of the rubber.
                // Each end can take more pressure as the other rolls away.
                crush += yieldRate * (material.velocity - crush);
                rock += yieldRate * (material.other - rock);
                const double tip = 14.0 * (crush - 0.61 * rock);
                const double back = 14.0 * (rock - 0.61 * crush);
                const double hard = material.anchored ? 0.23 : 0.89;
                nose *= 1.0 + hard * tip / sqrt(1.0 + sq(tip));
                heel *= 1.0 + hard * back / sqrt(1.0 + sq(back));
            }
            material.slide(local, pace * (0.943 - drift), force * nose, force * heel,
                           grip + 0.123 * hot, shape, pad);
        } else {
            material.contact.power = 0.0;
            material.second.power = 0.0;
        }
        const double metal = body < 2 ? 1.0 : (body == 2 ? 0.134 : 0.56);
        const double bodyLevel = material.middle;
        const double splash = tool == 3 ? (body == 0 ? 0.63 : 0.81) : 1.04;
        const double scatter = body == 0 ? 1.52 : (body == 1 ? 2.18 : 0.29);
        edge.step(hiss * splash * metal,
                  (body == 2 ? 0.021 : (tool < 2 ? 0.127 : 0.053)) * bodyLevel);
        middle = (bodyLevel + scatter * edge.middle +
                  (tool == 3 ? (body == 1 ? sound.roughness : hiss)
                             : (body == 1 ? 0.39 : 0.49) * metal * hiss)) *
                 fading;
        side = (material.side + 0.94 * scatter * edge.side) * fading;
        if (lifted) fading *= catchLoss;
        t += dt;
        ++count;
        if (count >= 16777216) count = 8388608;
    }
};
