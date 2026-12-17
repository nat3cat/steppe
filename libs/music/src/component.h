// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#pragma once
#include <supple/base/result.h>
#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vector>

// A reusable sample processor written by the musician in a small, straight-
// line subset of C++ (docs/specs/music-components.md, ADR-0152). The parser
// checks the text once and keeps two things: a canonical spelling for the
// score and the project, and a list of verified instructions. The renderer
// steps the instructions; the Script Player writer prints them with names it
// is given. Nothing the musician typed reaches the generated script.
namespace supple::music::detail {

inline constexpr const char* kComponentCode = "music.component";

struct Component {
    static constexpr std::size_t kMaxSource = 4096;  // bytes of component text
    static constexpr int kMaxInputs = 4;
    static constexpr int kMaxState = 16;
    static constexpr int kMaxInstructions = 128;
    static constexpr int kMaxDepth = 32;  // nested parentheses, calls and signs
    static constexpr std::size_t kMaxName = 63;
    static constexpr double kTiny = 1e-30;  // smaller state settles to zero

    // Register file of one step. Each instruction writes its own register.
    static constexpr int kInputBase = 0;
    static constexpr int kStateBase = kInputBase + kMaxInputs;
    static constexpr int kRate = kStateBase + kMaxState;
    static constexpr int kTempBase = kRate + 1;
    static constexpr int kRegisters = kTempBase + kMaxInstructions;

    enum class Fn : std::uint8_t {
        Const,
        Add,
        Sub,
        Mul,
        Div,
        Neg,
        Sin,
        Cos,
        Tan,
        Asin,
        Acos,
        Atan,
        Atan2,
        Sinh,
        Cosh,
        Tanh,
        Exp,
        Exp2,
        Log,
        Log2,
        Log10,
        Pow,
        Sqrt,
        Cbrt,
        Floor,
        Ceil,
        Trunc,
        Round,
        Fmod,
        Hypot,
        Abs,
        Min,
        Max,
        Clamp,
        Lerp,
        Sign,
        Mtof,
        Ftom
    };
    struct Instruction {
        Fn fn = Fn::Const;
        std::uint8_t a = 0, b = 0, c = 0;  // operand registers
        double value = 0;                  // Const only
        bool operator==(const Instruction&) const = default;
    };

    std::string name;                 // struct name
    std::vector<std::string> inputs;  // process() parameters, in order
    std::vector<std::string> fields;  // state fields, in declaration order
    std::vector<double> init;         // initial value of each field
    std::string canonical;            // reparses to an identical Component
    std::vector<Instruction> code;
    std::vector<std::uint8_t> next;  // register holding each field's new value
    std::uint8_t result = 0;         // register returned by process()

    // Same canonical text means same names, constants and instructions.
    bool operator==(const Component& other) const { return canonical == other.canonical; }
    std::size_t instructionCount() const { return code.size(); }

    // Put every field back to its initial value.
    void reset(std::span<double> state) const noexcept;

    // One sample. `state` holds fields.size() values, `in` inputs.size()
    // values. Fields write together after the return value is computed. When
    // the output or a written field is not finite, the output is 0 and every
    // field returns to its initial value. Then each field smaller in
    // magnitude than kTiny becomes 0. No allocation.
    double step(std::span<double> state, std::span<const double> in, double rate) const noexcept;

    // Names the caller generates for one use of the component in a script.
    struct Names {
        std::vector<std::string> inputs;  // expressions, one per input
        std::vector<std::string> state;   // lvalues like `s.c3_0`, one per field
        std::string rate = "rate";        // expression for the sample rate
        std::string prefix;               // unique prefix for temporaries, e.g. `c3_`
        std::string output;               // new `const double` holding the output
    };
    // Script Player statements that do exactly what step() does, one per
    // line, each starting with `indent`. Every identifier is one of `names`
    // or the prefix followed by generated digits. Rejects names that are not
    // plain generated identifiers or simple expressions.
    Result<std::string> writeBody(const Names& names, std::string_view indent = "") const;

    // The canonical text as a double-quoted Lua string literal.
    std::string luaLiteral() const;
};

// Check component text. Errors carry code music.component, a hint and a
// line and column counted from the start of `source`.
Result<Component> parseComponent(std::string_view source);

}  // namespace supple::music::detail
