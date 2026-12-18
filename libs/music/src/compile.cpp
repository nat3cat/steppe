// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "compiler.h"

#include "budget.h"

#include <supple/base/sha256.h>
#include <supple/json/pointer.h>
#include <supple/json/utf8.h>
#include <algorithm>
#include <bit>
#include <charconv>
#include <cmath>
#include <cstdlib>
#include <numbers>
#include <optional>
#include <string>

namespace supple::music::detail {

int line(lua_State* L) {
    lua_Debug info{};
    if (lua_getstack(L, 1, &info) && lua_getinfo(L, "l", &info))
        return std::max(1, info.currentline);
    return 1;
}
Error compileCancelled() {
    return Error("job.cancelled", "music compilation cancelled", {}, "retry when ready");
}
void stopScore(lua_State* L, bool cancelled, int level) {
    auto& b = builder(L);
    b.errorCode = cancelled ? "job.cancelled" : "music.limit";
    b.errorHint = cancelled ? "retry when ready" : "reduce the loop bounds or event count";
    luaL_where(L, level);
    lua_pushstring(L,
                   cancelled ? "music compilation cancelled" : "score instruction limit reached");
    lua_concat(L, 2);
    lua_error(L);
}
void chargeWork(lua_State* L, std::size_t units) {
    auto& b = builder(L);
    const bool stopped = units >= 1000 && b.cancelled && b.cancelled();
    const auto limit = b.budget.instructions;
    const auto left = b.instructions < limit ? limit - b.instructions : 0;
    if (!stopped && units < left) {
        b.instructions += units;
        return;
    }
    stopScore(L, stopped, 1);
}
int argumentError(lua_State* L, int index, const char* message) {
    auto& b = builder(L);
    const auto& o = b.options;
    // Only the call that unpacked the table has its marker at o.marker.
    const bool unpacked = o.serial && index >= o.slot &&
                          index < o.slot + static_cast<int>(o.fields.size()) &&
                          o.marker <= lua_gettop(L) && lua_touserdata(L, o.marker) == &b.options &&
                          lua_tointeger(L, o.marker + 1) == static_cast<lua_Integer>(o.serial);
    if (!unpacked) return luaL_argerror(L, index, message);
    lua_Debug info{};
    const char* function = "?";
    if (lua_getstack(L, 0, &info) && lua_getinfo(L, "n", &info) && info.name) function = info.name;
    b.errorCode = "music.arguments";
    if (o.example) b.errorHint = o.example;
    return luaL_error(L, "bad option '%s' to '%s' (%s)", o.fields[index - o.slot], function,
                      message);
}
int fail(lua_State* L, const char* code, const char* message) {
    builder(L).errorCode = code;
    return luaL_error(L, "%s", message);
}
int fail(lua_State* L, Error error) {
    builder(L).sourceError = std::move(error);
    lua_pushliteral(L, "music source error");
    return lua_error(L);
}
void chargeTable(lua_State* L, int index) {
    auto& b = builder(L);
    const auto slots = tableSlots(L, index);
    if (slots > b.tableBudget)
        fail(L, "music.limit",
             "too many table slots scanned. Rebuild sparse or emptied tables before reusing them");
    b.tableBudget -= slots;
}
void arity(lua_State* L, int least, int most, const char* example) {
    if (lua_gettop(L) < least || lua_gettop(L) > most) fail(L, "music.arguments", example);
}
double number(lua_State* L, int index) {
    if (lua_type(L, index) != LUA_TNUMBER || !std::isfinite(lua_tonumber(L, index)))
        argumentError(
            L, index,
            "expected a finite number; a knob is a signal, use control for a score value");
    return lua_tonumber(L, index);
}
double range(lua_State* L, int index, double lo, double hi, const char* message) {
    const double value = number(L, index);
    if (value < lo || value > hi) argumentError(L, index, message);
    return value;
}
std::string name(lua_State* L, int index) {
    if (lua_type(L, index) != LUA_TSTRING) argumentError(L, index, "expected a name");
    size_t n = 0;
    const char* s = lua_tolstring(L, index, &n);
    std::string_view v{s, n};
    if (!n || n > 64 || v.find('\0') != v.npos || json::firstInvalidUtf8(v) != v.npos)
        argumentError(L, index, "use 1 to 64 UTF-8 bytes without NUL");
    return std::string(v);
}
// Count constructed nodes separately from the pre-bound inputs. Adding an
// input must not put a working program over budget.
constexpr std::size_t inputCount() {
    std::size_t count = 0;
    for (const auto& row : optable::kInfo) count += row.binding == optable::Binding::Value;
    return count;
}
constexpr std::size_t kNodes = 32768 + inputCount();

std::optional<Builder::NodeKey> Builder::key(const Node& n, Site at) const {
    // Random sources stay independent, and so does anything built on them.
    if (!at.code || n.op == Op::Noise || n.op == Op::Drift) return std::nullopt;
    const auto same = [&](int id) { return id < 0 ? -1 : canon[static_cast<std::size_t>(id)]; };
    const auto bits = [](double x) { return std::bit_cast<std::uint64_t>(x); };
    return NodeKey{at.code,
                   at.pc,
                   at.paired,
                   n.implicitQ,
                   n.op,
                   {same(n.a), same(n.b), same(n.c), same(n.d)},
                   {bits(n.x), bits(n.y), bits(n.z), bits(n.w)},
                   n.line};
}
void Builder::forget(int id) {
    const auto k = key(nodes[static_cast<std::size_t>(id)], sites[static_cast<std::size_t>(id)]);
    if (const auto it = k ? interned.find(*k) : interned.end();
        it != interned.end() && it->second == id)
        interned.erase(it);
}

namespace {
int limit(lua_State* L) {
    builder(L).errorHint =
        "build the voice once before the loop and pass it to play() or emit(); "
        "each new noise() or drift() needs separate nodes";
    return fail(L, "music.limit", "more than 32768 signal nodes; reuse expressions between notes");
}
// An earlier node that a construction beyond kNodes may reuse.
int repeat(const Builder& b, const std::optional<Builder::NodeKey>& k) {
    const auto it = k ? b.interned.find(*k) : b.interned.end();
    if (it == b.interned.end() || b.labels.contains(it->second)) return -1;
    return it->second;
}
int make(lua_State* L, Node n, bool paired) {
    auto& b = builder(L);
    n.line = line(L);
    const auto at = callSite(L, paired);
    const auto k = b.key(n, at);
    if (b.nodes.size() >= kNodes) {
        const int same = repeat(b, k);
        if (same < 0 || b.nodes[static_cast<std::size_t>(same)].partner >= 0) return limit(L);
        b.repeated[static_cast<std::size_t>(same)] = true;
        return same;
    }
    const int id = static_cast<int>(b.nodes.size());
    b.nodes.push_back(n);
    b.sites.push_back(at);
    b.canon.push_back(k ? b.interned.emplace(*k, id).first->second : id);
    b.repeated.push_back(false);
    return id;
}
}  // namespace

int node(lua_State* L, Node n) { return make(L, n, false); }
int signal(lua_State* L, int index) {
    if (lua_type(L, index) == LUA_TNUMBER) return node(L, {Op::Number, -1, -1, number(L, index)});
    if (auto* id = static_cast<int*>(luaL_testudata(L, index, kSignal))) return *id;
    if (luaL_testudata(L, index, kBufferType)) {
        builder(L).errorHint = "play a buffer as a signal with b:play(position), e.g. b:play(t)";
        return fail(L, "music.buffer", "a buffer is data, not a signal");
    }
    return argumentError(L, index, "expected a signal or number, e.g. sine(pitch)");
}
int pushSignal(lua_State* L, int id) {
    auto* result = static_cast<int*>(lua_newuserdatauv(L, sizeof(int), 0));
    *result = id;
    luaL_setmetatable(L, kSignal);
    return 1;
}

// Pairs are a construction-time convenience. Lower each operator on its
// two channels independently, sharing all mono inputs. At render time
// only the final root can be a pair, and there is no per-node width test.
int pushOperation(lua_State* L, Node n) {
    Node right = n;
    bool stereo = false;
    auto split = [&](int& a, int& b) {
        if (a < 0) return;
        const auto& input = builder(L).nodes[a];
        if (input.op == Op::Stereo) {
            a = input.a;
            b = input.b;
            stereo = true;
        }
    };
    split(n.a, right.a);
    split(n.b, right.b);
    split(n.c, right.c);
    split(n.d, right.d);
    if (n.op == Op::Balance) {
        n.x = -1;
        right.x = 1;
        stereo = true;
    }
    if (!stereo) return pushSignal(L, node(L, n));
    auto& b = builder(L);
    if (b.nodes.size() + 2 > kNodes) {
        // Beyond the limit, reuse both sides of one earlier pair or neither.
        n.line = right.line = line(L);
        const auto at = callSite(L, true);
        const int left = repeat(b, b.key(n, at)), other = repeat(b, b.key(right, at));
        if (left < 0 || other < 0 || b.nodes[static_cast<std::size_t>(left)].partner != other)
            return limit(L);
        b.repeated[static_cast<std::size_t>(left)] = b.repeated[static_cast<std::size_t>(other)] =
            true;
        return pushSignal(L, node(L, {Op::Stereo, left, other}));
    }
    const auto left = make(L, n, true);
    const auto other = make(L, right, true);
    b.nodes[left].partner = other;
    b.nodes[other].partner = left;
    return pushSignal(L, node(L, {Op::Stereo, left, other}));
}

namespace {
constexpr int kHookStep = 1000;
void* allocate(void* data, void* ptr, size_t old, size_t size) {
    auto& used = static_cast<Builder*>(data)->memory;
    const auto heap = static_cast<Builder*>(data)->budget.heapBytes;
    const auto remaining = ptr ? used - old : used;
    if (!size) {
        std::free(ptr);
        used = remaining;
        return nullptr;
    }
    // One concatenation, conversion or comparison is one Lua instruction.
    // Bound its cost too: every new string, including each concatenation
    // result, is created fresh, and for a fresh object Lua supplies its type
    // tag. The cap is the payload limit plus Lua's own exact header.
    static const std::size_t kStringBlock = luaStringAllocation(kLuaStringBytes);
    if (!ptr && old == LUA_TSTRING && size > kStringBlock) {
        static_cast<Builder*>(data)->stringLimit = true;
        return nullptr;
    }
    if (size > heap - remaining) return nullptr;
    void* result = std::realloc(ptr, size);
    if (result) used = remaining + size;
    return result;
}
void budget(lua_State* L, lua_Debug*) {
    auto& b = builder(L);
    const bool stopped = b.cancelled && b.cancelled();
    if ((b.instructions += kHookStep) < b.budget.instructions && !stopped) return;
    stopScore(L, stopped, 0);
}

// Declares a control from (name, initial, min, max) on the stack. knob and
// inlet both end here, so an inlet is exactly the knob it lowers to.
int declare(lua_State* L, bool isSignal) {
    const auto label = name(L, 1);
    const auto initial = number(L, 2), low = number(L, 3), high = number(L, 4);
    if (!(low < high && initial >= low && initial <= high))
        return fail(L, "music.control", "expected minimum < maximum and initial in range");
    auto& b = builder(L);
    auto& controls = b.plan.score.controls;
    if (controls.size() >= 64) return fail(L, "music.limit", "at most 64 controls per program");
    for (const auto& c : controls)
        if (c.name == label)
            return fail(L, "music.control", "declare each control once, outside the loop");
    double value = initial;
    if (auto it = b.context.defaults.find(label);
        it != b.context.defaults.end() && it->second >= low && it->second <= high)
        value = it->second;
    if (auto it = b.context.controls.find(label); it != b.context.controls.end())
        value = it->second;
    if (b.context.recall && (value < low || value > high)) value = initial;
    if (!std::isfinite(value) || value < low || value > high) {
        b.errorCode = "music.control";
        b.errorPath = json::pointerJoin("/controls", label);
        b.errorHint =
            "choose a value in [" + std::to_string(low) + ", " + std::to_string(high) + "]";
        return luaL_error(L, "value for '%s' is outside its declared range", label.c_str());
    }
    controls.push_back({label, initial, low, high, value, isSignal});
    if (isSignal)
        return pushSignal(L, node(L, {Op::Knob, -1, -1, static_cast<double>(controls.size() - 1)}));
    lua_pushnumber(L, value);
    return 1;
}
int control(lua_State* L) {
    arity(L, 4, 4, "use knob(name, initial, min, max) or control(name, initial, min, max)");
    return declare(L, lua_toboolean(L, lua_upvalueindex(1)));
}
// inlet(name, min, max, default) is a checked spelling of
// knob(name, default, min, max) (docs/specs/music-inlets.md): the same
// rack-control-rate signal, control entry, voice and portable source. It is
// checked in its own argument order, then lowered by reordering the stack.
int inlet(lua_State* L) {
    arity(L, 4, 4, "use inlet(name, min, max, default)");
    (void)name(L, 1);
    const auto low = number(L, 2), high = number(L, 3), initial = number(L, 4);
    if (!(low < high && initial >= low && initial <= high))
        builder(L).errorHint =
            "use inlet(name, min, max, default), e.g. inlet('Cutoff', 200, 8000, 1200)";
    if (!(low < high))
        return fail(L, "music.control",
                    "an inlet needs min < max: use inlet(name, min, max, default)");
    if (initial < low || initial > high)
        return fail(L, "music.control",
                    "an inlet default must lie in [min, max]: use inlet(name, min, max, default)");
    lua_settop(L, 4);
    lua_rotate(L, 2, 1);  // name, min, max, default -> name, default, min, max
    return declare(L, true);
}

// Every operator and plain operation function: the registry row gives the
// arity, its hint and the signal operands; the cases below add what a row
// cannot say.
int operation(lua_State* L) {
    const auto op = static_cast<Op>(lua_tointeger(L, lua_upvalueindex(1)));
    const auto& row = opInfo(op);
    // Lua passes a second, dummy operand to unary metamethods.
    if (op != Op::Neg) arity(L, row.minArgs, row.maxArgs, row.usage.data());
    Node n{op};
    // Operands past minArgs are optional.
    int* slots[] = {&n.a, &n.b, &n.c, &n.d};
    for (int i = 0; i < row.inputs; ++i)
        if (i < row.minArgs || !lua_isnoneornil(L, i + 1)) *slots[i] = signal(L, i + 1);
    switch (op) {
        case Op::Stereo:
            if (builder(L).nodes[n.a].op == Op::Stereo || builder(L).nodes[n.b].op == Op::Stereo)
                return fail(L, "music.stereo",
                            "stereo needs two mono signals. Split a pair with channels(signal)");
            return pushSignal(L, node(L, n));
        case Op::Balance:
            if (builder(L).nodes[n.b].op == Op::Stereo)
                return fail(L, "music.stereo", "pan needs one position from -1 to 1");
            break;
        case Op::Adsr:
            n.x = range(L, 1, 0, 60, "attack must be 0..60 seconds");
            n.y = range(L, 2, 0, 60, "decay must be 0..60 seconds");
            n.z = range(L, 3, 0, 1, "sustain must be 0..1");
            n.w = range(L, 4, 0, 60, "release must be 0..60 seconds");
            break;
        case Op::Lowpass:
        case Op::Highpass:
        case Op::Bandpass:
            if (!lua_isnoneornil(L, 3) || op == Op::Bandpass) {
                n.implicitQ = lua_isnoneornil(L, 3);
                if (n.implicitQ)
                    n.c = node(L, {Op::Number, -1, -1, 1});
                else if (n.c < 0)
                    n.c = signal(L, 3);
                if (op == Op::Lowpass) n.op = Op::ResonantLowpass;
                if (op == Op::Highpass) n.op = Op::ResonantHighpass;
            }
            break;
        default:
            break;
    }
    return pushOperation(L, n);
}
int channels(lua_State* L) {
    arity(L, 1, 1, "use local left, right = channels(signal)");
    const int id = signal(L, 1);
    const auto& n = builder(L).nodes[id];
    pushSignal(L, n.op == Op::Stereo ? n.a : id);
    pushSignal(L, n.op == Op::Stereo ? n.b : id);
    return 2;
}
void bindOp(lua_State* L, Op op) {
    lua_pushinteger(L, static_cast<int>(op));
    lua_pushcclosure(L, operation, 1);
}
// Bind from the operation registry, in Op order. The inputs come first among
// constructed nodes, so they keep ids 0.. in that order.
void bindSignals(lua_State* L) {
    using optable::Binding;
    luaL_newmetatable(L, kSignal);
    for (const auto& row : optable::kInfo)
        if (row.binding == Binding::Operator) {
            bindOp(L, row.op);
            lua_setfield(L, -2, std::string(row.meta).c_str());
        }
    lua_pop(L, 1);
    lua_pushcfunction(L, channels);
    lua_setglobal(L, "channels");
    for (const auto& row : optable::kInfo) {
        if (row.binding == Binding::Function && !row.own) {
            bindOp(L, row.op);
            lua_setglobal(L, std::string(row.lua).c_str());
        } else if (row.binding == Binding::Value) {
            pushSignal(L, node(L, {row.op}));
            lua_setglobal(L, std::string(row.lua).c_str());
        }
    }
    lua_pushnumber(L, std::numbers::pi);
    lua_setglobal(L, "pi");
    lua_pushnumber(L, 2 * std::numbers::pi);
    lua_setglobal(L, "tau");
    for (bool isSignal : {false, true}) {
        lua_pushboolean(L, isSignal);
        lua_pushcclosure(L, control, 1);
        lua_setglobal(L, isSignal ? "knob" : "control");
    }
    lua_pushcfunction(L, inlet);
    lua_setglobal(L, "inlet");
}

// Private capabilities. In particular no loader, metatable/finalizer creation,
// unordered table iteration, protected call or coroutine can bypass the hook.
// pairs, print, tostring, table, string and math.random are the music
// versions from bindStandard (docs/specs/music-lua.md), never Lua's own.
int initialize(lua_State* L) {
    luaopen_base(L);
    lua_newtable(L);
    for (auto key : {"assert", "error", "ipairs", "select", "type", "tonumber"}) {
        lua_getfield(L, -2, key);
        lua_setfield(L, -2, key);
    }
    lua_rawseti(L, LUA_REGISTRYINDEX, LUA_RIDX_GLOBALS);
    lua_pop(L, 1);
    luaopen_math(L);
    for (auto key : {"random", "randomseed"}) {
        lua_pushnil(L);
        lua_setfield(L, -2, key);
    }
    lua_setglobal(L, "math");
    bindStandard(L);
    bindSignals(L);
    bindScore(L);
    bindCurve(L);
    bindInput(L);
    bindPart(L);
    bindReport(L);
    bindBuffers(L);
    bindComponents(L);
    return 0;
}

// Lua names the nil value a program tried to use. Say what to write instead.
std::string missingHint(std::string_view message) {
    const auto quoted = [&](std::string_view kind) -> std::optional<std::string_view> {
        const auto at = message.find(kind);
        if (at == message.npos) return std::nullopt;
        const auto start = at + kind.size();
        const auto end = message.find('\'', start);
        if (end == message.npos) return std::nullopt;
        return message.substr(start, end - start);
    };
    if (message.find("a nil value") == message.npos) return {};
    if (const auto global = quoted("(global '")) {
        const std::string key(*global);
        if (key == "unpack") return "use table.unpack(list)";
        if (key == "next" || key == "rawget" || key == "rawset" || key == "rawlen" ||
            key == "rawequal")
            return "'" + key + "' is not available; use pairs(t) (sorted keys), ipairs(t) or t[k]";
        if (key == "pcall" || key == "xpcall")
            return "errors stop the program; check values before use instead of catching errors";
        if (key == "setmetatable" || key == "getmetatable")
            return "metatables are not available; use plain tables and functions";
        if (key == "os" || key == "io")
            return "music code cannot read the clock, files or environment; use seed, beats and "
                   "sample_rate";
        if (key == "require" || key == "load" || key == "loadstring" || key == "dofile" ||
            key == "package")
            return "a music program is self-contained; define helpers in the same source";
        if (key == "coroutine") return "coroutines are not available; use loops and tables";
        if (key == "debug" || key == "collectgarbage" || key == "utf8" || key == "_G" ||
            key == "_ENV")
            return "'" + key + "' is not available in music code";
        return "'" + key +
               "' is not defined here. Check the spelling, or define it before this line";
    }
    if (const auto field = quoted("(field '");
        field && message.find("attempt to call") != message.npos)
        return "there is no function '" + std::string(*field) +
               "' there. table has insert, remove, concat, unpack and sort; string has format, "
               "len, sub, upper, lower and rep; math.random and math.randomseed are seeded";
    if (const auto method = quoted("(method '"))
        return "there is no method '" + std::string(*method) +
               "'. Strings have format, len, sub, upper, lower and rep";
    return {};
}

Error diagnostic(lua_State* L, const Builder& b, int status) {
    if (b.sourceError) return *b.sourceError;
    if (status == LUA_ERRMEM && b.stringLimit)
        return Error("music.memory", "a Lua string would exceed 4096 bytes", "/source",
                     "split long phrases by section and keep each string at most 4096 bytes");
    if (status == LUA_ERRMEM)
        return Error(
            "music.memory",
            "music code exceeded its " + mebibytes(b.budget.heapBytes) + " Lua memory budget",
            "/source", "reuse expressions and keep large buffers out of the score");
    std::string message = "music program raised an error";
    if (lua_type(L, -1) == LUA_TSTRING) {
        size_t size = 0;
        const char* bytes = lua_tolstring(L, -1, &size);
        std::string_view v(bytes, std::min<size_t>(size, 1024));
        v = v.substr(0, v.find('\0'));
        v = v.substr(0, json::firstInvalidUtf8(v));
        if (!v.empty()) message = v;
    }
    auto hint = b.errorHint;
    if (hint.empty() && status == LUA_ERRRUN) hint = missingHint(message);
    Error result(b.errorCode.empty() ? (status == LUA_ERRSYNTAX ? "music.syntax" : "music.runtime")
                                     : b.errorCode,
                 message, b.errorPath,
                 hint.empty() ? "check the indicated line in the music program" : hint);
    if (message.find("bad argument #") != std::string::npos && b.errorCode.empty())
        result.code = "music.arguments";
    constexpr std::string_view prefix = "music:";
    if (message.starts_with(prefix)) {
        int at = 0;
        const auto* end = message.data() + message.size();
        auto [p, ec] = std::from_chars(message.data() + prefix.size(), end, at);
        if (ec == std::errc() && p < end && *p == ':' && at > 0) result.loc = SourceLoc{at, 1};
    }
    return result;
}
}  // namespace
}  // namespace supple::music::detail

namespace supple::music {
const Score& Program::score() const { return plan_->score; }

Result<detail::Plan> detail::buildPlan(std::string_view source, const Context& c,
                                       const std::function<bool()>& cancelled) {
    using namespace detail;
    if (source.empty() || source.size() > kSourceBytes || source.find('\0') != source.npos ||
        json::firstInvalidUtf8(source) != source.npos)
        return Error("music.source", "expected 1..65536 UTF-8 bytes without NUL", "/source",
                     "use a short Lua program, e.g. emit(sine(440)*decay(.1),0,1,.2)");
    if (!(c.length > 0 && c.length <= 4096))
        return Error("music.context", "unsupported length", "/length",
                     "use 0 < length <= 4096 beats");
    if (!(c.position >= 0 && c.position <= 1e9))
        return Error("music.context", "unsupported start beat", "/position",
                     "use a beat in 0..1000000000");
    if (!(c.sampleRate >= 8000 && c.sampleRate <= 384000))
        return Error("music.context", "unsupported sample rate", "/sample_rate",
                     "use a rate in 8000..384000 Hz");
    if (c.seed < 0)
        return Error("music.context", "negative seed", "/seed", "use a nonnegative seed");
    if (cancelled && cancelled()) return detail::compileCancelled();
    if (c.part) SUPPLE_TRY(validatePart(*c.part));
    if (const auto& in = c.input) {
        if (!(in->sampleRate >= 8000 && in->sampleRate <= 384000) || in->channelCount() < 1 ||
            in->channelCount() > 2 || !in->frames() || in->frames() > kMaterialFrames ||
            (in->channelCount() == 2 && in->channels[1].size() != in->frames()))
            return Error("music.input", "invalid audio input", "/input",
                         "supply 1 to 12000000 mono or stereo frames at 8000 to 384000 Hz");
    }
    if (const auto& lane = c.automation) {
        if (!lane->base || !std::isfinite(lane->minimum) || !std::isfinite(lane->maximum) ||
            lane->minimum >= lane->maximum || lane->unit.size() > 64)
            return Error("music.context", "invalid automation lane", "/env",
                         "choose a continuous lane with a known range and a base curve");
    }
    // Background and Extended hold their Lua heap and buffer memory from the
    // shared pool for the whole evaluation, then keep only the played
    // buffers' bytes for as long as the plan can play them. Interactive
    // takes nothing.
    const auto& limits = budgetFor(c.profile);
    auto reserved = Reservation::take(limits.compileBytes(), "evaluating this score");
    if (!reserved) return std::move(reserved).error();
    Builder b(c, source, cancelled);
    auto& score = b.plan.score;
    score.sampleRate = c.sampleRate;
    score.frames = b.frame(c.length);
    std::unique_ptr<lua_State, decltype(&lua_close)> state(lua_newstate(allocate, &b), lua_close);
    if (!state)
        return Error("music.memory", "cannot open a Lua state", "/source", "free memory and retry");
    auto* L = state.get();
    *static_cast<Builder**>(lua_getextraspace(L)) = &b;
    lua_pushcfunction(L, initialize);
    int status = lua_pcall(L, 0, 0, 0);
    if (status == LUA_OK) status = luaL_loadbufferx(L, source.data(), source.size(), "@music", "t");
    if (status == LUA_OK) {
        lua_sethook(L, budget, LUA_MASKCOUNT, kHookStep);
        status = lua_pcall(L, 0, 0, 0);
        lua_sethook(L, nullptr, 0, 0);
    }
    if (status != LUA_OK) return diagnostic(L, b, status);
    score.bufferStats = {b.bufferWork, b.buffersCreated, b.bufferLedger->peak, b.bufferCollections};
    if (!c.recall)
        for (const auto& [key, value] : c.controls) {
            if (std::none_of(score.controls.begin(), score.controls.end(),
                             [&](const auto& control) { return control.name == key; }))
                return Error("music.control", "the program has no control named " + key,
                             json::pointerJoin("/controls", key),
                             "use the names returned by music.check");
        }
    SUPPLE_TRY(finishControllers(b));
    const bool sound = b.plan.masterSet || b.plan.echoTime || b.plan.roomTime ||
                       !score.instruments.empty() ||
                       std::any_of(score.controls.begin(), score.controls.end(),
                                   [](const Control& ctl) { return ctl.signal; });
    if (c.automation) {
        if (!score.events.empty() || sound)
            return Error("music.output", "a lane can only hold automation points", "/source",
                         "use control and curve. Write notes or audio on a separate item");
        if (score.curve.empty() && !(c.inspectOnly && score.report.size()))
            return Error("music.empty", "the program drew no points", "/source",
                         "try curve(0, base(0))");
    }
    if (score.events.empty() && score.curve.empty() &&
        !(c.allowInstrumentOnly && (!score.instruments.empty() || !b.plan.exports.empty())) &&
        !(c.inspectOnly && score.report.size()))
        return Error("music.empty", "the score schedules no events", "/source",
                     "call play(signal,0,'C4',1), emit(signal,0,1) or note(0,'C4',1)");
    if (c.edits && !score.midi)
        return Error("music.edits", "the revised score no longer produces MIDI", "/edits",
                     "choose leave to keep edits on the previous take");
    if (score.midi) {
        if (sound)
            return Error("music.output",
                         "a MIDI item cannot keep an audio effect, knob or instrument", "/source",
                         "use a score control and add instruments or effects on the track");
        SUPPLE_TRY(finishMidi(b));
        SUPPLE_TRY(resolveLanes(b));
    } else if (const auto most = limits.maxFrames(c.sampleRate);
               !score.events.empty() && (score.frames < 1 || score.frames > most)) {
        auto message = "a performance needs 1.." + std::to_string(most) + " audio frames";
        if (limits.seconds > 0)
            message += " (" + std::to_string(static_cast<int>(limits.seconds)) +
                       " s at most in the " + std::string(profileName(c.profile)) + " profile)";
        return Error("music.length", std::move(message), "/length",
                     c.profile == Profile::Background
                         ? "split long performances into shorter items, or use profile extended"
                         : "split long performances into shorter items");
    }
    if (c.tryWord) {
        if (c.tryWord->suggestEdit) proposeWordEdit(b, *c.tryWord);
        SUPPLE_TRY(tryWord(score, *c.tryWord));
    }
    // Many scores build a fresh, slightly different graph per note. Combine
    // variants of an unnamed voice by the line that built the signal.
    std::map<std::pair<std::string, int>, size_t> groups;
    for (size_t i = 0; i < score.events.size(); ++i) {
        const auto& e = score.events[i];
        const auto& voice = b.plan.voices[b.plan.eventVoice[i]];
        const int at = voice.nodes.back().line;
        const auto [it, inserted] =
            groups.emplace(std::make_pair(e.instrument, at), score.costs.size());
        if (inserted) score.costs.push_back({e.instrument, at, 0, 0, 0});
        auto& cost = score.costs[it->second];
        ++cost.events;
        cost.nodes = std::max(cost.nodes, voice.work);
        const auto samples = static_cast<std::uint64_t>(e.end - e.start) * voice.work;
        cost.samples += samples;
        score.work += samples;
    }
    std::stable_sort(score.costs.begin(), score.costs.end(),
                     [](const auto& a, const auto& other) { return a.samples > other.samples; });
    if (!score.midi && !c.inspectOnly && score.work > limits.renderWork) {
        const auto& first = score.costs.front();
        const auto who = first.instrument.empty() ? "voice at line " + std::to_string(first.line)
                                                  : first.instrument;
        return Error("music.limit",
                     "score needs " + std::to_string(score.work) + " node samples (limit " +
                         std::to_string(limits.renderWork) + "). " + who + " uses " +
                         std::to_string(first.samples),
                     "/source",
                     "compare voices with music.check, then shorten notes, releases or oneshot "
                     "lengths, "
                     "or simplify the busiest voices")
            .withLoc({first.line, 1});
    }
    b.plan.wiring = std::make_shared<const Wiring>(Wiring{std::move(b.nodes), sha256Hex(source)});
    // Played buffers outlive the evaluation: their bytes move into shares
    // owned with the buffers, and the rest of the reservation returns once
    // the Lua state has closed.
    SUPPLE_TRY(holdPlayedBuffers(b.plan.buffers, *reserved));
    return std::move(b.plan);
}

Result<Program> compile(std::string_view source, const Context& c,
                        const std::function<bool()>& cancelled) {
    auto plan = detail::buildPlan(source, c, cancelled);
    if (!plan) return std::move(plan).error();
    // The first Lua state and all compiler scratch space have been released.
    if (plan->score.wordEdit && plan->score.wordEdit->reason.empty())
        SUPPLE_TRY(detail::checkWordEdit(*plan, source, c, cancelled));
    return Program(std::make_shared<const detail::Plan>(std::move(*plan)));
}

}  // namespace supple::music

// The bytecode position of the Lua call that is constructing a node. Lua's
// public debug interface gives only the line, and one line can hold several
// calls that a stage edit must keep apart. The vendored Lua is fixed.
#include <ldebug.h>
#include <lstate.h>

supple::music::detail::Builder::Site supple::music::detail::callSite(lua_State* L, bool paired) {
    lua_Debug info{};
    if (!lua_getstack(L, 1, &info) || !info.i_ci || !isLua(info.i_ci)) return {0, -1, paired};
    const Proto* p = ci_func(info.i_ci)->p;
    return {reinterpret_cast<std::uintptr_t>(p), pcRel(info.i_ci->u.l.savedpc, p), paired};
}
