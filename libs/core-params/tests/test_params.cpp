// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
#include <doctest/doctest.h>
#include <supple/test/result.h>

#include <algorithm>
#include <cmath>
#include <limits>
#include <string>

#include <supple/json/json.h>
#include <supple/params/params.h>

using namespace supple;
using namespace supple::params;

namespace {

constexpr Choice kModes[] = {
    {"lowpass", "Low-pass"}, {"bandpass", "Band-pass"}, {"highpass", "High-pass"}};

constexpr ParamSpec kTable[] = {
    {.id = 0,
     .key = "filter.cutoff",
     .name = "Cutoff",
     .group = "Filter",
     .type = Type::Float,
     .unit = Unit::Hz,
     .min = 20,
     .max = 20000,
     .def = 1000,
     .curve = {CurveKind::Log},
     .digits = 3,
     .flags = kAutomatable | kModulatable},
    {.id = 1,
     .key = "filter.mode",
     .name = "Mode",
     .group = "Filter",
     .type = Type::Enum,
     .min = 0,
     .max = 2,
     .def = 0,
     .choices = kModes,
     .flags = kAutomatable},
    {.id = 2,
     .key = "env.attack",
     .name = "Attack",
     .group = "Envelope",
     .type = Type::Float,
     .unit = Unit::ms,
     .min = 0,
     .max = 10000,
     .def = 5,
     .curve = {CurveKind::Pow, 3.0},
     .digits = 3,
     .flags = kAutomatable | kModulatable},
    {.id = 3,
     .key = "osc.fine",
     .name = "Fine",
     .group = "Oscillator",
     .type = Type::Float,
     .unit = Unit::ct,
     .min = -100,
     .max = 100,
     .def = 0,
     .curve = {CurveKind::Bipolar, 2.0},
     .digits = 3,
     .flags = kAutomatable | kModulatable},
    {.id = 4,
     .key = "voice.count",
     .name = "Voices",
     .group = "Voice",
     .type = Type::Int,
     .min = 1,
     .max = 16,
     .def = 8,
     .flags = kAutomatable},
    {.id = 5,
     .key = "out.level",
     .name = "Level",
     .group = "Output",
     .type = Type::Float,
     .unit = Unit::dB,
     .min = -60,
     .max = 12,
     .def = 0,
     .curve = {CurveKind::Linear},
     .digits = 2,
     .flags = kAutomatable | kModulatable | kOffAtMin},
    {.id = 6,
     .key = "bypass",
     .name = "Bypass",
     .type = Type::Bool,
     .min = 0,
     .max = 1,
     .def = 0,
     .flags = kAutomatable | kBypass},
    {.id = 7,
     .key = "meter.out",
     .name = "Output Level",
     .group = "Meters",
     .type = Type::Float,
     .unit = Unit::dB,
     .min = -120,
     .max = 6,
     .def = -120,
     .digits = 3,
     .flags = kReadonly},
    {.id = 8,
     .key = "mix",
     .name = "Mix",
     .type = Type::Float,
     .unit = Unit::percent,
     .min = 0,
     .max = 100,
     .def = 100,
     .digits = 3,
     .flags = kAutomatable},
};

const ParamSpec& P(std::string_view key) {
    return *std::find_if(std::begin(kTable), std::end(kTable),
                         [&](const ParamSpec& p) { return p.key == key; });
}

// The same parameters as a plug-in describes them.
constexpr const char* kDescriptions = R"({
  "filter.cutoff": {"id": 0, "name": "Cutoff", "group": "Filter", "type": "float", "unit": "Hz",
                    "min": 20, "max": 20000, "default": 1000, "curve": "log",
                    "tags": ["role:brightness"], "description": "Low-pass corner frequency.",
                    "flags": ["automatable", "modulatable"]},
  "filter.mode": {"id": 1, "name": "Mode", "group": "Filter", "type": "enum",
                  "choices": ["lowpass", "bandpass", "highpass"], "default": "lowpass",
                  "flags": ["automatable"]},
  "env.attack": {"id": 2, "name": "Attack", "group": "Envelope", "type": "float", "unit": "ms",
                 "min": 0, "max": 10000, "default": 5, "curve": "pow:3",
                 "flags": ["automatable", "modulatable"]},
  "osc.fine": {"id": 3, "name": "Fine", "group": "Oscillator", "type": "float", "unit": "ct",
               "min": -100, "max": 100, "default": 0, "curve": "bipolar:2",
               "flags": ["automatable", "modulatable"]},
  "voice.count": {"id": 4, "name": "Voices", "group": "Voice", "type": "int", "min": 1, "max": 16,
                  "default": 8, "flags": ["automatable"]},
  "out.level": {"id": 5, "name": "Level", "group": "Output", "type": "float", "unit": "dB",
                "min": -60, "max": 12, "default": 0, "curve": "linear",
                "flags": ["automatable", "modulatable", "off_at_min"]},
  "bypass": {"id": 6, "name": "Bypass", "type": "bool", "default": false,
             "flags": ["automatable", "bypass"]},
  "meter.out": {"id": 7, "name": "Output Level", "group": "Meters", "type": "float", "unit": "dB",
                "min": -120, "max": 6, "flags": ["readonly"]},
  "mix": {"id": 8, "name": "Mix", "type": "float", "unit": "%", "min": 0, "max": 100,
          "default": 100, "curve": "linear", "flags": ["automatable"]}
})";

}  // namespace

TEST_CASE("normalization round-trips to 1e-9 relative on every curve, endpoints exact") {
    for (const char* key : {"filter.cutoff", "env.attack", "osc.fine", "out.level", "mix"}) {
        const ParamSpec& p = P(key);
        INFO(key);
        CHECK(toNormalized(p, p.min) == 0.0);
        CHECK(toNormalized(p, p.max) == 1.0);
        CHECK(fromNormalized(p, 0.0) == p.min);
        CHECK(fromNormalized(p, 1.0) == p.max);
        for (int i = 0; i <= 10000; ++i) {
            const double v = fromNormalized(p, i / 10000.0);
            const double back = fromNormalized(p, toNormalized(p, v));
            const double tol = std::max(1e-12, 1e-9 * std::fabs(v));
            if (std::fabs(back - v) > tol) {
                FAIL_CHECK("round trip failed at ", v, " -> ", back);
                break;
            }
        }
    }
    // Log: equal steps in normalized domain are equal frequency ratios.
    const ParamSpec& cutoff = P("filter.cutoff");
    CHECK(fromNormalized(cutoff, 0.5) == doctest::Approx(std::sqrt(20.0 * 20000.0)));
    // Bipolar: centre maps to the midpoint exactly.
    CHECK(fromNormalized(P("osc.fine"), 0.5) == 0.0);
    CHECK(toNormalized(P("osc.fine"), 0.0) == 0.5);
    // NaN never escapes.
    CHECK(clampPhysical(cutoff, std::numeric_limits<double>::quiet_NaN()) == 1000.0);
    CHECK(fromNormalized(cutoff, std::numeric_limits<double>::quiet_NaN()) == 1000.0);
}

TEST_CASE("CLAP value domain") {
    const ParamSpec& cutoff = P("filter.cutoff");
    CHECK(toClap(cutoff, 20000) == 1.0);
    CHECK(fromClap(cutoff, toClap(cutoff, 1234.5)) == doctest::Approx(1234.5).epsilon(1e-12));
    auto r = clapRange(cutoff);
    CHECK(r.min == 0.0);
    CHECK(r.max == 1.0);
    CHECK(r.def == doctest::Approx(toNormalized(cutoff, 1000)));
    CHECK_FALSE(r.stepped);
    const ParamSpec& mode = P("filter.mode");
    CHECK(toClap(mode, 2) == 2.0);
    auto mr = clapRange(mode);
    CHECK(mr.stepped);
    CHECK(mr.isEnum);
    CHECK(fromClap(P("voice.count"), 7.6) == 8.0);
}

TEST_CASE("a value's text has its unit and sign") {
    CHECK(format(P("filter.cutoff"), 1200) == "1.20 kHz");
    CHECK(format(P("filter.cutoff"), 250) == "250 Hz");
    CHECK(format(P("env.attack"), 1500) == "1.50 s");
    CHECK(format(P("env.attack"), 5) == "5.00 ms");
    CHECK(format(P("out.level"), -3) == "-3.0 dB");
    CHECK(format(P("out.level"), 3) == "+3.0 dB");
    CHECK(format(P("out.level"), -60) == "-inf dB");
    CHECK(format(P("osc.fine"), 7) == "+7.00 ct");
    CHECK(format(P("filter.mode"), 1) == "Band-pass");
    CHECK(format(P("bypass"), 1) == "on");
    CHECK(format(P("voice.count"), 8) == "8");
    CHECK(format(P("mix"), 50) == "50.0 %");
}

TEST_CASE("parse accepts units, labels and words; rejects junk and out-of-range") {
    CHECK(*parse(P("filter.cutoff"), "1.2 kHz") == doctest::Approx(1200));
    CHECK(*parse(P("filter.cutoff"), " 1200 ") == doctest::Approx(1200));
    CHECK(*parse(P("filter.cutoff"), "1.2k") == doctest::Approx(1200));
    CHECK(*parse(P("env.attack"), "0.25 s") == doctest::Approx(250));
    CHECK(*parse(P("out.level"), "-inf") == -60);
    CHECK(*parse(P("out.level"), "+3.0 dB") == doctest::Approx(3));
    CHECK(*parse(P("filter.mode"), "HIGHPASS") == 2);
    CHECK(*parse(P("filter.mode"), "Band-pass") == 1);
    CHECK(*parse(P("filter.mode"), "0") == 0);
    CHECK(*parse(P("bypass"), "true") == 1);
    CHECK(*parse(P("voice.count"), "3.6") == 4);
    auto junk = requireError(parse(P("filter.cutoff"), "1200 Hz please"));
    CHECK(junk.code == "params.parse");
    CHECK(junk.hint.find("1.00 kHz") != std::string::npos);
    auto high = requireError(parse(P("filter.cutoff"), "25 kHz"));
    CHECK(high.code == "params.out_of_range");
    CHECK(high.hint == "valid range: 20.0 Hz .. 20.0 kHz");
    auto wrongUnit = requireError(parse(P("filter.cutoff"), "5 ms"));
    CHECK(wrongUnit.code == "params.parse");
    auto badEnum = requireError(parse(P("filter.mode"), "lowpas"));
    CHECK(badEnum.code == "params.enum");
    CHECK(badEnum.hint.find("\"lowpass\"") != std::string::npos);
    // Every value survives format -> parse within display precision.
    for (const ParamSpec& p : kTable) {
        if (p.flags & kReadonly) continue;
        for (int i = 0; i <= 20; ++i) {
            const double v = fromNormalized(p, i / 20.0);
            auto back = parse(p, format(p, v));
            INFO(p.key, " ", format(p, v));
            REQUIRE(back);
            if (p.type == Type::Float) {
                if ((p.flags & kOffAtMin) && v <= p.min) continue;
                // Within half of the last displayed digit (digits are significant digits;
                // Hz and ms may display scaled by 1000, which only shrinks the step).
                const double mag = v == 0 ? 0 : std::floor(std::log10(std::fabs(v)));
                const double step = std::pow(10.0, std::max(mag - p.digits + 1, -6.0));
                CHECK(std::fabs(*back - v) <= 0.5 * step + 1e-9);
            } else {
                CHECK(*back == v);
            }
        }
    }
}

TEST_CASE("JSON values in physical units") {
    CHECK(json::writeCompact(toJson(P("filter.cutoff"), 1200)) == "1200.0");
    CHECK(json::writeCompact(toJson(P("filter.mode"), 2)) == "\"highpass\"");
    CHECK(json::writeCompact(toJson(P("bypass"), 1)) == "true");
    CHECK(json::writeCompact(toJson(P("voice.count"), 8)) == "8");
    CHECK(*fromJson(P("filter.cutoff"), json::Value(1200)) == 1200);
    CHECK(*fromJson(P("filter.cutoff"), json::Value("1.5 kHz")) == doctest::Approx(1500));
    CHECK_FALSE(fromJson(P("filter.cutoff"), json::Value("1.5 kHz"), false));
    CHECK(*fromJson(P("filter.mode"), json::Value("bandpass")) == 1);
    CHECK(*fromJson(P("filter.mode"), json::Value(2)) == 2);
    CHECK(*fromJson(P("bypass"), json::Value(false)) == 0);
    // As an automation lane holds them.
    CHECK(*fromJson(P("filter.mode"), json::Value(2.0)) == 2);
    CHECK(*fromJson(P("bypass"), json::Value(1.0)) == 1);
    CHECK(*fromJson(P("bypass"), json::Value(0)) == 0);
    CHECK(requireError(fromJson(P("filter.mode"), json::Value(1.5))).code == "params.type");
    CHECK(requireError(fromJson(P("filter.mode"), json::Value(99.0))).code == "params.enum");
    CHECK(requireError(fromJson(P("bypass"), json::Value(0.5))).code == "params.type");
    auto t = requireError(fromJson(P("bypass"), json::Value(3)));
    CHECK(t.code == "params.type");
    CHECK(t.hint == "e.g. false");
    auto r = requireError(fromJson(P("filter.cutoff"), json::Value(5)));
    CHECK(r.code == "params.out_of_range");
}

namespace {
double rtConvert(const ParamSpec& p, double v) SUPPLE_RT {
    return fromClap(p, toClap(p, v)) + fromNormalized(p, toNormalized(p, v)) + clampPhysical(p, v);
}
double rtNormalizedRoundTrip(const ParamSpec& p, double n) SUPPLE_RT {
    return toNormalized(p, fromNormalized(p, n));
}
}  // namespace

TEST_CASE("conversions are real-time safe" * doctest::description("rt")) {
    double sum = 0;
    for (const ParamSpec& p : kTable)
        for (int i = 0; i < 100; ++i) sum += rtConvert(p, p.min + (p.max - p.min) * i / 99.0);
    CHECK(std::isfinite(sum));
}

TEST_CASE("bipolar conversions preserve finite extreme midpoints") {
    for (const double sign : {-1.0, 1.0}) {
        ParamSpec p{.id = 0,
                    .key = "extreme",
                    .name = "Extreme",
                    .min = sign < 0 ? -1.6e308 : 1e308,
                    .max = sign < 0 ? -1e308 : 1.6e308,
                    .def = sign * 1.3e308,
                    .curve = {CurveKind::Bipolar, 2.0}};
        CHECK(toNormalized(p, p.def) == doctest::Approx(0.5));
        CHECK(fromNormalized(p, 0.5) / p.def == doctest::Approx(1.0));
        for (const double n : {0.0, 0.25, 0.5, 0.75, 1.0})
            CHECK(rtNormalizedRoundTrip(p, n) == doctest::Approx(n));
    }
}

TEST_CASE("integer parameters stay where a double holds every integer") {
    constexpr double limit = 9007199254740991.0;
    for (const char* value : {"-9007199254740991", "9007199254740991"}) {
        const auto described = requireValue(fromDescription(
            "integer",
            requireValue(json::parse(
                R"({"id":0,"type":"int","min":-9007199254740991,"max":9007199254740991,"default":)" +
                std::string(value) + "}"))));
        const ParamSpec& p = described->spec;
        CHECK(std::fabs(p.def) == limit);
        CHECK(requireValue(fromJson(p, toJson(p, p.def))) == p.def);
    }
    auto oversized = requireValue(json::parse(
        R"({"id":0,"name":"Integer","type":"int","min":0,"max":1e100,"default":1e99})"));
    auto invalidDescription = fromDescription("integer", oversized);
    REQUIRE_FALSE(invalidDescription);
    CHECK(invalidDescription.error().code == "params.description");
    CHECK(invalidDescription.error().path == "/integer/max");
    oversized["max"] = limit;
    invalidDescription = fromDescription("integer", oversized);
    REQUIRE_FALSE(invalidDescription);
    CHECK(invalidDescription.error().path == "/integer/default");
}

TEST_CASE("a range forgives rounding at its ends and nothing more") {
    // A wide range must not widen the slack at the other boundary.
    constexpr ParamSpec wide{.id = 0, .key = "wide", .name = "Wide", .min = 0, .max = 1e9};
    CHECK(parse(wide, "-0.5").error().code == "params.out_of_range");
    CHECK(fromJson(wide, json::Value(-0.5)).error().code == "params.out_of_range");
    CHECK(*parse(wide, "0") == 0.0);
    CHECK(*parse(wide, "1000000000.0000001") == 1e9);  // within 1e-9 of the boundary itself

    CHECK_FALSE(parse(P("out.level"), "inf").ok());  // "+inf" is not "off"
    CHECK(*parse(P("out.level"), "off") == -60);
}

TEST_CASE("a description reads back into a spec that converts identically (hosts)") {
    const auto descriptions = requireValue(json::parse(kDescriptions));
    for (const ParamSpec& p : kTable) {
        INFO(std::string(p.key));
        auto d = requireValue(fromDescription(p.key, *descriptions.find(p.key)));
        const ParamSpec& q = d->spec;
        CHECK(q.id == p.id);
        CHECK(q.key == p.key);
        CHECK(q.type == p.type);
        CHECK(q.unit == p.unit);
        CHECK(q.choices.size() == p.choices.size());
        CHECK(q.flags == p.flags);
        for (double n : {0.0, 0.1, 0.25, 0.5, 0.8, 1.0}) {
            const double v = fromNormalized(p, n);
            CHECK(fromNormalized(q, n) == doctest::Approx(v).epsilon(1e-12));
            CHECK(toNormalized(q, v) == doctest::Approx(toNormalized(p, v)).epsilon(1e-12));
            CHECK(toClap(q, v) == doctest::Approx(toClap(p, v)).epsilon(1e-12));
        }
        if (!(p.flags & kReadonly)) CHECK(q.def == doctest::Approx(p.def));
    }
    CHECK_FALSE(fromDescription("x", json::Value(3.0)));
    CHECK_FALSE(fromDescription("x", json::parse(R"({"name": "X"})").value()));  // no id
    CHECK_FALSE(fromDescription("x", json::parse(R"({"id": 1, "unit": "furlong"})").value()));
    for (const auto* text :
         {R"({"id":-1})", R"({"id":0.5})", R"({"id":4294967296})", R"({"id":1e100})"}) {
        auto bad = requireError(fromDescription("x", json::parse(text).value()));
        CHECK(bad.path == "/x/id");
    }
}

TEST_CASE("parameter descriptions reject non-string choices and flags") {
    for (const auto& [text, path] :
         {std::pair{R"({"id":1,"type":"enum","choices":[1,2]})", "/x/choices/0"},
          {R"({"id":1,"flags":[false]})", "/x/flags/0"}}) {
        auto value = requireValue(json::parse(text));
        auto result = requireError(fromDescription("x", value));
        CHECK(result.code == "params.description");
        CHECK(result.path == path);
        CHECK_FALSE(result.hint.empty());
    }
}

TEST_CASE("a curve's exponent is read exactly") {
    for (const auto& [text, k] : {std::pair{"0.0001", 0.0001},
                                  {"1.2345678901234567", 1.2345678901234567},
                                  {"3", 3.0},
                                  {"1e-100", 1e-100},
                                  {"5e-324", std::numeric_limits<double>::denorm_min()},
                                  {"1.7976931348623157e+308", std::numeric_limits<double>::max()}})
        for (const auto& [name, kind] :
             {std::pair{"pow:", CurveKind::Pow}, {"bipolar:", CurveKind::Bipolar}}) {
            auto description = requireValue(json::parse(R"({"id":0,"min":0,"max":1})"));
            description["curve"] = std::string(name) + text;
            const auto back = requireValue(fromDescription("x", description));
            CHECK(back->spec.curve.kind == kind);
            CHECK(back->spec.curve.k == k);
        }
    for (const auto text :
         {"pow:0", "pow:-2", "pow:nan", "bipolar:inf", "pow:1e999", "pow:", "pow:2x"}) {
        auto description = requireValue(json::parse(R"({"id":0,"min":0,"max":1})"));
        description["curve"] = text;
        auto back = requireError(fromDescription("env/attack", description));
        CHECK(back.code == "params.description");
        CHECK(back.path == "/env~1attack/curve");
        CHECK_FALSE(back.hint.empty());
    }
}
