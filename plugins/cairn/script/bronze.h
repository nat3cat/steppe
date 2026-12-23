// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio

// Each physical plate owns its motion. The bell, shoulder and edge of a ride
// exchange energy through exactly the same modes and paths.
struct Plate {
    Flexure sheet;
    Impact contactWave;
    Stick stickNote;
    Grip fingers;
    Spokes spokes;
    Array<Mode, 88> mode;
    Array<Coupling, 88> skin;
    Array<double, 88> pickup;
    Array<double, 88> projection;
    Array<double, 88> directivity;
    Array<double, 88> isolation;
    Array<int, 88> zone;
    Array<double, 44> split;
    Array<double, 44> offset;
    Grain centre;
    Grain difference;
    Packet point;
    Packet spray;
    Packet wash;
    Packet touchNoise;
    Packet tipRing;
    Packet tipAir;
    Packet sliding;
    Packet tread;
    Packet lowerEdge;
    Resonance tick;
    Resonance rod;
    Resonance lip;
    Resonance lipSide;
    Random spark;
    Random pattern;
    double rate = 0.0;
    double hold = 1.0;
    double lightRing = 1.0;
    double transfer = 1.0;
    double level = 0.0;
    double pitch = 1.0;
    double scatter = 0.0;
    double shine = 1.0;
    double waist = 1.0;
    double strikeTime = 0.0;
    double initial = 0.0;
    double diffusion = 0.0;
    double throat = 0.0;
    double roughness = 0.0;
    double patternLoss = 0.0;
    double hatForce = 1.0;
    double friction = 0.0;
    double drag = 1.0;
    double separation = 0.0;
    double settled = 0.0;
    double lower = 0.0;
    double scrub = 0.0;
    double braking = 0.0;
    double brakeLoss = 1.0;
    double hatBias = 1.0;
    double liftOff = 0.0;
    double footPressure = 0.0;
    double liftRate = 0.0;
    double shineMotion = 0.0;
    double aperture = 0.0;
    double glint = 0.0;
    double otherAngle = 0.0;
    double tighten = 0.0;
    double rock = 0.0;
    double contact = 0.0;
    double jitter = 0.0;
    double jet = 0.0;
    bool touching = false;
    int attack = 0;
    double hand = 1.0;
    double grip = 1.0;
    double palm = 1.0;
    double covered = 1.0;
    double binding = 1.0;
    double pinch = 0.0;
    double gap = 0.0;
    double close = 1.0;
    double pump = 0.0;
    double pumpLoss = 0.0;
    double swing = 0.0;
    double angle = 0.0;
    double speed = 0.0;
    double ringLoss = 0.0;
    double mounting = 0.0;
    double mountLoss = 0.0;
    double stopLoss = 0.0;
    int ending = 0;
    double movement = 0.0;
    double width = 0.0;
    double breath = 0.0;
    double bend = 0.0;
    double blur = 0.0;
    double texture = 0.0;
    double lift = 0.0;
    double stick = 0.0;
    int piece = 0;
    int count = 0;
    int left = 0;
    int interval = 0;
    int control = 0;
    int check = 0;
    bool follows = false;

    void prepare(double sr, int index) {
        rate = sr;
        piece = index;
        interval = max(6, roundToInt(sr * 0.00065));
        spark.seed(21791 + 829 * piece);
        pattern.seed(4119 + 691 * piece);

        // Hat, rides, crashes, chinas, splash and accent bell. The radiating
        // frequencies reflect the profile as well as the size of the plate.
        const Array<double, 10> area = {0.61, 1.16, 1.31, 0.87, 1.04, 0.75, 0.93, 0.85, 0.38, 0.27};
        const Array<double, 10> middle = {4660, 4800, 3440, 4050, 3430,
                                          4160, 3520, 2980, 3730, 5550};
        const Array<double, 10> high = {13840, 10639, 9750, 7650, 7910,
                                        9660,  7290,  9710, 9180, 9800};
        const Array<double, 10> tip = {14800, 12320, 10710, 10430, 10130,
                                       11570, 3760,  2710,  8920,  11300};
        const Array<double, 10> focus = {1.12, 2.94, 2.27, 1.70, 1.45,
                                         1.43, 1.11, 1.03, 1.83, 2.57};
        const Array<double, 10> roll = {18170, 12340, 9970,  11030, 11470,
                                        12200, 9820,  10600, 13880, 11420};
        sheet.prepare(sr, area[index], 0.23 * index);
        tick.design(12150.0, 3.77, rate);
        rod.design(247.0, 1.43, rate);
        lip.design(10230.0, 4.21, rate);
        lipSide.design(11703.0, 4.24, rate);
        spokes.prepare(sr, index, area[index]);
        const int pairs = piece == 0 ? 44 : (piece <= 2 ? 42 : 38);
        for (int i = 0; i < pairs; ++i) {
            split[i] = (1.48 + 4.38 * pattern.next()) / sqrt(area[index]);
            offset[i] = twoPi * pattern.next();
        }
        stopLoss = loss(16.0, sr);
        ending = ceilToInt(0.22 * sr);
        patternLoss = loss(index == 0 ? 18.0 : 12.7, sr / interval);
        centre.prepare(middle[index], high[index], tip[index], focus[index], roll[index], sr);
        difference.prepare(0.946 * middle[index], 1.05 * high[index], 0.92 * tip[index],
                           0.87 * focus[index], roll[index], sr);
        if (index == 0) {
            centre.faceLowerPlate(sr);
            difference.faceLowerPlate(sr);
            centre.reed.design(3460.0, 12.6, rate);
            centre.halo.design(12440.0, 5.6, rate);
            difference.reed.design(3653.0, 10.3, rate);
            difference.halo.design(11660.0, 4.3, rate);
        }
        speed = twoPi * (index == 0 ? 4.87 : (1.37 + 2.26 / area[index])) * interval / sr;
        tighten = 1.0 - loss(3.71, sr / interval);
        jitter = 1.0 - loss(18.0, sr / interval);
        brakeLoss = loss(18.5, sr / interval);
        ringLoss = loss(510.0 + 611.0 * area[index], sr / interval);
        mountLoss = loss(77.0, sr / interval);
    }

    void add(double hz, double force, double ms, double motion, double node = 0.0) {
        modePair(hz, force, ms, motion, node, offset[count / 2]);
    }

    void modePair(double hz, double force, double ms, double motion, double node, double bearing,
                  double partner = 0.0) {
        // The two orientations of a standing wave are degenerate on a
        // perfect disk. A rolled edge and an uneven thickness split them.
        const int pair = count / 2;
        const double direction = pair % 2 == 0 ? 1.0 : -1.0;
        const double shade = 1.0 + 0.29 * scatter * pattern.bipolar();
        double mirror = piece == 9 ? 0.07 : (piece <= 2 ? 0.46 : 0.61);
        if (piece == 0 && hz < 700.0) mirror = partner > 0.0 ? 0.53 : 0.31;
        const double loading = piece == 0 ? 0.52 : (piece <= 2 ? 0.087 : 0.31);
        double strength = 1.0;
        if (piece == 0)
            strength = hz < 700.0 ? 1.0 : 0.67;
        else if (piece == 1)
            strength = hz < 1210.0 ? 0.56 : 0.66;
        else if (piece == 2)
            strength = hz < 1210.0 ? 0.54 : 0.55;
        else if (piece <= 7)
            strength = hz < 1800.0 ? 0.79 : 0.63;
        const double high = clamp((hz - 4300.0) / 3500.0, 0.0, 1.0);
        const double band = lerp(1.0, waist, clamp((hz - 2050.0) / 850.0, 0.0, 1.0));
        const double amplitude = level * force * shade * strength * lerp(band, shine, high) /
                                 sqrt(1.0 + mirror * mirror);
        double phase =
            bearing + scatter * (piece == 0 && hz < 700 ? 0.31 : 0.84) * pattern.bipolar();
        if (piece >= 3 && piece <= 5 && pair < 7) {
            // The rim recoils as a unit. The first bending waves return
            // across a diameter together, then their speeds diverge.
            const double flight = piece == 3 ? 0.0117 : (piece == 4 ? 0.0138 : 0.0087);
            phase = 1.34 - twoPi * flight * hz * (1.0 + 0.064 * motion) + 0.47 * sin(phase);
        }
        const double second =
            partner > 0.0 ? partner : hz + direction * (split[pair] + 0.0014 * hz);
        for (int member = 0; member < 2; ++member) {
            const double f = (member == 0 ? hz : second) * pitch;
            const double push = (member == 0 ? amplitude : mirror * amplitude) *
                                clamp((0.45 - f / rate) * 21.0, 0.0, 1.0);
            const double delay = hz >= 4800.0 ? 1.0 : (piece == 0 ? 1.0 + 0.206 * gap : lightRing);
            const double sustain = ms * delay * hold * (member == 0 ? 1.0 : 0.82);
            const double azimuth = member == 0 ? 1.0 : -1.0;
            pickup[count] = lerp(pickup[count], azimuth * direction * width, transfer);
            zone[count] = hz < 1000.0 ? 0 : (hz < 5100.0 ? 1 : 2);
            if (piece == 0 && hz > 5600.0) zone[count] = 3;
            directivity[count] = azimuth * cos(offset[pair]);
            isolation[count] = node;
            mode[count].tune(f, sustain, motion * (1.0 - 0.41 * member), rate, abs(push));
            skin[count].launch(mode[count], push, phase + 2.037 * member, strikeTime, rate,
                               loading);
            ++count;
        }
    }

    void bloom(double clack, double strikeMs, double body, double rise, double tail, double hiss,
               double hissMs, double contactTime = 0.97) {
        point.send(level * clack * (0.44 + stick), contactTime, strikeMs, rate);
        wash.send(level * body, rise, tail * hold * lightRing, rate);
        spray.send(level * hiss * shine, (piece == 0 ? 0.74 : 0.57) * rise, hissMs * hold, rate);
    }

    void pedal(double fraction) {
        gap = clamp(fraction, 0.0, 1.0);
        // In a narrow opening the top plate collides at each excursion.
        // The loss falls steeply once only the largest excursions can touch.
        friction = (25.6 * exp(-9.57 * gap) + 1.06 * (1.0 - gap)) * hatForce;
        // As the rocking dies down, shallow openings settle on the bottom
        // plate. This makes a loose stroke close up near the end of its ring.
        separation = 1.0 / (1.0 + exp((gap - 0.632) * 26.0));
        const double slidingRange = 4.0 * gap * (1.0 - gap);
        const double pressure = max(0.0, hatForce - 0.96);
        // Grazing contact opposes the long waves most strongly. Short
        // ripples pass over small gaps between the two uneven edges.
        drag = exp(-slidingRange * separation * (0.95 + 1.28 * pressure) / (rate * hold));
        settled =
            loss((36.0 + 365.0 * gap) * (1.0 - slidingRange * pressure * 0.867), rate / interval);
    }

    void undercurrent(const Stroke& hit, int art) {
        if (piece == 0) {
            const double pressure = 0.29 + 0.72 * hit.velocity;
            const double ring = gap * pressure;
            const double bloom = 1.0 - 0.49 * gap * (1.0 - hit.velocity);
            if (art == 24) {
                // A foot splash sets both rims moving all the way round.
                // A stick puts more of that energy into particular modes.
                spokes.strike(hit, 0.03, 0.064, 0.084, 1273.0, 5.12, shine);
            } else {
                spokes.strike(hit, (0.021 + 0.063 * ring) * bloom, (0.031 + 0.073 * ring) * bloom,
                              (0.088 - 0.029 * gap) * bloom,
                              834.0 + (245.0 + 187.0 * pressure) * square(square(gap)), 6.8, shine);
            }
        } else if (piece == 1) {
            if (art == 53)
                spokes.strike(hit, 0.021, 0.04, 0.063, 244.0, 1.8, shine);
            else
                spokes.strike(hit, 0.007, 0.011, 0.032, 1090.0, 2.5, shine);
        } else if (piece == 2) {
            if (art == 31) {
                const double soft = 1.0 - square(hit.velocity);
                spokes.strike(hit, 0.093, 0.084 - 0.036 * soft, 0.071, 1231.0, 57.0, shine);
            } else if (art == 30)
                spokes.strike(hit, 0.019, 0.034, 0.057, 486.0, 1.4, shine);
            else
                spokes.strike(hit, 0.01, 0.011, 0.018, 1017.0, 3.1, shine);
        } else if (piece <= 5) {
            const double soft = 1.0 - square(hit.velocity);
            spokes.strike(hit, 0.036 + 0.011 * soft, 0.058 - 0.021 * soft, 0.084,
                          piece == 5 ? 617.0 : 861.0, 28.0, shine);
        } else if (piece == 6) {
            spokes.strike(hit, 0.031, 0.059, 0.052, 558.0, 8.4, shine);
        } else if (piece == 7) {
            spokes.strike(hit, 0.014, 0.042, 0.053, 573.0, 8.4, shine);
        } else if (piece == 8) {
            const double soft = 1.0 - hit.velocity;
            spokes.strike(hit, 0.021, 0.037, 0.077 - 0.047 * soft, 396.0 + 191.0 * soft, 11.0,
                          shine);
        } else {
            spokes.strike(hit, 0.006, 0.017, 0.051, 385.0, 2.9, shine);
        }
    }

    void hats(const Stroke& hit, int key, double opening) {
        const bool chick = key == 44;
        const bool splash = key == 24;
        // At an angle, some of a blow slides along the upper cymbal.
        // Once it pivots freely that angle matters even at equal velocity.
        const double sweep = splash ? 0.0 : square(opening) * hit.place;
        const double v = hit.velocity + 0.97 * sweep * hit.velocity * (1.0 - hit.velocity);
        // A gentle stroke leaves the whole edge in contact. A harder
        // one can briefly separate the plates even under a closed foot.
        const double pressure =
            chick ? 1.16 + 0.22 * v : 0.893 + 0.68 / (1.0 + exp((v - 0.52) * 16.0));
        hatForce = lerp(hatForce, pressure, transfer);
        footPressure = chick ? 0.973 : 0.0;
        follows = key == 26;
        pedal(opening);
        const double ringing = wash.sounding + spokes.energy();
        braking = 39.0 * max(0.0, aperture - gap) * ringing / (ringing + 0.023 * level + 1.0e-12);
        aperture = gap;
        const double h = gap;
        const double soft = 1.0 - v;
        const double brush = h * h * soft;
        lower = lerp(lower, 1.0, transfer);
        hatBias = lerp(hatBias, splash ? 0.23 : 1.0, transfer);
        const double accent = clamp((v - 0.47) * 2.29, 0.0, 1.0);
        const double edge =
            splash ? 0.037
                   : square(square(h)) *
                         (0.042 + 0.179 * v + 0.738 * square(accent) * (3.0 - 2.0 * accent));
        const double loose = splash ? 0.239 : sqrt(h) * (0.17 + 0.83 * v);
        const double tight = 1.0 - h;
        const double graze = 4.0 * h * tight;
        const double stickHit = chick || splash ? 0.0 : 1.0;
        const double bell = brush * stickHit;
        const double tip = h * stickHit;
        const double shoulder = h * h * v * stickHit;
        // Once the rims can separate all the way round, little of a long
        // bending wave reaches the other plate. A soft stroke can leave
        // a clear note near 626 Hz well after the high wash has faded.
        const double open = square(square(h));
        const double freeTip = open * stickHit;
        const double returnWave = freeTip * square(v) * soft;
        const double glance = freeTip * soft * (0.79 + 0.57 * hit.place);
        // A crooked landing on the pedal throws most of the energy
        // into the long waves, a flat slap into the short ones.
        const double tilt = exp2(hit.place * (splash ? 2.91 : freeTip * (1.12 - 0.48 * v)));
        if (splash) shine *= 0.91 - 0.39 * hit.place;

        width = 0.158 + 0.104 * h;
        throat = 0.23 + 0.23 * loose;
        strikeTime = chick ? 9.2 : (splash ? 1.27 : 2.15);
        bend = 0.012 + 0.056 * h;
        lift = 0.32 + 0.61 * h;
        texture = 0.913 + 0.05 * h;
        blur = 0.58 + 0.33 * loose;
        // The stand and the bottom cymbal are coupled when the pedal
        // is down. As it opens a light stroke excites the 626 Hz ring.
        // With enough force the stick instead turns the edge over.
        modePair(184.0, chick ? 0.089 : (splash ? 0.098 : 0.006 + 0.003 * tight),
                 splash ? 9.1 : 71.0, 0.15, 0.0, -2.21 - 0.83 * v);
        if (splash) strikeTime = 22.43;
        strikeTime += 1.67 * h * v;
        modePair(
            444.4 + 2.1 * open,
            tilt * (splash ? 0.061 : 0.005 + 0.016 * graze * v + 0.137 * edge + 0.178 * returnWave),
            splash ? 171.0 : 547.0 + freeTip * (578.0 + 666.0 * soft), 0.71, 0.0, -1.1 - 1.25 * v,
            450.5);
        modePair(498.0, tilt * (0.005 + 0.008 * h + 0.067 * edge), 701.0 + 113.0 * freeTip, 0.52,
                 0.0, -0.81 + 0.86 * v, 501.0);
        modePair(477.0 + 6.2 * open,
                 splash ? 0.015 * tilt : 0.005 + 0.009 * graze * v + 0.061 * edge,
                 596.0 + 569.0 * open, 0.63, 0.0, 2.67 - 2.06 * v);
        modePair(546.0, 0.007 + 0.007 * graze + 0.055 * edge, 322.0 + 235.0 * open, 0.41, 0.0,
                 -1.35 - 2.06 * v);
        strikeTime = chick || splash ? 7.4 : 3.35;
        add(1337.0, 0.006 + 0.061 * loose - 0.012 * bell, 693.0 + 498.0 * open, 0.16);
        add(1683.0, 0.012 + 0.039 * loose, 581.0 + 454.0 * open, 0.19);
        add(2519.0, 0.007 + 0.037 * loose + 0.006 * freeTip, 861.0 + 261.0 * freeTip, 0.16);
        add(3438.0, 0.012 + 0.041 * loose, 573.0 + 253.0 * open, 0.19);
        add(3907.0, 0.018 + 0.043 * loose, 602.0 + 146.0 * open, 0.15);
        add(4837.0, 0.028 + 0.068 * loose + (0.134 - 0.113 * open) * bell + 0.028 * graze * soft,
            307.0 + (232.0 + 175.0 * v) * open, 0.13);
        add(4964.0, 0.034 + 0.037 * loose + 0.017 * tight, 434.0 + 224.0 * open, 0.21, 0.094);
        add(7701.0, 0.036 + 0.029 * loose, 373.0 + 179.0 * open, 0.11);
        add(8560.0, 0.068 - 0.023 * open, 221.0 + 176.0 * open, 0.18, 0.172);
        add(10122.0, 0.048 + 0.04 * tight + 0.046 * bell + 0.024 * graze, 203.0, 0.14, 0.237);
        add(14812.0, 0.036 * tight + 0.02, 92.0, 0.12);
        modePair(626.0, 0.005 + 0.009 * graze + 0.047 * edge + (0.039 + 0.006 * open) * bell * tilt,
                 773.0 + freeTip * (351.0 + 607.0 * soft), 0.21, 0.0, -1.41 + 3.0 * accent, 635.0);
        if (splash)
            modePair(398.0, 0.0072 * tilt, 3490.0, 0.12, 0.0, -3.27);
        else
            modePair(386.0, 0.004 + 0.003 * v + 0.045 * edge, 132.0, 0.31, 0.0, -2.18 - 1.09 * h);
        add(1783.0, splash ? 0.038 : 0.004 + 0.047 * loose, splash ? 571.0 : 553.0 + 471.0 * open,
            0.21);
        add(2947.0, 0.004 + 0.018 * loose, 620.0, 0.18);
        add(3198.0, 0.009 + 0.041 * loose, 491.0, 0.22);
        add(4192.0, 0.007 + 0.046 * loose, 766.0, 0.12);
        add(5981.0, 0.029 + 0.018 * square(tight), 264.0 + 204.0 * open, 0.08, 0.431);
        add(7200.0, splash ? 0.082 : 0.034 + 0.022 * square(tight), 186.0 + 104.0 * open, 0.12,
            0.293);
        // The lower cymbal answers later. On lifting the foot its two
        // lowest edge modes ring through an already dispersing contact.
        strikeTime = splash ? 51.0 : 13.0;
        modePair(509.0, splash ? 0.069 * tilt : 0.051 * edge,
                 splash ? 232.0 : 571.0 + 457.0 * freeTip, 0.52, 0.0, 1.12);
        modePair(520.0, splash ? 0.016 * tilt : 0.021 * h + 0.081 * edge, splash ? 1127.0 : 287.0,
                 0.45, 0.0, -0.93);

        // The bow of the top plate sings under the stick. On
        // a quiet stroke its clearest note precedes the first rim contact.
        if (stickHit > 0.0) strikeTime = 2.74;
        modePair(
            1367.0,
            0.003 + (0.051 + 0.009 * open) * loose + (0.143 - 0.127 * open) * bell + 0.024 * graze,
            276.0 + 759.0 * open, 0.091, 0.0, -0.94);
        if (stickHit > 0.0) strikeTime = 11.4;
        add(2459.0, splash ? 0.027 : 0.002 + 0.03 * loose, 527.0 + 336.0 * open, 0.23);
        add(4051.0, splash ? 0.056 : 0.032 * loose, 546.0 + 157.0 * open, 0.18);
        add(9544.0, 0.025 + 0.011 * loose, 463.0 + 156.0 * open, 0.11);
        strikeTime = 7.0;
        modePair(267.0, stickHit * (0.009 + 0.02 * v) * tight, 69.0, 0.14, 0.0, -3.45 + 1.41 * v);
        strikeTime = 2.28;
        modePair(574.0, stickHit * (0.016 - 0.005 * h), 51.0, 0.23, 0.0, -0.4 - 2.77 * v);
        modePair(444.4, stickHit * 0.208 * edge * h, 25.0, 0.71, 0.0, -2.37);
        strikeTime = 4.36;
        add(12483.0, (0.029 + 0.026 * graze) * stickHit, 166.0, 0.097, 0.23);
        strikeTime = 1.51;
        add(3491.0, 0.141 * bell + 0.041 * tip, 67.0, 0.053);
        add(3843.0, 0.039 * bell + 0.097 * shoulder, 112.0, 0.127);
        add(4571.0, 0.092 * bell + 0.03 * shoulder, 91.0, 0.11);
        add(9174.0, 0.103 * bell + 0.029 * tip + 0.037 * glance, 62.0 + 92.0 * glance, 0.071);
        // The bow bends briefly against the lower plate. A light tip
        // and a lifting foot both bring it out above the much longer ring.
        const double dip = splash ? 0.144 : (0.154 * soft + 0.039) * bell * h;
        strikeTime = splash ? 6.7 : 0.84;
        modePair(1354.0, dip, splash ? 65.0 : 89.0, 0.081, 0.0, -1.31, 1381.0);
        // A glancing blow excites the short waves around the clutch
        // before rocking turns the two cymbals against one another.
        // A foot splash starts these from the far edge.
        strikeTime = splash ? 7.21 : 0.92;
        add(6261.0, 0.023 * open + 0.047 * glance, 521.0, 0.054);
        add(10139.0, 0.312 * glance * soft, 44.1, 0.042);
        add(12535.0, splash ? 0.102 : 0.043 * open + 0.327 * glance * soft, 63.0, 0.048);
        strikeTime = splash ? 11.39 : 9.7;
        add(12934.0, splash ? 0.067 : 0.033 * open + 0.044 * glance, 222.0, 0.073);
        add(13498.0, splash ? 0.076 : 0.031 * open + 0.032 * glance, 181.0, 0.054);
        const double slide = splash ? 0.048 : (0.117 - 0.019 * graze);
        const double glide = chick ? 7.32 : (splash ? 7.93 : 3.47);
        sliding.send(level * slide * shine, glide, (splash ? 307.0 : 159.0 + 14.0 * graze) * hold,
                     rate);
        if (splash || chick)
            tread.send(level * (splash ? 0.061 : 0.019), 3.81, 16.21, rate);
        else
            tread.send(level * 0.012 * tight, 3.16, 47.4, rate);
        if (splash) {
            lowerEdge.send(level * 0.018 * shine, 21.0, 302.0 * hold, rate);
            tipRing.send(level * 0.104, 7.5, 51.0, rate);
            tipAir.send(level * 0.117 * shine, 9.0, 43.0, rate);
            bloom(0.0, 1.1, 0.122, 11.38, 183.0, 0.428, 46.0);
            return;
        }
        // A large excursion leaves both edges vibrating between
        // their brief touches. The first pass takes time to reach
        // the far part of the lower rim.
        if (freeTip * accent > 0.0)
            lowerEdge.send(level * 0.038 * freeTip * accent * shine, 74.0, 539.0 * hold, rate);
        const double foot = chick ? 1.0 : 0.0;
        const double rise = 0.97 + 3.11 * v + 10.7 * foot + 3.47 * tight * (1.0 - foot);
        const double bite =
            1.0 + (0.21 + 0.11 * v) * graze + 0.18 * exp(-square((h - 0.128) / 0.069));
        if (!chick) {
            const double direct = 0.262 + 0.43 * soft + h * (0.569 + 0.14 * soft);
            contactWave.strike(hit, rate, shine, -0.39, direct, 0.67);
            // As the foot comes up there is room for the first wave to
            // turn back from the edge. On a glancing stroke the rebound
            // goes the other way and its pressure trough comes first.
            const double shoulderWave = graze * (0.091 - 0.244 * soft);
            contactWave.edge(hit, rate, 3.12, 414.0, shoulderWave * 1.7, -0.23, 0.89, 0.16, 0.79);
            // At glancing angles the wood rings briefly above the sound
            // of the two plates. A harder stroke buries it in the wash.
            tipRing.send(level * (0.076 * brush + 0.011 * h), 2.31, 27.2, rate);
            tipAir.send(level * (0.201 * brush + 0.133 * h) * (1.0 - 0.46 * open) * shine, 5.7,
                        38.0, rate);
        }
        const double tap = (1.0 - foot) * (0.054 + 0.126 * soft + h * (0.179 + 0.39 * soft));
        const double push = 1.0 - 0.48 * square(h) * soft - 0.124 * open;
        bloom(tap, 2.37 + 2.04 * h, bite * push * (0.038 + 0.038 * v + 0.067 * loose), rise, 585.0,
              bite * push * (0.213 - 0.121 * h + 0.072 * foot), 157.0 + 58.0 * graze);
    }

    void ride(const Stroke& hit, bool dark, bool bell, bool edge) {
        const double hard = square(hit.velocity);
        const double ring = bell ? 1.0 : 0.0;
        const double crash = edge ? 1.0 : 0.0;
        const double bow = 1.0 - ring - crash;
        const double foot = (0.5 + 0.5 * hard) * bow;
        const double arrival = edge ? 0.62 : (dark ? 0.78 : (bell ? 0.73 : 0.91));
        const double pulse = edge ? 0.67 : (bell ? (dark ? 0.61 : 0.52) : 0.791 + 0.051 * hard);
        contactWave.strike(hit, rate, shine, arrival, pulse, bell ? 0.92 : 0.67, edge ? 0.63 : 0.0);
        if (edge) {
            contactWave.edge(hit, rate, 10.93, 386.0, 0.56, 0.0, 0.45);
            contactWave.rim(hit, rate, true, false);
        } else
            contactWave.dome(hit, rate, dark, bell);
        const double brush = crash * (1.0 - hard);
        // The tip leaves before the wood stops vibrating. Its short clear
        // note is especially audible between gentle strokes on a ride.
        const double light = level * (0.46 + stick) * (1.0 + 0.19 * (1.0 - hard));
        stickNote.rebound(hit, rate, light * (1.0 + 0.71 * ring), dark);
        tipRing.send(light * (dark ? 0.023 : 0.016) * (1.0 + 0.31 * ring), 1.8, 27.1, rate);
        tipAir.send(light * shine * ((dark ? 0.048 : 0.063) - 0.017 * ring + 0.024 * crash), 3.18,
                    dark ? 33.0 : 25.0, rate);
        shine *= 1.0 - 0.54 * brush;
        waist = 1.0 - 0.46 * brush;
        width = 0.89 + (dark ? -0.049 : 0.29) * ring;
        throat = dark ? (edge ? 0.19 : 0.43) : 0.22;
        strikeTime = edge ? 9.2 : 2.6;
        lift = 0.43 + 0.37 * crash;
        bend = 0.006 + 0.008 * ring + 0.075 * crash;
        texture = 0.9893 - 0.008 * crash;
        blur = 0.855 - 0.022 * crash;
        if (!dark) {
            add(356.0, 0.029 * foot + 0.038 * ring, bell ? 171.0 : 1451.0, 0.54);
            add(390.0, 0.027 * foot + 0.058 * ring, bell ? 114.0 : 965.0, 0.66);
            add(457.0, 0.024 * foot + 0.109 * ring, 154.0, 0.81);
            add(634.0, 0.015 * foot + 0.063 * ring, bell ? 151.0 : 1641.0, 1.0);
            add(842.0, bell ? 0.009 : 0.014, 784.0, 0.73);
            add(1237.0, 0.012, 791.0, 0.45);
            add(1686.0, 0.013 + 0.026 * ring, 1065.0, 0.19);
            add(2588.0, 0.007 - 0.002 * ring, 793.0, 0.32);
            add(3628.0, 0.011 + 0.007 * ring, 716.0, 0.26);
            add(3694.0, 0.011 + 0.156 * ring, 47.0, 0.18);
            add(4028.0, 0.005 + 0.04 * ring, bell ? 143.0 : 397.0, 0.26);
            add(4248.0, 0.008 + 0.034 * ring, 123.0, 0.2);
            add(7423.0, 0.015 + 0.002 * ring, bell ? 126.0 : 571.0, 0.32);
            add(8585.0, 0.016, bell ? 157.0 : 348.0, 0.18);
            // The shoulder of the stick damps the rim as it leaves
            // the dome. A tip strike further out carries the rim with it.
            add(9117.0, 0.059 * bow + 0.003 * ring, bell ? 52.0 : 163.0, 0.11);
            add(10716.0, 0.019, bell ? 61.0 : 153.0, 0.13);
            add(2034.0, 0.006 + 0.013 * ring, 817.0, 0.24);
            add(2301.0, 0.006, 701.0, 0.16);
            add(3364.0, 0.004 + 0.033 * ring, 167.0, 0.18);
            add(4706.0, 0.004 + 0.072 * ring, 47.0, 0.19);
            add(4856.0, 0.009, 963.0, 0.14);
            add(6270.0, 0.008 + 0.073 * ring, bell ? 43.0 : 911.0, 0.17);
            add(7789.0, 0.019 - 0.006 * ring, bell ? 83.0 : 394.0, 0.18);
            add(10177.0, 0.022, bell ? 63.0 : 182.0, 0.16);
            // The bright face projects a cluster of high, short rings.
            // On the larger ride the ping separates from the lower wash.
            add(9303.0, 0.027 - 0.012 * ring, bell ? 74.0 : 216.0, 0.18);
            add(8224.0, 0.015, bell ? 174.0 : 383.0, 0.16);
            add(9775.0, 0.016 + 0.079 * ring, bell ? 52.0 : 221.0, 0.14);
            add(12920.0, 0.033 - 0.017 * ring, 45.0, 0.21);
            add(11764.0, 0.023 - 0.019 * ring, bell ? 121.0 : 116.0, 0.12);
            add(1560.0, 0.0061, 1031.0, 0.14);
            // A tip nearer the dome launches one family of short waves
            // while its shoulder touches and damps the other.
            const double dome = ring * (1.0 + 0.34 * hit.place);
            const double face = bow * (1.0 - 0.51 * hit.place);
            add(7510.0, 0.106 * dome + 0.008 * face, 39.0, 0.13);
            add(8742.0, 0.076 * dome + 0.011 * face, 49.0, 0.15);
            add(8429.0, 0.028 * ring + 0.009 * bow, 163.0, 0.15);
            add(11202.0, 0.081 * dome + 0.008 * face, 44.0, 0.21);
            add(12647.0, 0.036 * dome + 0.013 * face, 29.0, 0.23);
            add(11624.0, 0.031 * face + 0.004 * ring, bell ? 134.0 : 86.0, 0.18);
            add(12185.0, 0.021 * face, 47.0, 0.18);
            add(9053.0, 0.025 * face, 177.0, 0.11);
            // A narrow band of edge waves carries through the next stroke.
            // The bell adds a higher neighbour to the bright bow note.
            add(643.0, 0.018 * face, 771.0, 0.27);
            add(3948.0, 0.006 * bow + 0.048 * ring, 68.0, 0.16);
            add(10813.0, 0.024 * face + 0.011 * dome, 191.0, 0.11);
            add(10219.0, 0.014 * face + 0.023 * dome, 198.0, 0.13);
            bloom(0.113 - 0.039 * ring, 2.78, 0.009 + 0.032 * ring, 1.1, bell ? 73.0 : 178.0,
                  0.048 - 0.007 * ring, bell ? 39.0 : 77.0, 1.35);
        } else {
            add(237.0, 0.009 * foot + 0.116 * crash, 301.0, 0.72);
            add(286.0, 0.031 * foot + 0.009 + 0.088 * ring + 0.096 * crash,
                edge ? 148.0 : (bell ? 61.0 : 29.0), 0.81);
            add(310.0, 0.01 + 0.027 * foot + 0.003 * ring + 0.061 * crash + 0.046 * brush,
                bell ? 841.0 : 1412.0, 0.67);
            add(330.0, 0.010 + 0.013 * ring + 0.049 * crash + 0.022 * brush, 761.0, 0.57);
            add(386.0, 0.008 + 0.01 * foot + 0.066 * crash + 0.027 * brush, bell ? 554.0 : 986.0,
                0.38);
            add(411.0, 0.021 + 0.011 * foot + 0.035 * ring + 0.109 * crash,
                317.0 - 133.0 * ring + 117.0 * crash, 0.59);
            add(577.0, 0.011 + 0.016 * foot + 0.032 * ring + 0.074 * crash, 154.0 + 214.0 * crash,
                0.46);
            add(620.0, 0.012 + 0.009 * foot + 0.008 * ring + 0.075 * crash + 0.026 * brush,
                bell ? 287.0 : 1154.0, 0.38);
            add(1301.0, 0.013 + 0.001 * ring + 0.05 * crash, 974.0, 0.27);
            add(1366.0, 0.014 + 0.061 * crash, 613.0, 0.39);
            add(1422.0, 0.012 + 0.018 * ring + 0.042 * crash, bell ? 1286.0 : 583.0, 0.12);
            add(1896.0, 0.006 + 0.005 * bow + 0.046 * crash, bell ? 486.0 : 1501.0, 0.14);
            // The dome moves as a unit at this frequency. Both overheads
            // hear nearly the same pulse over the wider ring of the bow.
            const double across = width;
            width *= 1.0 - 0.51 * ring;
            add(2275.0, 0.016 + 0.134 * ring + 0.089 * crash, 428.0 - 257.0 * ring, 0.25);
            width = across;
            add(3241.0, 0.016 + 0.055 * ring + 0.108 * crash, bell ? 156.0 : 642.0, 0.19);
            add(3420.0, 0.016 + 0.025 * ring + 0.082 * crash, 519.0 - 345.0 * ring, 0.11);
            add(3982.0, 0.017 + 0.034 * ring + 0.113 * crash, 202.0 - 81.0 * ring + 423.0 * crash,
                0.23);
            add(857.0, 0.011 + 0.006 * foot + 0.056 * crash, 1002.0, 0.32);
            add(803.0, 0.008 + 0.008 * ring + 0.042 * crash, 1190.0, 0.23);
            add(1276.0, 0.008 + 0.008 * foot + 0.046 * crash, 692.0, 0.25);
            add(1408.0, 0.004 + 0.026 * ring + 0.032 * crash, 954.0, 0.19);
            add(2623.0, 0.015 + 0.005 * ring + 0.018 * crash, 709.0, 0.15);
            add(2661.0, 0.004 + 0.022 * ring + 0.041 * crash, 703.0, 0.21);
            add(3406.0, 0.053 * bow + 0.041 * ring + 0.056 * crash,
                bell ? 137.0 : (edge ? 681.0 : 67.0), 0.11);
            add(4644.0, 0.006 + 0.079 * ring + 0.063 * crash, bell ? 37.0 : 624.0, 0.09);
            const double ping = 0.71 + 0.46 * (1.0 - hard) + 0.42 * ring + 0.47 * crash;
            add(5012.0, 0.014 * ping, 391.0, 0.13);
            if (edge) strikeTime = 59.0;
            add(7481.0, 0.015 * ping + 0.048 * crash, 283.0 + 286.0 * crash, 0.18);
            add(8106.0, 0.014 * ping + 0.044 * crash, 327.0 + 246.0 * crash, 0.13);
            add(8664.0, 0.014 * ping + 0.049 * crash, 218.0 + 211.0 * crash, 0.11);
            add(9150.0, 0.012 * ping + 0.049 * crash, 237.0 + 243.0 * crash, 0.13);
            add(9782.0, 0.011 * ping + 0.042 * crash, 203.0 + 153.0 * crash, 0.17);
            const double shoulder = bow * (1.0 + 0.47 * hit.place);
            add(6416.0, 0.034 * shoulder + 0.032 * ring + 0.039 * crash, 47.0 + 492.0 * crash,
                0.24);
            add(6171.0, 0.012 * bow + 0.021 * ring + 0.051 * crash, 223.0 + 378.0 * crash, 0.15);
            add(5792.0, 0.009 * bow + 0.008 * ring + 0.047 * crash, 354.0 + 335.0 * crash, 0.16);
            add(5394.0, 0.006 * bow + 0.029 * ring + 0.091 * crash, 177.0 + 537.0 * crash, 0.16);
            add(5925.0, 0.005 * bow + 0.038 * ring + 0.047 * crash, 112.0 + 491.0 * crash, 0.13);
            add(11420.0, 0.023 * bow + 0.021 * ring, 222.0, 0.11);
            // Small changes in where the tip lands favour opposite sides
            // of the bow. The larger ride has two strong notes near 620 Hz.
            const double innerBow = bow * (1.0 - 0.48 * hit.place);
            strikeTime = edge ? 18.0 : 3.8;
            add(642.0, 0.027 * innerBow + 0.008 * ring + 0.041 * crash, 856.0, 0.29);
            add(794.0, 0.018 * shoulder + 0.008 * ring, 963.0, 0.21);
            add(6046.0, 0.019 * shoulder + 0.012 * ring, 301.0, 0.12);
            add(9001.0, 0.014 * innerBow + 0.009 * ring, 289.0, 0.13);
            add(13400.0, 0.037 * shoulder + 0.014 * ring, 29.0, 0.21);
            add(12445.0, 0.024 * bow + 0.032 * ring, 127.0, 0.19);
            bloom(0.079 + 0.074 * ring + 0.008 * crash, 3.39 + 10.4 * crash,
                  0.009 + 0.018 * ring + 0.134 * crash - 0.081 * brush, 1.1 + 48.0 * crash,
                  267.0 + 570.0 * crash, 0.051 + 0.029 * ring + 0.076 * crash,
                  72.0 + 377.0 * crash - 213.0 * brush, 1.45 + 6.87 * crash);
        }
    }

    void crash(const Stroke& hit, int size) {
        const bool broad = size == 1;
        const bool shorter = size == 2;
        const double arrival = broad ? 1.81 : (shorter ? 0.51 : -1.04);
        const double soft = 1.0 - square(hit.velocity);
        const double force = broad ? 0.39 + 0.091 * soft : (shorter ? 0.197 : 0.489 + 0.24 * soft);
        const double travel = broad ? 1.47 : (shorter ? 3.68 : 0.65);
        contactWave.strike(hit, rate, shine, arrival, force, broad ? 0.72 : 0.69, travel);
        if (!shorter) contactWave.rim(hit, rate, false, broad);
        if (broad)
            contactWave.edge(hit, rate, 14.29, 394.0, 0.74, 2.47, 0.63);
        else if (!shorter)
            contactWave.edge(hit, rate, 11.73, 543.0, 0.6, -0.29, 0.42);
        // A light touch can start the long bending modes without much
        // transfer into short waves. A heavy edge breaks into a wash.
        shine *= 1.0 - (broad ? 0.61 : 0.43) * soft;
        waist = 1.0 - (broad ? 0.54 : 0.38) * soft;
        const double flex = (0.424 + 0.318 * (1.0 - hit.velocity)) * (shorter ? 0.68 : 1.0);
        const double root = broad ? 315.0 : (shorter ? 479.0 : 391.0);
        const double ring = broad ? 1.24 : (shorter ? 0.69 : 1.0);
        const double support = (1.0 + 0.29 * soft) * ring;
        width = 1.02;
        strikeTime = shorter ? 7.34 : 13.9;
        throat = 0.096;
        lift = 0.81;
        bend = 0.071;
        texture = 0.971;
        blur = 0.83;
        add(root * 0.854, 0.058 * flex, 181.0, 0.73);
        add(root * 0.98, 0.211 * flex, 161.0 * (1.0 + 0.28 * soft), 1.0);
        add(root * 1.064, 0.151 * flex, 243.0 * (1.0 + 0.35 * soft), 0.69);
        add(root * 1.122, 0.147 * flex, 218.0, 0.63);
        add(root * 1.163, 0.218 * flex, 111.0, 0.47);
        add(root * 1.254, 0.11 * flex, 190.0, 1.0);
        add(root * 1.422, 0.091 * flex, 350.0, 0.68);
        strikeTime = 9.31;
        add(broad ? 518.0 : root * 1.752, 0.039 + (broad ? 0.034 * soft : 0.0), 288.0, 0.33);
        add(root * 2.124, broad ? 0.034 : 0.031, 301.0, 0.34);
        add(broad ? 1163.0 : root * 3.041, broad ? 0.055 : 0.019, 427.0, 0.15);
        strikeTime = broad ? 24.0 : 13.0;
        add(broad ? 2874.0 : (shorter ? 2982.0 : 3314.0), broad ? 0.127 : (shorter ? 0.099 : 0.081),
            575.0 * ring, 0.12);
        add(broad ? 3071.0 : (shorter ? 4211.0 : 3962.0), broad ? 0.092 : 0.064, 442.0 * ring,
            0.18);
        add(broad ? 3746.0 : 4169.0, 0.072, 513.0 * ring, 0.12);
        add(broad ? 4547.0 : (shorter ? 5467.0 : 5547.0), 0.057, 492.0 * ring, 0.12);
        add(broad ? 3451.0 : (shorter ? 5895.0 : 6450.0), 0.047, 471.0 * ring, 0.13);
        add(7063.0 / ring, 0.035, 245.0 * ring, 0.16);
        // The short waves arrive after the first, low edge flex.
        strikeTime = 26.0 * ring;
        add(root * 1.147, (0.098 + 0.067 * soft) * flex, 612.0 * support, 0.24);
        add(broad ? 955.0 : root * 2.33, (broad ? 0.057 : 0.031) * flex, 401.0 * ring, 0.33);
        add(broad ? 2291.0 : (shorter ? 2273.0 : 2546.0), broad ? 0.048 : 0.074, 746.0 * ring,
            0.14);
        add(broad ? 3107.0 : (shorter ? 3630.0 : 3296.0), 0.046, 711.0 * ring, 0.11);
        add(broad ? 3888.0 : (shorter ? 3759.0 : 4317.0), broad ? 0.069 : 0.041, 731.0 * ring,
            0.18);
        add(broad ? 4809.0 : (shorter ? 4660.0 : 4410.0), broad ? 0.062 : 0.036, 655.0 * ring,
            0.12);
        add(7672.0, 0.045, 523.0 * ring, 0.11);
        add(8591.0, 0.037, 614.0 * ring, 0.09);
        strikeTime = 45.0 * ring;
        add(root * 1.821, 0.032 * flex, 541.0 * ring, 0.52);
        add(broad ? 1985.0 : 1789.0, 0.019, 497.0 * ring, 0.24);
        add(broad ? 6303.0 : 6481.0, broad ? 0.053 : 0.024, 518.0 * ring, 0.17);
        add(7329.0, 0.047, 317.0 * ring, 0.13);
        add(9247.0, 0.051, 351.0 * ring, 0.18);
        add(10793.0, broad ? 0.026 : 0.044, 258.0 * ring, 0.13);
        // The middle ring persists when a light brush of the edge
        // fails to set up a full wash. It identifies the plate.
        strikeTime = broad ? 21.8 : (shorter ? 5.8 : 12.3);
        add(broad ? 1646.0 : (shorter ? 1402.0 : 2567.0), broad ? 0.083 : 0.061,
            broad ? 544.0 : 197.0 * ring, 0.21);
        add(broad ? 1711.0 : (shorter ? 1622.0 : 2490.0), broad ? 0.046 : 0.057, 238.0 * ring,
            0.17);
        add(broad ? 2221.0 : (shorter ? 1536.0 : 2146.0), 0.034, 392.0 * ring, 0.23);
        add(broad ? 3764.0 : (shorter ? 4241.0 : 4443.0), 0.054, 278.0 * ring, 0.09);
        strikeTime = 32.0;
        add(broad ? 1477.0 : (shorter ? 1034.0 : 1891.0), 0.026, 588.0 * ring, 0.18);
        add(broad ? 5813.0 : (shorter ? 5323.0 : 5732.0), broad ? 0.064 : 0.038, 545.0 * ring,
            0.12);
        add(broad ? 5358.0 : (shorter ? 7557.0 : 5259.0), 0.039, 487.0 * ring, 0.15);
        add(broad ? 344.0 : (shorter ? 497.0 : 469.0), (0.057 + 0.069 * soft) * flex,
            676.0 * support, 0.36);
        bloom((shorter ? 0.065 : 0.107 + 0.016 * soft), 18.3,
              0.126 + (shorter ? 0.016 : 0.0) - 0.041 * soft, 45.0 * ring, 621.0 * ring,
              broad ? 0.067 : 0.087, (broad ? 373.0 : 428.0) * ring * (1.0 - 0.33 * soft), 10.7);
    }

    void china(const Stroke& hit, bool pale) {
        // The lip turns upward. The tip and the first strong curvature
        // travel in the same direction towards the nearer overhead.
        contactWave.strike(hit, rate, shine, pale ? -0.83 : 1.81, pale ? 0.678 : 0.667, 0.44,
                           pale ? 0.69 : 0.65);
        contactWave.edge(hit, rate, pale ? 1.53 : 1.46, pale ? 648.0 : 613.0, pale ? 0.463 : 0.531,
                         0.0, 0.97, 1.81, pale ? 0.29 : 0.37);
        width = 1.034;
        throat = 0.26;
        strikeTime = 5.6;
        lift = 0.79;
        bend = pale ? 0.035 : 0.051;
        lightRing = pale ? 1.29 : 1.107;
        texture = 0.956;
        blur = 0.86;
        const double flex = pale ? 0.078 : 0.033;
        const double root = pale ? 1154.0 : 907.0;
        add(root * 0.36, pale ? 0.004 : 0.021, 85.0, 0.55);
        add(root * 0.681, flex * (pale ? 0.48 : 0.41), 180.0, 1.0);
        add(root * 0.933, flex * 0.58, 101.0, 0.84);
        add(root * 0.959, flex * 0.64, 121.0, 0.68);
        add(root, flex, 202.0, 0.53);
        add(root * 1.024, flex * 0.63, 231.0, 0.67);
        add(root * 1.046, flex * 0.53, 167.0, 0.74);
        add(root * 1.074, flex * 0.73, 134.0, 0.48);
        add(root * 1.45, 0.04, 189.0, 0.31);
        add(pale ? 1878.0 : 1721.0, 0.036, 262.0, 0.28);
        add(pale ? 2292.0 : 2651.0, 0.03, 236.0, 0.22);
        add(pale ? 2867.0 : 2710.0, 0.029, 184.0, 0.2);
        add(3464.0, pale ? 0.017 : 0.035, 170.0, 0.18);
        add(4647.0, 0.032, 129.0, 0.16);
        add(pale ? 7559.0 : 7359.0, pale ? 0.025 : 0.036, 271.0, 0.18);
        add(pale ? 5433.0 : 5959.0, pale ? 0.019 : 0.031, 262.0, 0.19);
        add(10093.0, pale ? 0.021 : 0.016, 139.0, 0.13);
        // The higher, narrower lip leaves two clear notes above the
        // rattle. The heavier china has a broad response in the middle.
        add(pale ? 9359.0 : 5840.0, pale ? 0.018 : 0.035, 324.0, 0.14);
        add(pale ? 2839.0 : 4293.0, pale ? 0.012 : 0.039, 157.0, 0.21);
        add(pale ? 2329.0 : 1879.0, pale ? 0.014 : 0.029, 188.0, 0.19);
        add(pale ? 7535.0 : 5323.0, pale ? 0.014 : 0.035, 185.0, 0.16);
        add(pale ? 763.0 : 470.0, pale ? 0.019 : 0.041, pale ? 363.0 : 48.0, 0.43);
        add(pale ? 1131.0 : 1441.0, 0.049, 43.0, 0.33);
        add(pale ? 1178.0 : 5218.0, pale ? 0.017 : 0.037, 185.0, 0.23);
        // The longest bends collect around the rolled edge and hub as the
        // metal settles. Each arrives well after the initial recoil.
        strikeTime = 99.0;
        add(pale ? 237.0 : 247.0, pale ? 0.0014 : 0.0028, pale ? 2440.0 : 3310.0, 0.41);
        add(pale ? 218.0 : 261.0, pale ? 0.001 : 0.0023, pale ? 2560.0 : 3190.0, 0.31);
        add(pale ? 721.0 : 429.0, pale ? 0.00195 : 0.0024, 1740.0, 0.32);
        add(pale ? 749.0 : 905.0, pale ? 0.004 : 0.011, 1341.0, 0.31);
        add(pale ? 1158.0 : 1882.0, pale ? 0.004 : 0.014, 1121.0, 0.27);
        add(pale ? 1181.0 : 1307.0, pale ? 0.006 : 0.012, 1019.0, 0.19);
        add(pale ? 1104.0 : 1198.0, 0.0054, 924.0, 0.19);
        add(pale ? 1110.0 : 497.0, 0.0029, 1307.0, 0.22);
        add(pale ? 1236.0 : 1883.0, 0.0031, 1125.0, 0.21);
        add(pale ? 404.0 : 368.0, 0.0017, 1771.0, 0.28);
        add(pale ? 764.0 : 913.0, 0.0031, 1338.0, 0.24);
        add(pale ? 855.0 : 1904.0, 0.0041, 1027.0, 0.22);
        add(pale ? 625.0 : 636.0, 0.0019, 1510.0, 0.23);
        add(pale ? 1123.0 : 2340.0, 0.0033, 1071.0, 0.17);
        bloom(pale ? 0.118 : 0.182, 2.81, pale ? 0.067 : 0.163, 9.4, 278.0, pale ? 0.077 : 0.126,
              273.0);
    }

    void smallBell(const Stroke& hit, bool accent) {
        const double hard = clamp((hit.velocity - 0.22) / 0.61, 0.0, 1.0);
        width = accent ? 1.27 : 0.55 + 0.363 * hard;
        throat = 0.046;
        strikeTime = accent ? 1.26 : 7.5;
        lift = accent ? 0.14 : 0.61;
        bend = accent ? 0.0164 : 0.049;
        texture = accent ? 0.981 : 0.923;
        blur = accent ? 0.91 : 0.81;
        contactWave.fromRight = accent;
        if (accent) {
            contactWave.strike(hit, rate, shine, 0.19, 0.716, 0.86, 0.63);
            contactWave.edge(hit, rate, 1.22, 1330.0, 0.28, 0.0, 0.94, 0.17, 0.72);
            add(1792.0, 0.212, 331.0, 1.0);
            add(1587.0, 0.048, 612.0, 0.47);
            add(1061.0, 0.015, 1295.0, 0.18);
            add(2711.0, 0.023, 546.0, 0.39);
            add(2254.0, -0.022, 163.0, 0.29);
            add(3837.0, 0.028, 92.0, 0.21);
            add(5665.0, 0.047, 304.0, 0.18);
            add(7841.0, 0.023, 261.0, 0.22);
            add(11054.0, 0.064, 36.0, 0.15);
            add(1564.0, 0.042, 237.0, 0.34);
            add(5708.0, 0.059, 141.0, 0.12);
            add(1356.0, 0.0075, 2090.0, 0.11);
            add(8586.0, 0.016, 142.0, 0.24);
            add(5751.0, 0.033, 54.0, 0.33);
            add(975.0, 0.003, 746.0, 0.17);
            // The two edges of the wall ring together at first. One
            // stores energy much longer. Its pitch settles near 1792 Hz.
            strikeTime = 83.0;
            add(896.0, 0.0011, 2270.0, 0.21);
            modePair(1792.0, 0.023, 1560.0, 1.0, 0.0, offset[0]);
            add(2252.0, 0.009, 843.0, 0.32);
            add(531.0, 0.0007, 2583.0, 0.23);
            bloom(0.139, 2.9, 0.033, 0.56, 76.0, 0.06, 70.0, 1.61);
        } else {
            contactWave.edge(hit, rate, 4.32, 1089.0, 0.31 - 0.071 * hard, 0.0, 0.77, 0.96, 0.65);
            const double roll = 1.44 - 0.95 * hard;
            const double thin = 0.34 + 0.63 * square(hard);
            const double life = 1.97 - 0.91 * hard;
            strikeTime = 3.6;
            add(610.0, 0.079 * roll, 113.0, 1.0);
            add(1023.0, 0.107 * roll, 231.0 * life, 0.63);
            add(1045.0, 0.165 * roll, 194.0 * life, 0.55);
            add(1084.0, 0.159 * roll, 210.0 * life, 0.74);
            add(1133.0, 0.098 * roll, 169.0 * life, 0.54);
            add(1652.0, 0.041, 97.0, 0.48);
            add(3126.0, 0.029, 207.0, 0.27);
            add(6071.0, 0.032, 231.0, 0.18);
            add(7103.0, 0.032, 193.0, 0.17);
            add(1062.0, 0.057 * roll, 216.0, 0.65);
            add(1106.0, 0.059 * roll, 221.0, 0.58);
            add(1195.0, 0.219 * roll, 32.0, 0.61);
            add(1242.0, 0.217 * roll, 27.0, 0.56);
            add(1465.0, 0.139 * roll, 53.0, 0.37);
            strikeTime = 19.0;
            add(9460.0, 0.081 * thin, 173.0, 0.08);
            add(9624.0, 0.081 * thin, 184.0, 0.14);
            add(7715.0, 0.027 + 0.014 * thin, 265.0, 0.13);
            add(1061.0, 0.097 * roll, 191.0 * life, 0.64);
            add(1149.0, 0.068 * roll, 157.0 * life, 0.37);
            add(902.0, 0.059 * roll, 285.0 * life, 0.58);
            add(4588.0, 0.037 * roll, 236.0 * life, 0.17);
            add(2033.0, 0.032 * roll, 224.0 * life, 0.29);
            add(2606.0, 0.029 * roll, 238.0 * life, 0.22);
            add(3095.0, 0.041 * roll, 206.0 * life, 0.17);
            add(2451.0, 0.011, 473.0, 0.23);
            add(881.0, 0.009, 392.0, 0.28);
            add(170.0, 0.0034, 531.0, 0.33);
            add(5436.0, 0.031, 234.0, 0.16);
            add(6091.0, 0.024, 239.0, 0.22);
            bloom(0.064 - 0.031 * hard, 4.11, 0.083, 24.0, 203.0 * life, 0.181 * thin, 193.0, 1.79);
        }
    }

    double energy() const {
        double stored = square(wash.sounding) + square(spokes.energy());
        for (int i = 0; i < count; ++i) stored += square(mode[i].x) + square(mode[i].v);
        return stored;
    }

    void strike(const Stroke& hit, int key, double opening, double colour, double sway) {
        // A tap on the bell adds a new sound without resetting the rocking
        // of a loud edge. A change of foot position moves the entire hat.
        const double stored = energy();
        const double nextGap = key == 26 ? opening : ((key == 46 || key == 24) ? 1.0 : 0.0);
        const bool foot = piece == 0 && (key == 44 || key == 24 || gap != nextGap);
        const bool fresh = left <= 0 || pinch > 0.0 || foot;
        transfer =
            fresh || stored < 1.0e-19 ? 1.0 : square(hit.level) / (square(hit.level) + stored);
        const double oldBend = bend;
        const double oldWidth = width;
        const double oldBlend = blur;
        const double oldThroat = throat;
        const double oldTexture = texture;
        const double oldShine = shine;
        scatter = hit.scatter;
        // The two heavier rides keep their clear, high note through a
        // sequence of strokes. Most of the change is in which modes ring.
        const double tuning = piece == 9 ? 0.00035 : (piece == 1 || piece == 2 ? 0.00093 : 0.0036);
        pitch = hit.pitch * (1.0 + tuning * scatter * pattern.bipolar());
        hold = hit.length * (1.0 + 0.069 * scatter * pattern.bipolar());
        // In a large excursion the lower modes transfer more of their
        // energy to the wash. A soft stroke leaves them freer to ring.
        const bool edge = key == 31 || key == 49 || key == 57;
        lightRing = edge ? 1.0 + 0.267 * (1.0 - square(hit.velocity)) : 1.0;
        if (edge)
            mounting = lerp(mounting, 1.0, transfer);
        else if (fresh)
            mounting = 0.0;
        level = hit.level;
        shine = colour * (0.75 + 0.34 * hit.velocity);
        stick = hit.hardness;
        count = 0;
        if (fresh) control = 0;
        hand = 1.0;
        palm = 1.0;
        covered = 1.0;
        pinch = 0.0;
        if (piece == 0)
            hats(hit, key, nextGap);
        else if (piece <= 2)
            ride(hit, piece == 2, key == 53 || key == 30, key == 31);
        else if (piece <= 5)
            crash(hit, piece - 3);
        else if (piece <= 7)
            china(hit, piece == 7);
        else
            smallBell(hit, piece == 9);

        undercurrent(hit, key);
        bend = lerp(oldBend, bend, transfer);
        width = lerp(oldWidth, width, transfer);
        blur = lerp(oldBlend, blur, transfer);
        throat = lerp(oldThroat, throat, transfer);
        texture = lerp(oldTexture, texture, transfer);
        shine = lerp(oldShine, shine, transfer);
        attack = max(attack, ceilToInt(0.014 * (piece == 0 ? 51.0 : strikeTime) * rate));
        const double energy = max(wash.sounding, spokes.energy());
        initial = lerp(initial, level / (level + 79.0 * energy + 1.0e-14), transfer);
        liftOff = (key == 44 || key == 24) ? 0.0 : 1.0;
        liftRate = 1.0 - loss(key == 24 ? 4.31 : 9.1, rate);
        pump = min(1.6, lerp(pump, pump * 0.5 + hit.velocity, transfer));
        pumpLoss = loss(piece == 9 ? 322.0 : 68.0, rate / interval);
        movement = sway;
        const double remainder = piece == 0 ? 0.13 + 0.43 * gap : 0.71;
        swing = min(1.45,
                    lerp(swing, swing * remainder + (0.35 + 0.65 * hit.velocity) * lift, transfer));
        angle += 0.47 * hit.place * transfer;
        otherAngle += 0.84 * hit.place * transfer;
        if (angle < 0.0) angle += twoPi;
        if (otherAngle < 0.0) otherAngle += twoPi;
        left = max(left, ceilToInt(rate * max(1.4, hold * 13.0)));
    }

    void catchEdge(double strength) {
        if (left <= 0) return;
        if (strength <= pinch) return;
        if (piece > 0) {
            const double speed = pinch > 0.0 ? 0.0 : min(0.27, sqrt(energy()));
            fingers.close(piece, rate, pitch, speed, strength, angle);
            if (speed > 0.0) {
                // The hand breaks the symmetry of the rim. As the fingers
                // settle, deflect some energy back across the bow. The
                // short waves die first, leaving a soft halo at the nodes.
                const double scattered = speed * sqrt(strength * (1.0 - strength));
                spokes.low.send(scattered * 0.49, 11.0, 573.0, rate);
                spokes.middle.send(scattered * 0.46, 8.3, 271.0, rate);
                spokes.high.send(scattered * 0.39, 5.7, 241.0, rate);
            }
        }
        pinch = strength;
        // A relaxed fingertip catches the short waves first. Several modes
        // have a node near the grip and keep ringing until the palm closes.
        hand = loss(5.1 + 241.0 * square(1.0 - strength), rate);
        palm = loss(6.7 + 422.0 * square(1.0 - strength), rate);
        covered = loss(6.4 + 539.0 * (1.0 - strength), rate);
    }

    void shift() {
        angle += speed;
        if (angle >= twoPi) angle -= twoPi;
        otherAngle += speed * (piece == 0 ? 0.621 : 1.611);
        if (otherAngle >= twoPi) otherAngle -= twoPi;
        const double tilt = sin(angle);
        const double nod = sin(otherAngle);
        const double weight = swing * movement;
        // A thin edge flexes locally before the whole sheet tilts.
        const bool crash = piece >= 3 && piece <= 5;
        const double sweep =
            (piece == 5 ? 1.0 - 0.64 * min(1.0, pump) : 1.0) - 0.94 * min(1.0, 1.57 * mounting);
        const double wobble = (0.53 * tilt + 0.48 * nod) * weight * sweep;
        // A rolling disc is also a moving source. Different lobes of a
        // bending mode approach the pickup from opposite sides of the nut.
        const double travel = weight * (piece == 1 ? 0.27 : (piece == 2 ? 0.41 : 1.0));
        const double outward = 0.0031 * travel * cos(angle);
        const double sideways = 0.0047 * travel * cos(otherAngle);
        const double rough = spark.bipolar() * pump;
        if (piece == 0) {
            const double motion = aperture - gap;
            aperture -= tighten * motion;
            if (motion > 0.0) {
                // The moving plates collide as the foot comes down. A
                // silent hat stays silent. Only stored motion feeds the slap.
                const double collision = tighten * motion * wash.sounding;
                spray.travelling = min(0.69, spray.travelling + 1.37 * collision);
            }
            lower *= settled;
            const double pressure = max(0.0, 1.0 - lower * 4.15);
            const double collisions =
                separation * square(pressure) * (10.8 + 18.1 * square(square(1.0 - gap)));
            close = exp(-((friction + collisions) / hold + braking) / rate);
            braking *= brakeLoss;
        }
        // A very long wash can reach the host tail limit. Drain the
        // last motion smoothly, including the displacement of each mode.
        const double release = left < ending ? stopLoss : 1.0;
        grip = hand * close * release;
        binding = covered * close * release * drag;
        if (piece == 0 && aperture > 0.08) {
            // A top plate rocks about its mount. Glancing contact makes
            // a spray of very short waves and a faint knock on the rod.
            // The high and low rims meet twice per cycle. Nodding
            // shifts the contact point and can miss a glancing stroke.
            const double reach = tilt + 0.34 * nod;
            const double loose = square(square(aperture));
            const double swingLimit = (0.051 + 0.212 * max(0.0, hatForce - 0.97)) * loose;
            const bool meeting = abs(reach) > 0.738 && abs(reach) * weight > swingLimit;
            if (meeting && !touching) {
                // The top can still brush the lower rim on a slow pass.
                // An accent pushes it further off axis, leaving a few
                // late contacts before it stops reaching across the gap.
                const double excursion = clamp((1.3 - hatForce) * 2.7, 0.0, 1.0);
                const double reachBack = loose * square(1.0 - lower) * (1.0 - lower) * excursion;
                const double force =
                    wash.sounding * aperture * (weight + 0.49 * reachBack) * hatBias;
                const double rebound =
                    (1.13 + 3.42 * (1.0 - lower)) * (1.0 + 0.67 * spark.bipolar());
                const double impulse = force * rebound * (1.0 - 0.31 * loose * excursion);
                touchNoise.send(impulse, 0.91, 10.6, rate);
                // Some energy stays in the metal along the touching arc.
                sliding.send(0.39 * impulse * shine, 2.11, 22.4, rate);
            }
            touching = meeting;
        }
        const double drift = bend * (pump * 0.68 + 0.19 * wobble + 0.14 * rough);
        // Strike and scrape are stochastic. As the material quietens the
        // junction closes, leaving the original bending waves to interfere.
        sheet.curve(0.32 * wobble + 0.19 * rough, texture * (1.0 - 0.81 * initial));
        diffusion = 1.0 - blur + initial * 0.87;
        initial *= patternLoss;
        const double scrape = piece == 0 ? aperture * (1.0 - aperture) * 4.0 : 0.0;
        roughness += 0.071 * (spark.bipolar() - roughness);
        scrub += 0.054 * (spark.bipolar() - scrub);
        const double rattle = piece == 0 ? aperture * hatBias : 0.0;
        const double touch = clamp(3.4 * (abs(wobble) - (0.13 + 0.31 * aperture)), 0.0, 1.0);
        contact += jitter * (touch - contact);
        const double rub = rattle * (contact + lower * scrub);
        const double flare = rattle * weight * (1.14 * nod - 0.17 * tilt);
        const double shimmer = clamp(1.23 * (0.47 + tilt * nod + 0.38 * nod) * rattle, 0.0, 1.6);
        // Low notes radiate around the rim. The shorter bending waves
        // project upwards and sweep past a microphone as the mount rocks.
        const double spread = crash ? 1.57 : (piece == 0 ? 0.73 : (piece <= 2 ? 1.17 : 0.74));
        rock = clamp(1.0 + spread * wobble - 0.23 * rub, 0.19, 1.81);
        glint = clamp(1.0 - 0.63 * wobble + 0.39 * nod * weight - 0.57 * flare, 0.24, 1.74);
        breath = clamp(1.0 + (0.12 + scrape * 0.28) * wobble +
                           (0.39 * roughness + 0.75 * rub) * movement - 0.51 * flare,
                       0.21, 1.62);
        shineMotion = clamp(1.0 - ((crash ? 0.89 : 0.53) + 0.4 * rattle) * wobble +
                                (0.64 * roughness + 0.83 * rub) * movement,
                            0.26, 1.91);
        // Glancing contact as the plates rock brings out a sequence of
        // short high sprays above the more slowly turning lower modes.
        jet = clamp(shineMotion + (shimmer - 0.66 * rattle) * weight, 0.18, 2.08);
        const Array<double, 4> facingGain = {rock, glint, jet, lerp(1.0, jet, 0.72)};
        for (int n = 0; n < count; ++n) {
            // Modes with a node at the touching edge keep a bright
            // after-ring through the closing foot.
            const double contactLoss = piece == 0 ? lerp(close, 1.0, isolation[n]) : close;
            const double damping =
                (n % 3 == 0 ? palm : hand) * contactLoss * release * (zone[n] < 2 ? drag : 1.0);
            const double facing = directivity[n];
            // The short ripples near the hat clutch move through a
            // smaller arc than the edges. Their pitch wanders less.
            const bool upperRide = (piece == 1 || piece == 2) && zone[n] == 2;
            const double lever = zone[n] == 3 ? 0.27 : (upperRide ? 0.48 : 1.0);
            mode[n].move(lever * drift, damping, lever * (outward + facing * sideways));
            projection[n] = facingGain[zone[n]] * (1.0 + 0.33 * facing * tilt * weight);
        }
        spokes.move(drift, grip, binding, outward, sideways);
        fingers.sway(outward, sideways);
        swing *= ringLoss;
        mounting *= mountLoss;
        pump *= pumpLoss;
        control = interval;
        if (++check == 32) {
            check = 0;
            double energy = wash.sounding + spray.sounding + point.sounding + spokes.energy() +
                            sliding.sounding + touchNoise.sounding + lowerEdge.sounding;
            for (int n = 0; n < count; ++n) energy += abs(mode[n].x) + abs(mode[n].v);
            if (energy < 0.00000033 && fingers.left <= 0) {
                for (Mode& m : spokes.vibration) energy += abs(m.x) + abs(m.v);
                if (energy < 0.00000033) left = 0;
            }
        }
    }

    void step(Stereo& out, double pan) {
        --left;
        if (control == 0) shift();
        contactWave.step(out, pan, grip);
        if (stickNote.left > 0) stickNote.step(out, pan);
        fingers.step(out, pan, left < ending);
        --control;
        liftOff += liftRate * (1.0 - liftOff);
        double body = 0.0, across = 0.0;
        if (attack > 0) {
            for (int n = 0; n < count; ++n) {
                const double y = mode[n].step();
                body += projection[n] * (y - skin[n].waiting(mode[n]));
                across += projection[n] * (mode[n].v - skin[n].v) * pickup[n];
            }
            if (--attack == 0) {
                for (Coupling& c : skin) c.clear();
            }
        } else {
            for (int n = 0; n < count; ++n) {
                body += projection[n] * mode[n].step();
                across += projection[n] * mode[n].v * pickup[n];
            }
        }

        const double clack = point.step(grip);
        const double hiss = spray.step(grip);
        const double edge = wash.step(0.5 * (grip + binding));
        double mid = 0.0, side = 0.0;
        if (clack + hiss + edge + spokes.energy() + sliding.sounding > 0.00000001) {
            const double a = spark.bipolar() * 1.73205;
            const double b = spark.bipolar() * 1.73205;
            sheet.step(a, b);
            // The first flight of the waves is heard without a return.
            const double direct = diffusion;
            mid =
                centre.radiate(a * direct + sheet.front * blur, a, edge, hiss * jet, clack, throat);
            side = difference.radiate(b * direct + sheet.side * blur, b, edge, hiss * jet, clack,
                                      throat);
            if (piece <= 2) {
                const double ring = tipRing.step(grip);
                const double air = tipAir.step(grip);
                mid += centre.impact(a, ring, air);
                side += difference.impact(b, ring, air);
            }
        }
        Stereo field;
        spokes.step(field, rock, glint, shineMotion, grip, binding, sheet.radial, sheet.across);
        if (piece == 0) {
            const double glide = sliding.step(grip) * jet;
            field.l += lip.step(sheet.across) * glide;
            field.r -= lipSide.step(sheet.radial) * glide;
            const double sparkForce = touchNoise.step(grip);
            const double foot = tread.step(grip);
            const double returning = lowerEdge.step(grip);
            if (sparkForce + foot + returning > 0.00000001) {
                const double surface = 1.73205 * spark.bipolar();
                const double hissTop = tick.step(surface) * (sparkForce * shine + returning);
                field.l += hissTop + rod.step(surface) * (0.026 * sparkForce + foot);
                field.r -= hissTop * 0.41;
            }
        }
        // The chick starts with pedal travel. The rod and plates
        // build pressure together as the top cymbal comes to rest.
        const double hit = 1.0 - footPressure * (1.0 - liftOff);
        out.spot((body + field.l) * hit + mid * breath * liftOff,
                 (across + width * field.r) * hit + width * side * breath * liftOff, pan);
    }
};

// A light tip on the top plate alone is independent of the pedal. The
// short-wavelength vibration is heard above an existing open hat. It
// neither grips that plate nor changes who can catch it with pressure.
struct HatTip {
    Array<Mode, 6> modes;
    Array<Coupling, 6> front;
    Resonance tip;
    Resonance edge;
    Packet tap;
    Packet ring;
    Random fibre;
    double rate = 0.0;
    int left = 0;

    void prepare(double sr) {
        rate = sr;
        fibre.seed(37813);
        tip.design(14470.0, 2.52, rate);
        edge.design(7160.0, 1.73, rate);
    }

    void strike(const Stroke& hit, double colour, bool light) {
        const double force = hit.level * (light ? 0.72 : 0.215) * (0.56 + hit.hardness);
        const Array<double, 6> hz = {1239, 4646, 5127, 7805, 9943, 13837};
        for (int i = 0; i < 6; ++i) {
            const double pitch = hit.pitch * hz[i];
            const double gain = clamp((0.45 - pitch / rate) * 23.0, 0.0, 1.0) *
                                (i == 0 ? 0.094 : (i == 1 ? 0.054 : 0.102));
            const double shade =
                (i >= 3 ? colour : 1.0) * (1.0 + 0.34 * hit.place * fibre.bipolar());
            modes[i].tune(pitch, (23.6 - 2.16 * i) * hit.length, 0.0, rate);
            front[i].launch(modes[i], force * gain * shade, i * 5.43 + hit.place, 0.47, rate);
        }
        tap.send(force * 0.24 * colour, 0.52, 3.14, rate);
        ring.send(force * 0.133 * colour, 1.57, 15.3 * hit.length, rate);
        left = ceilToInt(rate * 0.491 * hit.length);
    }

    void step(Stereo& out, double pan) {
        if (left <= 0) return;
        --left;
        double bell = 0.0;
        for (int i = 0; i < 6; ++i) {
            const double y = modes[i].step();
            bell += y - front[i].waiting(modes[i]);
        }
        const double x = 1.73 * fibre.bipolar();
        const double wood = tap.step(1.0) * tip.step(x);
        const double metal = ring.step(1.0) * edge.step(x);
        out.spot(bell + wood + metal, 0.24 * (wood - metal), pan);
    }
};
