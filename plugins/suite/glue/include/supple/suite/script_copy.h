// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
//
// A script's plugin struct as the main thread runs it, apart from the audio
// code's: for its editor (editor(), draw(), pointer()) and for noteNames().
// It holds the runtime record and what such code reaches through that record:
// text, parameter names, and the edits and notes pointer() makes. Main thread
// only.
#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <memory>
#include <utility>
#include <vector>

#include "core/Definition.h"
#include "core/Param.h"
#include "supple/script_code.h"
#include "supple/script_files.h"
#include "supple/script_runtime.h"

namespace supple::suite {

namespace S = supple::script;
namespace D = supple::script::detail;

class ScriptCopy final : public D::EditorServices {
  public:
    ScriptCopy(std::shared_ptr<const D::Code> code, const ParamTable& table, double sampleRate)
        : code_(std::move(code)), table_(table), self_(code_->create()), text_(kTextRoom) {
        record_.sampleRate = sampleRate > 0.0 ? sampleRate : 48000.0;
        record_.editor = this;
        D::Instance::bind(*static_cast<S::Plugin*>(self_), &record_);
        for (const D::FileModel& f : code_->files())
            if (f.kind != D::FileModel::Kind::Impulse)
                files_.push_back({f.id, static_cast<unsigned char*>(self_) + f.offset, {}});
        for (const D::ParamModel& m : code_->params()) {
            const int i = table.indexOf(m.id);
            if (i < 0) continue;
            auto* p = reinterpret_cast<S::Param*>(static_cast<unsigned char*>(self_) + m.offset);
            D::ParamBinding::setSlot(*p, i);
            const ParamDef& def = table.at(static_cast<size_t>(i));
            D::ParamBinding::setRange(*p, def.min, def.is(pflag::kOffAtMin));
            params_.push_back({p, static_cast<size_t>(i)});
        }
    }
    ~ScriptCopy() { code_->destroy(self_); }
    ScriptCopy(const ScriptCopy&) = delete;
    ScriptCopy& operator=(const ScriptCopy&) = delete;

    const D::Code& code() const { return *code_; }
    void* self() const { return self_; }
    const D::Status& status() const { return record_.status; }

    // Every Param to `plain(its definition, its table index)`.
    template <class Plain>
    void setParams(Plain plain) {
        for (const auto& [param, index] : params_)
            D::ParamBinding::setValue(*param, plain(table_.at(index), index), false);
    }

    // Pin one immutable source per slot. The worker can finish another
    // load at any time, including in the middle of a paint or a gesture.
    template <class GetPreview>
    bool refreshFiles(GetPreview preview) {
        bool changed = false;
        for (auto& f : files_) {
            auto next = preview(f.id);
            if (next == f.samples) continue;
            f.samples = std::dynamic_pointer_cast<const D::MeasuredAudio>(std::move(next));
            D::FileBinding::bindAudio(f.member, f.samples.get());
            changed = true;
        }
        return changed;
    }

    // A hook, in the copy, on its budget. False when it was stopped.
    bool run(D::Hooks::UiHook hook, void* object) {
        used_ = 0;
        D::CurrentScope scope(&record_);
        record_.budget = kBudget;
        const std::uint32_t before = record_.status.budgetExceeded.load(std::memory_order_relaxed);
        hook(&record_, self_, object);
        return record_.status.budgetExceeded.load(std::memory_order_relaxed) == before;
    }

    // --- D::EditorServices ---
    char* text(int bytes) override {
        if (bytes <= 0 || used_ + bytes > kTextRoom) return nullptr;
        char* at = text_.data() + used_;
        used_ += bytes;
        return at;
    }
    const char* paramText(int slot, double value) override {
        if (slot < 0 || static_cast<size_t>(slot) >= table_.count()) return "";
        const ParamDef& def = table_.at(static_cast<size_t>(slot));
        char* out = text(64);
        if (!out) return "";
        formatValue(def, toHost(def, value), out, 64);
        return out;
    }
    const char* paramName(int slot) override {
        if (slot < 0 || static_cast<size_t>(slot) >= table_.count()) return "";
        return table_.at(static_cast<size_t>(slot)).name;
    }
    double paramNormalized(int slot, double value) override {
        if (slot < 0 || static_cast<size_t>(slot) >= table_.count()) return 0.0;
        const ParamDef& def = table_.at(static_cast<size_t>(slot));
        return toNormalized(def, sanitizeHost(def, toHost(def, value)));
    }
    void editParam(int slot, Edit kind, double value) override {
        if (!editing_ || slot < 0 || static_cast<size_t>(slot) >= table_.count()) return;
        const auto index = static_cast<size_t>(slot);
        const ParamDef& def = table_.at(index);
        if (def.isOutput() || (kind != Edit::Default && !std::isfinite(value))) return;
        const double host = sanitizeHost(def, kind == Edit::Value      ? toHost(def, value)
                                              : kind == Edit::Position ? fromNormalized(def, value)
                                                                       : hostDefault(def));
        for (const auto& [param, i] : params_)
            if (i == index) D::ParamBinding::setValue(*param, toPlain(def, host), false);
        for (Edited& e : edits_)
            if (e.index == index) {
                e.host = host;
                return;
            }
        edits_.push_back({index, host});
    }

    // pointer()'s edits, taken while allowed: each parameter's last.
    struct Edited {
        size_t index;  // in the table
        double host;
    };
    void allowEdits(bool on) { editing_ = on; }
    std::vector<Edited> takeEdits() { return std::exchange(edits_, {}); }

    // pointer()'s notes, taken while edits are allowed, in order.
    struct Note {
        int key;
        double velocity;
        bool on;
    };
    void playNote(int key, double velocity, bool on) override {
        if (!editing_ || key < 0 || key > 127) return;
        notes_.push_back({key, std::isfinite(velocity) ? std::clamp(velocity, 0.0, 1.0) : 0.0, on});
    }
    std::vector<Note> takeNotes() { return std::exchange(notes_, {}); }

  private:
    // Loop iterations a hook may take: an audio hook's.
    static constexpr std::int64_t kBudget = std::int64_t{1} << 26;
    // Text a hook may make (format(), Param::text()) before it runs out.
    static constexpr int kTextRoom = 32 * 1024;

    std::shared_ptr<const D::Code> code_;
    const ParamTable& table_;
    void* self_;
    D::Instance record_;
    std::vector<std::pair<S::Param*, size_t>> params_;  // each Param member, and its table index
    struct File {
        std::uint32_t id;
        void* member;
        std::shared_ptr<const D::MeasuredAudio> samples;
    };
    std::vector<File> files_;
    std::vector<char> text_;
    int used_ = 0;
    bool editing_ = false;
    std::vector<Edited> edits_;
    std::vector<Note> notes_;
};

}  // namespace supple::suite
