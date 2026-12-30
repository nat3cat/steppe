// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// A start in the middle of the song (docs/specs/midi.md, "Starting in the middle"): the notes and
// the controllers that began before it. The fixture's state instrument sounds what it holds, so a
// start that brings everything sounds as the whole song does from there, frame by frame.
#include <map>
#include <random>

#include "midi/heard_midi.h"
#include "playback/chase.h"
#include "playback/chase_fixture.h"
#include "playback/plan.h"
#include "playback/plan_compile.h"
#include "playback/plan_process.h"

namespace {

using namespace chase_fixture;

constexpr double kEnd = 6.0;

// The song from `at` seconds on, rendered alone, against the whole song's render from there.
void checkStart(const Song& song, double at, std::uint32_t block = 512) {
    CAPTURE(at);
    CAPTURE(block);
    CAPTURE(song.rate);
    const auto session = songSession(song);
    const auto whole = rendered(session, 0, kEnd, block);
    const auto part = rendered(session, at, kEnd, block);
    const auto from = static_cast<std::size_t>(std::llround(at * 48000 / song.rate));
    // A take chain that starts here has its latency still to run (render.md).
    const std::size_t late = song.where == Where::LateTake ? 64 : 0;
    for (int side = 0; side < 2; ++side) {
        const auto& w = whole.audio.channels[std::size_t(side)];
        const auto& p = part.audio.channels[std::size_t(side)];
        REQUIRE(p.size() + from == w.size());
        std::size_t first = p.size();
        for (std::size_t i = p.size(); i-- > late;)
            if (p[i] != w[from + i]) first = i;
        INFO("side " << side << ", first difference at frame " << first);
        CHECK(first == p.size());
    }
}

Song heldSong() {
    Song song;
    // A chord held over the third beat, a note that ended before it and one that starts there.
    song.notes = {{0, 3000, 0, 60, 100, 0},
                  {480, 4800, 0, 64, 80, 0},
                  {960, 960, 1, 67, 90, 0},
                  {1920, 960, 0, 72, 70, 0}};
    song.controls = {{100, midi::ControlKind::CC, 0, 1, 90},
                     {200, midi::ControlKind::CC, 0, 11, 60},
                     {300, midi::ControlKind::PitchBend, 0, 0, 2048},
                     {400, midi::ControlKind::ChannelPressure, 1, 0, 33},
                     {900, midi::ControlKind::CC, 0, 64, 127},
                     {1000, midi::ControlKind::CC, 0, 1, 45}};
    return song;
}

// What a receiver of a stream is left with by its events, played one by one.
struct Receiver {
    struct Note {
        int channel, key, velocity, pressure = 0;
        bool sostenuto = false;
        bool operator==(const Note&) const = default;
    };
    struct Channel {
        std::map<int, int> controls;                    // by number; a mode by its first
        std::map<std::pair<int, int>, int> parameters;  // by kind and number, then MSB or LSB
        std::array<int, 4> number{};                    // CC 98 to 101
        int selected = -1;                              // 0: non-registered, 2: registered, 4: none
        std::array<int, 3> program{-1, -1, -1};         // under a bank
        int bend = -1, pressure = -1;
        int control(int of) const {
            const auto at = controls.find(of);
            return at == controls.end() ? 0 : at->second;
        }
        bool operator==(const Channel&) const = default;
    };
    std::map<int, Note> notes;  // by id
    std::array<Channel, 16> channels;
    bool operator==(const Receiver&) const = default;

    void hear(const host::Event& e) {
        using Kind = host::Event::Kind;
        if (e.kind == Kind::NoteOn)
            notes[e.noteId] = {e.channel, e.key, static_cast<int>(std::lround(e.velocity * 127))};
        if (e.kind == Kind::NoteOff) notes.erase(e.noteId);
        if (e.kind != Kind::Midi) return;
        const int at = e.midi[0] & 15, a = e.midi[1], b = e.midi[2];
        Channel& c = channels[std::size_t(at)];
        const auto held = [&](auto&& change) {
            for (auto& [id, n] : notes)
                if (n.channel == at) change(n);
        };
        switch (e.midi[0] & 0xf0) {
            case 0xa0:
                return held([&](Note& n) {
                    if (n.key == a) n.pressure = b;
                });
            case 0xc0:
                c.program = {c.control(0), c.control(32), a};
                return;
            case 0xd0:
                c.pressure = a;
                return;
            case 0xe0:
                c.bend = b * 128 + a;
                return;
            default:
                break;
        }
        if (a == 6 || a == 38) {
            if (c.selected == -1) c.controls[a] = b;
            if (c.selected != 0 && c.selected != 2) return;
            const int low = c.selected;
            c.parameters[{low * 100 + a,
                          c.number[std::size_t(low + 1)] * 128 + c.number[std::size_t(low)]}] = b;
        } else if (a >= 98 && a <= 101) {
            c.number[std::size_t(a - 98)] = b;
            c.selected = (a - 98) & 2;
            if (c.number[std::size_t(c.selected)] == 127 &&
                c.number[std::size_t(c.selected + 1)] == 127)
                c.selected = 4;
        } else if (a == 120 || a == 123) {
            std::erase_if(notes, [&](const auto& n) { return n.second.channel == at; });
        } else if (a == 121) {
            for (const int k : {1, 11, 64, 66}) c.controls.erase(k);
            c.bend = c.pressure = -1;
            c.number = {};
            c.selected = 4;
            held([](Note& n) {
                n.pressure = 0;
                n.sostenuto = false;
            });
        } else if (a >= 124) {
            c.controls[a & ~1] = a;
        } else {
            if (a == 66)
                held(
                    [&](Note& n) { n.sostenuto = b >= 64 && (n.sostenuto || c.control(66) < 64); });
            c.controls[a] = a == 66 ? (b >= 64) * 127 : b;  // a switch
        }
    }
};

struct Heard {
    host::Event event;
};

// Notes and controllers on two channels, crowded: every kind of message, few keys and values.
std::vector<Heard> crowdedStream(std::mt19937& random, int count) {
    const auto pick = [&](auto... of) {
        const std::array values{of...};
        return values[random() % values.size()];
    };
    std::vector<Heard> out;
    std::vector<host::Event> held;
    std::int32_t next = 0;
    for (int i = 0; i < count; ++i) {
        host::Event e;
        const int channel = pick(0, 3), what = static_cast<int>(random() % 10);
        e.channel = static_cast<std::int16_t>(channel);
        if (what < 2) {
            e.kind = host::Event::Kind::NoteOn;
            e.key = static_cast<std::int16_t>(pick(60, 61, 62));
            e.velocity = pick(10, 90, 127) / 127.0;
            e.noteId = next++;
            held.push_back(e);
        } else if (what < 4) {
            if (held.empty()) continue;
            const auto at = held.begin() + static_cast<std::ptrdiff_t>(random() % held.size());
            e = *at;
            e.kind = host::Event::Kind::NoteOff;
            held.erase(at);
        } else {
            e.kind = host::Event::Kind::Midi;
            const int status = what < 5 ? pick(0xa0, 0xc0, 0xd0, 0xe0) : 0xb0;
            e.midi[0] = static_cast<std::uint8_t>(status | channel);
            e.midi[1] = static_cast<std::uint8_t>(
                status == 0xa0   ? pick(60, 61, 62)
                : status != 0xb0 ? pick(0, 5, 127)
                                 : pick(0, 1, 6, 6, 11, 32, 38, 64, 66, 98, 99, 100, 101, 100, 101,
                                        120, 121, 122, 123, 124, 125, 126, 127));
            e.midi[2] = static_cast<std::uint8_t>(pick(0, 1, 64, 127));
        }
        out.push_back({e});
    }
    return out;
}

}  // namespace

TEST_CASE("what a start finds leaves a receiver as the stream itself does") {
    for (unsigned seed = 0; seed < 300; ++seed) {
        CAPTURE(seed);
        std::mt19937 random(seed);
        const auto stream = crowdedStream(random, 120);
        const auto index = detail::chaseIndexOf(stream);
        Receiver played;
        std::vector<std::uint32_t> found;
        found.reserve(index.most());
        for (std::size_t cursor = 0; cursor <= stream.size(); ++cursor) {
            CAPTURE(cursor);
            Receiver started;
            std::size_t sent = 0;
            const auto take = [&] {
                sent += found.size();
                for (const auto i : found) {
                    REQUIRE(i < cursor);
                    started.hear(stream[i].event);
                }
            };
            index.controllers(cursor, found);
            take();
            index.notes(cursor, found, [](std::size_t) { return false; });
            take();
            REQUIRE(sent <= index.most());
            if (!(started == played)) FAIL("the start and the stream differ");
            if (cursor < stream.size()) played.hear(stream[cursor].event);
        }
    }
}

TEST_CASE("a start in a later pass of a stream that repeats leaves a receiver as the stream does") {
    for (unsigned seed = 0; seed < 300; ++seed) {
        CAPTURE(seed);
        std::mt19937 random(seed);
        auto stream = crowdedStream(random, 60);
        // (A data entry sets the parameter its own pass has selected.)
        std::erase_if(stream, [](const Heard& h) {
            return h.event.kind == host::Event::Kind::Midi && (h.event.midi[0] & 0xf0) == 0xb0 &&
                   (h.event.midi[1] == 6 || h.event.midi[1] == 38);
        });
        std::vector<host::Event> open;
        for (const Heard& h : stream) {
            if (h.event.kind == host::Event::Kind::NoteOn) open.push_back(h.event);
            if (h.event.kind == host::Event::Kind::NoteOff)
                std::erase_if(open, [&](const auto& e) { return e.noteId == h.event.noteId; });
        }
        for (host::Event e : open) {  // it ends what it holds
            e.kind = host::Event::Kind::NoteOff;
            stream.push_back({e});
        }
        const auto index = detail::chaseIndexOf(stream);
        Receiver played;
        for (const Heard& h : stream) played.hear(h.event);
        std::vector<std::uint32_t> found;
        found.reserve(index.most());
        for (std::size_t cursor = 0; cursor <= stream.size(); ++cursor) {
            CAPTURE(cursor);
            Receiver started;
            std::size_t sent = 0;
            const auto take = [&] {
                sent += found.size();
                for (const auto i : found) started.hear(stream[i].event);
            };
            index.controllers(stream.size(), found);
            take();
            index.sostenutoLeft(cursor, found);
            take();
            index.controllers(cursor, found);
            take();
            index.notes(cursor, found, [](std::size_t) { return false; });
            take();
            REQUIRE(sent <= 2 * index.most());
            if (!(started == played)) FAIL("the start and the stream differ");
            if (cursor < stream.size()) played.hear(stream[cursor].event);
        }
    }
}

TEST_CASE("a start's work doesn't grow with the song before it") {
    // A hundred thousand short notes under one long one, and as many bends.
    std::vector<Heard> stream;
    const auto note = [&](std::int32_t id, int key, bool on) {
        host::Event e;
        e.kind = on ? host::Event::Kind::NoteOn : host::Event::Kind::NoteOff;
        e.noteId = id;
        e.key = static_cast<std::int16_t>(key);
        stream.push_back({e});
    };
    note(0, 40, true);
    for (int i = 1; i <= 100'000; ++i) {
        note(i, 60, true);
        host::Event bend;
        bend.kind = host::Event::Kind::Midi;
        bend.midi[0] = 0xe0;
        bend.midi[2] = static_cast<std::uint8_t>(i % 128);
        stream.push_back({bend});
        note(i, 60, false);
    }
    note(0, 40, false);
    const auto index = detail::chaseIndexOf(stream);
    std::vector<std::uint32_t> found;
    found.reserve(index.most());
    for (const std::size_t cursor : {std::size_t{1}, stream.size() / 2, stream.size() - 1}) {
        CAPTURE(cursor);
        std::size_t looked = index.controllers(cursor, found);
        CHECK(found.size() == (cursor > 2 ? 1 : 0));
        looked += index.notes(cursor, found, [](std::size_t) { return false; });
        CHECK(found.size() >= 1);
        CHECK(found.front() == 0);
        CHECK(looked < 200);
    }
}

TEST_CASE("a start in the middle of the song has its held notes and controllers") {
    for (const Where where :
         {Where::Track, Where::Take, Where::LateTake, Where::Sent, Where::Waiting})
        for (const double rate : {1.0, 1.25})
            for (const double at : {0.0, 0.5, 1.0, 1.25, 2.5}) {
                CAPTURE(static_cast<int>(where));
                Song song = heldSong();
                song.where = where;
                song.rate = rate;
                checkStart(song, at);
            }
}

TEST_CASE("a sostenuto pedal pressed where the song starts catches what is held, not what begins") {
    for (const Where where :
         {Where::Track, Where::Take, Where::LateTake, Where::Sent, Where::Waiting})
        for (const double rate : {1.0, 1.25})
            for (const int key : {60, 64}) {
                CAPTURE(static_cast<int>(where));
                CAPTURE(key);
                Song song;
                song.notes = {{0, 1400, 0, 60, 65, 0},
                              {960, 1900, 0, static_cast<std::uint8_t>(key), 81, 0}};
                song.controls = {{960, midi::ControlKind::CC, 0, 66, 127}};
                song.where = where;
                song.rate = rate;
                for (const double at : {0.25, 0.5}) checkStart(song, at);
            }
}

TEST_CASE("a wrap puts every controller back that has a rest") {
    using Kinds = engine::detail::RestingControllers;
    for (std::size_t kind = 0; kind < Kinds::kCount; ++kind) {
        CAPTURE(kind);
        Song song{.length = 4, .source = 4 * 960};
        midi::Control moved{3000, midi::ControlKind::CC, 0, Kinds::kRest[kind][0], 100};
        if (kind == Kinds::kPressure || kind == Kinds::kBend)
            moved = {3000,
                     kind == Kinds::kBend ? midi::ControlKind::PitchBend
                                          : midi::ControlKind::ChannelPressure,
                     0, 0, 100};
        song.controls = {moved};
        auto pool = makePool();
        const auto out = requireValue(
            renderOffline(songSession(song), pool,
                          {.startSeconds = 0, .endSeconds = 4, .loop = std::pair{0.0, 2.0}}));
        const auto& heard = out.audio.channels[1];
        REQUIRE(heard.size() == 4 * 48000);
        CHECK(heard[90000] != heard[0]);
        CHECK(std::equal(heard.begin(), heard.begin() + 2 * 48000, heard.begin() + 2 * 48000));
    }
}

TEST_CASE("a start anywhere in any song sounds as the song does from there") {
    for (unsigned seed = 0; seed < 45; ++seed) {
        CAPTURE(seed);
        std::mt19937 random(seed);
        const auto within = [&](int from, int to) {
            return from + static_cast<int>(random() % static_cast<unsigned>(to - from));
        };
        Song song;
        for (int i = 0; i < 40; ++i)
            song.notes.push_back({within(0, 11000), within(20, 4000),
                                  static_cast<std::uint8_t>(within(0, 2)),
                                  static_cast<std::uint8_t>(within(50, 58)),
                                  static_cast<std::uint8_t>(within(1, 128)), 0});
        for (int i = 0; i < 60; ++i) {
            midi::Control c{within(0, 11000), midi::ControlKind::CC,
                            static_cast<std::uint8_t>(within(0, 2)), 0, within(0, 128)};
            constexpr std::array<int, 10> kNumbers{0, 1, 6, 11, 32, 38, 64, 98, 99, 66};
            c.number = static_cast<std::uint8_t>(kNumbers[random() % kNumbers.size()]);
            if (i % 6 == 0) c.kind = midi::ControlKind::ProgramChange;
            if (i % 6 == 1) c.kind = midi::ControlKind::ChannelPressure;
            if (i % 6 == 2) {
                c.kind = midi::ControlKind::PitchBend;
                c.value = within(-8192, 8192);
            }
            if (i % 6 == 3) {
                c.kind = midi::ControlKind::PolyPressure;
                c.number = static_cast<std::uint8_t>(within(50, 58));
            }
            song.controls.push_back(c);
        }
        song.where = std::array{Where::Track, Where::Take, Where::LateTake, Where::Sent,
                                Where::Waiting}[seed % 5];
        song.rate = std::array{1.0, 1.25, 0.5}[seed / 5 % 3];
        // A place on a frame of the rate, as the whole song reads it too.
        const double at = double(within(1, 5 * 480)) / 480;
        checkStart(song, at, seed % 2 ? 37 : 512);
    }
}

TEST_CASE("a looping item plays nothing that lies past its source's length") {
    // Three beats, and in the source a note, a controller and a message after them.
    Song song;
    song.looped = true;
    song.source = 3 * 960;
    song.notes = {{0, 960, 0, 60, 100, 0}, {1000, 400, 0, 64, 80, 0}};
    song.controls = {{500, midi::ControlKind::CC, 0, 1, 20},
                     {2000, midi::ControlKind::PitchBend, 0, 0, 512}};
    const auto within = rendered(songSession(song), 0, kEnd);
    song.notes.push_back({2900, 300, 0, 72, 90, 0});
    song.controls.push_back({3000, midi::ControlKind::CC, 0, 1, 90});
    const auto session = songSession(song);
    const auto played = rendered(session, 0, kEnd);
    for (std::size_t side = 0; side < 2; ++side)
        CHECK((played.audio.channels[side] == within.audio.channels[side]));

    // The commands that write down what an item plays write as much.
    const model::Item& item = *session.items.begin()->value;
    const model::Take& take = *session.takes.find(*item.activeTake);
    midi::Sequence source = session.midi.find(*take.source)->sequence, heard;
    source.sysex = {{700, {0xf0, 1, 0xf7}}, {2950, {0xf0, 2, 0xf7}}};
    heard.ppq = 960;
    detail::heardMidi(session, item, take, source, 0, heard);
    CHECK(heard.notes.size() == 4 * 2);
    CHECK(heard.controls.size() == 4 * 2);
    CHECK(heard.sysex.size() == 4);
    for (const auto& c : heard.controls) CHECK(c.value != 90);
    for (const auto& x : heard.sysex) CHECK(x.bytes[1] == 1);
}

TEST_CASE("an edit that gives another take an instrument moves none of a track's controllers") {
    using namespace supple::engine::detail;
    // What the stream holds as the edit comes, for all alike, and as the two that hear it are told
    // apart (kChainsController).
    const auto control = [](std::uint8_t status, std::uint8_t number, std::uint8_t value) {
        host::Event e;
        e.kind = host::Event::Kind::Midi;
        e.midi[0] = status;
        e.midi[1] = number;
        e.midi[2] = value;
        return e;
    };
    const std::vector<host::Event> alike{control(0xb0, 64, 127), control(0xb0, 0, 3),
                                         control(0xc0, 12, 0), control(0xb1, 1, 40)};
    std::vector<host::Event> apart;
    for (const std::int32_t whose : {kChainsController, kSendsController})
        for (host::Event e : alike) {
            e.noteId = whose;
            apart.push_back(e);
        }
    for (const bool gives : {true, false}) {
        CAPTURE(gives);
        const auto& before = gives ? alike : apart;
        const auto& after = gives ? apart : alike;
        ChaseState stream;
        stream.due = false;
        for (const auto& e : before) stream.hear(e);
        StreamPast was, past;
        was.reserve(before.size());
        past.reserve(before.size());
        past.carry(was, stream, [&](StreamPast& x) {
            for (const auto& e : before) x.add(e, false);
        });
        std::vector<host::Event> sent;
        sent.reserve(16);  // what hears it is a real-time function
        const auto hear = [&](const host::Event& e) {
            sent.push_back(e);
            stream.hear(e);
        };
        past.mend(
            stream,
            [&](StreamPast& x) {
                for (const auto& e : after) x.add(e, false);
            },
            hear);
        CHECK(sent.empty());
        // The song goes on, and the next start lets go of what it then holds no more.
        const ChaseIndex nothing;
        stream.rest(nothing, 0, hear);
        REQUIRE(sent.size() == (gives ? 4 : 2));
        for (const auto& e : sent) {
            CHECK(RestingControllers::atRest(e.midi));
            CHECK((e.noteId == kPlayersController) == !gives);
        }
    }
}
