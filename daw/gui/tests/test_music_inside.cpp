// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// Inside a note: measuring a strike and listening along its signal path.
#include "music_studio.h"

namespace {
using namespace supple;
using namespace supple::gui::test;

TEST_CASE("music editor: inside a played note the ear can follow it back to the filter") {
    Studio f(true);
    if (!f.music) return;
    f.create();
    const auto version = f.app->head().version;
    const std::string source = R"(local open=knob("Open",.64,0,1)
local bow=saw(pitch) * .5
local air=highpass(noise(), 3800) * .13
local reed=lowpass(bow+air, 350+open*1400)
local v=instrument("Reed",tanh(reed*2.4)*attack(.014)*decay(.2))
play(v,0,"C3",1)
play(v,2,"C5",1.5))";
    f.type(source);
    f.frame();
    auto job = f.music->jobId();
    REQUIRE_FALSE(job.empty());
    f.settle();
    CHECK_FALSE(f.dispatcher->jobs().status(job));
    REQUIRE(f.node("music.inside").visible);
    const auto b = f.node("music.phrase").bounds();
    const ui::Point p{b.x + b.w * .6f, b.y + 28};
    CHECK(f.node("music.phrase").hintAt(p).name.find("Right-click") != std::string::npos);
    f.r().pointer({.type = ui::PointerEvent::Type::Down, .pos = p, .button = 3});
    f.r().pointer({.type = ui::PointerEvent::Type::Up, .pos = p, .button = 3});
    job = f.music->jobId();
    REQUIRE_FALSE(job.empty());
    f.settle();
    CHECK_FALSE(f.dispatcher->jobs().status(job));
    CHECK_FALSE(f.app->audition().status().playing);
    REQUIRE(f.node("music.trace").visible);
    CHECK_FALSE(f.code().visible);
    CHECK(f.text("music.trace.title").find("C5") != std::string::npos);
    CHECK(f.text("music.trace.title").find("Beat 2") != std::string::npos);
    CHECK(f.r().focused() == &f.node("music.trace.rows"));
    REQUIRE(f.text("music.trace.rows").find("High-pass") != std::string::npos);
    gui::test::snapshot(f.r(), "music-inside.png");
    f.r().key(SDLK_SPACE, 0);
    job = f.music->jobId();
    f.settle();
    CHECK_FALSE(f.dispatcher->jobs().status(job));
    CHECK(f.app->audition().status().playing);
    CHECK(f.node("music.status").hint.name.find("Tap") != std::string::npos);
    CHECK(f.app->audition().status().seconds == doctest::Approx(.75));
    f.manualBackend->run(40);
    f.app->tick();
    f.frame();
    gui::test::snapshot(f.r(), "music-tap.png");
    f.r().key(SDLK_B, 0);
    f.settle();
    CHECK(f.node("music.status").hint.name.find("Without") != std::string::npos);
    f.r().key(SDLK_D, 0);
    f.settle();
    CHECK(f.node("music.status").hint.name.starts_with("Dry note"));
    f.r().key(SDLK_RETURN, 0);
    f.frame();
    CHECK(f.code().visible);
    CHECK(f.r().focused() == &f.code());
    CHECK(f.code().caretLineColumn().first == 3);
    CHECK(f.app->head().version == version);
    CHECK(f.code().text() == source);
    CHECK(f.app->head().items.empty());
}

TEST_CASE("music editor: inside a key, mute only one contribution and keep the dry voice") {
    Studio f(true, true);
    if (!f.music) return;
    f.create();
    f.type(R"(local body = sine(pitch)*decay(.11)
local edge = .3*sine(pitch*2.4)*decay(.032)
local v = instrument("Cup", body + edge))");
    f.settle();
    f.click("music.inside");
    f.settle();
    REQUIRE(f.node("music.trace").visible);
    CHECK(f.text("music.trace.title").find("C4") != std::string::npos);
    f.r().key(SDLK_END, 0);
    f.frame();
    CHECK(f.text("music.trace.rows").starts_with("Sum"));
    REQUIRE(f.node("music.trace.without").visible);
    CHECK(f.text("music.trace.without") == "Mute A");
    CHECK(f.text("music.trace.second") == "Mute B");
    gui::test::snapshot(f.r(), "music-inside-light.png");
    f.click("music.trace.second");
    f.settle();
    auto a = f.app->audition().status().path;
    REQUIRE_FALSE(a.empty());
    f.click("music.trace.without");
    f.settle();
    const auto b = f.app->audition().status().path;
    REQUIRE_FALSE(b.empty());
    CHECK(a != b);
    f.r().focus(&f.node("music.keys"));
    f.r().key(SDLK_RIGHT, 0);
    f.settle();
    CHECK(f.text("music.trace.title").find("C#4") != std::string::npos);
    CHECK(f.app->audition().status().path != b);
    f.click("music.trace.detail");
    f.settle();
    CHECK(f.text("music.trace.detail") == "Sound path");
    f.r().focus(&f.node("music.trace.rows"));
    f.r().key(SDLK_HOME, 0);
    f.frame();
    CHECK_FALSE(f.node("music.trace.tap").enabled);
    const auto before = f.app->audition().status().path;
    f.r().key(SDLK_SPACE, 0);
    f.settle();
    CHECK(f.app->audition().status().path == before);
    f.r().key(SDLK_ESCAPE, 0);
    f.frame();
    CHECK(f.code().visible);
    CHECK_FALSE(f.node("music.trace").visible);
}

TEST_CASE("music editor: inside follows control changes and gives up a superseded result") {
    Studio f(true);
    if (!f.music) return;
    f.create();
    f.type(R"(local n=control('Root',36,36,60)
local v=instrument('Tile',sine(by_key({[math.floor(n)]=330})) * oneshot(.28)))");
    f.settle();
    f.click("music.inside");
    f.settle();
    REQUIRE(f.text("music.trace.title").find("C2") != std::string::npos);
    f.fill("music.ctrl.1.value", "60");
    f.r().key(SDLK_RETURN, 0);
    f.settle();
    CHECK(f.text("music.trace.title").find("C4") != std::string::npos);
    f.click("music.vary");
    f.settle();
    CHECK(f.app->audition().status().playing);
    CHECK(f.node("music.status").hint.name.find("C4") != std::string::npos);
    f.click("music.trace.detail");
    const auto old = f.music->jobId();
    REQUIRE_FALSE(old.empty());
    f.click("music.inside");
    CHECK_FALSE(f.dispatcher->jobs().status(old));
    f.settle();
    CHECK(f.code().visible);
    CHECK_FALSE(f.node("music.trace").visible);
    f.click("music.inside");
    auto abandoned = f.music->jobId();
    REQUIRE_FALSE(abandoned.empty());
    f.panel->close();
    CHECK_FALSE(f.dispatcher->jobs().status(abandoned));
    CHECK(f.music->jobId().empty());
    CHECK_FALSE(f.music->draftKey().empty());
    CHECK(f.app->head().items.empty());
}

TEST_CASE("music editor: inside has pages and works without a playback device") {
    Studio f;
    if (!f.music) return;
    f.create();
    f.type(R"(local n=control('Partials',60,1,64)
local s=sine(110)
for i=2,n do s=s+sine(110*i)/i end
emit(s,0,.5))");
    f.settle();
    f.click("music.inside");
    f.settle();
    CHECK(f.node("music.trace.next").visible);
    CHECK_FALSE(f.node("music.trace.prev").enabled);
    f.click("music.trace.next");
    f.settle();
    CHECK(f.node("music.trace.prev").enabled);
    CHECK(f.text("music.trace.count").starts_with("65"));
    f.fill("music.ctrl.1.value", "2");
    f.r().focus(&f.node("music.trace.rows"));
    f.settle();
    CHECK_FALSE(f.node("music.trace.next").visible);
    f.r().key(SDLK_END, 0);
    f.frame();
    CHECK(f.text("music.trace.info").find("L3") != std::string::npos);
    f.click("music.trace.tap");
    f.settle();
    CHECK(f.text("music.status").find("engine") != std::string::npos);
    CHECK(f.node("music.trace.line").enabled);
    f.click("music.trace.line");
    f.frame();
    CHECK(f.code().caretLineColumn().first == 3);
    CHECK(f.code().visible);
}

TEST_CASE("music editor: MIDI and readings have no misleading path through the reference voice") {
    Studio f;
    if (!f.music) return;
    f.create();
    for (const auto& text : {"note(0,60,1)", "report('v',3)"}) {
        f.type(text);
        f.settle();
        CHECK_FALSE(f.node("music.inside").visible);
        CHECK_FALSE(f.node("music.trace").visible);
        CHECK(f.code().visible);
    }
}

TEST_CASE("music editor: inside shortcuts stay local through a measurement, a write and undo") {
    Studio f(true);
    if (!f.music) return;
    f.create();
    f.type(R"(local v=lowpass(saw(pitch),knob("Tone",820,500,1100))
play(v,0,48,.5)
play(v,2,72,1))");
    f.settle();
    int leaked = 0;
    f.panel->onUnhandledKey = [&](const auto&, auto&) {
        ++leaked;
        return true;
    };
    f.click("music.inside");
    REQUIRE_FALSE(f.music->jobId().empty());
    for (auto key : {SDLK_SPACE, SDLK_HOME, SDLK_END, SDLK_D, SDLK_B, SDLK_A, SDLK_RETURN})
        f.r().key(key);
    CHECK(leaked == 0);
    f.settle();
    REQUIRE(f.text("music.trace.title").find("C3") != std::string::npos);
    f.click("music.trace.tap");
    f.settle();
    f.r().key(SDLK_D);
    f.settle();
    CHECK(f.node("music.status").hint.name.starts_with("Dry note"));
    f.r().key(SDLK_SPACE);
    f.settle();
    CHECK(f.node("music.status").hint.name.starts_with("Tap"));
    f.click("music.write");
    const auto b = f.node("music.phrase").bounds();
    const ui::Point p{b.x + b.w * .6f, b.y + 28};
    auto select = [&] {
        f.r().pointer({.type = ui::PointerEvent::Type::Down, .pos = p, .button = 1});
        f.r().pointer({.type = ui::PointerEvent::Type::Up, .pos = p, .button = 1});
        f.settle();
    };
    select();
    f.click("music.trace.dry");
    f.settle();
    CHECK(f.text("music.trace.title").find("C3") != std::string::npos);
    CHECK(f.app->audition().status().seconds == doctest::Approx(.25));
    f.r().key(SDLK_HOME);
    f.r().key(SDLK_DOWN);
    f.frame();
    const auto before = f.text("music.trace.line");
    select();
    REQUIRE(f.text("music.trace.title").find("C5") != std::string::npos);
    CHECK(f.text("music.trace.line") == before);
    f.r().focus(&f.node("music.ctrl.1"));
    f.r().key(SDLK_RIGHT);
    f.settle();
    f.r().key(SDLK_Z, ui::kCtrl);
    f.settle();
    REQUIRE(f.node("music.trace").visible);
    CHECK(f.text("music.ctrl.1.value") == "820");
    f.click("music.trace.dry");
    f.settle();
    f.r().key(SDLK_ESCAPE);
    f.frame();
    CHECK(f.panel->isOpen());
    CHECK(f.code().visible);
    CHECK(leaked == 0);
}

TEST_CASE("music editor: hear what excited a resonator and read the strike at note-on") {
    Studio f(true);
    if (!f.music) return;
    f.create();
    f.type(R"(local bow = saw(pitch) * decay(.03)
local tap = velocity * decay(.006)
instrument("Wire", resonate(bow, pitch, 1.8, tap)))");
    f.settle();
    const auto version = f.app->head().version;
    f.click("music.inside");
    f.settle();
    f.r().key(SDLK_END, 0);
    f.frame();
    const auto row = f.text("music.trace.rows");
    INFO(row);
    REQUIRE(row.starts_with("Resonator"));
    CHECK(row.find("Ring 1.8 s") != std::string::npos);
    CHECK(row.find("Strike 1") != std::string::npos);
    gui::test::snapshot(f.r(), "music-inside-wire.png");
    f.r().key(SDLK_SPACE, 0);
    f.settle();
    const auto ring = f.app->audition().status().path;
    REQUIRE_FALSE(ring.empty());
    f.r().key(SDLK_B, 0);
    f.settle();
    auto drive = f.app->audition().status().path;
    CHECK_FALSE(drive.empty());
    CHECK(ring != drive);
    CHECK(f.app->head().version == version);
    CHECK(f.app->head().items.empty());
}

TEST_CASE("music editor: the note and its knob explain a limited turn") {
    Studio f(true);
    if (!f.music) return;
    f.create();
    f.type(R"(local open=knob("Open",.6,0,1)
local cutoff=knob("Cutoff",12000,50,20000)
local v=instrument("Horn",lowpass(sine(pitch)*open,cutoff))
play(v,0,"C3",1)
play(v,2,"C5",1.5,{turn={Open=.5,Cutoff=1200}}))");
    f.frame();
    f.settle();
    const auto b = f.node("music.phrase").bounds();
    const ui::Point p{b.x + b.w * .6f, b.y + 28};
    const auto caption = f.node("music.phrase").hintAt(p).name;
    CHECK(caption.find("Open +0.5 (at limit)") != std::string::npos);
    CHECK(caption.find("Cutoff +1200") != std::string::npos);
    f.r().pointer({.type = ui::PointerEvent::Type::Down, .pos = p, .button = 3});
    f.r().pointer({.type = ui::PointerEvent::Type::Up, .pos = p, .button = 3});
    f.settle();
    f.r().key(SDLK_HOME);
    for (int i = 0; i < 6 && !f.text("music.trace.rows").starts_with("Open"); ++i)
        f.r().key(SDLK_DOWN);
    const auto label = f.text("music.trace.rows");
    CHECK(label.find("0.6 + 0.5") != std::string::npos);
    CHECK(label.find("At limit") != std::string::npos);
    f.r().key(SDLK_DOWN);
    CHECK(f.text("music.trace.rows").find("12000 + 1200") != std::string::npos);
    gui::test::snapshot(f.r(), "music-inside-turn.png");
}

TEST_CASE(
    "music editor: a player can keep a setting while its default moves through it and reset it "
    "explicitly") {
    Studio f;
    if (!f.music) return;
    auto source = [](const std::string& start) {
        return "local v=knob('Air'," + start + ",0,1)\nemit(sine(440)*v,0,1)";
    };
    f.exec("music.write", Value::object({{"new_track", true},
                                         {"source", source(".4")},
                                         {"controls", Value::object({{"Air", .8}})}}));
    REQUIRE(f.music->open("it_1"));
    f.settle();
    CHECK(f.text("music.ctrl.1.value") == "0.8");
    f.type(source(".8"));
    f.settle();
    f.click("music.write");
    f.settle();
    auto score = f.exec("music.get", Value::object({{"item", "it_1"}}));
    REQUIRE(score["recipe"]["controls"].at(0).find("retained"));
    f.panel->close();
    REQUIRE(f.music->open("it_1"));
    f.settle();
    auto& slider = f.node("music.ctrl.1");
    REQUIRE(slider.hint.name.find("Kept") != std::string::npos);
    bool reset = false;
    SUBCASE("keep the adjustment") {}
    SUBCASE("double-click while the value coincides with the new default") {
        using Type = ui::PointerEvent::Type;
        const auto b = slider.bounds();
        const ui::Point p{b.x + b.w * .5f, b.y + b.h * .5f};
        f.r().pointer({.type = Type::Down, .pos = p, .button = 1, .clicks = 2});
        f.r().pointer({.type = Type::Up, .pos = p, .button = 1, .clicks = 2});
        f.settle();
        CHECK(f.node("music.ctrl.1").hint.name.find("Kept") == std::string::npos);
        reset = true;
    }
    f.type(source(".6"));
    f.settle();
    CHECK(f.text("music.ctrl.1.value") == (reset ? "0.6" : "0.8"));
}

// The music.trace component contract, ahead of the engine: an ordinary stage
// with op "component" whose `component` carries the C++ name, input names,
// state count, cost and canonical source. Synthetic results keep the panel's
// behaviour independent of the compiler.
namespace component_trace {
const std::string kPole =
    "struct OnePole : Processor {\n    double y = 0;\n    double process(double in, double "
    "amount) { y += amount * (in - y); return y; } // " +
    std::string(260, '~') + "\n};";
const std::string kFold =
    "struct Fold : Processor {\n    double process(double in) { return in "
    "> 1 ? 2 - in : in; }\n};";

std::string row(const std::string& id, const char* op, const char* label, int line, int step,
                bool sound, bool output, const std::string& extra) {
    return R"({"id":")" + id + R"(","op":")" + op + R"(","label":")" + label + R"(","line":)" +
           std::to_string(line) + R"(,"uses":1,"sound":)" + (sound ? "true" : "false") +
           R"(,"listen":)" + (sound ? "true" : "false") + R"(,"bypass":false,"output":)" +
           (output ? "true" : "false") +
           R"(,"stereo":false,"peak":0.5,"rms":0.25,"mean":0,"value":0.1,"step":)" +
           std::to_string(step) + R"(,"bins":[[-0.5,0.5,0],[-0.4,0.4,0.2]])" + extra + "}";
}
std::string source(int step, const char* op, const char* label, int line) {
    return R"({"step":)" + std::to_string(step) + R"(,"op":")" + op + R"(","label":")" + label +
           R"(","line":)" + std::to_string(line) + "}";
}
std::string component(const char* name, const char* inputs, int states, int cost,
                      const std::string& text) {
    return R"(,"component":{"name":")" + std::string(name) + R"(","inputs":)" + inputs +
           R"(,"states":)" + std::to_string(states) + R"(,"instructions":7,"cost":)" +
           std::to_string(cost) + R"(,"source":)" + json::writeCompact(Value(text)) + "}";
}
Value trace(const std::string& poleSource = kPole, const std::string& pole = "s2") {
    const auto feedsTo = [](const char* id, int step, const char* op, const char* label, int line,
                            const char* input) {
        return std::string(R"(,"feeds":[{"id":")") + id + R"(","step":)" + std::to_string(step) +
               R"(,"op":")" + op + R"(","label":")" + label + R"(","line":)" +
               std::to_string(line) + R"(,"input":")" + input + R"("}])";
    };
    std::vector<std::string> rows = {
        row("s1", "saw", "saw", 2, 1, true, false,
            feedsTo(pole.c_str(), 2, "component", "OnePole", 2, "in") +
                R"(,"inputs":[{"id":"p","name":"frequency","unit":"Hz","value":261.6,"source":)" +
                source(0, "pitch", "pitch", 2) + "}]"),
        row(pole, "component", "OnePole", 2, 2, true, false,
            feedsTo("s4", 4, "mul", "mul", 3, "input") +
                R"(,"inputs":[{"id":"s1","name":"in","value":0.1,"source":)" +
                source(1, "saw", "saw", 2) + R"(},{"id":"n1","name":"amount","value":0.15}])" +
                component("OnePole", R"(["in","amount"])", 1, 9, poleSource)),
        row("s3", "adsr", "adsr", 3, 3, false, false,
            feedsTo("s4", 4, "mul", "mul", 3, "other") + R"(,"inputs":[])"),
        row("s4", "mul", "mul", 3, 4, true, true,
            R"(,"feeds":[],"inputs":[{"id":")" + pole +
                R"(","name":"input","value":0.1,"source":)" + source(2, "component", "OnePole", 2) +
                R"(},{"id":"s3","name":"other","value":0.7,"source":)" +
                source(3, "adsr", "adsr", 3) + "}]"),
        row("s5", "component", "Fold", 4, 5, true, false,
            R"(,"feeds":[],"inputs":[{"id":"s4","name":"in","value":0.07,"source":)" +
                source(4, "mul", "mul", 3) + "}]" + component("Fold", R"(["in"])", 0, 4, kFold)),
    };
    std::string text =
        R"({"instrument":"Lead","key":60,"seconds":0.5,"sample_rate":48000,"cursor":0,)"
        R"("frames":24000,"peak":0.5,"total":5,"first":1,"stages":[)";
    for (std::size_t i = 0; i < rows.size(); ++i) text += (i ? "," : "") + rows[i];
    text += R"json(],"lines":{"2":"local s = saw(pitch)"}})json";
    auto v = json::parse(text);
    INFO(text);
    REQUIRE(v);
    return *v;
}

struct Pane : gui::test::OffscreenWindow {
    std::unique_ptr<ui::Root> root;
    gui::MusicInside* inside = nullptr;
    std::vector<std::pair<gui::MusicInside::Listen, std::string>> heard;
    std::vector<int> lines;
    Pane(int width, int height) {
        if (!openWindow("inside", width, height)) return;
        root = std::make_unique<ui::Root>(*window, fonts, ui::Theme::dark());
        auto content = std::make_unique<ui::Node>("window");
        content->layout.dir = ui::Layout::Dir::Column;
        inside = &content->emplace<gui::MusicInside>();
        inside->visible = true;
        inside->onListen = [this](gui::MusicInside::Listen how, std::string at) {
            heard.emplace_back(how, std::move(at));
        };
        inside->onSource = [this](int line) { lines.push_back(line); };
        root->setContent(std::move(content));
        inside->display(trace());
        root->focus(inside->list());
        root->frame(false);
    }
    ui::Node& node(std::string_view id) {
        auto* n = root->find(id);
        INFO(id);
        REQUIRE(n);
        return *n;
    }
    std::string text(std::string_view id) { return node(id).valueText(); }
    ui::TextArea& code() {
        return dynamic_cast<ui::TextArea&>(node("music.trace.component.source"));
    }
    void key(int k, unsigned mods = 0) {
        root->key(k, mods);
        root->frame(false);
    }
    void reach(std::string_view name) {
        root->focus(&node("music.trace.rows"));
        key(SDLK_HOME);
        for (int i = 0; i < 8 && !text("music.trace.rows").starts_with(name); ++i) key(SDLK_DOWN);
        REQUIRE(text("music.trace.rows").starts_with(name));
    }
    // Every visible control in a row stays inside the window.
    void fits(std::string_view id) {
        const auto width = window->width();
        for (const auto& child : node(id).children())
            if (child->visible) {
                INFO(child->id());
                CHECK(child->bounds().right() <= width + .5f);
            }
    }
};
}  // namespace component_trace

TEST_CASE("music inside: a measurement missing a member fails instead of drawing") {
    component_trace::Pane f(1100, 620);
    if (!f.inside) return;
    auto broken = component_trace::trace();
    broken.asObject().erase("stages");
    f.inside->display(broken);
    f.root->frame(false);
    CHECK(f.text("music.trace.rows").starts_with("Unexpected measurement"));
    // A strike with neither an event nor a key has no pitch to draw against.
    auto unnamed = component_trace::trace();
    unnamed.asObject().erase("key");
    f.inside->display(unnamed);
    f.root->frame(false);
    CHECK(f.text("music.trace.rows") == "The measurement names no strike");
    f.inside->display(component_trace::trace());
    f.root->frame(false);
    CHECK(f.text("music.trace.rows").starts_with("Saw"));
}

TEST_CASE("music component: picking a C++ stage shows its contract and exact source") {
    component_trace::Pane f(1100, 620);
    if (!f.inside) return;
    CHECK(f.text("music.trace.rows").starts_with("Saw"));
    CHECK_FALSE(f.node("music.trace.source").visible);
    f.reach("OnePole");
    const auto info = f.text("music.trace.info");
    CHECK(info.find("C++    ·    1 state    ·    7 instructions    ·    Cost 9") !=
          std::string::npos);
    REQUIRE(f.node("music.trace.source").visible);
    CHECK(f.node("music.trace.source").enabled);
    CHECK(f.text("music.trace.source") == "C++ source");
    f.key(SDLK_C);
    REQUIRE(f.inside->readingSource());
    CHECK_FALSE(f.node("music.trace.rows").visible);
    CHECK(f.root->focused() == &f.code());
    CHECK(f.inside->list() == &f.code());
    CHECK(f.code().readOnly);
    CHECK(f.code().text() == component_trace::kPole);
    CHECK(f.code().lineCount() == 4);
    CHECK(f.text("music.trace.component.title") ==
          "OnePole    ·    C++ component    ·    Called on line 2");
    CHECK(f.text("music.trace.component.stats") == "1 state    ·    7 instructions    ·    Cost 9");
    CHECK(f.text("music.trace.component.inputs") == "in  0.1  ← Saw L2    ·    amount  0.15");
    CHECK(f.text("music.trace.source") == "Signals");
    CHECK(f.node("music.trace.wires").visible);
    CHECK_FALSE(f.node("music.trace.zoom").visible);
    gui::test::snapshot(*f.root, "music-component-source.png");

    // A viewer: the caret moves and the long line scrolls, nothing edits.
    f.key(SDLK_DOWN);
    f.key(SDLK_DOWN);
    f.key(SDLK_END);
    CHECK(f.code().caretLineColumn().first == 3);
    f.root->text("x");
    f.key(SDLK_BACKSPACE);
    f.key(SDLK_RETURN);
    CHECK(f.code().text() == component_trace::kPole);
    const auto caret = f.code().caret();

    // The strike's listening keys still reach the stage.
    f.key(SDLK_SPACE);
    f.key(SDLK_D);
    REQUIRE(f.heard.size() == 2);
    CHECK(f.heard[0].first == gui::MusicInside::Listen::Tap);
    CHECK(f.heard[0].second == "s2");
    CHECK(f.heard[1].first == gui::MusicInside::Listen::Dry);
    REQUIRE(f.root->click("music.trace.line"));
    CHECK(f.lines == std::vector<int>{2});

    SUBCASE("measuring again shows no text until the same source returns") {
        f.inside->pending(true);
        f.root->frame(false);
        CHECK(f.inside->readingSource());
        CHECK(f.code().text().empty());
        CHECK(f.text("music.trace.component.inputs").empty());
        f.inside->display(component_trace::trace());
        CHECK(f.code().text() == component_trace::kPole);
        CHECK(f.code().caret() == caret);
        f.inside->pending(true);
        f.inside->display(component_trace::trace(component_trace::kFold));
        CHECK(f.code().text() == component_trace::kFold);
        CHECK(f.code().caret() == 0);
    }
    SUBCASE("a strike without that stage closes the reader") {
        f.root->focus(&f.code());
        f.inside->pending();
        f.inside->display(component_trace::trace(component_trace::kPole, "other"));
        f.root->frame(false);
        CHECK_FALSE(f.inside->readingSource());
        CHECK(f.code().text().empty());
        CHECK(f.node("music.trace.rows").visible);
        CHECK(f.text("music.trace.rows").starts_with("Saw"));
        CHECK(f.root->focused() == &f.node("music.trace.rows"));
    }
    SUBCASE("moving the selection follows another component or closes") {
        f.root->focus(&f.node("music.trace.source"));
        f.key(SDLK_END);
        REQUIRE(f.inside->readingSource());
        CHECK(f.code().text() == component_trace::kFold);
        CHECK(f.code().caret() == 0);
        CHECK(f.text("music.trace.component.inputs") == "in  0.07  ← Multiply L3");
        CHECK(f.text("music.trace.component.stats").starts_with("0 states"));
        f.key(SDLK_UP);
        CHECK_FALSE(f.inside->readingSource());
        CHECK(f.code().text().empty());
        CHECK(f.text("music.trace.rows").starts_with("Multiply"));
    }
    SUBCASE("W follows its wires and Escape returns to the list") {
        f.key(SDLK_W);
        CHECK_FALSE(f.inside->readingSource());
        CHECK(f.text("music.trace.wires") == "List");
        CHECK(f.text("music.trace.rows").starts_with("OnePole"));
        CHECK(f.text("music.trace.rows").find("1 input    ·    1 use") != std::string::npos);
        f.key(SDLK_C);
        REQUIRE(f.inside->readingSource());
        f.key(SDLK_ESCAPE);
        CHECK_FALSE(f.inside->readingSource());
        CHECK(f.text("music.trace.wires") == "List");
        CHECK(f.root->focused() == &f.node("music.trace.rows"));
        CHECK(f.lines == std::vector<int>{2});
    }
}

TEST_CASE("music component: the source reader stays usable in a small window") {
    component_trace::Pane f(520, 300);
    if (!f.inside) return;
    f.reach("OnePole");
    f.fits("music.trace.controls");
    f.key(SDLK_C);
    REQUIRE(f.inside->readingSource());
    CHECK(f.code().bounds().h >= 40);
    CHECK(f.code().bounds().w > 200);
    f.fits("music.trace.controls");
    f.fits("music.trace.header");
    CHECK(f.node("music.trace.source").enabled);
    gui::test::snapshot(*f.root, "music-component-small.png");
    f.root->click("music.trace.source");
    f.root->frame(false);
    CHECK_FALSE(f.inside->readingSource());
}

TEST_CASE("music component: a Lua component inside an instrument is readable and audible") {
    InsideStudio f;
    if (!f.music) return;
    const std::string pole =
        "struct OnePole : Processor { double y = 0; double process(double in, double amount) "
        "{ y += amount * (in - y); return y; } };";
    const std::string source = "local soft=component [[" + pole + R"(]]
local v=instrument("Soft",soft(saw(pitch),.15)*adsr(.01,.1,.7,.2))
play(v,0,"C4",1))";
    f.inspect(source);
    INFO(f.diagnostic("music.status"));
    f.reach("OnePole");
    CHECK(f.text("music.trace.info").find("C++") != std::string::npos);
    REQUIRE(f.node("music.trace.source").visible);
    f.r().key(SDLK_C);
    f.frame();
    REQUIRE(f.node("music.trace.component").visible);
    const auto& viewer = dynamic_cast<ui::TextArea&>(f.node("music.trace.component.source"));
    CHECK(viewer.text().find("struct OnePole") != std::string::npos);
    CHECK(f.text("music.trace.component.inputs").find("← Saw") != std::string::npos);
    CHECK(f.text("music.trace.component.stats").starts_with("1 state"));
    gui::test::snapshot(f.r(), "music-component-lua.png");
    f.r().key(SDLK_SPACE);
    f.settle();
    CHECK(f.node("music.status").hint.name.find("Tap") != std::string::npos);
    f.click("music.trace.line");
    f.frame();
    CHECK(f.code().visible);
    CHECK(f.code().caretLineColumn().first == 2);
    CHECK(f.code().text() == source);
}
}  // namespace
