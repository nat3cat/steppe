// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// The standard functions a music program may use (docs/specs/music-lua.md)
// and the diagnostics for options, mixed calls and missing names.
#include <supple/music/music.h>

#include <doctest/doctest.h>
#include <supple/json/write.h>
#include <supple/test/result.h>
#include <clocale>
#include <string>

using namespace supple;

namespace {
struct Rig {
    time::TimeMap tempo;
    harmony::ContextIndex harmony;
    music::Context context{
        tempo, [this](double b) { return harmony::Place{harmony.keyAt(b), harmony.chordAt(b)}; },
        48000, 0,
        4,     1,
        {}};
    // Run `source` and return its reports as canonical JSON text.
    std::string reports(const std::string& source) {
        context.inspectOnly = true;
        const auto program = requireValue(music::compile(source, context));
        auto report = program.score().report;
        report.asObject().sortKeys();
        return json::writeCompact(report);
    }
    Error error(const std::string& source) { return requireError(music::compile(source, context)); }
};
}  // namespace

TEST_CASE("music lua: table functions follow Lua and stay deterministic") {
    Rig r;
    CHECK(r.reports(R"(
local t = {}
table.insert(t, 'b') table.insert(t, 'd') table.insert(t, 1, 'a') table.insert(t, 3, 'c')
local last = table.remove(t)
local first = table.remove(t, 1)
report('t', table.concat(t, ','), last, first, #t)
report('u', table.unpack({1, 2, 3}, 2))
report('c', table.concat({1, 2.5, 'x', 3.0}, '-', 2, 4))
local e = {} report('e', table.remove(e) == nil, table.concat(e), select('#', table.unpack(e)))
)") == R"({"c":"2.5-x-3.0","e":[true,"",0],"t":["b,c","d","a",2],"u":[2,3]})");
}

TEST_CASE("music lua: sort is a stable merge sort with byte-ordered strings") {
    Rig r;
    // 300 records with only three distinct keys: stability fixes the order.
    CHECK(r.reports(R"(
local recs = {}
for i = 1, 300 do recs[i] = {k = i % 3, i = i} end
table.sort(recs, function(a, b) return a.k < b.k end)
local ok = true
for i = 2, 300 do
  local a, b = recs[i - 1], recs[i]
  if a.k > b.k or (a.k == b.k and a.i > b.i) then ok = false end
end
local n = {5, -1, 3.5, 2, 2, 0}
table.sort(n)
local s = {'b', 'B', 'a', 'A', '_', 'ab'}
table.sort(s)
local d = {3, 1, 2}
table.sort(d, function(a, b) return a > b end)
report('r', ok, recs[1].i, recs[300].i)
report('n', table.concat(n, ' '))
report('s', table.concat(s, ' '))
report('d', table.concat(d, ' '))
)") == R"({"d":"3 2 1","n":"-1 0 2 2 3.5 5","r":[true,3,299],"s":"A B _ a ab b"})");
    const auto mixed = r.error("table.sort({1, 'a'})");
    CHECK(mixed.code == "music.arguments");
    CHECK(mixed.hint.find("comparison") == std::string::npos);
    CHECK(mixed.hint.find("table.sort(list, function") != std::string::npos);
}

TEST_CASE("music lua: pairs visits keys in a documented order") {
    Rig r;
    CHECK(r.reports(R"(
local t = {zeta = 1, alpha = 2, [10] = 3, [2] = 4, [1.5] = 5, [true] = 6, [false] = 7, Beta = 8}
local keys = {}
for k, v in pairs(t) do keys[#keys + 1] = tostring(k) .. '=' .. v end
report('order', table.concat(keys, ' '))
local removing = {a = 1, b = 2, c = 3}
local seen = {}
for k in pairs(removing) do seen[#seen + 1] = k removing.b = nil end
report('removing', table.concat(seen))
local count = 0 for _ in pairs({}) do count = count + 1 end
report('empty', count)
)") == R"({"empty":0,"order":"1.5=5 2=4 10=3 Beta=8 alpha=2 zeta=1 false=7 true=6","removing":"ac"})");
    const auto bad = r.error("for k in pairs({[{}] = 1}) do end");
    CHECK(bad.code == "music.arguments");
    CHECK(bad.message.find("number, string and boolean keys") != std::string::npos);
}

TEST_CASE("music lua: tostring, print and string.format never show addresses or locale") {
    Rig r;
    // A comma decimal point must not change any text a score makes.
    const char* previous = std::setlocale(LC_NUMERIC, nullptr);
    const std::string saved = previous ? previous : "C";
    (void)(std::setlocale(LC_NUMERIC, "de_DE.UTF-8") || std::setlocale(LC_NUMERIC, "fr_FR.UTF-8"));
    const auto text = r.reports(R"(
print('a', 1, 2.5, nil, true, {}, sine(440), print)
print(tostring(1e15), tostring(0/0), tostring(-1/0), tostring(10/2), tostring(2^63))
print(string.format('%5.2f|%-4d|%04d|%+d|%x|%X|%o|%e|%g|%G|%s|%.2s|%c|%%', 3.14159, 7, 42, 5,
  255, 255, 8, 12345.678, 0.0001, 1e20, {}, 'hello', 65))
print(('%d-%s'):format(3, 'x'), ('abc'):upper(), ('ABC'):lower(), ('abc'):sub(-2), ('x'):rep(3, ','), ('abc'):len())
)");
    std::setlocale(LC_NUMERIC, saved.c_str());
    CHECK(text == R"({"print":["a\t1\t2.5\tnil\ttrue\ttable\tsignal\tfunction",)"
                  R"("1e+15\tnan\t-inf\t5.0\t9.2233720368548e+18",)"
                  R"(" 3.14|7   |0042|+5|ff|FF|10|1.234568e+04|0.0001|1E+20|table|he|A|%",)"
                  R"("3-x\tABC\tabc\tbc\tx,x,x\t3"]})");
    CHECK(text.find("0x") == std::string::npos);
    for (const auto* code :
         {"string.format('%q', 'x')", "string.format('%#x', 1)", "string.format('%123d', 1)",
          "string.format('%d', 1.5)", "string.format('%d')"}) {
        CAPTURE(code);
        CHECK(r.error(code).code == "music.arguments");
    }
    // Every produced string is capped like a concatenation.
    const auto big = r.error("local s = string.rep('x', 4097)");
    CHECK(big.code == "music.memory");
    CHECK(r.error("local s = ('%99d'):rep(50) string.format(s, " +
                  [] {
                      std::string args = "1";
                      for (int i = 1; i < 50; ++i) args += ",1";
                      return args;
                  }() +
                  ")")
              .code == "music.memory");
    CHECK(r.error("report('print', 1) print('x')").code == "music.report");
}

TEST_CASE("music lua: string.rep of empty text with a huge count returns at once") {
    Rig r;
    // Nothing to repeat: the result is known without looping count times.
    CHECK(r.reports(R"(
report('a', #string.rep('', math.maxinteger), #string.rep('', math.maxinteger, ''))
report('b', #string.rep('x', 0), #string.rep('x', math.mininteger, ','))
report('c', #string.rep('', 5, ','), #string.rep('ab', 3, ''))
)") == R"({"a":[0,0],"b":[0,0],"c":[4,6]})");
    // A non-empty separator still stops at the 4096-byte cap.
    CHECK(r.error("local s = string.rep('', math.maxinteger, ',')").code == "music.memory");
    CHECK(r.error("local s = ('x'):rep(math.maxinteger)").code == "music.memory");
}

TEST_CASE("music lua: math.random is seeded, shared with rand and Lua-compatible") {
    Rig r;
    const std::string source = R"(
local a = {}
for i = 1, 200 do
  local x, y, z = math.random(), math.random(6), math.random(-3, 3)
  assert(x >= 0 and x < 1 and y >= 1 and y <= 6 and z >= -3 and z <= 3)
  assert(math.type(y) == 'integer')
  a[#a + 1] = y
end
report('dice', table.concat(a, '', 1, 12))
math.randomseed(seed)
local first = rand()
math.randomseed(seed)
report('restart', first == rand(), math.random(5, 5), math.type(math.random(0)))
)";
    const auto once = r.reports(source);
    CHECK(once == r.reports(source));
    CHECK(once.find(R"("restart":[true,5,"integer"])") != std::string::npos);
    r.context.seed = 2;
    CHECK(once != r.reports(source));
    CHECK(r.error("math.random(3, 1)").message.find("interval is empty") != std::string::npos);
    CHECK(r.error("math.random(1.5)").code == "music.arguments");
    CHECK(r.error("math.randomseed()").hint.find("item seed") != std::string::npos);
}

TEST_CASE("music lua: native work is charged to the instruction budget") {
    Rig r;
    // Few instructions, quadratic native work: insert at the front.
    for (const auto* code :
         {"local t = {} for i = 1, 4000 do table.insert(t, 1, i) end",
          "local t = {} for i = 1, 20000 do t[i] = i end for i = 1, 200 do table.sort(t) end",
          "local t = {} for i = 1, 20000 do t['k' .. i] = i end for i = 1, 100 do for _ in "
          "pairs(t) "
          "do break end end",
          "local t = {} for i = 1, 20000 do t[i] = i end for i = 1, 200 do table.unpack(t, 1, "
          "19000) end"}) {
        CAPTURE(code);
        const auto e = r.error(std::string(code) + " note(0,60,1)");
        CHECK(e.code == "music.limit");
        CHECK(e.message.find("instruction limit") != std::string::npos);
    }
}

TEST_CASE("music lua: options and mixed calls name what to fix") {
    Rig r;
    auto e = r.error("play(sine(pitch), 0, 'C4', 1, {gain = 1, pan = 2})");
    CHECK(e.code == "music.arguments");
    CHECK(e.message.find("bad option 'pan' to 'play' (pan must be -1..1)") != std::string::npos);
    CHECK(e.hint.find("play and emit options") != std::string::npos);
    e = r.error("note(0, 60, 1, {velocity = 'loud'})");
    CHECK(e.message.find("bad option 'velocity' to 'note'") != std::string::npos);
    // The same slot given positionally keeps the positional wording.
    e = r.error("play(sine(pitch), 0, 'C4', 1, {gain = 1}) play(sine(pitch), 0, 'C4', 1, 1, 2)");
    CHECK(e.message.find("bad argument #6 to 'play'") != std::string::npos);
    for (const auto* code :
         {"play(sine(pitch), 0, 'C4', 1, .5, {pan = 1})", "emit(sine(440), 0, 1, .5, {pan = 1})",
          "note(0, 60, 1, 90, {channel = 2})"}) {
        CAPTURE(code);
        e = r.error(code);
        CHECK(e.code == "music.arguments");
        CHECK(e.message.find("never both") != std::string::npos);
    }
}

TEST_CASE("music lua: missing names get a specific hint") {
    Rig r;
    const std::pair<const char*, const char*> cases[] = {
        {"local x = unpack({1})", "table.unpack"},
        {"pcall(print)", "catching errors"},
        {"local x = os.time()", "seed, beats"},
        {"setmetatable({}, {})", "metatables"},
        {"local x = next({})", "pairs(t)"},
        {"local x = require('m')", "self-contained"},
        {"local x = undefinedThing + 1", "'undefinedThing' is not defined"},
        {"table.move({}, 1, 1, 1)", "table has insert"},
        {"string.gsub('a', 'a', 'b')", "string has format"},
        {"local s = ('a'):gsub('a', 'b')", "no method 'gsub'"}};
    for (const auto& [code, hint] : cases) {
        CAPTURE(code);
        const auto e = r.error(code);
        CHECK(e.code == "music.runtime");
        CHECK(e.hint.find(hint) != std::string::npos);
    }
}
