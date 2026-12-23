// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio

Param kickLevel = decibels("Kick Level", -72, 9, 0)
                      .in("Kick")
                      .offAtMin()
                      .smoothed(20)
                      .help("Channel level, applied before the room send and the output switch.");
Param kickPan = percent("Kick Pan", 0, -100, 100)
                    .in("Kick")
                    .smoothed(20)
                    .help("Stereo balance, from the left speaker to the right.");
Param kickSend = decibels("Kick Send", -72, 6, -4)
                     .in("Kick")
                     .offAtMin()
                     .smoothed(20)
                     .help("Post-fader level to the room microphones.");
Param kickMonitor = choice("Kick Monitor", {"Normal", "Solo", "Mute"}, 0)
                        .in("Kick")
                        .help("Solo keeps the room send. Mute cuts the channel and its send.");
Param kickOut =
    choice("Kick Output", {"Main", "Both", "Direct"}, 0)
        .in("Kick")
        .help("Send to the main mix, both outputs, or only the stereo pair before bus processing.");
Param snareLevel = kickLevel.repeat("Snare Level", "snare_level", "Snare");
Param snarePan = kickPan.repeat("Snare Pan", "snare_pan", "Snare");
Param snareSend = kickSend.repeat("Snare Send", "snare_send", "Snare", 0);
Param snareMonitor = kickMonitor.repeat("Snare Monitor", "snare_monitor", "Snare");
Param snareOut = kickOut.repeat("Snare Output", "snare_out", "Snare");
Param tomsLevel = kickLevel.repeat("Toms Level", "toms_level", "Toms");
Param tomsPan = kickPan.repeat("Toms Pan", "toms_pan", "Toms");
Param tomsSend = kickSend.repeat("Toms Send", "toms_send", "Toms", 0);
Param tomsMonitor = kickMonitor.repeat("Toms Monitor", "toms_monitor", "Toms");
Param tomsOut = kickOut.repeat("Toms Output", "toms_out", "Toms");
Param hatLevel = kickLevel.repeat("Hat Level", "hat_level", "Hat");
Param hatPan = kickPan.repeat("Hat Pan", "hat_pan", "Hat");
Param hatSend = kickSend.repeat("Hat Send", "hat_send", "Hat", 0);
Param hatMonitor = kickMonitor.repeat("Hat Monitor", "hat_monitor", "Hat");
Param hatOut = kickOut.repeat("Hat Output", "hat_out", "Hat");
Param ridesLevel = kickLevel.repeat("Rides Level", "rides_level", "Rides");
Param ridesPan = kickPan.repeat("Rides Pan", "rides_pan", "Rides");
Param ridesSend = kickSend.repeat("Rides Send", "rides_send", "Rides", 0);
Param ridesMonitor = kickMonitor.repeat("Rides Monitor", "rides_monitor", "Rides");
Param ridesOut = kickOut.repeat("Rides Output", "rides_out", "Rides");
Param crashesLevel = kickLevel.repeat("Crashes Level", "crashes_level", "Crashes");
Param crashesPan = kickPan.repeat("Crashes Pan", "crashes_pan", "Crashes");
Param crashesSend = kickSend.repeat("Crashes Send", "crashes_send", "Crashes", 0);
Param crashesMonitor = kickMonitor.repeat("Crashes Monitor", "crashes_monitor", "Crashes");
Param crashesOut = kickOut.repeat("Crashes Output", "crashes_out", "Crashes");
Param colourLevel = kickLevel.repeat("Colour Level", "colour_level", "Colour");
Param colourPan = kickPan.repeat("Colour Pan", "colour_pan", "Colour");
Param colourSend = kickSend.repeat("Colour Send", "colour_send", "Colour", 0);
Param colourMonitor = kickMonitor.repeat("Colour Monitor", "colour_monitor", "Colour");
Param colourOut = kickOut.repeat("Colour Output", "colour_out", "Colour");
Param roomLevel = kickLevel.repeat("Room Level", "room_level", "Room", -9);
Param roomPan = kickPan.repeat("Room Pan", "room_pan", "Room");
Param roomMonitor = choice("Room Monitor", {"Normal", "Solo", "Mute"}, 0)
                        .in("Room")
                        .help("Solo cuts the dry microphones. Mute silences the room.");
Param roomOut = kickOut.repeat("Room Output", "room_out", "Room");

const Param& channelLevel(int strip) const {
    if (strip == 1) return snareLevel;
    if (strip == 2) return tomsLevel;
    if (strip == 3) return hatLevel;
    if (strip == 4) return ridesLevel;
    if (strip == 5) return crashesLevel;
    if (strip == 6) return colourLevel;
    if (strip == 7) return roomLevel;
    return kickLevel;
}

const Param& channelPan(int strip) const {
    if (strip == 1) return snarePan;
    if (strip == 2) return tomsPan;
    if (strip == 3) return hatPan;
    if (strip == 4) return ridesPan;
    if (strip == 5) return crashesPan;
    if (strip == 6) return colourPan;
    if (strip == 7) return roomPan;
    return kickPan;
}

const Param& channelSend(int strip) const {
    if (strip == 1) return snareSend;
    if (strip == 2) return tomsSend;
    if (strip == 3) return hatSend;
    if (strip == 4) return ridesSend;
    if (strip == 5) return crashesSend;
    if (strip == 6) return colourSend;
    return kickSend;
}

const Param& channelMonitor(int strip) const {
    if (strip == 1) return snareMonitor;
    if (strip == 2) return tomsMonitor;
    if (strip == 3) return hatMonitor;
    if (strip == 4) return ridesMonitor;
    if (strip == 5) return crashesMonitor;
    if (strip == 6) return colourMonitor;
    if (strip == 7) return roomMonitor;
    return kickMonitor;
}

const Param& channelOut(int strip) const {
    if (strip == 1) return snareOut;
    if (strip == 2) return tomsOut;
    if (strip == 3) return hatOut;
    if (strip == 4) return ridesOut;
    if (strip == 5) return crashesOut;
    if (strip == 6) return colourOut;
    if (strip == 7) return roomOut;
    return kickOut;
}
