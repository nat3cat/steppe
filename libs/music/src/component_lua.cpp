// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// `component [[struct Name : Processor { ... };]]` in music code
// (docs/specs/music-components.md). The text is checked once and the call
// returns a function that wires the processor into a voice like any other
// signal operation, or, given a buffer, runs it over the buffer's samples.
#include "compiler.h"

#include <algorithm>
#include <array>
#include <optional>

#include "buffer.h"
#include "delay_pool.h"
#include "module_export.h"
#include "signal_delay.h"

namespace supple::music::detail {
namespace {
// The bytes of distinct component text one program may check. A loop that
// keeps rewording a declaration cannot make compilation slow.
constexpr std::size_t kComponentBytes = 64 * Component::kMaxSource;

// The line of a byte in the program, from 1.
int lineAt(const Builder& b, std::size_t at) {
    return static_cast<int>(std::upper_bound(b.lineStarts.begin(), b.lineStarts.end(), at) -
                            b.lineStarts.begin());
}

// Where the declared text begins in the program, when it is written there
// as a literal. Lua reports a call on the line where its arguments end, so
// the literal spans the call's line, or ends just before it on a long
// bracket's skipped first newline.
std::optional<std::size_t> written(const Builder& b, std::string_view text, int callLine) {
    if (text.empty() || callLine < 1 || static_cast<std::size_t>(callLine) > b.lineStarts.size())
        return std::nullopt;
    const auto line = b.lineStarts[static_cast<std::size_t>(callLine - 1)];
    const auto from = line > text.size() + 2 ? line - text.size() - 2 : 0;
    const auto last = static_cast<std::size_t>(callLine) < b.lineStarts.size()
                          ? b.lineStarts[static_cast<std::size_t>(callLine)]
                          : b.source.size();
    for (auto at = b.source.find(text, from); at != std::string_view::npos && at < last;
         at = b.source.find(text, at + 1))
        if (lineAt(b, at) - 1 <= callLine && callLine <= lineAt(b, at + text.size())) return at;
    return std::nullopt;
}

// Place a parser error, counted inside the component text, in the program.
Error locate(const Builder& b, Error error, std::string_view text, int callLine) {
    error.path = "/source";
    const auto inside = error.loc.value_or(SourceLoc{1, 1});
    const auto at = written(b, text, callLine);
    if (!at) {
        // Computed text: name the place inside it and point at the call.
        error.message += " (component text line " + std::to_string(inside.line) + ", column " +
                         std::to_string(inside.column) + ")";
        error.loc = SourceLoc{callLine, 1};
        return error;
    }
    const auto line = lineAt(b, *at);
    const auto column =
        static_cast<int>(*at - b.lineStarts[static_cast<std::size_t>(line - 1)]) + 1;
    error.loc = SourceLoc{line + inside.line - 1,
                          inside.line == 1 ? column + inside.column - 1 : inside.column};
    return error;
}

// Check and record a declaration. Returns the index in Plan::components,
// or -1 with b.sourceError set. Raises no Lua error, so every C++ object
// here is destroyed before the caller unwinds.
int admit(Builder& b, std::string_view text, int callLine) {
    if (const auto seen = b.componentTexts.find(text); seen != b.componentTexts.end())
        return seen->second;
    b.componentBytes += text.size();
    if (b.componentBytes > kComponentBytes) {
        b.sourceError = Error("music.limit",
                              "components ask to check more than " +
                                  std::to_string(kComponentBytes / 1024) + " KiB of text",
                              "/source", "declare each component once, outside loops")
                            .withLoc({callLine, 1});
        return -1;
    }
    auto parsed = parseComponent(text);
    if (!parsed) {
        b.sourceError = locate(b, std::move(parsed).error(), text, callLine);
        return -1;
    }
    auto& all = b.plan.components;
    auto index = static_cast<int>(std::find(all.begin(), all.end(), *parsed) - all.begin());
    if (index == static_cast<int>(all.size())) {
        if (all.size() >= kMaxComponents) {
            b.sourceError =
                Error("music.limit",
                      "use at most " + std::to_string(kMaxComponents) + " distinct components",
                      "/source", "reuse one component for several voices or notes")
                    .withLoc({callLine, 1});
            return -1;
        }
        all.push_back(std::move(*parsed));
    }
    b.componentTexts.emplace(std::string(text), index);
    return index;
}

// Frames stepped between cancellation checks over a buffer.
constexpr std::size_t kCancelStride = 16384;

// Every input of a component run over buffers: a real buffer or a number
// repeated for every frame. All buffers share one length and rate.
struct Operands {
    std::array<const BufferData*, Component::kMaxInputs> data{};
    std::array<double, Component::kMaxInputs> scalar{};
    const BufferData* shape = nullptr;
};

// c(x, ...) with at least one buffer operand: a new buffer with one output
// per frame. State starts from the declared values on every call and the
// rate is the buffers' own, so the result is the same wherever it runs.
// The caller has checked the operand count. Registered through guarded<>,
// so running out of memory is music.memory.
int processBuffers(lua_State* L) {
    const auto index = static_cast<std::size_t>(lua_tointeger(L, lua_upvalueindex(1)));
    const auto& c = builder(L).plan.components[index];
    const int count = static_cast<int>(c.inputs.size());
    Operands in;
    for (int k = 0; k < count; ++k) {
        const int arg = k + 1;
        if (lua_type(L, arg) == LUA_TNUMBER) {
            in.scalar[k] = number(L, arg);
            continue;
        }
        if (!toBuffer(L, arg) && luaL_testudata(L, arg, kSignal))
            return bufferError(L, "music.buffer",
                               c.name + " over buffers takes buffers and numbers, not a signal",
                               "render the signal into data first, or pass only signals and "
                               "numbers to build a voice");
        const auto* d = checkRealBuffer(L, arg);
        if (in.shape && d->size() != in.shape->size())
            return bufferError(L, "music.buffer", c.name + " needs buffers of the same length",
                               "use b:sub(i, j) or b:pad(before, after) to match lengths");
        if (in.shape && d->rate != in.shape->rate)
            return bufferError(
                L, "music.buffer", c.name + " needs buffers with the same sample rate",
                "resample one with b:resample(rate) or relabel it with b:with_rate(rate)");
        in.data[k] = d;
        if (!in.shape) in.shape = d;
    }
    const std::size_t frames = in.shape->size();
    // Its delays get the lanes a voice of this component alone would, checked
    // before anything is allocated for them. Nothing else shares them, so
    // all its lines may be long (kDelayBufferSeconds), not only a voice's 8 s.
    if (!c.delays.empty())
        if (auto ok = checkDelayLayout(c.delays, DelayUse::Buffer); !ok)
            return bufferError(L, ok.error().code.c_str(), c.name + ": " + ok.error().message,
                               ok.error().hint.c_str());
    const double rate = in.shape->rate;
    // Per frame: every instruction, every field written back, every input
    // gathered and the output stored, and each delay's read and push, which
    // costs about what a voice charges for it (componentWork). Memory: the
    // result and the delay lanes.
    const double perFrame = static_cast<double>(c.instructionCount() + c.fields.size() +
                                                c.inputs.size() + 1 + 4 * c.delays.size());
    const double delayBytes =
        c.delays.empty() ? 0. : static_cast<double>(delayScratchBytes(c.delays, rate));
    admitBuffer(L, perFrame * static_cast<double>(frames),
                8. * static_cast<double>(frames) + delayBytes);
    auto& b = builder(L);
    return produceBuffer(L, c.name.c_str(), [&] {
        auto out = newBuffer(L, frames, in.shape->rate);
        std::array<double, Component::kMaxState> state{};
        const std::span<double> fields(state.data(), c.fields.size());
        c.reset(fields);
        std::array<double, Component::kMaxInputs> now{};
        const std::span<const double> inputs(now.data(), c.inputs.size());
        // Fresh delay memory on every call, like the fields.
        DelayNote delays;
        Component::DelayLanes lanes;
        if (!c.delays.empty()) {
            delays.prepare(c.delays, rate);
            lanes.context = &delays;
            lanes.read = [](void* note, std::size_t lane, double samples) noexcept {
                return static_cast<DelayNote*>(note)->read(static_cast<int>(lane), samples);
            };
            lanes.push = [](void* note, std::size_t lane, double x) noexcept {
                static_cast<DelayNote*>(note)->push(static_cast<int>(lane), x);
            };
        }
        const auto* use = c.delays.empty() ? nullptr : &lanes;
        for (std::size_t i = 0; i < frames; ++i) {
            if (i % kCancelStride == kCancelStride - 1 && b.cancelled && b.cancelled())
                bufferCancelled(L);
            for (int k = 0; k < count; ++k)
                now[k] = in.data[k] ? in.data[k]->values[i] : in.scalar[k];
            out->values[i] = c.step(fields, inputs, rate, use);
        }
        return out;
    });
}

// The function a declaration returns: one operand per process() input.
int process(lua_State* L) {
    const auto index = static_cast<std::size_t>(lua_tointeger(L, lua_upvalueindex(1)));
    auto& b = builder(L);
    const auto& c = b.plan.components[index];
    const int count = static_cast<int>(c.inputs.size());
    bool buffers = false;
    for (int k = 1; k <= std::min(lua_gettop(L), count); ++k) buffers |= toBuffer(L, k) != nullptr;
    if (lua_gettop(L) != count) {
        b.errorCode = "music.arguments";
        b.errorHint = buffers ? "pass one buffer or number for each of"
                              : "pass one signal or number for each of";
        for (const auto& input : c.inputs) b.errorHint += " " + input;
        return luaL_error(L, "%s takes %d input%s, like its process()", c.name.c_str(), count,
                          count == 1 ? "" : "s");
    }
    if (buffers) return guarded<processBuffers>(L);
    Node n{Op::Component};
    for (int k = 0; k < count; ++k) {
        const int id = signal(L, k + 1);
        (k == 0 ? n.a : k == 1 ? n.b : k == 2 ? n.c : n.d) = id;
    }
    n.x = static_cast<double>(index);
    n.y = componentWork(c);
    return pushOperation(L, n);
}

int declare(lua_State* L) {
    arity(L, 1, 1, "use local f = component [[struct Name : Processor { ... };]]");
    if (lua_type(L, 1) != LUA_TSTRING)
        return luaL_argerror(L, 1, "expected component text, e.g. component [[struct ...]]");
    std::size_t size = 0;
    const char* bytes = lua_tolstring(L, 1, &size);
    const int index = admit(builder(L), {bytes, size}, line(L));
    if (index < 0) {
        lua_pushliteral(L, "music source error");
        return lua_error(L);
    }
    lua_pushinteger(L, index);
    lua_pushcclosure(L, process, 1);
    return 1;
}
}  // namespace

int componentFunction(lua_State* L, int index) {
    if (lua_tocfunction(L, index) != process) return -1;
    if (!lua_getupvalue(L, index, 1)) return -1;
    const int at = lua_isinteger(L, -1) ? static_cast<int>(lua_tointeger(L, -1)) : -1;
    lua_pop(L, 1);
    return at;
}

void bindComponents(lua_State* L) {
    lua_register(L, "component", declare);
    lua_register(L, "delay", signalDelay<admit>);
    bindModuleExports(L);
}
}  // namespace supple::music::detail
