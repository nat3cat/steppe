// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// Internal: what the host asks of a plugin bridge and what it answers (ADR-0013), shared by
// both sides. See ADR-0037 for versioning.
#pragma once

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstring>
#include <string>
#include <string_view>
#include <type_traits>
#include <vector>
#include "bridge_memory.h"
#include "bridge_signals.h"
#include "bridge_transport.h"

#include "supple/base/result.h"
#include "supple/host/clap_host.h"

namespace supple::host::bridge {

// 6 (unreleased): error details, restart failures, complete output event
// metadata in shared memory, an idle-output drain, process wake and ordered clears.
// 8: auxiliary output ports (ADR-0021) in Create and the data plane.
// 9: the Activate reply carries the widths the plug-in settled on.
// 10: the Header carries the audio thread's scheduling (ADR-0026).
// 11: a versioned outward notification subscription and process-level rearm.
// 12: a main-thread plugin-status query (no data-plane change).
// 13: read-only factory patches through semantic-params.
// 17/18: Floating carries a Cocoa owner window number (ADR-0041).
// 18/19: EditorScale renegotiates a live display-scale change (ADR-0040).
// 19/20: Cocoa editor window frames: EditorOpen takes one, EditorRequests and
// EditorClose report one (ADR-0040).
// 20/21: plug-in note and MIDI output (ADR-0068): the Create reply says whether
// the plug-in outputs notes; the Header carries the host sink's capacity and
// the unsupported-output count; OutputEvent gains its MIDI kinds and bytes.
// 21/22: every command carries the audio thread's class, background or live
// (ADR-0081), and the bridge reports whether it got it.
// 22/23: every command carries its timing, the bridge thread's CPU and
// migrations, and the class it read back (ADR-0081 diagnostics).
// 23/24: every command carries the device period, which sizes the live class
// on macOS (ADR-0081 §5).
// 24/25: that period is a duration (ns), not device frames, which the bridge
// read at an oversampled plug-in's rate.
// 25/26: the AckNotifications reply names the instances with new captures,
// so the parent pulls only those.
// 28/29: NoteNames queries CLAP_EXT_NOTE_NAME over the control plane.
// 29/30: a ParamMod with a note id is per voice. An older bridge would
// apply the amount to every voice in the instrument.
// 30/31: Event::Kind::NoteExpression (a voice's tuning, pressure ...). An
// older bridge would drop it.
// 31/32: KeepRun hands the bridge the file it describes its plug-ins and its own crash in; the
// Create reply says nothing of the bridge's execution table any more.
#if defined(_WIN32)
inline constexpr std::uint32_t kVersion = 32;  // Windows runs one ahead: native control handles
#else
inline constexpr std::uint32_t kVersion = 31;
#endif
inline constexpr std::uint32_t kMaxChannels = 16;
// Auxiliary output channels carried (ADR-0021); a plug-in's further ones go
// to scratch in the bridge.
inline constexpr std::uint32_t kMaxAuxChannels = 128;
inline constexpr std::uint32_t kMaxAuxPorts = 128;
inline constexpr std::uint32_t kMaxParamClears = 4096;

// --- control plane -----------------------------------------------------------------

enum class Op : std::uint32_t {
    Create = 1,  // path, id, identity → info
    Activate,    // rate, min, max (+ memfd) → ok
    Deactivate,
    Params,  // → [ParamInfo]
    ParamValue,
    ParamText,
    ParamFromText,
    SetParam,
    Latency,  // → u32 latency, u32 tail, u8 reportsTail
    SemanticSchema,
    GetPatch,
    SetPatch,
    Describe,
    SaveState,
    LoadState,
    Service,  // serviceMainThread → didWork, notifications, log lines, needsAudioFlush
    Destroy,
    // The two parameter domains a VST3 has (identity for CLAP): main-thread
    // conversions for a host that holds a value in the other domain. Appended
    // so the numbers of the ops above do not change.
    NormalizedParam,  // id, plain → normalized
    PlainParam,       // id, normalized → plain
    // Native editor: X11/Win32 embedded; Cocoa floats in a bridge-owned window.
    EditorOpen,       // u8 parent kind, u64 parent handle, f64 scale, frame → u32 width, u32
                      // height, u8 resizable
    EditorResize,     // u32 width, u32 height → the accepted size (as EditorOpen)
    EditorClose,      // → frame (the window's final one)
    EditorRequests,   // → u8 resize, u8 closed, u32 width, u32 height, u8 show, u8 hide, frame
    TakeIdleOutputs,  // → u64 dropped, u32 count, [OutputEvent]
    SubscribeNotifications,  // process id 0: u32 version (+ eventfd) → u32 version
    AckNotifications,        // process id 0: no payload → u32 count, [u32 instance]
    PluginStatus,            // no payload → JSON text (null if unsupported)
    FactoryPatches,          // no payload → canonical patch array JSON text
    EditorScale,             // f64 scale → the size for the window (as EditorOpen)
    KeepRun,                 // process id 0: u32 record version (+ the run's file) → ok
    NoteNames,               // no payload → JSON array of {key, name[, channel, port]}
};

enum class Reply : std::uint32_t { Ok = 0, Error = 1 };

// Byte-oriented encoding of the payloads.
class Writer {
  public:
    std::vector<std::uint8_t> bytes;
    void u8(std::uint8_t v) { bytes.push_back(v); }
    void u32(std::uint32_t v) { raw(&v, 4); }
    void u16(std::uint16_t v) { raw(&v, 2); }
    void i16(std::int16_t v) { raw(&v, 2); }
    void i32(std::int32_t v) { raw(&v, 4); }
    void u64(std::uint64_t v) { raw(&v, 8); }
    void i64(std::int64_t v) { raw(&v, 8); }
    void f64(double v) { raw(&v, 8); }
    void str(std::string_view s) {
        u32(static_cast<std::uint32_t>(s.size()));
        raw(s.data(), s.size());
    }
    void blob(const std::vector<std::uint8_t>& b) {
        u32(static_cast<std::uint32_t>(b.size()));
        raw(b.data(), b.size());
    }
    void error(const Error& e) {
        str(e.code);
        str(e.message);
        str(e.path);
        str(e.hint);
        u32(static_cast<std::uint32_t>(e.details.size()));
        for (const auto& detail : e.details) error(detail);
    }

  private:
    void raw(const void* p, std::size_t n) {
        if (!n) return;
        const auto* b = static_cast<const std::uint8_t*>(p);
        bytes.insert(bytes.end(), b, b + n);
    }
};

class Reader {
  public:
    Reader(const std::uint8_t* data, std::size_t size)
        : p_(size ? data : &empty_), end_(p_ + size) {}
    bool ok() const { return ok_; }
    void fail() { ok_ = false; }
    bool done() const { return ok_ && p_ == end_; }
    void skipString() {
        const auto n = u32();
        skip(n);
    }
    void skip(std::size_t n) {
        if (!ok_ || static_cast<std::size_t>(end_ - p_) < n)
            ok_ = false;
        else
            p_ += n;
    }
    std::uint8_t u8() {
        std::uint8_t v = 0;
        raw(&v, 1);
        return v;
    }
    std::uint32_t u32() {
        std::uint32_t v = 0;
        raw(&v, 4);
        return v;
    }
    std::uint16_t u16() {
        std::uint16_t v = 0;
        raw(&v, 2);
        return v;
    }
    std::int16_t i16() {
        std::int16_t v = 0;
        raw(&v, 2);
        return v;
    }
    std::int32_t i32() {
        std::int32_t v = 0;
        raw(&v, 4);
        return v;
    }
    std::int64_t i64() {
        std::int64_t v = 0;
        raw(&v, 8);
        return v;
    }
    std::uint64_t u64() {
        std::uint64_t v = 0;
        raw(&v, 8);
        return v;
    }
    double f64() {
        double v = 0;
        raw(&v, 8);
        return v;
    }
    std::string str() {
        const std::uint32_t n = u32();
        if (!ok_ || static_cast<std::size_t>(end_ - p_) < n) {
            ok_ = false;
            return {};
        }
        std::string s(reinterpret_cast<const char*>(p_), n);
        p_ += n;
        return s;
    }
    std::vector<std::uint8_t> blob() {
        const std::uint32_t n = u32();
        if (!ok_ || static_cast<std::size_t>(end_ - p_) < n) {
            ok_ = false;
            return {};
        }
        std::vector<std::uint8_t> b(p_, p_ + n);
        p_ += n;
        return b;
    }
    Error error(unsigned depth = 0) {
        if (depth >= 32) {
            ok_ = false;
            return {};
        }
        std::string code = str(), message = str(), path = str(), hint = str();
        Error result(std::move(code), std::move(message), std::move(path), std::move(hint));
        const auto count = u32();
        if (count > static_cast<std::size_t>(end_ - p_) / 20) {
            ok_ = false;
            return result;
        }
        for (std::uint32_t i = 0; i < count && ok_; ++i) result.details.push_back(error(depth + 1));
        return result;
    }

  private:
    void raw(void* out, std::size_t n) {
        if (!ok_ || static_cast<std::size_t>(end_ - p_) < n) {
            ok_ = false;
            return;
        }
        std::memcpy(out, p_, n);
        p_ += n;
    }
    inline static constexpr std::uint8_t empty_ = 0;
    const std::uint8_t* p_;
    const std::uint8_t* end_;
    bool ok_ = true;
};

void writeOutputEvent(Writer& writer, const OutputEvent& event);
OutputEvent readOutputEvent(Reader& reader);

// An optional editor window frame: u8 present, i32 x, i32 y, u32 width, u32 height
// (17 bytes, fields zero when absent). Sizes beyond kMaxEditorFrame are invalid.
inline constexpr std::uint32_t kMaxEditorFrame = 1u << 20;
inline void writeFrame(Writer& w, const std::optional<Instance::EditorFrame>& f) {
    w.u8(f ? 1 : 0);
    w.i32(f ? f->x : 0);
    w.i32(f ? f->y : 0);
    w.u32(f ? f->width : 0);
    w.u32(f ? f->height : 0);
}
// The reader is left not ok when the flag or a size is out of range.
inline std::optional<Instance::EditorFrame> readFrame(Reader& r) {
    const auto present = r.u8();
    Instance::EditorFrame f;
    f.x = r.i32();
    f.y = r.i32();
    f.width = r.u32();
    f.height = r.u32();
    if (present > 1 || f.width > kMaxEditorFrame || f.height > kMaxEditorFrame ||
        (!present && (f.x || f.y || f.width || f.height)))
        r.fail();
    return present == 1 ? std::optional<Instance::EditorFrame>(f) : std::nullopt;
}
bool validRequest(Op op, Reader r);
bool validReply(Op op, Reader r);

}  // namespace supple::host::bridge
