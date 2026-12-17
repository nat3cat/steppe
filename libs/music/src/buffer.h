// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// Private helpers for bindings that read or make buffers (ADR-0150).
//
// Lua is compiled as C++ (third_party/CMakeLists.txt), so a Lua error is a
// C++ exception and unwinds through a binding with its destructors. A
// binding that makes a buffer reads its arguments, charges the work with
// admitBuffer(), and returns produceBuffer() around the computation. Other
// files (components run over buffers, signals rendered into buffers) use the
// same calls so every buffer pays the same ledgers.
#pragma once
#include <memory>
#include <new>
#include <string>

#include "compiler.h"

namespace supple::music::detail {

int renderBuffer(lua_State* L);

// The buffer at `index`, or nullptr when it is not a buffer.
const BufferData* toBuffer(lua_State* L, int index);
// The buffer at `index`; raises music.arguments, or music.buffer for a signal.
const BufferData* checkBuffer(lua_State* L, int index);
// As checkBuffer, and raises music.buffer for complex bins.
const BufferData* checkRealBuffer(lua_State* L, int index);

// Raises `code` with a message and hint at the score's line.
int bufferError(lua_State* L, const char* code, const std::string& message, const char* hint);
// Raises job.cancelled for buffer work.
int bufferCancelled(lua_State* L);

// Charges `work` units and checks that `bytes` more of results and scratch
// fit the live budget, after one forced collection if needed. Raises
// job.cancelled or music.limit. Call before allocating.
void admitBuffer(lua_State* L, double work, double bytes);

// A zeroed buffer counted in this compilation's ledger.
std::shared_ptr<BufferData> newBuffer(lua_State* L, std::size_t count, double rate,
                                      bool complex = false);

// Checks that every value is finite (music.buffer naming `what` and the
// one-based index, with `hint` or a general one) and pushes a handle.
int pushBuffer(lua_State* L, std::shared_ptr<BufferData> data, const char* what,
               const char* hint = nullptr);

// Raises music.memory for a std::bad_alloc caught in a binding.
int outOfMemory(lua_State* L);

// Runs `compute` (returning a shared_ptr<BufferData>) and pushes its result.
// compute may raise Lua errors; its locals unwind normally.
template <typename F>
int produceBuffer(lua_State* L, const char* what, F&& compute, const char* hint = nullptr) {
    std::shared_ptr<BufferData> out;
    try {
        out = compute();
    } catch (const std::bad_alloc&) {
        return outOfMemory(L);
    }
    return pushBuffer(L, std::move(out), what, hint);
}

// Wraps a binding so that std::bad_alloc anywhere in it becomes
// music.memory. Only that exception is caught: Lua's own errors are C++
// exceptions too (Lua is compiled as C++) and must reach lua_pcall
// untouched, so never catch (...) here. Register bindings as guarded<fn>.
template <lua_CFunction F>
int guarded(lua_State* L) {
    try {
        return F(L);
    } catch (const std::bad_alloc&) {
        return outOfMemory(L);
    }
}

}  // namespace supple::music::detail
