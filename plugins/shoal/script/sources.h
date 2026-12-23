// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio

AudioFile sound1 = audioFile("Sound 1")
                       .forSampler()
                       .withDefault("factory:keel.flac")
                       .help("Recording for zone 1. Replace with a mono or stereo sound.");
AudioFile sound2 = audioFile("Sound 2")
                       .forSampler()
                       .withDefault("factory:slat.flac")
                       .help("Recording for zone 2. Replace with a mono or stereo sound.");
AudioFile sound3 = audioFile("Sound 3")
                       .forSampler()
                       .withDefault("factory:hook.flac")
                       .help("Recording for zone 3. Replace with a mono or stereo sound.");
AudioFile sound4 = audioFile("Sound 4")
                       .forSampler()
                       .withDefault("factory:hands.flac")
                       .help("Recording for zone 4. Replace with a mono or stereo sound.");
AudioFile sound5 = audioFile("Sound 5")
                       .forSampler()
                       .withDefault("factory:dune.flac")
                       .help("Recording for zone 5. Replace with a mono or stereo sound.");
AudioFile sound6 = audioFile("Sound 6")
                       .forSampler()
                       .withDefault("factory:stave.flac")
                       .help("Recording for zone 6. Replace with a mono or stereo sound.");
AudioFile sound7 = audioFile("Sound 7")
                       .forSampler()
                       .withDefault("factory:chick.flac")
                       .help("Recording for zone 7. Replace with a mono or stereo sound.");
AudioFile sound8 = audioFile("Sound 8")
                       .forSampler()
                       .withDefault("factory:wake.flac")
                       .help("Recording for zone 8. Replace with a mono or stereo sound.");
AudioFile sound9 = audioFile("Sound 9")
                       .forSampler()
                       .withDefault("factory:bow.flac")
                       .help("Recording for zone 9. Replace with a mono or stereo sound.");
AudioFile sound10 = audioFile("Sound 10")
                        .forSampler()
                        .withDefault("factory:tip.flac")
                        .help("Recording for zone 10. Replace with a mono or stereo sound.");
AudioFile sound11 = audioFile("Sound 11")
                        .forSampler()
                        .withDefault("factory:seeds.flac")
                        .help("Recording for zone 11. Replace with a mono or stereo sound.");
AudioFile sound12 = audioFile("Sound 12")
                        .forSampler()
                        .withDefault("factory:reef.flac")
                        .help("Recording for zone 12. Replace with a mono or stereo sound.");
AudioFile sound13 = audioFile("Sound 13")
                        .forSampler()
                        .withDefault("factory:droplet.flac")
                        .help("Recording for zone 13. Replace with a mono or stereo sound.");
AudioFile sound14 = audioFile("Sound 14")
                        .forSampler()
                        .withDefault("factory:air.flac")
                        .help("Recording for zone 14. Replace with a mono or stereo sound.");
AudioFile sound15 = audioFile("Sound 15")
                        .forSampler()
                        .withDefault("factory:brass.flac")
                        .help("Recording for zone 15. Replace with a mono or stereo sound.");
AudioFile sound16 = audioFile("Sound 16")
                        .forSampler()
                        .withDefault("factory:foam.flac")
                        .help("Recording for zone 16. Replace with a mono or stereo sound.");

const AudioFile& fileAt(int i) const {
    if (i == 0) return sound1;
    if (i == 1) return sound2;
    if (i == 2) return sound3;
    if (i == 3) return sound4;
    if (i == 4) return sound5;
    if (i == 5) return sound6;
    if (i == 6) return sound7;
    if (i == 7) return sound8;
    if (i == 8) return sound9;
    if (i == 9) return sound10;
    if (i == 10) return sound11;
    if (i == 11) return sound12;
    if (i == 12) return sound13;
    if (i == 13) return sound14;
    if (i == 14) return sound15;
    return sound16;
}
