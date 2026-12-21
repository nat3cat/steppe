// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
#include <doctest/doctest.h>

#include "module_harness.h"
#include "signals.h"
#include "stock_lookup.h"
#include "supple/rack/module_type.h"

using namespace supple::rack::test;

TEST_CASE("Wave Sketch morphs continuously and removes each drawing's DC") {
    ModuleHarness h(stock("table"));
    h.input("pitch", 1, constant(octaveOf(250)));
    h.set("morph", 0);
    h.modulate(
        "morph", 2,
        [](int c, std::int64_t n) { return c == 0 ? 0.0 : static_cast<double>(n % 192) / 191.0; },
        100);
    h.run(1920);
    CHECK((h.output("out", 0) == h.output("a")));
    CHECK(std::abs(mean(h.output("b"))) < 1e-10);
    double error = 0.0;
    for (std::size_t n = 0; n < 1920; ++n) {
        const double t = static_cast<double>(n % 192) / 191.0;
        error = std::max(error, std::abs(h.output("out", 1)[n] -
                                         std::lerp(h.output("a")[n], h.output("b")[n], t)));
    }
    CHECK(error < 1e-12);
    CHECK(amplitudeAt(h.output("a"), 250, 48000) > 0.70);
    CHECK(amplitudeAt(h.output("b"), 1250, 48000) > 0.08);
}

TEST_CASE("Wave Sketch interpolates a custom wave, sharpens its edges and turns B independently") {
    ModuleHarness h(stock("table"));
    for (int j = 1; j <= 16; ++j) {
        const double height = j <= 8 ? 100.0 : -100.0;
        h.set("a_" + std::to_string(j), height);
        h.set("b_" + std::to_string(j), height);
    }
    h.set("morph", 50);
    h.set("twist", 180);
    h.set("edge", 0);
    h.input("phase", 1, [](int, std::int64_t n) { return static_cast<double>(n % 240) / 240; });
    h.modulate("edge", 2, [](int c, std::int64_t) { return c * 1.0; }, 100);
    h.run(4800);
    CHECK(peak(h.output("out")) < 1e-12);
    CHECK(peak(h.output("out", 1)) < 1e-12);
    CHECK(amplitudeAt(h.output("a", 1), 2200, 48000) >
          10 * amplitudeAt(h.output("a"), 2200, 48000));
    CHECK(peak(h.output("a", 1)) > 0.8);
}

TEST_CASE("Wave Sketch tapers its upper harmonics instead of folding them into the bass") {
    constexpr int cycles = 71, n = 1024;
    ModuleHarness h(stock("table"));
    h.input("pitch", 1, constant(octaveOf(48000.0 * cycles / n)));
    h.set("edge", 100);
    h.run(n);
    CHECK(rms(h.output("b")) > 0.25);
    CHECK(inharmonicDb(h.output("b"), cycles) < -110);
}

TEST_CASE("Wave Sketch limits B independently when Twist sweeps several octaves faster than A") {
    constexpr int cycles = 71, n = 1024;
    ModuleHarness h(stock("table"));
    h.input("pitch", 1, constant(octaveOf(48000.0 * 3 / n)));
    h.set("edge", 100);
    h.modulate(
        "twist", 1,
        [](int, std::int64_t i) {
            return 2.0 * static_cast<double>(i * (cycles - 3) % n) / n - 1.0;
        },
        180);
    h.run(2 * n);
    const auto a = slice(h.output("a"), n);
    const auto b = slice(h.output("b"), n);
    CHECK(amplitudeAt(a, 48000.0 * 45 / n, 48000) > 0.03);
    CHECK(rms(b) > 0.25);
    CHECK(inharmonicDb(b, cycles) < -100);
}

namespace {
struct DrawingEdits final : sd::EditorServices {
    struct Change {
        int slot;
        Edit kind;
        double value;
    };
    std::vector<Change> changes;
    char* text(int) override { return nullptr; }
    const char* paramText(int, double) override { return ""; }
    const char* paramName(int) override { return ""; }
    double paramNormalized(int, double value) override { return value; }
    void editParam(int slot, Edit kind, double value) override {
        changes.push_back({slot, kind, value});
    }
    void playNote(int, double, bool) override {}
};
}  // namespace

TEST_CASE(
    "Wave Sketch draws across skipped points, captures one row and resets it on double-click") {
    const auto& code = stock("table");
    REQUIRE(code.pointer());
    const auto layout = supple::rack::layoutOf(code);
    REQUIRE(layout.custom);
    REQUIRE(layout.items.size() == code.params().size() + code.ports().size() + 2);
    DrawingEdits edits;
    sd::Instance record;
    record.editor = &edits;
    sd::CurrentScope scope(&record);
    auto destroy = [&](void* instance) { code.destroy(instance); };
    const std::unique_ptr<void, decltype(destroy)> self(code.create(), destroy);
    sd::Instance::bind(*reinterpret_cast<ss::Plugin*>(self.get()), &record);
    for (std::size_t j = 0; j < code.params().size(); ++j) {
        auto& knob = *reinterpret_cast<ss::Param*>(static_cast<unsigned char*>(self.get()) +
                                                   code.params()[j].offset);
        sd::ParamBinding::setSlot(knob, static_cast<int>(j));
    }
    using Action = ss::PointerAction;
    auto touch = [&](Action action, double x, double y, bool twice = false) {
        ss::Pointer p;
        sd::Layout::set(p, action, x, y, 0, 0, 0, twice, false, false, false);
        record.budget = 100000;
        code.pointer()(&record, self.get(), &p);
    };
    touch(Action::Press, 19, 41);
    touch(Action::Drag, 349, 196);
    touch(Action::Release, 349, 196);
    REQUIRE(edits.changes.size() == 16);
    for (int j = 0; j < 16; ++j) {
        const auto& change = edits.changes[j];
        CHECK(change.slot == j);
        CHECK(change.kind == DrawingEdits::Edit::Position);
        CHECK(change.value == doctest::Approx(1.0 - j / 15.0));
    }
    edits.changes.clear();
    touch(Action::Press, 129, 197, true);
    REQUIRE(edits.changes.size() == 16);
    for (int j = 0; j < 16; ++j) {
        CHECK(edits.changes[j].slot == 16 + j);
        CHECK(edits.changes[j].kind == DrawingEdits::Edit::Default);
    }
}
