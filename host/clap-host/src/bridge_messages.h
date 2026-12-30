// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// Internal: what the host asks of a bridge and what it answers (the control plane, ADR-0013).
// Each request is a struct that names its reply; bridge_codec.h turns both into bytes,
// bridge_transport.h carries them. Audio does not come this way (bridge_memory.h).
#pragma once

#include <cstdint>
#include <limits>
#include <optional>
#include <string>
#include <tuple>
#include <vector>

#include "bridge_codec.h"
#include "supple/base/native_window.h"
#include "supple/host/instance.h"
#include "supple/host/presets.h"

namespace supple::host::bridge {

// Raised with any change to a message, to the shared memory or to what either means. A bridge
// runs only with the host it was built with; Subscribe, which every version starts with and
// which never changes, tells the two apart.
inline constexpr std::uint32_t kVersion = 39;

inline constexpr std::uint32_t kMaxChannels = 64;  // of the main input, main output and key
// A plug-in's further auxiliary output channels go to scratch in the bridge.
inline constexpr std::uint32_t kMaxAuxChannels = 128;
// 127 ports past the main one, and a main output's own channels past its pair, two to a port.
inline constexpr std::uint32_t kMaxAuxPorts = 158;
inline constexpr std::uint32_t kMaxParamClears = 4096;
inline constexpr std::uint32_t kMaxEditorFrame = 1u << 20;  // a side of a window

enum class Op : std::uint32_t {
    Create = 1,
    Activate,
    Deactivate,
    Params,
    ParamValue,
    ParamText,
    ParamFromText,
    SetParam,
    Latency,
    SemanticSchema,
    GetPatch,
    SetPatch,
    Describe,
    SaveState,
    LoadState,
    Service,
    Destroy,
    NormalizedParam,
    PlainParam,
    EditorOpen,
    EditorResize,
    EditorClose,
    EditorRequests,
    TakeIdleOutputs,
    Subscribe,
    Acknowledge,
    PluginStatus,
    FactoryPatches,
    EditorScale,
    KeepRun,
    NoteNames,
    Programs,
    LoadPreset,
};

// --- the host's own types ---------------------------------------------------------------------

inline auto fields(Wire, HostIdentity& h) { return std::tie(h.name, h.vendor, h.url, h.version); }
inline auto fields(Wire, AudioPortInfo& p) { return std::tie(p.name, p.channels); }
inline auto fields(Wire, PluginPorts& p) {
    return std::tie(p.in, p.out, p.outPastPair, p.key, p.aux, p.acceptsNotes, p.outputsNotes);
}
inline bool acceptable(Wire, const PluginPorts& p) { return p.aux.size() <= kMaxAuxPorts; }
inline auto fields(Wire, ParamInfo& p) {
    return std::tie(p.id, p.name, p.module, p.min, p.max, p.def, p.flags);
}
inline auto fields(Wire, NoteNameInfo& n) { return std::tie(n.name, n.port, n.channel, n.key); }
inline bool acceptable(Wire, const NoteNameInfo& n) {
    return !n.name.empty() && n.key >= -1 && n.key <= 127;
}
inline auto fields(Wire, NativePreset& p) {
    return std::tie(p.kind, p.name, p.group, p.factory, p.location, p.key);
}
inline bool acceptable(Wire, const NativePreset& p) {
    return p.kind <= NativePreset::Kind::ClapInternal;
}
inline auto fields(Wire, OutputEvent& e) {
    return std::tie(e.kind, e.time, e.paramId, e.value, e.noteId, e.flags, e.port, e.channel,
                    e.key);
}
// Only what a flush puts out travels in a message; notes and MIDI belong to a block.
inline bool acceptable(Wire, const OutputEvent& e) { return e.kind <= OutputEvent::Kind::NoteEnd; }
inline auto fields(Wire, Instance::IdleOutputs& o) { return std::tie(o.dropped, o.events); }
inline bool acceptable(Wire, const Instance::IdleOutputs& o) {
    return o.events.size() <= Instance::IdleOutputs::kCapacity;
}
inline auto fields(Wire, Instance::Notifications::ParamClear& c) { return std::tie(c.id, c.flags); }
inline auto fields(Wire, Instance::Notifications& n) {
    return std::tie(n.stateDirty, n.paramsRescan, n.latencyChanged, n.semanticChanged,
                    n.tailChanged, n.restartError, n.paramsClear, n.paramsRescanFlags,
                    n.droppedEvents);
}
inline bool acceptable(Wire, const Instance::Notifications& n) {
    return n.paramsClear.size() <= kMaxParamClears;
}
inline auto fields(Wire, Instance::EditorSize& s) {
    return std::tie(s.width, s.height, s.resizable);
}
inline auto fields(Wire, EditorFrame& f) { return std::tie(f.x, f.y, f.width, f.height); }
inline bool acceptable(Wire, const EditorFrame& f) {
    return f.width <= kMaxEditorFrame && f.height <= kMaxEditorFrame;
}
inline auto fields(Wire, Instance::EditorKey& k) { return std::tie(k.key, k.modifiers); }
inline auto fields(Wire, Instance::EditorRequests& q) {
    return std::tie(q.resize, q.closed, q.show, q.hide, q.width, q.height, q.frame, q.keys);
}
inline bool acceptable(Wire, const Instance::EditorRequests& q) {
    return q.keys.size() <= Instance::EditorRequests::kMaxKeys;
}
inline auto fields(Wire, NativeWindow& w) { return std::tie(w.kind, w.handle); }
// A floating editor's parent is the number of the window it stays above, or 0.
inline bool acceptable(Wire, const NativeWindow& w) {
    return w.kind <= NativeWindow::Kind::Floating &&
           (w.kind != NativeWindow::Kind::Floating ||
            w.handle <= std::numeric_limits<std::uint32_t>::max());
}

// --- messages ---------------------------------------------------------------------------------

struct Nothing {};
inline auto fields(Wire, Nothing&) { return std::tie(); }

namespace msg {

// To the bridge itself, with instance 0.

// The first request. The descriptor (POSIX) or event (Windows) sent with it is what the bridge
// signals when an instance has something new. Answers the bridge's version.
struct Subscribe {
    static constexpr Op kOp = Op::Subscribe;
    using Reply = std::uint32_t;
    std::uint32_t version = kVersion;
};
inline auto fields(Wire, Subscribe& m) { return std::tie(m.version); }

// The host has seen the signal; answers the instances that caused it, each once.
struct Acknowledge : Nothing {
    static constexpr Op kOp = Op::Acknowledge;
    using Reply = std::vector<std::uint32_t>;
};

// The file sent with it is where the bridge describes its plug-ins and its own
// crash. `version` is the record's.
struct KeepRun {
    static constexpr Op kOp = Op::KeepRun;
    using Reply = Nothing;
    std::uint32_t version = 0;
};
inline auto fields(Wire, KeepRun& m) { return std::tie(m.version); }

struct Created {
    std::uint32_t instance = 0;  // the id every later request carries; never 0
    PluginPorts ports;
    bool semantic = false, editor = false;
};
inline auto fields(Wire, Created& m) { return std::tie(m.instance, m.ports, m.semantic, m.editor); }
inline bool acceptable(Wire, const Created& m) { return m.instance != 0; }
struct Create {
    static constexpr Op kOp = Op::Create;
    using Reply = Created;
    std::string path, id, format;
    HostIdentity host;
};
inline auto fields(Wire, Create& m) { return std::tie(m.path, m.id, m.format, m.host); }

// To one instance. One that changes what Service would answer says so: the host then looks
// again without being told.
struct Changing {
    static constexpr bool kChanges = true;
};

// The shared memory is sent with it; its Header says how it is laid out. Windows also gives the
// bridge the two events that ring it. Answers the ports the plug-in settled on.
struct Activate : Changing {
    static constexpr Op kOp = Op::Activate;
    using Reply = PluginPorts;
    double sampleRate = 0;
    std::uint32_t minFrames = 0, maxFrames = 0;
    std::uint32_t memorySize = 0;
    std::uint64_t requestEvent = 0, doneEvent = 0;
    RenderMode mode = RenderMode::Realtime;
};
inline auto fields(Wire, Activate& m) {
    return std::tie(m.sampleRate, m.minFrames, m.maxFrames, m.memorySize, m.requestEvent,
                    m.doneEvent, m.mode);
}
inline bool acceptable(Wire, const Activate& m) { return m.mode <= RenderMode::Offline; }
struct Deactivate : Nothing, Changing {
    static constexpr Op kOp = Op::Deactivate;
    using Reply = Nothing;
};
struct Destroy : Nothing {
    static constexpr Op kOp = Op::Destroy;
    using Reply = Nothing;
};

struct Delays {
    std::uint32_t latency = 0, tail = 0;
    bool reportsTail = false;
    // Instance::activations() and activeLatency() in the bridge, which restarts it by itself.
    std::uint32_t activations = 0, activeLatency = 0;
    bool operator==(const Delays&) const = default;
};
inline auto fields(Wire, Delays& m) {
    return std::tie(m.latency, m.tail, m.reportsTail, m.activations, m.activeLatency);
}
struct Latency : Nothing {
    static constexpr Op kOp = Op::Latency;
    using Reply = Delays;
};

struct Params : Nothing {
    static constexpr Op kOp = Op::Params;
    using Reply = std::vector<ParamInfo>;
};
struct ParamValue {
    static constexpr Op kOp = Op::ParamValue;
    using Reply = double;
    std::uint32_t id = 0;
};
inline auto fields(Wire, ParamValue& m) { return std::tie(m.id); }
// Four that take a parameter and a value.
template <Op kWhich, class Answer>
struct WithValue {
    static constexpr Op kOp = kWhich;
    using Reply = Answer;
    std::uint32_t id = 0;
    double value = 0;
};
template <Op kWhich, class Answer>
auto fields(Wire, WithValue<kWhich, Answer>& m) {
    return std::tie(m.id, m.value);
}
using ParamText = WithValue<Op::ParamText, std::string>;
using NormalizedParam = WithValue<Op::NormalizedParam, double>;  // of a plain value
using PlainParam = WithValue<Op::PlainParam, double>;            // of a normalized one
struct SetParam : WithValue<Op::SetParam, Nothing>, Changing {};
struct ParamFromText {
    static constexpr Op kOp = Op::ParamFromText;
    using Reply = double;
    std::uint32_t id = 0;
    std::string text;
};
inline auto fields(Wire, ParamFromText& m) { return std::tie(m.id, m.text); }

// Documents, as JSON text. The bridge has checked each; the plug-in's status is "null" when it
// offers none.
template <Op kWhich>
struct Document : Nothing {
    static constexpr Op kOp = kWhich;
    using Reply = std::string;
};
using SemanticSchema = Document<Op::SemanticSchema>;
using PluginStatus = Document<Op::PluginStatus>;
using FactoryPatches = Document<Op::FactoryPatches>;
template <Op kWhich>
struct PatchDocument {
    static constexpr Op kOp = kWhich;
    using Reply = std::string;
    bool changedOnly = false;
};
template <Op kWhich>
auto fields(Wire, PatchDocument<kWhich>& m) {
    return std::tie(m.changedOnly);
}
using GetPatch = PatchDocument<Op::GetPatch>;
using Describe = PatchDocument<Op::Describe>;
struct SetPatch : Changing {
    static constexpr Op kOp = Op::SetPatch;
    using Reply = Nothing;
    std::string json;
    std::uint32_t mode = 0;
};
inline auto fields(Wire, SetPatch& m) { return std::tie(m.json, m.mode); }
struct NoteNames : Nothing {
    static constexpr Op kOp = Op::NoteNames;
    using Reply = std::vector<NoteNameInfo>;
};

struct SaveState : Nothing {
    static constexpr Op kOp = Op::SaveState;
    using Reply = Bytes;
};
struct LoadState : Changing {
    static constexpr Op kOp = Op::LoadState;
    using Reply = Nothing;
    Bytes state;
};
inline auto fields(Wire, LoadState& m) { return std::tie(m.state); }
struct Programs : Nothing {
    static constexpr Op kOp = Op::Programs;
    using Reply = std::vector<NativePreset>;
};
struct LoadPreset : Changing {
    static constexpr Op kOp = Op::LoadPreset;
    using Reply = Nothing;
    NativePreset preset;
};
inline auto fields(Wire, LoadPreset& m) { return std::tie(m.preset); }

// Runs the instance's main-thread work and answers all that is new since the last answer.
struct Serviced {
    bool did = false;
    Instance::Notifications notes;
    std::vector<std::string> log;
    bool processRequested = false, needsAudioFlush = false;
    bool restartPending = false;  // waits for processing to stop
    Delays delays;                // which a restart may have changed
};
inline auto fields(Wire, Serviced& m) {
    return std::tie(m.did, m.notes, m.log, m.processRequested, m.needsAudioFlush, m.restartPending,
                    m.delays);
}
struct Service : Nothing {
    static constexpr Op kOp = Op::Service;
    using Reply = Serviced;
};
struct TakeIdleOutputs : Nothing {
    static constexpr Op kOp = Op::TakeIdleOutputs;
    using Reply = Instance::IdleOutputs;
};

// The editor: in the host's window (X11, Win32), or in one of the bridge's own, which opens at
// `frame` when it has one (Cocoa).
struct EditorOpen : Changing {
    static constexpr Op kOp = Op::EditorOpen;
    using Reply = Instance::EditorSize;
    NativeWindow parent;
    double scale = 1;
    std::optional<EditorFrame> frame;
};
inline auto fields(Wire, EditorOpen& m) { return std::tie(m.parent, m.scale, m.frame); }
struct EditorResize : Changing {
    static constexpr Op kOp = Op::EditorResize;
    using Reply = Instance::EditorSize;  // what the plug-in accepted
    std::uint32_t width = 0, height = 0;
};
inline auto fields(Wire, EditorResize& m) { return std::tie(m.width, m.height); }
struct EditorScale : Changing {
    static constexpr Op kOp = Op::EditorScale;
    using Reply = Instance::EditorSize;  // what the window should be
    double scale = 1;
};
inline auto fields(Wire, EditorScale& m) { return std::tie(m.scale); }
struct EditorClose : Nothing, Changing {
    static constexpr Op kOp = Op::EditorClose;
    using Reply = std::optional<EditorFrame>;  // where the bridge's own window was
};
struct EditorRequests : Nothing {
    static constexpr Op kOp = Op::EditorRequests;
    using Reply = Instance::EditorRequests;
};

}  // namespace msg

}  // namespace supple::host::bridge
