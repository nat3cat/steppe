// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "bridge_protocol.h"

#include <limits>

namespace supple::host::bridge {

void writeOutputEvent(Writer& w, const OutputEvent& e) {
    w.u8(static_cast<std::uint8_t>(e.kind));
    w.u32(e.time);
    w.u32(e.paramId);
    w.f64(e.value);
    w.i32(e.noteId);
    w.u32(e.flags);
    w.i16(e.port);
    w.i16(e.channel);
    w.i16(e.key);
}

OutputEvent readOutputEvent(Reader& r) {
    OutputEvent e;
    e.kind = static_cast<OutputEvent::Kind>(r.u8());
    e.time = r.u32();
    e.paramId = r.u32();
    e.value = r.f64();
    e.noteId = r.i32();
    e.flags = r.u32();
    e.port = r.i16();
    e.channel = r.i16();
    e.key = r.i16();
    return e;
}

bool validRequest(Op op, Reader r) {
    switch (op) {
        case Op::Create:
            for (int i = 0; i < 7; ++i) r.skipString();
            break;
        case Op::SubscribeNotifications:
            r.skip(4);
            break;
        case Op::AckNotifications:
            break;
        case Op::KeepRun:
            r.skip(4);  // the record's version; the file travels beside the frame
            break;
        case Op::Activate:
            r.skip(20);
#if defined(_WIN32)
            r.skip(16);  // duplicated request and done events
#endif
            break;
        case Op::ParamValue:
            r.skip(4);
            break;
        case Op::ParamText:
        case Op::SetParam:
        case Op::NormalizedParam:
        case Op::PlainParam:
            r.skip(12);
            break;
        case Op::ParamFromText:
            r.skip(4);
            r.skipString();
            break;
        case Op::GetPatch:
        case Op::Describe:
            r.skip(1);
            break;
        case Op::SetPatch:
            r.skipString();
            r.skip(4);
            break;
        case Op::LoadState:
            r.skipString();
            break;
        case Op::EditorOpen: {
            const auto kind = r.u8();
            if (kind > static_cast<std::uint8_t>(NativeWindow::Kind::Floating)) return false;
            const auto handle = r.u64();
            if (kind == static_cast<std::uint8_t>(NativeWindow::Kind::Floating) &&
                handle > std::numeric_limits<std::uint32_t>::max())
                return false;
            r.skip(8);
            (void)readFrame(r);
            break;
        }
        case Op::EditorResize:
        case Op::EditorScale:
            r.skip(8);
            break;
        case Op::Deactivate:
        case Op::Params:
        case Op::Latency:
        case Op::SemanticSchema:
        case Op::PluginStatus:
        case Op::FactoryPatches:
        case Op::NoteNames:
        case Op::SaveState:
        case Op::Service:
        case Op::Destroy:
        case Op::EditorClose:
        case Op::EditorRequests:
        case Op::TakeIdleOutputs:
            break;
        default:
            return false;
    }
    return r.done();
}

bool validReply(Op op, Reader r) {
    switch (op) {
        case Op::Create: {
            if (!r.u32()) return false;
            r.skip(16);
            const auto ports = r.u32();  // auxiliary outputs: name, channels
            if (ports > kMaxAuxPorts) return false;
            for (std::uint32_t i = 0; i < ports && r.ok(); ++i) {
                r.skipString();
                r.skip(4);
            }
            break;
        }
        case Op::Activate: {  // the settled widths: in, out, key, auxiliary outputs
            r.skip(12);
            const auto ports = r.u32();
            if (ports > kMaxAuxPorts) return false;
            for (std::uint32_t i = 0; i < ports && r.ok(); ++i) {
                r.skipString();
                r.skip(4);
            }
            break;
        }
        case Op::Params: {
            const auto count = r.u32();
            for (std::uint32_t i = 0; i < count && r.ok(); ++i) {
                r.skip(4);
                r.skipString();
                r.skipString();
                r.skip(28);
            }
            break;
        }
        case Op::ParamValue:
        case Op::ParamFromText:
        case Op::NormalizedParam:
        case Op::PlainParam:
            r.skip(8);
            break;
        case Op::ParamText:
        case Op::SemanticSchema:
        case Op::PluginStatus:
        case Op::FactoryPatches:
        case Op::NoteNames:
        case Op::GetPatch:
        case Op::Describe:
        case Op::SaveState:
            r.skipString();
            break;
        case Op::Latency:
            r.skip(9);
            break;
        case Op::Service: {
            r.skip(10);                    // work/flags and paramsRescanFlags
            if (r.u8() > 1) return false;  // consumed request_process
            const auto clears = r.u32();
            if (clears > kMaxParamClears) return false;
            r.skip(static_cast<std::size_t>(clears) * 8);
            r.skip(5);  // droppedEvents, needsAudioFlush
            const auto lines = r.u32();
            for (std::uint32_t i = 0; i < lines && r.ok(); ++i) r.skipString();
            r.skip(10);  // latency, tail, reportsTail, restartPending
            if (r.u8()) (void)r.error();
            break;
        }
        case Op::EditorOpen:
        case Op::EditorResize:
        case Op::EditorScale:
            r.skip(9);
            break;
        case Op::EditorRequests:
            r.skip(12);
            (void)readFrame(r);
            break;
        case Op::EditorClose:
            (void)readFrame(r);
            break;
        case Op::TakeIdleOutputs: {
            (void)r.u64();
            const auto count = r.u32();
            if (count > Instance::IdleOutputs::kCapacity) return false;
            for (std::uint32_t i = 0; i < count && r.ok(); ++i) {
                const auto e = readOutputEvent(r);
                if (e.kind > OutputEvent::Kind::NoteEnd) return false;
            }
            break;
        }
        case Op::SubscribeNotifications:
            if (r.u32() != kVersion) return false;
            break;
        case Op::AckNotifications: {  // the instances with new captures
            const auto count = r.u32();
            for (std::uint32_t i = 0; i < count && r.ok(); ++i) r.skip(4);
            break;
        }
        case Op::KeepRun:
        case Op::Deactivate:
        case Op::SetParam:
        case Op::SetPatch:
        case Op::LoadState:
        case Op::Destroy:
            break;
        default:
            return false;
    }
    return r.done();
}

}  // namespace supple::host::bridge
