// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
#include <doctest/doctest.h>

#include <cmath>

#include "module_harness.h"
#include "signals.h"
#include "stock_lookup.h"

using namespace supple::rack::test;

namespace {
// A pointer edit reaches the next rack block as a new knob target.
class PadEditor final : public sd::EditorServices {
  public:
    explicit PadEditor(ModuleHarness& h) : h_(h) {}
    char* text(int) override { return nullptr; }
    const char* paramText(int, double) override { return ""; }
    const char* paramName(int) override { return ""; }
    double paramNormalized(int, double value) override { return value; }
    void playNote(int, double, bool) override {}
    void editParam(int slot, Edit kind, double value) override {
        const auto& model = stock("vectorpad").params().at(static_cast<std::size_t>(slot));
        h_.set(model.key,
               kind == Edit::Position ? model.min + value * (model.max - model.min) : value);
    }

    void send(ss::PointerAction action, double x, double y) {
        sd::Instance instance;
        instance.editor = this;
        ss::Pointer event;
        sd::Layout::set(event, action, x, y, 0, 0, 0, false, false, false, false);
        sd::CurrentScope scope(&instance);
        stock("vectorpad").pointer()(&instance, &h_.as<ss::Module>(), &event);
        h_.run(32);
    }

  private:
    ModuleHarness& h_;
};
}  // namespace

TEST_CASE(
    "vectorpad: dragging out of bounds clamps to the far corner and releases the touch gate") {
    REQUIRE(stock("vectorpad").pointer() != nullptr);
    ModuleHarness h(stock("vectorpad"));
    h.set("glide", 0);
    PadEditor ui(h);
    ui.send(ss::PointerAction::Press, 28, 52);
    ui.send(ss::PointerAction::Drag, 118, 142);
    ui.send(ss::PointerAction::Drag, 260, 282);
    ui.send(ss::PointerAction::Release, 260, 282);
    CHECK(h.output("gate")[0] == 1);
    CHECK(h.output("a")[0] == 1);
    CHECK(h.output("x")[0] == -1);
    CHECK(h.output("y")[0] == 1);
    CHECK(h.output("radius")[32] == 0);
    CHECK(h.output("d")[32] == 0.25);
    CHECK(h.output("c")[64] == 1);
    CHECK(h.output("radius")[64] == 1);
    CHECK(h.output("gate")[96] == 0);
    CHECK(h.output("c")[96] == 1);
}

TEST_CASE("vectorpad: corner gains sum to unity as one channel springs home") {
    ModuleHarness h(stock("vectorpad"));
    h.set("spring", 1);
    h.set("glide", 10);
    h.set("across", 80);
    h.set("up", -40);
    h.input("press", 2, [](int c, std::int64_t i) { return c == 1 || i == 0 ? 1.0 : 0.0; });
    h.run(500);
    CHECK(h.output("x")[480] == doctest::Approx(0.8 * std::exp(-1.0)));
    CHECK(h.output("y", 1)[480] == doctest::Approx(-0.4));
    CHECK(h.output("gate", 1)[480] == 1);
    for (std::size_t i = 0; i < 500; ++i)
        REQUIRE(h.output("a")[i] + h.output("b")[i] + h.output("c")[i] + h.output("d")[i] ==
                doctest::Approx(1.0));
}
