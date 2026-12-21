// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
#include <doctest/doctest.h>

#include "module_harness.h"
#include "signals.h"
#include "stock_lookup.h"

using namespace supple::rack::test;

TEST_CASE("Painted Paths latches a note at the clock edge and keeps tint moving through rests") {
    ModuleHarness h(stock("paths"));
    h.set("length", 3);
    h.set("cv_length", 2);
    h.set("transpose", -12);
    h.input("clock", 1, clockOf(200));
    h.input("root", 2, [](int c, std::int64_t n) { return c + (n % 200 == 0 ? 0.25 : 0.0); });
    h.modulate("note_2", 2, [](int c, std::int64_t) { return c; }, 2.0);
    h.run(1250);
    CHECK(rises(h.output("gate")) == std::vector<std::int64_t>{0, 200, 600, 800, 1200});
    CHECK(rises(h.output("start")) == std::vector<std::int64_t>{0, 600, 1200});
    CHECK(h.output("start")[47] == 1);
    CHECK(h.output("start")[48] == 0);
    CHECK(h.output("gate")[99] == 1);
    CHECK(h.output("gate")[100] == 0);
    CHECK(h.output("pitch")[1] == -0.75);
    CHECK(h.output("pitch", 1)[200] == 1.0);
    CHECK(h.output("pitch")[400] == h.output("pitch")[200]);
    CHECK(h.output("velocity")[0] == doctest::Approx(112.0 / 127));
    CHECK(h.output("velocity")[400] == 0);
    CHECK(h.output("cv")[400] == -0.5);
    CHECK(h.output("cv")[600] == -0.25);
    CHECK(h.output("position")[400] == 1);
}

TEST_CASE("Painted Paths picks within a wrapping window and rewinds both heads before a clock") {
    ModuleHarness h(stock("paths"), 8000);
    h.set("length", 4);
    h.set("first", 16);
    h.set("cv_length", 3);
    h.set("glide", 10);
    h.input("clock", 1, clockOf(200));
    h.input("reverse", 1, constant(1));
    h.input("reset", 1, pulseAt(400));
    h.run(600);
    CHECK(h.output("pitch")[0] == doctest::Approx(-2.0 / 12));
    CHECK(h.output("position")[200] == 1);
    CHECK(h.output("cv")[239] == doctest::Approx(0));
    CHECK(h.output("cv")[279] == 0.5);
    CHECK(h.output("cv")[400] == -0.5);
    CHECK(h.output("position")[400] == 0);
    h.input("address", 1, constant(0.6));
    h.run(400);
    CHECK(h.output("position")[600] == doctest::Approx(2.0 / 3));
    CHECK(h.output("pitch")[600] == doctest::Approx(7.0 / 12));
    CHECK(h.output("cv")[800] == doctest::Approx(0.5 - 0.75 / 80));
}

TEST_CASE("Painted Paths follows song eighths and falls silent at a stop") {
    ModuleHarness h(stock("paths"));
    h.startAt(73);
    h.run(100);
    song(h, 120);
    h.runSplit(12100, {13, 5, 77});
    h.transport({});
    h.run(512);
    CHECK(rises(h.output("gate")) == std::vector<std::int64_t>{100, 12100});
    CHECK(h.output("gate")[12200] == 0);
}

namespace {
class PathEdits final : public sd::EditorServices {
  public:
    ModuleHarness rack{stock("paths")};
    void touch(ss::PointerAction action, double x, double y, bool shift = false) {
        sd::Instance ui;
        ui.editor = this;
        sd::CurrentScope scope(&ui);
        ss::Pointer pointer;
        sd::Layout::set(pointer, action, x, y, 0, 0, 0, false, shift, false, false);
        stock("paths").pointer()(&ui, &rack.as<ss::Plugin>(), &pointer);
        CHECK(ui.status.outOfRange.load() == 0);
    }
    void editParam(int slot, Edit kind, double value) override {
        REQUIRE(kind == Edit::Value);
        rack.set(stock("paths").params().at(static_cast<std::size_t>(slot)).key, value);
    }
    char* text(int) override { return nullptr; }
    const char* paramText(int, double) override { return ""; }
    const char* paramName(int) override { return ""; }
    double paramNormalized(int, double) override { return 0; }
    void playNote(int, double, bool) override {}
};
}  // namespace

TEST_CASE("A quick stroke in Painted Paths fills the skipped steps and stays in its lane") {
    PathEdits face;
    using A = ss::PointerAction;
    face.touch(A::Press, 32, 157);
    face.touch(A::Drag, 176, 61);
    face.touch(A::Release, 176, 61);
    face.touch(A::Press, 128, 169);
    face.touch(A::Release, 128, 169);
    face.touch(A::Press, 80, 43, true);
    face.touch(A::Release, 80, 43);
    face.touch(A::Press, 80, 212);
    face.touch(A::Drag, 32, 400);
    face.touch(A::Release, 32, 400);
    face.rack.input("clock", 1, clockOf(200));
    face.rack.run(800);
    const auto& pitch = face.rack.output("pitch");
    CHECK(pitch[0] == -1);
    CHECK(pitch[200] == doctest::Approx(-4.0 / 12));
    CHECK(pitch[400] == doctest::Approx(4.0 / 12));
    CHECK(pitch[600] == 1);
    CHECK(face.rack.output("velocity")[400] == 1);
    CHECK(face.rack.output("cv")[0] == 1);
}

TEST_CASE("Painted Paths does not add a pickup after a locate or shift exact beats by one frame") {
    ModuleHarness h(stock("paths"), 8000);
    h.startAt(3);
    h.set("hit_3", 100);
    song(h, 125);
    h.runSplit(4500, {7, 32, 4});
    CHECK(rises(h.output("gate")) == std::vector<std::int64_t>{0, 1920, 3840});
    CHECK(h.output("gate")[3840] == 1);
    ModuleHarness located(stock("paths"), 8000);
    song(located, 125, 0.25);
    located.run(2000);
    CHECK(rises(located.output("gate")) == std::vector<std::int64_t>{960});
    CHECK(located.output("pitch")[960] == 0.0);
}
