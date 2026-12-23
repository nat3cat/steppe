// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio

// One shared key map for drums, velocity layers and pitched recordings.
struct Zone {
    Param role =
        choice("Label", {"Slot",  "Kick", "Rim",  "Snare", "Clap",   "Tom",  "Wood",  "Hat",
                         "Open",  "Tip",  "Bell", "Beads", "Shaker", "Drop", "Air",   "Metal",
                         "Crash", "Pan",  "Keys", "Bass",  "Chord",  "Wash", "Voice", "FX"},
               0)
            .defaults({1, 2, 3, 4, 5, 6, 7, 8, 5, 9, 11, 12, 13, 14, 10, 16})
            .help("Name in the piano roll and on the pad. Slot uses the slot number.");
    Param root = integer("Root", 0, 127, 36)
                     .defaults({36, 37, 38, 39, 40, 41, 42, 43, 44, 45, 46, 47, 48, 49, 50, 51})
                     .help("This MIDI key plays the sample at its recorded pitch.");
    Param low = integer("First key", 0, 127, 36)
                    .defaults({36, 37, 38, 39, 40, 41, 42, 43, 44, 45, 46, 47, 48, 49, 50, 51})
                    .help("Lowest MIDI key at the near side of this zone.");
    Param high = integer("Last key", 0, 127, 36)
                     .defaults({36, 37, 38, 39, 40, 41, 42, 43, 44, 45, 46, 47, 48, 49, 50, 51})
                     .help("Highest MIDI key at the far side of this zone.");
    Param feather = integer("Key fade", 0, 12, 0)
                        .help("Equal power fade either side of each key boundary, in semitones.");
    Param track =
        percent("Track", 100, 0, 200)
            .help("Keyboard tracking relative to Root. At zero all keys play the same pitch.");
    Param soft =
        integer("Min velocity", 1, 127, 1)
            .help("First velocity of this layer. Match the adjacent layer's end plus one.");
    Param loud =
        integer("Max velocity", 1, 127, 127).help("Last velocity of this layer, inclusive.");
    Param blend =
        integer("Velocity fade", 0, 63, 0)
            .help("Equal power fade this many velocity steps either side of a layer boundary.");
    Param take = integer("Cycle", 0, 8, 0)
                     .help(
                         "Zero stacks this sound. From each numbered group, one matching zone "
                         "plays per key press.");
    Param cut = integer("Choke", 0, 8, 0)
                    .defaults({0, 0, 0, 0, 0, 0, 1, 1, 0, 0, 0, 0, 0, 0, 0, 0})
                    .help(
                        "Silence older hits with the same nonzero number. Layers on one strike "
                        "ring together.");
    Param bus = integer("Pair", 0, 8, 0)
                    .help(
                        "Zero sends this zone to the main mix. One to eight select a separate "
                        "stereo output at note-on.");
    Param mode = choice("Play", {"Shot", "Gate", "Repeat", "Return"}, 0)
                     .help(
                         "Shot plays through key-up. Gate releases on key-up. Repeat and Return "
                         "loop while held.");
    Param reverse = toggle("Reverse", false).help("Start at the last frame of the trim.");
    Param begin =
        percent("In", 0).help("First frame of the playable part, measured in the whole file.");
    Param end = percent("Out", 100).help("First frame after the playable part of the recording.");
    Param loopIn = percent("Loop in", 22)
                       .activeWhen(mode, {"repeat", "return"})
                       .help("Lower edge of the loop in the whole file. Kept inside the trim.");
    Param loopOut = percent("Loop out", 78)
                        .activeWhen(mode, {"repeat", "return"})
                        .help("Upper edge of the loop in the whole file. Kept inside the trim.");
    Param splice =
        milliseconds("Splice", 0, 420, 14)
            .activeWhen(mode, {"repeat"})
            .help("Overlap the start and end of each repeat in source time. Shortens the period.");
    Param offset =
        milliseconds("Delay", 0, 90, 0)
            .help("Delay this layer at the next strike. Useful when aligning two attacks.");
    Param invert =
        toggle("Invert", false).help("Reverse polarity on both channels when layering recordings.");
    Param level = decibels("Level", -60, 18, 0)
                      .offAtMin()
                      .defaults({0, -1, -3, 0, -4, -2, -2, -5, -4, -2, 1, 1, -2, -4, -6, -9})
                      .help("Level of this zone on the main and direct outputs.");
    Param pan = percent("Pan", 0, -100, 100)
                    .defaults({0, -5, 0, 5, -16, 21, -17, -16, 18, -9, 22, 24, -30, 26, 0, 23})
                    .help("Stereo balance. The opposite side is silent at either extreme.");
    Param pitch =
        semitones("Tune", -48, 48, 0)
            .help("Tune in semitones. Enter a decimal or hold Shift for fine adjustments.");
    Param attack = milliseconds("Attack", 0, 1800, 0)
                       .help("Fade up each new hit. Zero keeps the very first sample.");
    Param release = milliseconds("Release", .5, 8000, 130)
                        .activeUnless(mode, {"shot"})
                        .help("Length of the falling envelope when the key or pedal lifts.");
    Param decay =
        milliseconds("Decay", 0, 8000, 0)
            .help("Time for a held sound to fall by 60 dB. Zero leaves the recording's own decay.");
    Param tone = frequency("Shade", 40, 22000, 22000)
                     .help("Per-zone low-pass cutoff. Fully open bypasses the filter.");
    Param velocity = percent("Velocity", 77).help("How strongly the played velocity shapes gain.");
    Param monitor =
        choice("Listen", {"Mute", "Play", "Solo"}, 1)
            .help("Solo listens to just the soloed pads on all outputs. Mute silences this pad.");

    int first(int frames) const { return clamp(roundToInt(frames * begin), 0, max(0, frames - 1)); }
    int past(int frames) const {
        return min(frames, max(first(frames) + 1, roundToInt(frames * end)));
    }
    int a(int frames) const {
        return clamp(roundToInt(loopIn * frames), first(frames),
                     max(first(frames), past(frames) - 2));
    }
    int b(int frames) const {
        return clamp(roundToInt(loopOut * frames), min(past(frames), a(frames) + 2), past(frames));
    }
    int keyLow() const { return min(low.index(), high.index()); }
    int keyHigh() const { return max(low.index(), high.index()); }
    int softest() const { return min(soft.index(), loud.index()); }
    int hardest() const { return max(soft.index(), loud.index()); }
    double weight(int key, int vel) const {
        // Centre a taper between the two boundary keys. At adjacent
        // equal fades the two squared gains sum to one at every step.
        double gain = 1.0;
        const int f = feather.index(), v = blend.index();
        if (keyLow() > 0) gain *= edgePower(key - keyLow(), f);
        if (keyHigh() < 127) gain *= edgePower(keyHigh() - key, f);
        if (softest() > 1) gain *= edgePower(vel - softest(), v);
        if (hardest() < 127) gain *= edgePower(hardest() - vel, v);
        return sqrt(gain);
    }
    double edgePower(int distance, int width) const {
        if (width <= 0) return distance >= 0 ? 1.0 : 0.0;
        const double u = clamp(.5 + (.5 + distance) / (2.0 * width), 0.0, 1.0);
        return u * u * (3.0 - 2.0 * u);
    }
};
