// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include <supple/harmony/harmony.h>
#include <supple/notation/notation.h>

#include <doctest/doctest.h>
#include <supple/base/environment.h>
#include <supple/test/result.h>
#include <algorithm>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <limits>
#include <random>
#include <set>
#include <sstream>

using namespace supple::notation;

namespace {
std::string readText(const std::filesystem::path& path) {
    std::ifstream stream(path);
    return {std::istreambuf_iterator<char>(stream), std::istreambuf_iterator<char>()};
}
std::string dump(const supple::midi::Sequence& sequence) {
    std::ostringstream out;
    out << "ppq " << sequence.ppq << " length " << sequence.length << '\n';
    for (const auto& n : sequence.notes)
        out << "note " << n.start << ' ' << n.length << ' ' << int(n.channel) << ' ' << int(n.pitch)
            << ' ' << int(n.velocity) << ' ' << int(n.offVelocity) << '\n';
    for (const auto& c : sequence.controls)
        out << "control " << c.tick << ' ' << int(c.kind) << ' ' << int(c.channel) << ' '
            << int(c.number) << ' ' << c.value << '\n';
    for (const auto& sx : sequence.sysex) {
        out << "sysex " << sx.tick;
        for (auto byte : sx.bytes) out << ' ' << int(byte);
        out << '\n';
    }
    return out.str();
}
}  // namespace

TEST_CASE("notation rejects overflowing positions and invalid compile contexts") {
    CompileContext context;
    context.ppq = 0;
    CHECK_FALSE(compile("voice a; 1: C4:q", context));
    CHECK_FALSE(compile("meter -4294967292/4; voice a; 1: C4:q"));
    CHECK_FALSE(compile("length 1+9223372036854775807t; voice a; 1: C4:q"));
    CHECK_FALSE(compile("lane cc 1 ch 1; 1.1+9223372036854775807t 80"));
}

TEST_CASE("notation lane ramps near the tick limit reject without overflowing") {
    const auto pickup = std::to_string(std::numeric_limits<std::int64_t>::max() - 1000);
    for (const auto shape : {"lin", "slow", "fast"}) {
        auto result = requireError(
            compile("pickup " + pickup + "t; lane cc 1 ch 1; 1.1 0; 1.2+30t 127 " + shape));
        CHECK(result.code == "notation.bad_duration");
    }
}

TEST_CASE("notation decompiler validates event ranges and every used meter") {
    supple::midi::Sequence sequence;
    sequence.length = 7680;
    SUBCASE("note end overflow") {
        sequence.notes = {{std::numeric_limits<std::int64_t>::max(), 1, 0, 60, 100, 0}};
        CHECK_FALSE(decompile(sequence));
    }
    SUBCASE("control kind") {
        sequence.controls = {{0, static_cast<supple::midi::ControlKind>(255), 0, 0, 1}};
        CHECK_FALSE(decompile(sequence));
    }
    SUBCASE("control value") {
        sequence.controls = {{0, supple::midi::ControlKind::CC, 0, 1, 128}};
        CHECK_FALSE(decompile(sequence));
    }
    SUBCASE("sysex framing") {
        sequence.sysex = {{0, {0xf0, 0x01}}};
        CHECK_FALSE(decompile(sequence));
    }
    SUBCASE("invalid later meter") {
        DecompileOptions options;
        options.meterAt = [](int bar) { return supple::midi::Meter{4, bar == 1 ? 4 : 0}; };
        CHECK_FALSE(decompile(sequence, options));
    }
}

TEST_CASE("notation duration sums require a term after every plus") {
    for (const auto duration : {"q+", "q+e+", "700t+"}) {
        auto result = requireError(compile(std::string("voice a; 1: C4:") + duration + " r:*"));
        CHECK(result.code == "notation.bad_duration");
        CHECK_FALSE(result.hint.empty());
    }
    auto valid = requireValue(compile("voice a; 1: C4:q+e r:*"));
    REQUIRE(valid.sequence.notes.size() == 1);
    CHECK(valid.sequence.notes.front().length == 1440);
}

TEST_CASE("notation round trips the final supported bar boundary") {
    supple::midi::Sequence sequence;
    sequence.length = 100000LL * 3840;
    auto written = requireValue(decompile(sequence));
    auto compiled = requireValue(compile(written));
    CHECK(compiled.sequence == sequence);
}

TEST_CASE("notation inline bars respect the supported bar limit") {
    REQUIRE(compile("voice a; 99999: r:* | r:*"));
    for (const auto text : {"voice a; 100000: r:* | r:*", "voice a; 100000: r:* | 100001: r:*"}) {
        auto result = requireError(compile(text));
        CHECK(result.code == "notation.syntax");
    }
}

TEST_CASE("valid notation corpus matches event listings") {
    const auto root = std::filesystem::path(NOTATION_CORPUS_DIR) / "valid";
    int count = 0;
    for (const auto& entry : std::filesystem::directory_iterator(root)) {
        if (entry.path().extension() != ".note") continue;
        ++count;
        auto result = compile(readText(entry.path()));
        INFO(entry.path().string());
        std::string errorInfo;
        if (!result) {
            errorInfo = result.error().toString();
            for (const auto& detail : result.error().details) errorInfo += "\n" + detail.toString();
        }
        INFO(errorInfo);
        REQUIRE(result);
        const auto expectedPath =
            entry.path().parent_path() / (entry.path().stem().string() + ".events");
        const auto actual = dump(result->sequence);
        if (supple::environmentFlagEnabled("SUPPLE_UPDATE_NOTATION_GOLDENS")) {
            std::ofstream output(expectedPath);
            output << actual;
        } else
            CHECK(actual == readText(expectedPath));
    }
    CHECK(count >= 40);
}

TEST_CASE("invalid notation corpus has precise errors") {
    const auto root = std::filesystem::path(NOTATION_CORPUS_DIR) / "invalid";
    int count = 0;
    for (const auto& entry : std::filesystem::directory_iterator(root)) {
        if (entry.path().extension() != ".note") continue;
        ++count;
        const auto expectPath =
            entry.path().parent_path() / (entry.path().stem().string() + ".expect");
        std::istringstream expectation(readText(expectPath));
        std::string code, hint;
        int line = 0, column = 0;
        expectation >> code >> line >> column >> hint;
        auto result = compile(readText(entry.path()));
        INFO(entry.path().string());
        REQUIRE_FALSE(result.ok());
        std::vector<supple::Error> errors;
        if (result.error().details.empty())
            errors.push_back(result.error());
        else
            errors = result.error().details;
        bool matched = false;
        for (const auto& e : errors)
            if (e.code == code && e.loc && e.loc->line == line && e.loc->column == column &&
                !e.hint.empty() && e.hint.find(hint) != std::string::npos)
                matched = true;
        CHECK(matched);
    }
    CHECK(count >= 30);
}

TEST_CASE("compile a simple voice") {
    auto result = requireValue(
        compile("notation 1\nppq 960\nmeter 4/4\nvoice bass ch 1\n1: C4:q D4:q E4:q F4:q\n"));
    CHECK(result.sequence.notes.size() == 4);
    CHECK(result.sequence.length == 3840);
}

TEST_CASE("thirty-second duration is distinct from exact tick suffix") {
    auto result = requireValue(compile("voice lead\n1: C4:t D4:120t r:*\n"));
    REQUIRE(result.sequence.notes.size() == 2);
    CHECK(result.sequence.notes[0].length == 120);
    CHECK(result.sequence.notes[1].length == 120);
}

TEST_CASE("implicit main voice matches an explicit declaration") {
    const auto implicit = compile("notation 1\n1: C4:q E4:q G4:h\n");
    const auto explicitVoice = compile("notation 1\nvoice main\n1: C4:q E4:q G4:h\n");
    REQUIRE(implicit);
    REQUIRE(explicitVoice);
    CHECK(implicit->sequence == explicitVoice->sequence);
    auto written = requireValue(decompile(implicit->sequence));
    CHECK(written.find("voice ") != std::string::npos);
}

TEST_CASE("numbered bar outside a voice suggests a voice declaration") {
    auto result = compile("lane cc 74\n1: C4:w\n");
    REQUIRE_FALSE(result.ok());
    CHECK(result.error().hint.find("voice NAME") != std::string::npos);
}

TEST_CASE("a bar number after a pipe is accepted when it is the next bar") {
    const std::string numbered =
        "notation 1\nmeter 3/4\n"
        "1: C4:q E4:q G4:q | 2: A4:q G4:q E4:q | 3: F4:q A4:q C5:q | 4: G4:q E4:q C4:q\n";
    const std::string byLine =
        "notation 1\nmeter 3/4\n"
        "1: C4:q E4:q G4:q\n2: A4:q G4:q E4:q\n3: F4:q A4:q C5:q\n4: G4:q E4:q C4:q\n";
    auto withNumbers = requireValue(compile(numbered));
    auto withNewlines = requireValue(compile(byLine));
    CHECK(withNumbers.sequence == withNewlines.sequence);
}

TEST_CASE("a pipe number that is not the next bar is an error") {
    auto result = compile("voice lead\n1: C4:w | 3: D4:w\n");
    REQUIRE_FALSE(result.ok());
    CHECK(result.error().code == "notation.bar_after_pipe");
    REQUIRE(result.error().loc.has_value());
    CHECK(result.error().loc->line == 2);
    CHECK(result.error().loc->column == 11);
    CHECK(result.error().message.find("Bar 3 follows a pipe where bar 2 comes next") !=
          std::string::npos);
    CHECK(result.error().hint.find("new line") != std::string::npos);
}

TEST_CASE("a pipe without a number still continues the next bar") {
    auto result = requireValue(compile("voice lead\n1: C4:w | D4:w\n"));
    REQUIRE(result.sequence.notes.size() == 2);
    CHECK(result.sequence.length == 7680);
    auto numbered = requireValue(compile("voice lead\n1: C4:w | 2: D4:w\n"));
    CHECK(numbered.sequence == result.sequence);
}

TEST_CASE("exact item length and repeated lane point") {
    auto result =
        requireValue(compile("notation 1\nppq 960\nlength 0+1t\nlane cc 1\n1.1 10\n1.1 20\n"));
    CHECK(result.sequence.length == 1);
    CHECK(result.sequence.controls.size() == 2);
}

TEST_CASE("note round trip") {
    supple::midi::Sequence s;
    s.length = 900;
    s.notes = {{50, 800, 0, 60, 100, 20}, {100, 200, 0, 64, 70, 0}};
    auto written = requireValue(decompile(s));
    auto compiled = requireValue(compile(written));
    s.canonicalize();
    CHECK(compiled.sequence == s);
}

TEST_CASE("decompiler emits grid and copy lines when exact") {
    supple::midi::Sequence drums;
    drums.length = 3840;
    drums.notes = {{0, 240, 9, 36, 100, 0}, {960, 240, 9, 36, 100, 0}};
    auto grid = requireValue(decompile(drums));
    CHECK(grid.find("voice drums ch 10 grid s") != std::string::npos);
    auto compiledGrid = requireValue(compile(grid));
    drums.canonicalize();
    CHECK(compiledGrid.sequence == drums);

    supple::midi::Sequence repeated;
    repeated.length = 11520;
    repeated.notes = {
        {0, 3840, 0, 60, 96, 0}, {3840, 3840, 0, 60, 96, 0}, {7680, 3840, 0, 60, 96, 0}};
    auto copied = requireValue(decompile(repeated));
    CHECK(copied.find("2-3 = 1") != std::string::npos);
    auto compiledCopy = requireValue(compile(copied));
    repeated.canonicalize();
    CHECK(compiledCopy.sequence == repeated);
}

TEST_CASE("same-tick lane writes retain order through decompile") {
    supple::midi::Sequence s;
    s.length = 1;
    s.controls = {{0, supple::midi::ControlKind::CC, 0, 74, 20},
                  {0, supple::midi::ControlKind::CC, 0, 74, 90}};
    auto written = requireValue(decompile(s));
    CHECK(written.find("1.1 20\n1.1 90") != std::string::npos);
    auto compiled = requireValue(compile(written));
    CHECK(compiled.sequence == s);
}

TEST_CASE("fractional denominator beats retain integer tick controls") {
    for (int ppq : {1, 3}) {
        supple::midi::Sequence s;
        s.ppq = ppq;
        s.length = ppq * 3;
        s.controls = {{2, supple::midi::ControlKind::CC, 0, 1, 80}};
        DecompileOptions options;
        options.meterAt = [](int) { return supple::midi::Meter{6, 8}; };
        CompileContext context;
        context.meterAt = options.meterAt;
        auto written = requireValue(decompile(s, options));
        CHECK(written.find("1.1+2t 80") != std::string::npos);
        auto compiled = requireValue(compile(written, context));
        CHECK(compiled.sequence == s);
    }
}

TEST_CASE("round-trip random canonical sequences") {
    constexpr std::uint32_t seed = 0x5a17c0de;
    std::mt19937 rng(seed);
    const int ppqs[] = {96, 480, 960, 1920};
    const supple::midi::Meter meters[] = {{4, 4}, {3, 4}, {6, 8}, {5, 8}};
    for (int iteration = 0; iteration < 2000; ++iteration) {
        supple::midi::Sequence s;
        s.ppq = ppqs[rng() % 4];
        const auto meter = meters[rng() % 4];
        const auto span = s.ppq * 4 * meter.numerator / meter.denominator;
        const int noteCount = rng() % 9;
        for (int i = 0; i < noteCount; ++i)
            s.notes.push_back({static_cast<std::int64_t>(rng() % (span * 3)),
                               static_cast<std::int64_t>(rng() % (span * 2)),
                               static_cast<std::uint8_t>(rng() % 16),
                               static_cast<std::uint8_t>(rng() % 128),
                               static_cast<std::uint8_t>(1 + rng() % 127),
                               static_cast<std::uint8_t>(rng() % 128)});
        const int controlCount = rng() % 9;
        for (int i = 0; i < controlCount; ++i) {
            const auto kind = static_cast<supple::midi::ControlKind>(rng() % 5);
            s.controls.push_back(
                {static_cast<std::int64_t>(rng() % (span * 3)), kind,
                 static_cast<std::uint8_t>(rng() % 16),
                 static_cast<std::uint8_t>(kind == supple::midi::ControlKind::CC ||
                                                   kind == supple::midi::ControlKind::PolyPressure
                                               ? rng() % 128
                                               : 0),
                 kind == supple::midi::ControlKind::PitchBend
                     ? static_cast<int>(rng() % 16384) - 8192
                     : static_cast<int>(rng() % 128)});
        }
        if (rng() % 4 == 0)
            s.sysex.push_back({static_cast<std::int64_t>(rng() % (span * 3)),
                               {0xf0, 0x7e, static_cast<std::uint8_t>(rng() % 128), 0xf7}});
        std::int64_t end = 0;
        for (const auto& n : s.notes) end = std::max(end, n.start + n.length);
        for (const auto& c : s.controls) end = std::max(end, c.tick);
        for (const auto& x : s.sysex) end = std::max(end, x.tick);
        s.length = end + static_cast<std::int64_t>(rng() % (span + 1));
        s.canonicalize();
        DecompileOptions options;
        options.meterAt = [meter](int) { return meter; };
        CompileContext context;
        context.meterAt = options.meterAt;
        auto text = decompile(s, options);
        INFO("seed=", seed, " iteration=", iteration);
        REQUIRE(text);
        auto compiled = compile(*text, context);
        INFO(*text);
        std::string errorInfo;
        if (!compiled) {
            errorInfo = compiled.error().toString();
            for (const auto& detail : compiled.error().details)
                errorInfo += "\n" + detail.toString();
        }
        INFO(errorInfo);
        REQUIRE(compiled);
        CHECK(compiled->sequence == s);
    }
}

TEST_CASE("notation indexes long bar timelines without repeated meter walks") {
    supple::midi::Sequence sequence;
    sequence.length = 2000 * 3840;
    for (int bar = 0; bar < 2000; ++bar) sequence.notes.push_back({bar * 3840, 960, 0, 60, 100, 0});
    int calls = 0;
    DecompileOptions options;
    options.meterAt = [&](int) {
        ++calls;
        return supple::midi::Meter{4, 4};
    };
    auto written = requireValue(decompile(sequence, options));
    CHECK(calls <= 2002);
    CompileContext context;
    context.meterAt = [](int) { return supple::midi::Meter{4, 4}; };
    auto roundtrip = requireValue(compile(written, context));
    CHECK(roundtrip.sequence == sequence);
}

TEST_CASE("chord symbols compile to the pitches harmony voices") {
    for (const auto& [quality, intervals] : supple::harmony::chordQualities())
        for (const std::string bass : {"", "/E", "/Bb"}) {
            const std::string symbol = "C" + quality + bass;
            const auto compiled = compile("voice a; 1: {" + symbol + "}:w");
            REQUIRE_MESSAGE(compiled, symbol);
            std::vector<int> got;
            for (const auto& n : compiled->sequence.notes) got.push_back(n.pitch);
            std::sort(got.begin(), got.end());
            const auto chord = requireValue(supple::harmony::parseChord(symbol));
            auto want = requireValue(supple::harmony::chordPitches(chord, 3));
            std::sort(want.begin(), want.end());
            CHECK_MESSAGE(got == want, symbol);
        }
}

TEST_CASE("chord symbol errors keep the compiler's codes") {
    auto codes = [](const std::string& text) {
        std::vector<std::string> out;
        const auto result = compile(text);
        if (result) return out;
        if (result.error().details.empty()) out.push_back(result.error().code);
        for (const auto& e : result.error().details) out.push_back(e.code);
        return out;
    };
    CHECK(codes("voice a; 1: {H7}:w") == std::vector<std::string>{"notation.bad_pitch"});
    CHECK(codes("voice a; 1: {Cmajj7}:w") == std::vector<std::string>{"notation.unknown_chord"});
    CHECK(codes("voice a; 1: {C/H}:w") == std::vector<std::string>{"notation.bad_pitch"});
    CHECK(codes("voice a octave 8; 1: {C13}:w") ==
          std::vector<std::string>{"notation.pitch_range"});
}

TEST_CASE("decompile spells pitches by the key it is given") {
    supple::midi::Sequence sequence;
    sequence.ppq = 960;
    sequence.length = 3840;
    sequence.notes = {{0, 960, 0, 70, 100, 0}, {960, 960, 0, 61, 100, 0}};  // A#4/Bb4, C#4
    const auto plain = requireValue(decompile(sequence));
    CHECK(plain.find("Bb4") != std::string::npos);  // no key: the default table, as always
    CHECK(plain.find("C#4") != std::string::npos);
    supple::notation::DecompileOptions options;
    options.key =
        supple::harmony::Key{*supple::harmony::parsePitchClass("F"), supple::harmony::Scale::Major};
    const auto inF = requireValue(decompile(sequence, options));
    CHECK(inF.find("Bb4") != std::string::npos);
    CHECK(inF.find("Db4") != std::string::npos);  // one flat: out-of-scale notes take flats
    options.key =
        supple::harmony::Key{*supple::harmony::parsePitchClass("A"), supple::harmony::Scale::Major};
    const auto inA = requireValue(decompile(sequence, options));
    CHECK(inA.find("A#4") != std::string::npos);
    CHECK(inA.find("C#4") != std::string::npos);
    // What it prints compiles back to the same notes in every spelling.
    const auto back = requireValue(compile(inF));
    CHECK(back.sequence.notes.size() == 2);
    CHECK(back.sequence.notes[0].pitch == 70);
}

namespace {
std::string chordsOf(const Compiled& c) {
    std::string out;
    for (const auto& s : c.chords)
        out += std::to_string(s.tick) + " " + s.voice + " " + supple::harmony::printChord(s.chord) +
               "\n";
    return out;
}
}  // namespace

TEST_CASE("notation hands over the chord symbols as compiled (ADR-0098)") {
    SUBCASE("two voices, a tie, a slash chord") {
        const auto c = requireValue(compile(
            "voice bass\n1: {Cm7}:h~ {Cm7}:h\n2: {F/A}:w\nvoice lead\n1: {Cm7}:w\n2: C4:w\n"));
        // The tied continuation adds none; at tick 0 the earlier-declared voice is first.
        CHECK(chordsOf(c) == "0 bass Cm7\n0 lead Cm7\n3840 bass F/A\n");
    }
    SUBCASE("a text with no voice line has one implicit voice") {
        const auto c = requireValue(compile("1: {C}:h {G7}:h\n"));
        CHECK(chordsOf(c) == "0 main C\n1920 main G7\n");
    }
    SUBCASE("a bad quality fails the compile, so no entries are handed over") {
        const auto c = requireError(compile("voice bass\n1: {Czz}:w\n"));
        CHECK(c.code == "notation.unknown_chord");
    }
    SUBCASE("a copy line gives entries for the bars it repeats") {
        // A bar range (2-4: ...) is for grid voices only, which hold no chord symbols.
        const auto c =
            requireValue(compile("voice a\n1: {C}:w\n2: {G}:w\n3-4 = 1-2\n5: {F}:w\n6-7 = 5\n"));
        CHECK(chordsOf(c) ==
              "0 a C\n3840 a G\n7680 a C\n11520 a G\n15360 a F\n19200 a F\n"
              "23040 a F\n");
    }
    SUBCASE("declaration order decides a tie, whatever order the events were written in") {
        const auto c =
            requireValue(compile("voice first\n2: {Am}:w\nvoice second\n1: {C}:w\n2: {Dm}:w\n"));
        CHECK(chordsOf(c) == "0 second C\n3840 first Am\n3840 second Dm\n");
    }
    SUBCASE("notes, length and the other members are as before") {
        const auto withSymbol = compile("voice a\n1: {Cm7}:w\n");
        const auto plain = compile("voice a\n1: [C3 Eb3 G3 Bb3]:w\n");
        REQUIRE(withSymbol);
        REQUIRE(plain);
        CHECK(dump(withSymbol->sequence) == dump(plain->sequence));
        CHECK(plain->chords.empty());
    }
}

TEST_CASE("every name harmony::spell produces for a chord place compiles back to its pitch") {
    // For every root spelling, every quality, a few keys and every pitch 0..127: the name is
    // one note of a bar and compiles to that pitch (doubles, `B#` and the octave edges included).
    const std::vector<std::optional<supple::harmony::Key>> keys = {
        std::nullopt, supple::harmony::Key{{'C', 0}, supple::harmony::Scale::Major},
        supple::harmony::Key{{'G', 1}, supple::harmony::Scale::Minor},
        supple::harmony::Key{{'G', -1}, supple::harmony::Scale::Major},
        supple::harmony::Key{{'C', 1}, supple::harmony::Scale::Chromatic}};
    std::set<std::pair<int, std::string>> seen;
    for (const char letter : {'A', 'B', 'C', 'D', 'E', 'F', 'G'})
        for (const int accidental : {-1, 0, 1})
            for (const auto& [quality, intervals] : supple::harmony::chordQualities()) {
                (void)intervals;
                const supple::harmony::Chord chord{{letter, accidental}, quality, std::nullopt};
                for (const auto& key : keys)
                    for (int pitch = 0; pitch < 128; ++pitch)
                        seen.insert({pitch, supple::harmony::spell(
                                                pitch, supple::harmony::Place{key, chord})});
            }
    CHECK(seen.size() > 128);
    for (const auto& [pitch, name] : seen) {
        CAPTURE(name);
        const auto compiled = requireValue(compile("voice a\n1: " + name + ":q r:*\n"));
        REQUIRE(compiled.sequence.notes.size() == 1);
        CHECK(compiled.sequence.notes[0].pitch == pitch);
    }
}

TEST_CASE("decompile names each note by the place at its start") {
    using supple::harmony::Chord;
    using supple::harmony::Key;
    using supple::harmony::Place;
    using supple::harmony::Scale;
    const auto chord = [](std::string_view symbol) { return *supple::harmony::parseChord(symbol); };
    const Key cMajor{{'C', 0}, Scale::Major};
    const auto contains = [](const std::string& text, std::string_view part) {
        return text.find(part) != std::string::npos;
    };
    supple::midi::Sequence s;
    s.length = 7680;
    // Bar 1 under E, bar 2 under Ab; G#/Ab (68) is the third of E and the root of Ab.
    s.notes = {{0, 960, 0, 64, 90, 0},
               {960, 960, 0, 68, 90, 0},
               {1920, 960, 0, 71, 90, 0},
               {3840, 960, 0, 68, 90, 0},
               {4800, 960, 0, 72, 90, 0}};
    DecompileOptions options;
    options.key = cMajor;  // placeAt wins over it
    options.placeAt = [&](std::int64_t tick) {
        return Place{cMajor, tick < 3840 ? chord("E") : chord("Ab")};
    };
    SUBCASE("a chord tone reads by its degree under each chord") {
        const auto text = requireValue(decompile(s, options));
        CHECK(contains(text, "G#4"));
        CHECK(contains(text, "Ab4"));
        CHECK_FALSE(contains(text, "A#"));
        // Bar 1: E4 G#4 B4; bar 2: Ab4 C5 (C is Ab's third).
        CHECK(contains(text, "1: E4:q G#4:q B4:q"));
        CHECK(contains(text, "2: Ab4:q C5:q"));
        const auto back = requireValue(compile(text));
        s.canonicalize();
        CHECK(back.sequence.notes == s.notes);
    }
    SUBCASE("with no place the key alone decides, as before") {
        DecompileOptions keyOnly;
        keyOnly.key = cMajor;
        const auto text = requireValue(decompile(s, keyOnly));
        CHECK(contains(text, "Ab4"));  // C major's direction table
        CHECK_FALSE(contains(text, "G#4"));
        CHECK(*decompile(s) == *decompile(s, DecompileOptions{}));
    }
    SUBCASE("a tied continuation keeps its first piece's names") {
        supple::midi::Sequence tied;
        tied.length = 7680;
        tied.notes = {{2880, 2880, 0, 68, 90, 0}};  // starts in bar 1 under E, runs into bar 2
        const auto text = requireValue(decompile(tied, options));
        CHECK(contains(text, "G#4:"));
        CHECK_FALSE(contains(text, "Ab4"));
        CHECK(contains(text, "~"));
        const auto back = requireValue(compile(text));
        CHECK(back.sequence.notes == tied.notes);
    }
    SUBCASE("a stacked chord is named by one place") {
        supple::midi::Sequence stack;
        stack.length = 3840;
        stack.notes = {{0, 960, 0, 64, 90, 0}, {0, 960, 0, 68, 90, 0}, {0, 960, 0, 71, 90, 0}};
        const auto text = requireValue(decompile(stack, options));
        CHECK(contains(text, "[E4 G#4 B4]:q"));
    }
}

namespace {
// One line per note: its start, pitch, and the voice and line:column that wrote it.
std::string originsOf(const Compiled& c) {
    REQUIRE(c.origins.size() == c.sequence.notes.size());
    std::string out;
    for (std::size_t i = 0; i < c.origins.size(); ++i) {
        const auto& note = c.sequence.notes[i];
        const auto& origin = c.origins[i];
        out += std::to_string(note.start) + " " + std::to_string(note.pitch) + " " + origin.voice +
               " " + std::to_string(origin.loc.line) + ":" + std::to_string(origin.loc.column) +
               "\n";
    }
    return out;
}
std::string phraseOrigins(std::string_view text) {
    PhraseBudget budget;
    return originsOf(requireValue(compilePhrase(text, CompileContext{}, budget)));
}
std::string locationOf(const supple::Error& error) {
    if (!error.loc) return "none";
    return std::to_string(error.loc->line) + ":" + std::to_string(error.loc->column);
}
}  // namespace

TEST_CASE("compilePhrase matches compile on the corpus or refuses what is not a note") {
    const auto root = std::filesystem::path(NOTATION_CORPUS_DIR) / "valid";
    int accepted = 0, refused = 0;
    for (const auto& entry : std::filesystem::directory_iterator(root)) {
        if (entry.path().extension() != ".note") continue;
        INFO(entry.path().string());
        const auto text = readText(entry.path());
        const auto full = requireValue(compile(text));
        const auto& notes = full.sequence.notes;
        const bool notesOnly =
            !full.tempo && full.sequence.controls.empty() && full.sequence.sysex.empty() &&
            std::all_of(notes.begin(), notes.end(),
                        [](const auto& n) { return n.length > 0 && n.offVelocity == 0; });
        PhraseBudget budget;
        const auto phrase = compilePhrase(text, CompileContext{}, budget);
        if (!notesOnly) {
            ++refused;
            CHECK(requireError(phrase).code == "notation.notes_only");
            continue;
        }
        ++accepted;
        REQUIRE(phrase);
        CHECK(phrase->sequence == full.sequence);
        CHECK(phrase->barMeters == full.barMeters);
        CHECK(phrase->pickupTicks == full.pickupTicks);
        CHECK(chordsOf(*phrase) == chordsOf(full));
        CHECK(phrase->origins.size() == notes.size());
        CHECK(full.origins.empty());
    }
    CHECK(accepted >= 30);
    CHECK(refused >= 8);
}

TEST_CASE("compilePhrase origins follow the canonical note order") {
    SUBCASE("voices interleave by start then pitch, and a chord's notes share its token") {
        CHECK(phraseOrigins("voice high ch 1\n1: E5:q D5:q r:h\n"
                            "voice low ch 2\n1: C3:h [C4 E4]:h\n") ==
              "0 48 low 4:4\n0 76 high 2:4\n960 74 high 2:9\n"
              "1920 60 low 4:9\n1920 64 low 4:9\n");
    }
    SUBCASE("a tied note points at its first piece") {
        CHECK(phraseOrigins("voice lead\n1: C4:h r:q E4:q~\n2: E4:q G4:h.~\n3: G4:w\n") ==
              "0 60 lead 2:4\n2880 64 lead 2:13\n4800 67 lead 3:9\n");
    }
    SUBCASE("a copied note points at the bar that wrote it") {
        CHECK(phraseOrigins("voice lead\n1: C4:w~\n2: C4:h D4:h\n3-4 = 1-2\n") ==
              "0 60 lead 2:4\n5760 62 lead 3:9\n7680 60 lead 2:4\n13440 62 lead 3:9\n");
    }
    SUBCASE("a tie carried through a copied bar is one note") {
        CHECK(phraseOrigins("voice lead\n1: C4:w~\n2 = 1\n3: C4:w\n") == "0 60 lead 2:4\n");
    }
    SUBCASE("grid hits point at the start of their row's pattern") {
        CHECK(phraseOrigins("voice drums ch 10 grid q\n1: kick x.x.\n1: snare .x.x\n"
                            "2-3: hat x... ..x.\n4 = 1\n") ==
              "0 36 drums 2:9\n960 38 drums 3:10\n1920 36 drums 2:9\n2880 38 drums 3:10\n"
              "3840 42 drums 4:10\n9600 42 drums 4:10\n"
              "11520 36 drums 2:9\n12480 38 drums 3:10\n13440 36 drums 2:9\n"
              "14400 38 drums 3:10\n");
    }
    SUBCASE("an unnamed voice is main") { CHECK(phraseOrigins("1: C4:w\n") == "0 60 main 1:4\n"); }
}

TEST_CASE("compilePhrase gives identical notes the first declared voice's origin") {
    // zed and mid write the same note; alpha's differs only in velocity and sorts first.
    const std::string text =
        "voice zed vel 100\n1: C4:w\nvoice alpha vel 90\n1: C4:w\nvoice mid vel 100\n1: C4:w\n";
    PhraseBudget budget;
    const auto out = requireValue(compilePhrase(text, CompileContext{}, budget));
    REQUIRE(out.sequence.notes.size() == 2);
    CHECK(out.sequence.notes[0].velocity == 90);
    CHECK(out.sequence.notes[1].velocity == 100);
    CHECK(originsOf(out) == "0 60 alpha 4:4\n0 60 zed 2:4\n");
}

TEST_CASE("compilePhrase keeps one word on an attack, including copied chords and unisons") {
    PhraseBudget budget;
    const auto out = requireValue(compilePhrase(
        "1: [C4 E4]:h~(low-a) [C4 E4]:h\n2: G4:q.>(dùm) A4:e'(ki) {Dm}:h(oh)\n3-4 = 1-2",
        CompileContext{}, budget));
    REQUIRE(out.origins.size() == 14);
    for (const auto i : {0, 7}) {
        CHECK(out.origins[i].word == "low-a");
        CHECK(out.origins[i + 1].word == "low-a");
        CHECK(out.origins[i].wordColumn == 15);
        CHECK(out.origins[i].loc.line == 1);
        CHECK(out.sequence.notes[i].length == 3840);
        CHECK(out.origins[i + 2].word == "dùm");
        CHECK(out.origins[i + 2].wordColumn == 11);
        CHECK(out.origins[i + 3].word == "ki");
        for (int j = 4; j <= 6; ++j) CHECK(out.origins[i + j].word == "oh");
    }
    const auto twins = requireValue(
        compilePhrase("1: C4:w&(zip) C4:w&(air) C4:w&(zip) C4:w", CompileContext{}, budget));
    REQUIRE(twins.origins.size() == 3);
    CHECK(twins.origins[0].word == "zip");
    CHECK(twins.origins[1].word == "air");
    CHECK(twins.origins[2].word.empty());
    CHECK(twins.origins[2].wordColumn == 0);
}

TEST_CASE("Words are only for phrase attacks and are charged with the origin") {
    CHECK_FALSE(compile("1: C4:w(blow)"));
    for (const auto* text :
         {"1: r:w(blow)", "1: C4:h~ C4:h(blow)", "1: C4:w()", "1: C4:w(aa)(bb)", "1: C4:w(3)",
          "1: C4:w(scoop", "1: C4:w(abcdefghijklmnopqrstuvwxyz1234567)"}) {
        CAPTURE(text);
        PhraseBudget budget;
        const auto error = requireError(compilePhrase(text, CompileContext{}, budget));
        CHECK_FALSE(error.hint.empty());
    }
    PhraseBudget plain, with;
    REQUIRE(compilePhrase("1: C4:w\n2-9 = 1", CompileContext{}, plain));
    REQUIRE(compilePhrase("1: C4:w(drum)\n2-9 = 1", CompileContext{}, with));
    CHECK(with.work + 9 * 4 < plain.work);
}

TEST_CASE("compilePhrase uses the host's PPQ and meter") {
    CompileContext context;
    context.ppq = 480;
    context.meterAt = [](int bar) { return supple::midi::Meter{bar % 2 == 0 ? 3 : 4, 4}; };
    const std::string text = "voice lead\n1: C4:w\n2: D4:h.\n3 = 1\n4 = 2\n";
    PhraseBudget budget;
    const auto out = requireValue(compilePhrase(text, context, budget));
    const auto full = requireValue(compile(text, context));
    CHECK(out.sequence == full.sequence);
    CHECK(out.barMeters == full.barMeters);
    CHECK(out.sequence.length == 6720);
    CHECK(originsOf(out) ==
          "0 60 lead 2:4\n1920 62 lead 3:4\n3360 60 lead 2:4\n5280 62 lead 3:4\n");

    const auto mismatch =
        requireError(compilePhrase("meter 3/4\nvoice lead\n1: C4:h.\n", context, budget));
    CHECK(mismatch.code == "notation.meter_mismatch");
    CHECK(locationOf(mismatch) == "1:1");
}

TEST_CASE("compilePhrase reports ordinary mistakes as compile does") {
    for (const std::string text :
         {"voice a\n1: C4:q\n", "voice a\n1: H4:w\n", "voice a\n1: C4:w~\n",
          "voice a\n1: C4:w\n3 = 2\n", "voice a\n1: C4:w | 3: D4:w\n",
          "voice d grid q\n1: kick x.x\n", "voice d grid q\n1: kik x.x.\n"}) {
        CAPTURE(text);
        PhraseBudget budget;
        const auto phrase = requireError(compilePhrase(text, CompileContext{}, budget));
        const auto full = requireError(compile(text));
        CHECK(phrase.code == full.code);
        CHECK(phrase.code != "notation.invalid");
        CHECK(locationOf(phrase) == locationOf(full));
    }
}

TEST_CASE("compilePhrase refuses everything but plain notes, at the offending token") {
    struct Case {
        std::string text;
        std::string location;
    };
    const std::vector<Case> cases = {
        {"notation 1\n  tempo 120\nvoice a\n1: C4:w\n", "2:3"},
        {"voice a\n1: C4:w\nlane cc 74\n1.1 64\n", "3:1"},
        {"voice a\n1: C4:w; lane bend\n", "2:10"},  // a lane with no points is still a lane
        {"voice a\n1: C4:w\nevents ch 2\n1.1 program 5\n", "3:1"},
        {"voice a\n1: C4:q D4:0t r:*\n", "2:9"},
        {"voice a\n1: C4:q D4:q:90/20 r:h\n", "2:9"},
        {"voice a\n1: C4:h~ C4:h:90/20\n", "2:10"}};  // release on the tied continuation
    for (const auto& [text, location] : cases) {
        CAPTURE(text);
        REQUIRE(compile(text));  // only the phrase rule refuses it
        PhraseBudget budget;
        const auto error = requireError(compilePhrase(text, CompileContext{}, budget));
        CHECK(error.code == "notation.notes_only");
        CHECK(locationOf(error) == location);
        CHECK_FALSE(error.hint.empty());
    }
    PhraseBudget budget;
    const auto zeroRelease =
        requireValue(compilePhrase("voice a\n1: C4:w:90/0\n", CompileContext{}, budget));
    CHECK(originsOf(zeroRelease) == "0 60 a 2:4\n");
}

TEST_CASE("compilePhrase stops at its note limit") {
    struct Case {
        std::string text;
        std::size_t notes;  // exactly what the text needs
    };
    const std::vector<Case> cases = {
        {"voice a\n1: C4:q D4:q E4:q F4:q\n", 4},
        {"voice a\n1: [C4 E4 G4]:w\n", 3},
        {"voice a\n1: C4:w\n2-5 = 1\n", 5},
        {"voice d grid q\n1: kick x.xx\n", 3},
        {"voice a\n1: C4:w\nvoice b\n1: C4:w\n", 2}};  // counted before identical notes merge
    for (const auto& [text, notes] : cases) {
        CAPTURE(text);
        PhraseBudget exact;
        exact.notes = notes;
        CHECK(compilePhrase(text, CompileContext{}, exact));
        CHECK(exact.notes == 0);
        PhraseBudget tooFew;
        tooFew.notes = notes - 1;
        CHECK(requireError(compilePhrase(text, CompileContext{}, tooFew)).code == "notation.limit");
    }
    PhraseBudget budget;
    budget.notes = 3;
    const auto error =
        requireError(compilePhrase("voice a\n1: C4:q D4:q E4:q F4:q\n", CompileContext{}, budget));
    CHECK(locationOf(error) == "2:19");  // the first note past the limit
}

TEST_CASE("compilePhrase limits long and high numbered bars before expanding them") {
    struct Case {
        std::string text;
        int line;  // of the statement that expands; 0 where no one statement does
    };
    const std::vector<Case> cases = {{"voice a\n1: C4:w\n2-100000 = 1\n", 3},
                                     {"voice d grid w\n1-100000: kick x\n", 2},
                                     {"voice a\n100000: C4:w\n", 2},
                                     {"voice a\n99999: C4:w\n100000 = 99999\n", 0},
                                     {"length 100000\nvoice a\n1: C4:w\n", 0}};
    for (const auto& [text, line] : cases) {
        CAPTURE(text);
        int meterCalls = 0;
        CompileContext context;
        context.meterAt = [&](int) {
            ++meterCalls;
            return supple::midi::Meter{4, 4};
        };
        PhraseBudget budget;
        budget.work = 64;
        const auto error = requireError(compilePhrase(text, context, budget));
        CHECK(error.code == "notation.limit");
        CHECK(meterCalls < 1000);  // it stopped early instead of walking every bar
        REQUIRE(error.loc.has_value());
        if (line != 0) CHECK(error.loc->line == line);
    }
}

TEST_CASE("compilePhrase charges a copy for what the copied bar holds") {
    // Rests only, so nothing but the copied tokens can make the dense bar cost more.
    std::string dense = "voice a\n1:";
    for (int i = 0; i < 16; ++i) dense += " r:s";
    dense += "\n2-1001 = 1\n";
    PhraseBudget measured;
    const auto before = measured.work;
    REQUIRE(compilePhrase("voice a\n1: r:w\n2-1001 = 1\n", CompileContext{}, measured));
    PhraseBudget budget;
    budget.work = before - measured.work + 10000;  // 1000 copies of 15 more tokens need more
    const auto error = requireError(compilePhrase(dense, CompileContext{}, budget));
    CHECK(error.code == "notation.limit");
    CHECK(locationOf(error) == "3:1");
}

TEST_CASE("compilePhrase debits one budget across calls") {
    const std::string text = "voice a\n1: C4:q D4:q E4:q F4:q\n";
    SUBCASE("notes") {
        PhraseBudget budget;
        budget.notes = 8;
        REQUIRE(compilePhrase(text, CompileContext{}, budget));
        CHECK(budget.notes == 4);
        REQUIRE(compilePhrase(text, CompileContext{}, budget));
        CHECK(budget.notes == 0);
        const auto error =
            requireError(compilePhrase("voice b\n1: G4:w\n", CompileContext{}, budget));
        CHECK(error.code == "notation.limit");
        CHECK(locationOf(error) == "2:4");
    }
    SUBCASE("work") {
        PhraseBudget measured;
        const auto before = measured.work;
        REQUIRE(compilePhrase(text, CompileContext{}, measured));
        REQUIRE(measured.work < before);
        const auto cost = before - measured.work;

        PhraseBudget budget;
        budget.work = 2 * cost - 1;  // one unit short of two calls
        REQUIRE(compilePhrase(text, CompileContext{}, budget));
        CHECK(budget.work == cost - 1);
        CHECK(requireError(compilePhrase(text, CompileContext{}, budget)).code == "notation.limit");
    }
}

TEST_CASE("compilePhrase reports cancellation") {
    SUBCASE("already cancelled") {
        PhraseBudget budget;
        budget.cancelled = [] { return true; };
        const auto error =
            requireError(compilePhrase("voice a\n1: C4:w\n", CompileContext{}, budget));
        CHECK(error.code == "job.cancelled");
    }
    SUBCASE("cancelled while copying bars") {
        int polls = 0;
        PhraseBudget budget;
        budget.work = 10000000;  // leaves cancellation as the only reason to stop
        budget.cancelled = [&] { return ++polls >= 10; };
        const auto error = requireError(
            compilePhrase("voice a\n1: C4:w\n2-10000 = 1\n", CompileContext{}, budget));
        CHECK(error.code == "job.cancelled");
        CHECK(polls < 100);
    }
    SUBCASE("a callback that never cancels changes nothing") {
        PhraseBudget budget;
        budget.cancelled = [] { return false; };
        CHECK(compilePhrase("voice a\n1: C4:w\n", CompileContext{}, budget));
    }
}
