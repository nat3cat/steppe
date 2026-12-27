// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include <supple/midi/midi.h>

#include <doctest/doctest.h>
#include <supple/test/result.h>
#include <supple/test/smf_files.h>
#include <limits>

using namespace supple::midi;

TEST_CASE("canonical order retains controller writes at one address") {
    Sequence s;
    s.notes = {{100, 10, 1, 60, 90, 0}, {0, 10, 0, 60, 90, 0}, {0, 10, 0, 60, 90, 0}};
    s.controls = {{0, ControlKind::CC, 0, 1, 20}, {0, ControlKind::CC, 0, 1, 10}};
    s.canonicalize();
    CHECK(s.notes.size() == 2);
    CHECK(s.notes[0].start == 0);
    CHECK(s.controls[0].value == 20);
    CHECK(s.controls[1].value == 10);
}

TEST_CASE("SMF format zero round trip") {
    Sequence s;
    s.length = 3840;
    s.notes = {{0, 960, 0, 60, 100, 55}, {1000, 0, 9, 36, 60, 0}};
    s.controls = {{500, ControlKind::CC, 0, 74, 127},
                  {900, ControlKind::PitchBend, 0, 0, -300},
                  {1000, ControlKind::ProgramChange, 0, 0, 5}};
    s.sysex = {{1200, {0xf0, 0x7e, 0x7f, 0xf7}}};
    auto encoded = requireValue(writeSmf(s, {{0, Meter{4, 4}}}, {{0, 120.0}}));
    SmfInfo info;
    auto decoded = requireValue(readSmf(encoded, &info));
    s.canonicalize();
    CHECK(decoded == s);
    CHECK(info.meters == std::vector<std::pair<std::int64_t, Meter>>{{0, Meter{4, 4}}});
    REQUIRE(info.tempos.size() == 1);
    CHECK(info.tempos[0].second == doctest::Approx(120.0));
}

TEST_CASE("an SMF keeps each key pressure with its note") {
    Sequence s;
    s.length = 960;
    // One note after another on a key, a third without a length and a fourth from the same tick,
    // each pressed as it begins.
    s.notes = {{0, 480, 0, 60, 100, 0},
               {480, 240, 0, 60, 90, 0},
               {720, 0, 0, 60, 80, 0},
               {720, 240, 0, 62, 80, 0}};
    for (const std::int64_t tick : {0, 480, 720})
        s.controls.push_back({tick, ControlKind::PolyPressure, 0, 60, 40});
    s.controls.push_back({480, ControlKind::CC, 0, 11, 70});
    s.canonicalize();
    const auto encoded = requireValue(writeSmf(s, {}, {}));
    CHECK(requireValue(readSmf(encoded)) == s);
    // For a synthesizer that plays the file: the pressure after its note, the controller before it.
    std::vector<int> kinds;
    for (std::size_t i = 22; i + 3 < encoded.size();) {
        while (encoded[i] & 0x80) ++i;
        if (encoded[++i] == 0xff) break;
        kinds.push_back(encoded[i] >> 4);
        i += 3;
    }
    CHECK(kinds == std::vector<int>{9, 10, 8, 11, 9, 10, 8, 9, 9, 10, 8, 8});

    // Another program's file has the pressures that end a note before the next one's start. They
    // stay with the note they were for: a tick earlier, or not at all where it is that short.
    const std::vector<std::uint8_t> smf{
        'M', 'T',  'h', 'd', 0,   0,    0,  6,  0, 0,    0,    1,
        0,   96,   'M', 'T', 'r', 'k',  0,  0,  0, 48,              //
        0,   0x90, 60,  100, 10,  0xa0, 60, 20, 0, 0x80, 60,   0,   // pressed to its end,
        0,   0x90, 60,  90,  0,   0xa0, 60, 30, 0, 0x80, 60,   0,   // nothing long, pressed too,
        0,   0x90, 60,  80,  10,  0x80, 60, 0,  0, 0xa0, 60,   40,  // pressed after its end:
        0,   0x90, 60,  70,  10,  0x80, 60, 0,  0, 0xff, 0x2f, 0};  // so before the next
    const auto read = requireValue(readSmf(smf));
    CHECK(read.controls == std::vector<Control>{{9, ControlKind::PolyPressure, 0, 60, 20},
                                                {20, ControlKind::PolyPressure, 0, 60, 40}});
}

TEST_CASE("running status, zero-velocity off, and unterminated note") {
    const std::vector<std::uint8_t> smf{
        'M', 'T', 'h', 'd', 0, 0,    0,  6,   0,    0,  0,  1,    3,  0xc0, 'M',  'T',  'r',  'k',
        0,   0,   0,   14,  0, 0x90, 60, 100, 0x10, 62, 90, 0x10, 60, 0,    0x10, 0xff, 0x2f, 0};
    auto result = requireValue(readSmf(smf));
    REQUIRE(result.notes.size() == 2);
    CHECK(result.notes[0].length == 32);
    CHECK(result.notes[1].length == 32);
}

TEST_CASE("a parameter that a file sets at one tick keeps its number before its value") {
    // Bend range 12, then no parameter, all at tick 0; and a parameter of the other kind.
    const std::vector<std::uint8_t> smf{
        'M', 'T', 'h', 'd', 0,   0,    0,   6, 0, 0,   0, 1, 3, 0xc0, 'M', 'T',  'r',  'k',
        0,   0,   0,   32,  0,   0xb0, 101, 0, 0, 100, 0, 0, 6, 12,   0,   38,   0,    0,
        101, 127, 0,   100, 127, 0,    99,  1, 0, 98,  8, 0, 6, 40,   0,   0xff, 0x2f, 0};
    const auto read = requireValue(readSmf(smf));
    const std::vector<Control> want{
        {0, ControlKind::CC, 0, 100, 0},   {0, ControlKind::CC, 0, 101, 0},
        {1, ControlKind::CC, 0, 6, 12},    {1, ControlKind::CC, 0, 38, 0},
        {1, ControlKind::CC, 0, 100, 127}, {1, ControlKind::CC, 0, 101, 127},
        {2, ControlKind::CC, 0, 98, 8},    {2, ControlKind::CC, 0, 99, 1},
        {3, ControlKind::CC, 0, 6, 40}};
    CHECK((read.controls == want));
    CHECK(read.length == 3);
    // What is in order stays where it is.
    const auto again = requireValue(writeSmf(read, {{0, Meter{4, 4}}}, {{0, 120.0}}));
    CHECK((requireValue(readSmf(again)) == read));
}

TEST_CASE("a bank that a file sets behind a program at one tick stays behind it") {
    // Bank 2 and program 5, and then the bank of the next program: all at tick 0. At tick 96 that
    // program, one of another channel, and the bank of one that is still to come.
    const std::vector<std::uint8_t> smf{
        'M',  'T', 'h', 'd', 0,    0, 0,    6,    0, 0, 0,    1,  0, 96,   'M',  'T',  'r',
        'k',  0,   0,   0,   29,   0, 0xb0, 0,    2, 0, 0xc0, 5,  0, 0xb0, 0,    3,    0,
        0xb0, 32,  1,   96,  0xc0, 6, 0,    0xc1, 7, 0, 0xb0, 32, 4, 0,    0xff, 0x2f, 0};
    const auto read = requireValue(readSmf(smf));
    using Kind = ControlKind;
    const std::vector<Control> want{{0, Kind::CC, 0, 0, 2},
                                    {0, Kind::ProgramChange, 0, 0, 5},
                                    {1, Kind::CC, 0, 0, 3},
                                    {1, Kind::CC, 0, 32, 1},
                                    {96, Kind::ProgramChange, 0, 0, 6},
                                    {96, Kind::ProgramChange, 1, 0, 7},
                                    {97, Kind::CC, 0, 32, 4}};
    CHECK((read.controls == want));
}

TEST_CASE("format one merges tracks before pairing notes") {
    const std::vector<std::uint8_t> smf{
        'M', 'T', 'h', 'd', 0,   0, 0,    6,  0,   1,  0,    2,    3,  0xc0, 'M',  'T',  'r',
        'k', 0,   0,   0,   13,  0, 0x90, 60, 100, 20, 0xff, 0x03, 1,  'A',  0,    0xff, 0x2f,
        0,   'M', 'T', 'r', 'k', 0, 0,    0,  8,   10, 0x80, 60,   40, 0,    0xff, 0x2f, 0};
    SmfInfo info;
    auto result = requireValue(readSmf(smf, &info));
    REQUIRE(result.notes.size() == 1);
    CHECK(result.notes[0].length == 10);
    CHECK(result.notes[0].offVelocity == 40);
    CHECK(result.length == 20);
    REQUIRE(info.tracks.size() == 2);
    CHECK(info.tracks[0].name == "A");
    CHECK(info.tracks[1].name.empty());
    CHECK(info.format == 1);
    CHECK(info.trackCount == 2);
    auto selected = requireValue(readSmf(smf, nullptr, SmfReadOptions{0}));
    REQUIRE(selected.notes.size() == 1);
    CHECK(selected.notes[0].length == 20);
    auto badTrack = readSmf(smf, nullptr, SmfReadOptions{2});
    REQUIRE_FALSE(badTrack.ok());
    CHECK(badTrack.error().code == "midi.track_range");
}

TEST_CASE("a file's parts are its tracks with notes, or the channels of a single one") {
    const auto file = [](const std::vector<std::vector<std::uint8_t>>& tracks) {
        const auto format = static_cast<std::uint8_t>(tracks.size() > 1);
        std::vector<std::uint8_t> out{
            'M', 'T', 'h', 'd', 0, 0, 0, 6, 0, format, 0, static_cast<std::uint8_t>(tracks.size()),
            3,   0xc0};
        for (auto track : tracks) {
            track.insert(track.end(), {0, 0xff, 0x2f, 0});
            out.insert(out.end(),
                       {'M', 'T', 'r', 'k', 0, 0, 0, static_cast<std::uint8_t>(track.size())});
            out.insert(out.end(), track.begin(), track.end());
        }
        return out;
    };
    const auto partsOf = [](const std::vector<std::uint8_t>& bytes) {
        SmfInfo info;
        REQUIRE(readSmf(bytes, &info));
        std::string out;
        for (const SmfPart& p : smfParts(info))
            out += "[" + p.name + " track " + std::to_string(*p.where.track) + " channel " +
                   (p.where.channel ? std::to_string(*p.where.channel) : "-") + ", " +
                   std::to_string(p.notes) + "]";
        return out;
    };
    // A track of names and tempo has no notes, and is none.
    const std::vector<std::uint8_t> conductor{0, 0xff, 3, 4, 'S', 'o', 'n', 'g'},
        bass{0, 0xff, 3, 4, 'B', 'a', 's', 's', 0, 0x91, 40, 90, 10, 0x81, 40, 0},
        drums{0, 0x99, 36, 90, 10, 0x89, 36, 0, 0, 0x99, 38, 90, 10, 0x89, 38, 0};
    CHECK(partsOf(file({conductor, bass, drums})) ==
          "[Bass track 1 channel -, 1][ track 2 channel -, 2]");
    std::vector<std::uint8_t> both = bass;
    both.insert(both.end(), drums.begin(), drums.end());
    CHECK(partsOf(file({both})) == "[ track 0 channel 1, 1][ track 0 channel 9, 2]");
    CHECK(partsOf(file({conductor, both})) == "[ track 1 channel 1, 1][ track 1 channel 9, 2]");
    CHECK(partsOf(file({bass})) == "[Bass track 0 channel -, 1]");
    CHECK(partsOf(file({conductor})).empty());
    // Its channels are the notes of one instrument.
    std::vector<std::uint8_t> mpe{0, 0xb0, 101, 0, 0, 0xb0, 100, 6, 0, 0xb0, 6, 15};
    mpe.insert(mpe.end(), both.begin(), both.end());
    CHECK(partsOf(file({mpe})) == "[Bass track 0 channel -, 3]");

    const auto bytes = file({both});
    const auto kit = requireValue(readSmf(bytes, nullptr, {.channel = 9}));
    REQUIRE(kit.notes.size() == 2);
    CHECK(kit.notes[0].pitch == 36);
    CHECK(kit.length == 30);  // the file's, so that parts end together
    const auto refused = readSmf(bytes, nullptr, {.channel = 16});
    REQUIRE_FALSE(refused);
    CHECK(refused.error().code == "midi.channel_range");
}

TEST_CASE("tempos and metres are those of all tracks in order, and a repeat is no change") {
    using smf_files::Track;
    const auto info = [](std::vector<Track> tracks) {
        SmfInfo out;
        REQUIRE(readSmf(smf_files::file(std::move(tracks)), &out));
        return out;
    };
    using Meters = std::vector<std::pair<std::int64_t, Meter>>;
    using Tempos = std::vector<std::pair<std::int64_t, double>>;
    constexpr int at8 = 8 * smf_files::kPpq;
    // The same changes in every track, as some programs write them.
    const auto both =
        info({Track("A").meter(0, 4, 2).tempo(0, 500000).meter(8, 3, 2),
              Track("B").meter(0, 4, 2).tempo(0, 500000).meter(8, 3, 2).note(0, 1, 60)});
    CHECK(both.meters == Meters{{0, {4, 4}}, {at8, {3, 4}}});
    CHECK(both.tempos == Tempos{{0, 120}});
    // A track may have one of its own, before those of a track above it.
    const auto apart = info({Track("A").tempo(8, 600000), Track("B").tempo(0, 500000)});
    CHECK(apart.tempos == Tempos{{0, 120}, {at8, 100}});
    // Of two at one time the last is heard. Here it changes nothing any more.
    const auto last = info({Track("A").meter(0, 4, 2).meter(8, 3, 2), Track("B").meter(8, 4, 2)});
    CHECK(last.meters == Meters{{0, {4, 4}}});
}

TEST_CASE("SMF writer validates the clip and metadata") {
    Sequence s;
    s.ppq = 0;
    CHECK_FALSE(writeSmf(s, {}, {}).ok());
    s.ppq = 960;
    s.notes = {{0, 100, 0, 60, 0, 0}};
    s.length = 100;
    CHECK_FALSE(writeSmf(s, {}, {}).ok());
    s.notes[0].velocity = 96;
    CHECK_FALSE(writeSmf(s, {{0, Meter{3, 3}}}, {}).ok());
    CHECK_FALSE(writeSmf(s, {}, {{0, -10.0}}).ok());
    CHECK(writeSmf(s, {{0, Meter{3, 4}}}, {{0, 120.0}}));
}

TEST_CASE("SMF writing rejects unbounded delta padding with a structured error") {
    Sequence source;
    source.length = std::numeric_limits<std::int64_t>::max();
    auto encoded = writeSmf(source, {}, {});
    REQUIRE_FALSE(encoded);
    CHECK(encoded.error().code == "midi.smf_too_large");
    CHECK(encoded.error().path == "/length");
    CHECK_FALSE(encoded.error().hint.empty());
    // A long but bounded delta still round-trips (with padding meta events).
    source.length = 0x0fffffffLL * 3 + 10;
    encoded = writeSmf(source, {}, {});
    REQUIRE(encoded);
    CHECK(encoded->size() <= kMaxSmfBytes);
    const auto decoded = requireValue(readSmf(*encoded));
    CHECK(decoded.length == source.length);
}

TEST_CASE("SMF writing enforces the encoded byte budget for payloads") {
    Sequence source;
    source.sysex = {{0, std::vector<std::uint8_t>(kMaxSmfBytes, 0)}};
    source.sysex[0].bytes.front() = 0xf0;
    source.sysex[0].bytes.back() = 0xf7;
    auto encoded = requireError(writeSmf(source, {}, {}));
    CHECK(encoded.code == "midi.smf_too_large");
}

TEST_CASE("malformed time signatures are skipped and valid meters remain exact") {
    for (const std::vector<std::uint8_t>& payload : {std::vector<std::uint8_t>{},
                                                     {3},
                                                     {3, 2},
                                                     {3, 2, 24},
                                                     {0, 2, 24, 8},
                                                     {4, 7, 24, 8},
                                                     {4, 31, 24, 8},
                                                     {4, 255, 24, 8},
                                                     {65, 2, 24, 8},
                                                     {6, 3, 24, 8},
                                                     {1, 0, 24, 8},
                                                     {64, 6, 24, 8}}) {
        std::vector<std::uint8_t> smf{'M',  'T', 'h', 'd', 0,   0, 0, 6, 0, 0, 0,    1,   3,
                                      0xc0, 'M', 'T', 'r', 'k', 0, 0, 0, 0, 0, 0xff, 0x58};
        smf.push_back(static_cast<std::uint8_t>(payload.size()));
        smf.insert(smf.end(), payload.begin(), payload.end());
        smf.insert(smf.end(), {0, 0xff, 0x2f, 0});
        smf[21] = static_cast<std::uint8_t>(smf.size() - 22);
        SmfInfo info;
        auto result = requireValue(readSmf(smf, &info));
        if (payload.size() >= 4 && payload[0] >= 1 && payload[0] <= 64 && payload[1] <= 6) {
            REQUIRE(info.meters.size() == 1);
            CHECK(info.meters[0].second == Meter{payload[0], 1 << payload[1]});
            CHECK(writeSmf(result, info.meters, info.tempos));
        } else
            CHECK(info.meters.empty());
    }
}
