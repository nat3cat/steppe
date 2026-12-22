// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
//
// What a Program holds beside its description and hooks (internal): its
// instances' layout, and the MIR context that owns its code.
#pragma once

#include <memory>
#include <span>
#include <string>
#include <vector>

#include "model.h"
#include "supple/script_program.hpp"

namespace supple::scriptc {

struct ProgramData {
    std::string typeName;
    int size = 0, align = 8;
    std::vector<ObjectSlot> objects;
    std::vector<InitialValue> initial;
    std::vector<MemberSpare> memberSpares;
    std::vector<ParamSlot> paramSlots;
    std::vector<SourceSlot> sourceSlots;
    // Ranges of the prepared instance to restore. Each covers whole
    // runtime objects in the immutable layout above. Empty = full copy.
    struct CopyRange {
        int begin, end;
        std::span<const ObjectSlot> objects;
        void copy(void* dst, const void* src) const;
    };
    std::vector<CopyRange> audioCopy;
    std::vector<std::string> audioStateMembers;
    // String literals the code points at.
    std::vector<std::unique_ptr<std::string>> strings;
    void* mir = nullptr;  // MIR_context_t: owns the code
    bool generator = false;
    bool interpreted = false;
    std::string listing;
    std::vector<std::unique_ptr<unsigned char[]>> prototypes;  // images of locals' starting state
};

struct CompileOptions {
    bool interpret = false;
    int optimize = 2;
    bool listing = false;
};

// Generates code for an analysed unit. A failure inside MIR (a compiler bug)
// becomes a diagnostic.
std::shared_ptr<const Program> generate(Unit& unit, Analysis& analysis,
                                        const CompileOptions& options, Diagnostics& diags);

}  // namespace supple::scriptc
