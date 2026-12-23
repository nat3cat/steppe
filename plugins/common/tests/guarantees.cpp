// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio

// The same checks against each product's native catalog and processor.
#include <array>
#include <cmath>
#include <limits>
#include <memory>
#include <string_view>

#include "stock_engine.h"

namespace {
using supple::test::StockEngine;

bool rateControl(const supple::ParamDef& p) {
    if (std::string_view(p.name) == "Oversampling") return true;
    // The two analysis-only switches distinguish a sample peak from an
    // estimate between samples. They are subject to the same default.
    for (int i = 0; i < p.labelCount; ++i) {
        const std::string_view label(p.labels[i]);
        if (label == "4x ISP" || label == "4x intersample") return true;
    }
    return false;
}

TEST(new_instances_and_every_factory_sound_start_at_project_rate) {
    const auto definition = product::makeCatalog()->list().front();
    const auto& params = definition->params();
    for (size_t i = 0; i < params.count(); ++i) {
        const auto& p = params.at(i);
        if (!rateControl(p)) continue;
        CHECK_MSG(p.def == 0.0, "%s defaults to %.1f", p.name, p.def);
        CHECK(p.labelCount > 0 && (std::string_view(p.labels[0]) == "Off" ||
                                   std::string_view(p.labels[0]) == "Sample"));
        for (const auto& preset : definition->presets())
            for (const auto& [id, value] : preset.values)
                if (id == p.id)
                    CHECK_MSG(value == 0.0, "%s sets %s to %.1f", preset.name.c_str(), p.name,
                              value);
    }
}

TEST(factory_sounds_only_refer_to_files_in_the_product) {
    const auto definition = product::makeCatalog()->list().front();
    const auto& props = definition->properties();
    for (size_t i = 0; i < props.count(); ++i) {
        const auto& p = props.at(i);
        if (!p.isFile()) continue;
        auto check = [&](std::string_view path) {
            if (path.empty()) return;
            CHECK_MSG(supple::files::factoryFile(path), "%s needs %.*s", p.name,
                      static_cast<int>(path.size()), path.data());
        };
        check(p.def);
        for (const auto& preset : definition->presets())
            for (const auto& [id, path] : preset.texts)
                if (id == p.id) check(path);
    }
}

// Use an odd block length and follow the bad frames through a second
// of possible history. The framework can mute a damaged block and reset
// the processor as a last resort. That would mask failure in a peak check.
constexpr int kBlock = 257;
using Block = std::array<std::array<double, kBlock>, 2>;

void exercise(StockEngine& e) {
    const auto& name = e.definition()->info().name;
    if (name == "Estuary") {
        e.set("Sync", 0);
        e.set("Time", 120);
    } else if (name == "Rill") {
        e.set("Precision", 1);
        e.set("Skew", 4.5);
    } else if (name == "Undertow")
        e.set("Source", 1);
    else if (name == "Ibis")
        e.set("Key", 1);
    else if (name == "Scree")
        e.set("Mode", 2);
    else if (name == "Cirrus") {
        const auto& presets = e.definition()->presets();
        if (presets.size() < 2) {
            CHECK_MSG(false, "expected an active EQ preset");
            return;
        }
        const auto& preset = presets[1];
        const auto& table = e.definition()->params();
        for (const auto& [id, value] : preset.values) {
            const int index = table.indexOf(id);
            CHECK(index >= 0);
            if (index >= 0) e.store().set(index, supple::toHost(table.at(index), value));
        }
    }
}

void process(StockEngine& e, const Block& in, const Block& key, Block& out) {
    const double* main[] = {in[0].data(), in[1].data()};
    const double* external[] = {key[0].data(), key[1].data()};
    double* result[] = {out[0].data(), out[1].data()};
    const supple::AudioBuses<double> io{
        .in = main,
        .out = result,
        .sidechain = e.definition()->info().sidechain ? external : nullptr};
    supple::NoEvents events;
    e.process(io, kBlock, events);
}

TEST(bad_frames_on_main_and_key_behave_exactly_like_zero_including_the_tail) {
    const auto definition = product::makeCatalog()->list().front();
    if (!definition->info().audioInput()) return;
    for (int width : {1, 2}) {
        auto clean = std::make_unique<StockEngine>();
        auto dirty = std::make_unique<StockEngine>();
        for (auto* e : {clean.get(), dirty.get()}) {
            exercise(*e);
            CHECK(e->activate(48000, kBlock, width, width));
        }
        bool identical = true;
        for (int n = 0; n < 192; ++n) {
            Block input{}, side{}, expected{}, actual{};
            if (n < 14) {
                for (int c = 0; c < width; ++c)
                    for (int i = 0; i < kBlock; ++i) {
                        input[c][i] = 0.37 * std::sin((i + n * kBlock) * (0.07 + 0.042 * c));
                        side[c][i] = 0.54 * std::cos((i + n * kBlock) * (0.03 + 0.031 * c));
                    }
            }
            Block raw = input, key = side;
            if (n == 3 || n == 9) {
                auto& good = n == 3 ? input : side;
                auto& bad = n == 3 ? raw : key;
                for (int c = 0; c < width; ++c) {
                    good[c][c] = good[c][163] = good[c][kBlock - 1] = 0.0;
                    bad[c][c] = std::numeric_limits<double>::quiet_NaN();
                    bad[c][163] = std::numeric_limits<double>::infinity();
                    bad[c][kBlock - 1] = -std::numeric_limits<double>::infinity();
                }
            }
            process(*clean, input, side, expected);
            process(*dirty, raw, key, actual);
            identical &= actual == expected;
            for (size_t i : definition->params().outputs())
                identical &= clean->store().get(i) == dirty->store().get(i);
        }
        CHECK_MSG(identical, "audio or meter history differs at width %d", width);
        CHECK(clean->safetyResets() == 0);
        CHECK(dirty->safetyResets() == 0);
        clean->deactivate();
        dirty->deactivate();
    }
}

TEST(neutral_paths_keep_even_the_quiet_channel_at_double_precision) {
    const auto definition = product::makeCatalog()->list().front();
    const auto& name = definition->info().name;
    if (name != "Rill" && name != "Meridian" && name != "Cirrus") return;
    for (int width : {1, 2}) {
        auto engine = std::make_unique<StockEngine>();
        CHECK(engine->activate(44100, kBlock, width, width));
        CHECK(engine->latency() == 0);
        Block input{}, output{};
        for (int n = 0; n < 8; ++n) {
            for (int i = 0; i < kBlock; ++i) {
                input[0][i] = std::sin(0.11 * (i + n * kBlock));
                if (width == 2) input[1][i] = 1e-18 * std::cos(0.07 * (i + n * kBlock));
            }
            process(*engine, input, input, output);
            CHECK(output == input);
        }
        engine->deactivate();
    }
}
}  // namespace
