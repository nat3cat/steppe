// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <numbers>
#include <span>
#include <string_view>
#include <vector>

#include "Check.h"
#include "core/Catalog.h"
#include "core/Engine.h"

namespace {

using namespace supple;
using Expression = NoteExpression::Type;
using Events = std::vector<EngineEvent>;

constexpr int rate = 48000;

EngineEvent key(uint32_t when, int16_t pitch, int id, bool down) {
    EngineEvent e;
    e.type = EngineEvent::Type::Note;
    e.time = when;
    e.note = {down ? NoteEvent::Type::On : NoteEvent::Type::Off, pitch, 0, 0, id, 0.58};
    return e;
}

EngineEvent midi(uint32_t when, MidiMessage message) {
    EngineEvent e;
    e.type = EngineEvent::Type::Midi;
    e.time = when;
    e.midi = message;
    return e;
}

EngineEvent expression(uint32_t when, int id, Expression kind, double value) {
    EngineEvent e;
    e.type = EngineEvent::Type::Expression;
    e.time = when;
    e.address.noteId = id;
    e.expression = kind;
    e.value = value;
    return e;
}

EngineEvent setting(uint32_t when, std::string_view name, double value) {
    const auto definition = catalog().list().at(0);
    const auto& table = definition->params();
    EngineEvent e;
    e.time = when;
    for (size_t i = 0; i < table.count(); ++i) {
        if (table.at(i).name != name) continue;
        e.index = static_cast<int>(i);
        e.value = toHost(table.at(i), value);
        return e;
    }
    CHECK_MSG(false, "parameter %s not found", name.data());
    return e;
}

struct Source {
    std::span<const EngineEvent> pending;
    uint32_t start = 0;
    uint32_t end = 0;

    bool next(EngineEvent& e) {
        if (pending.empty() || pending.front().time >= end) return false;
        e = pending.front();
        e.time -= start;
        pending = pending.subspan(1);
        return true;
    }
};

struct Signal {
    std::array<std::vector<double>, 2> out;

    double energy(int first, int last, int ch = 0) const {
        double sum = 0;
        for (int i = first; i < last; ++i) {
            const double x = out[ch][i];
            sum += x * x;
        }
        return sum / (last - first);
    }

    double component(double hz, int first, int last) const {
        double a = 0;
        double b = 0;
        for (int i = first; i < last; ++i) {
            const double sample = 0.5 * (out[0][i] + out[1][i]);
            const double phase = 2.0 * std::numbers::pi * hz * i / rate;
            a += sample * std::cos(phase);
            b += sample * std::sin(phase);
        }
        return std::hypot(a, b) / (last - first);
    }

    double brilliance(int first, int last) const {
        double sum = 0;
        for (int i = first + 1; i < last; ++i) {
            const double d = out[0][i] - out[0][i - 1];
            sum += d * d;
        }
        return sum / ((last - first) * energy(first, last));
    }
};

Signal render(const Events& events, int block = 192, bool offline = false, bool ensemble = false,
              const FactoryPreset* preset = nullptr) {
    const auto definition = catalog().list().at(0);
    Engine engine(definition);
    const auto& table = definition->params();
    auto set = [&](std::string_view name, double value) {
        const auto e = setting(0, name, value);
        if (e.index >= 0) engine.store().set(e.index, e.value);
    };
    if (preset) {
        for (const auto& [id, value] : preset->values) {
            const int i = table.indexOf(id);
            CHECK(i >= 0);
            if (i >= 0) engine.store().set(i, toHost(table.at(i), value));
        }
        for (const auto& [id, text] : preset->texts) {
            const int i = definition->properties().indexOf(id);
            CHECK(i >= 0);
            if (i >= 0) CHECK(engine.setProperty(i, text));
        }
    } else {
        set("Instrument", ensemble ? 0 : 1);
        set("Players", ensemble ? 2 : 0);
        set("Room", 0);
        set("Attack", 46);
        set("Release", 78);
        set("Bend range", 12);
        if (!ensemble) {
            set("Vibrato", 0);
            set("Scatter", 0);
        }
    }
    engine.setOffline(offline);
    CHECK(engine.activate(rate, block, 0, 2));
    Signal result;
    constexpr int frames = 2 * rate;
    for (auto& output : result.out) output.resize(frames);
    Source source{events};
    for (int pos = 0; pos < frames; pos += block) {
        const int n = std::min(block, frames - pos);
        source.start = static_cast<uint32_t>(pos);
        source.end = static_cast<uint32_t>(pos + n);
        double* outputs[] = {result.out[0].data() + pos, result.out[1].data() + pos};
        engine.process<double>(nullptr, outputs, n, source);
    }
    CHECK(source.pending.empty());
    engine.deactivate();
    return result;
}

TEST(pressure_follows_the_key_and_pan_follows_the_note_id) {
    const auto played = render(
        {key(0, 69, 10, true), midi(16931, MidiMessage::make(0xA0, 0, 69, 127)),
         expression(32910, 10, Expression::Pan, 1.0), expression(48630, 11, Expression::Volume, 0),
         expression(65726, 10, Expression::Volume, 0)});
    CHECK(played.energy(23000, 32000) > 2.5 * played.energy(6900, 15900));
    CHECK(played.energy(55000, 63000, 1) > 2.0 * played.energy(55000, 63000, 0));
    CHECK(played.energy(55000, 63000, 1) > 1e-5);
    CHECK(played.energy(82000, 94000, 1) < 1e-10);
}

TEST(independent_tuning_and_volume_for_two_bows_on_the_same_key) {
    const auto played = render({key(0, 69, 42, true), key(273, 69, 43, true),
                                expression(287, 43, Expression::Tuning, 7),
                                expression(39265, 43, Expression::Volume, 0)});
    const double e5 = 440.0 * std::exp2(7.0 / 12.0);
    const double before = played.component(e5, 18000, 36000);
    CHECK(before > .0005);
    CHECK(played.component(e5, 64000, 82000) < .035 * before);
    CHECK(played.component(440, 64000, 82000) > .0005);
}

TEST(slide_expression_and_wrist_change_a_sounding_string) {
    const auto held = key(0, 69, 33, true);
    const auto plain = render({held});
    const auto played = render({held, expression(17773, 33, Expression::Brightness, 1),
                                expression(36204, 33, Expression::Brightness, 0),
                                expression(36204, 33, Expression::Expression, 1),
                                expression(59781, 33, Expression::Expression, 0),
                                expression(59781, 33, Expression::Vibrato, 1)});
    CHECK(played.brilliance(26200, 34100) > 1.5 * plain.brilliance(26200, 34100));
    CHECK(played.energy(44700, 58900) > 2 * plain.energy(44700, 58900));
    // With the wrist in motion some of the steady 440 Hz line moves to
    // sidebands. The window spans exactly two cycles of the offset.
    auto sidebands = [](const Signal& s) {
        return s.component(435, 72000, 91200) + s.component(445, 72000, 91200);
    };
    CHECK(sidebands(played) > 3 * sidebands(plain));
}

TEST(changing_stroke_between_keys_keeps_the_earlier_bow_sounding) {
    const Events changes = {key(0, 69, 1, true),         setting(19207, "Stroke", 1),
                            key(19209, 76, 2, true),     key(29616, 76, 2, false),
                            setting(36603, "Stroke", 2), key(36603, 72, 3, true),
                            key(36671, 72, 3, false),    key(67589, 69, 1, false)};
    const auto fine = render(changes, 1);
    const auto coarse = render(changes, 4096, true);
    CHECK(fine.out == coarse.out);
    CHECK(fine.component(440, 52000, 66000) > .001);
    CHECK(fine.component(440 * std::exp2(7.0 / 12), 20200, 26000) > .001);
    CHECK(fine.component(440 * std::exp2(3.0 / 12), 37500, 41000) > .001);
    CHECK(fine.energy(89800, 95000) < 1e-10);
}

TEST(legato_returns_to_the_earlier_key_and_restarts_after_a_gap) {
    const auto played =
        render({setting(0, "Legato", 1), key(0, 69, 12, true), key(15689, 72, 13, true),
                key(35830, 72, 13, false), key(51239, 69, 12, false), key(52341, 76, 14, true),
                key(79000, 76, 14, false)});
    const double c = 440 * std::exp2(3.0 / 12);
    const double e = 440 * std::exp2(7.0 / 12);
    CHECK(played.component(c, 22100, 32500) > .001);
    CHECK(played.component(440, 41100, 50300) > .001);
    CHECK(played.component(e, 67000, 78000) > .001);
    CHECK(played.energy(94000, 95500) < 1e-8);
}

TEST(pedal_holds_a_bent_note_with_an_additional_tuning_expression) {
    const auto played =
        render({key(0, 69, 30, true), midi(11388, MidiMessage::cc(0, 64, 127)),
                midi(17452, MidiMessage::bend(0, .5)), expression(32871, 30, Expression::Tuning, 1),
                key(39161, 69, 30, false), midi(64936, MidiMessage::cc(0, 64, 0))});
    const double dSharp5 = 440 * std::exp2(6.0 / 12.0);
    const double e5 = 440 * std::exp2(7.0 / 12.0);
    CHECK(played.component(440, 7000, 16000) > .0005);
    CHECK(played.component(dSharp5, 22100, 31600) > 5 * played.component(440, 22100, 31600));
    CHECK(played.component(e5, 45000, 61000) > 5 * played.component(dSharp5, 45000, 61000));
    CHECK(played.energy(45000, 61000) > 1e-5);
    CHECK(played.energy(87000, 95000) < 1e-10);
}

TEST(stolen_and_released_sections_repeat_across_unrelated_blocks) {
    Events crowd;
    for (int n = 0; n < 28; ++n) {
        const auto at = static_cast<uint32_t>(1077 * n + 31);
        const auto pitch = static_cast<int16_t>(32 + (n * 7) % 51);
        crowd.push_back(key(at, pitch, n, true));
        crowd.push_back(expression(at + 281, n, Expression::Brightness, .63));
        crowd.push_back(expression(at + 622, n, Expression::Vibrato, .4));
    }
    crowd.push_back(midi(32817, MidiMessage::bend(0, .22)));
    for (int n = 0; n < 28; ++n) {
        const auto pitch = static_cast<int16_t>(32 + (n * 7) % 51);
        crowd.push_back(key(static_cast<uint32_t>(38925 + 658 * n), pitch, n, false));
    }
    const auto live = render(crowd, 113, false, true);
    const auto bounce = render(crowd, 512, true, true);
    CHECK(live.out == bounce.out);
    CHECK(live.energy(24500, 39000) > 1e-4);
    CHECK(live.energy(87500, 95000) < 1e-10);
    for (const auto& channel : live.out)
        CHECK(
            std::all_of(channel.begin(), channel.end(), [](double x) { return std::abs(x) < 1; }));
}

TEST(factory_players_respond_to_the_conductor) {
    const auto definition = catalog().list().at(0);
    bool wheel = false;
    bool pedal = false;
    for (const auto& preset : definition->presets()) {
        const Events events = {key(0, 55, 14, true), midi(26791, MidiMessage::cc(0, 1, 127)),
                               midi(44197, MidiMessage::cc(0, 11, 127)),
                               midi(57408, MidiMessage::make(0xD0, 0, 127)),
                               key(65620, 55, 14, false)};
        const auto played = render(events, 241, false, false, &preset);
        CHECK_MSG(played.energy(0, 66000) > 1e-7, "%s does not speak", preset.name.c_str());
        for (const auto& channel : played.out)
            CHECK_MSG(std::all_of(channel.begin(), channel.end(),
                                  [](double x) { return std::abs(x) < 1; }),
                      "%s clips", preset.name.c_str());
        if (preset.name == "Conduct with wheel") {
            wheel = true;
            CHECK(played.energy(34300, 43000) > 10 * played.energy(16000, 24700));
        }
        if (preset.name == "Flautando") {
            pedal = true;
            CHECK(played.energy(50700, 56900) > 4 * played.energy(36200, 42400));
        }
    }
    CHECK(wheel && pedal);
}

TEST(rapid_string_crossings_can_interrupt_another_ring) {
    const auto definition = catalog().list().at(0);
    const auto& patches = definition->presets();
    const auto solo = std::find_if(patches.begin(), patches.end(),
                                   [](const auto& p) { return p.name == "Concertmaster"; });
    CHECK(solo != patches.end());
    if (solo == patches.end()) return;
    Events phrase;
    int16_t previous = 55;
    phrase.push_back(key(0, previous, 0, true));
    uint32_t frame = 15176;
    for (int n = 1; n <= 20; ++n) {
        const int16_t next = n % 2 == 0 ? 56 : 77;
        phrase.push_back(key(frame, next, n, true));
        phrase.push_back(key(frame + 5, previous, n - 1, false));
        previous = next;
        frame += n % 3 == 0 ? 29 : 1581;
    }
    phrase.push_back(key(frame + 19103, previous, 20, false));
    const auto shortBlocks = render(phrase, 61, false, false, &*solo);
    const auto longBlocks = render(phrase, 521, true, false, &*solo);
    CHECK(shortBlocks.out == longBlocks.out);
    CHECK(shortBlocks.energy(13200, 31591) > 1e-5);
    CHECK(shortBlocks.energy(44000, 53200) > 1e-5);
}

}  // namespace

SUPPLE_TEST_MAIN
