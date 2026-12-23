// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio

// Canonical articulation numbers double as the factory key assignments.
Param mapRimOne =
    integer("Rimshot 1", -1, 127, 19)
        .in("MIDI Map")
        .notAutomatable()
        .help("MIDI key, or -1 to unassign it. The first assignment wins a shared key.");
Param mapRimTwo = mapRimOne.repeat("Rimshot 2", "map_rim_two", "MIDI Map", 20);
Param mapStopRides = mapRimOne.repeat("Choke rides", "map_stop_rides", "MIDI Map", 21);
Param mapStopCrashes = mapRimOne.repeat("Choke crashes", "map_stop_crashes", "MIDI Map", 22);
Param mapStopChinas = mapRimOne.repeat("Choke chinas", "map_stop_chinas", "MIDI Map", 23);
Param mapFootSplash = mapRimOne.repeat("Hat foot splash", "map_foot_splash", "MIDI Map", 24);
Param mapGhostOne = mapRimOne.repeat("Ghost 1", "map_ghost_one", "MIDI Map", 25);
Param mapHalfHat = mapRimOne.repeat("Hat on pedal", "map_half_hat", "MIDI Map", 26);
Param mapBareOne = mapRimOne.repeat("Snare 1 wires off", "map_bare_one", "MIDI Map", 27);
Param mapGhostTwo = mapRimOne.repeat("Ghost 2", "map_ghost_two", "MIDI Map", 28);
Param mapBareTwo = mapRimOne.repeat("Snare 2 wires off", "map_bare_two", "MIDI Map", 29);
Param mapDarkBell = mapRimOne.repeat("Dark ride bell", "map_dark_bell", "MIDI Map", 30);
Param mapDarkEdge = mapRimOne.repeat("Dark ride edge", "map_dark_edge", "MIDI Map", 31);
Param mapShortCrash = mapRimOne.repeat("Crash 3", "map_short_crash", "MIDI Map", 32);
Param mapSmallChina = mapRimOne.repeat("China 2", "map_small_china", "MIDI Map", 33);
Param mapAccent = mapRimOne.repeat("Accent bell", "map_accent", "MIDI Map", 34);
Param mapRoundKick = mapRimOne.repeat("Round kick", "map_round_kick", "MIDI Map", 35);
Param mapHardKick = mapRimOne.repeat("Hard kick", "map_hard_kick", "MIDI Map", 36);
Param mapStick = mapRimOne.repeat("Cross-stick", "map_stick", "MIDI Map", 37);
Param mapSnareOne = mapRimOne.repeat("Snare 1", "map_snare_one", "MIDI Map", 38);
Param mapSnareTwo = mapRimOne.repeat("Snare 2", "map_snare_two", "MIDI Map", 40);
Param mapFloor = mapRimOne.repeat("Floor tom", "map_floor", "MIDI Map", 41);
Param mapHat = mapRimOne.repeat("Closed hat", "map_hat", "MIDI Map", 42);
Param mapChick = mapRimOne.repeat("Hat chick", "map_chick", "MIDI Map", 44);
Param mapLow = mapRimOne.repeat("Low tom", "map_low", "MIDI Map", 45);
Param mapOpenHat = mapRimOne.repeat("Open hat", "map_open_hat", "MIDI Map", 46);
Param mapMid = mapRimOne.repeat("Mid tom", "map_mid", "MIDI Map", 47);
Param mapCrash = mapRimOne.repeat("Crash 1", "map_crash", "MIDI Map", 49);
Param mapHigh = mapRimOne.repeat("High tom", "map_high", "MIDI Map", 50);
Param mapRide = mapRimOne.repeat("Bright ride", "map_ride", "MIDI Map", 51);
Param mapChina = mapRimOne.repeat("China 1", "map_china", "MIDI Map", 52);
Param mapBell = mapRimOne.repeat("Bright ride bell", "map_bell", "MIDI Map", 53);
Param mapTip = mapRimOne.repeat("Hat tip", "map_tip", "MIDI Map", 54);
Param mapSplash = mapRimOne.repeat("Splash", "map_splash", "MIDI Map", 55);
Param mapCowbell = mapRimOne.repeat("Cowbell", "map_cowbell", "MIDI Map", 56);
Param mapBroadCrash = mapRimOne.repeat("Crash 2", "map_broad_crash", "MIDI Map", 57);
Param mapDarkRide = mapRimOne.repeat("Dark ride", "map_dark_ride", "MIDI Map", 59);

const Param& mapping(int art) const {
    switch (art) {
        case 19:
            return mapRimOne;
        case 20:
            return mapRimTwo;
        case 21:
            return mapStopRides;
        case 22:
            return mapStopCrashes;
        case 23:
            return mapStopChinas;
        case 24:
            return mapFootSplash;
        case 25:
            return mapGhostOne;
        case 26:
            return mapHalfHat;
        case 27:
            return mapBareOne;
        case 28:
            return mapGhostTwo;
        case 29:
            return mapBareTwo;
        case 30:
            return mapDarkBell;
        case 31:
            return mapDarkEdge;
        case 32:
            return mapShortCrash;
        case 33:
            return mapSmallChina;
        case 34:
            return mapAccent;
        case 35:
            return mapRoundKick;
        case 36:
            return mapHardKick;
        case 37:
            return mapStick;
        case 38:
            return mapSnareOne;
        case 40:
            return mapSnareTwo;
        case 41:
            return mapFloor;
        case 42:
            return mapHat;
        case 44:
            return mapChick;
        case 45:
            return mapLow;
        case 46:
            return mapOpenHat;
        case 47:
            return mapMid;
        case 49:
            return mapCrash;
        case 50:
            return mapHigh;
        case 51:
            return mapRide;
        case 52:
            return mapChina;
        case 53:
            return mapBell;
        case 54:
            return mapTip;
        case 55:
            return mapSplash;
        case 56:
            return mapCowbell;
        case 57:
            return mapBroadCrash;
        case 59:
            return mapDarkRide;
    }
    return mapHardKick;
}

void noteNames(NoteNames& names) {
    for (int art = 19; art <= 59; ++art) {
        if (bodyOf(art) == -2) continue;
        const auto& entry = mapping(art);
        if (entry.index() >= 0) names.add(entry.index(), entry.name());
    }
    if (mapBareOne.index() == 27) names.add(39, mapBareOne.name());
    if (mapFloor.index() == 41) names.add(43, mapFloor.name());
    if (mapMid.index() == 47) names.add(48, mapMid.name());
}

int articulation(int key) const {
    for (int art = 19; art <= 59; ++art) {
        if (bodyOf(art) != -2 && mapping(art).index() == key) return art;
    }
    if (key == 39 && mapBareOne.index() == 27) return 27;
    if (key == 43 && mapFloor.index() == 41) return 41;
    if (key == 48 && mapMid.index() == 47) return 47;
    return -1;
}
