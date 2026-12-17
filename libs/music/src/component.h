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
    static constexpr double kTiny = 1e-30;            // smaller state settles to zero
    static constexpr int kMaxDelays = 8;              // delay() calls, one lane each
    static constexpr double kMaxDelaySeconds = 0.25;  // largest maxSeconds literal
    static constexpr double kMaxFeedback = 0.999;     // delay feedback is clamped to ±this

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
        Ftom,
        Delay  // a input, b seconds, c lane, value max seconds, feedback register or -1
    };
    struct Instruction {
        Fn fn = Fn::Const;
        std::uint8_t a = 0, b = 0, c = 0;  // operand registers (Delay: c is the lane)
        double value = 0;                  // Const value; Delay max seconds
        int feedback = -1;                 // Delay: feedback register, or -1 for none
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
    // Max seconds of each delay() call, in order of occurrence. Lane k of a
    // use is the caller's base + k. Empty when the component has no delay.
    std::vector<double> delays;

    // Same canonical text means same names, constants and instructions.
    bool operator==(const Component& other) const { return canonical == other.canonical; }
    std::size_t instructionCount() const { return code.size(); }

    // Put every field back to its initial value.
    void reset(std::span<double> state) const noexcept;

    // Delay memory the caller owns, reached without allocation. At each
    // delay() call step() calls read(context, base + k, samples) and then
    // push(context, base + k, x), k being the call's lane. `samples` is
    // max(min(seconds * rate, maxSeconds * rate), 0), or 0 when that is not
    // finite. `x` is the input, or, for delay(in, seconds, maxSeconds,
    // feedback), in + clamp(feedback, -kMaxFeedback, kMaxFeedback) * d with
    // d the value read; 0 when that is not finite. The call returns d.
    struct DelayLanes {
        void* context = nullptr;
        double (*read)(void* context, std::size_t lane, double samples) noexcept = nullptr;
        void (*push)(void* context, std::size_t lane, double value) noexcept = nullptr;
        std::size_t base = 0;
    };

    // One sample. `state` holds fields.size() values, `in` inputs.size()
    // values. Fields write together after the return value is computed. When
    // the output or a written field is not finite, the output is 0 and every
    // field returns to its initial value. Then each field smaller in
    // magnitude than kTiny becomes 0. No allocation. A component with
    // delays and no `lanes` (or one without read or push) returns 0 and
    // puts every field back to its initial value without running.
    double step(std::span<double> state, std::span<const double> in, double rate,
                const DelayLanes* lanes = nullptr) const noexcept;

    // Names the caller generates for one use of the component in a script.
    struct Names {
        std::vector<std::string> inputs;  // expressions, one per input
        std::vector<std::string> state;   // lvalues like `s.c3_0`, one per field
        std::string rate = "rate";        // expression for the sample rate
        std::string prefix;               // unique prefix for temporaries, e.g. `c3_`
        std::string output;               // new `const double` holding the output
        // Only for a component with delays, which needs `delays` set:
        std::string delays;         // object with read and push, e.g. `delays`
        std::string voice = "v";    // first argument of read and push
        std::size_t delayBase = 0;  // lane of this use's first delay
    };
    // Script Player statements that do exactly what step() does, one per
    // line, each starting with `indent`. Every identifier is one of `names`
    // or the prefix followed by generated letters and digits, plus the
    // builtins (isFinite, abs, clamp, ...). Rejects names that are not
    // plain generated identifiers or simple expressions. A delay call
    // reads `<delays>.read(<voice>, <lane>, samples)` and then
    // `<delays>.push(<voice>, <lane>, x)` (x as step() computes it), with lane delayBase + k
    // printed as a number. A component without delays writes the same body it always did, whatever
    // the delay names hold.
    Result<std::string> writeBody(const Names& names, std::string_view indent = "") const;

    // The canonical text as a double-quoted Lua string literal.
    std::string luaLiteral() const;
};

// Check component text. Errors carry code music.component, a hint and a
// line and column counted from the start of `source`.
Result<Component> parseComponent(std::string_view source);

}  // namespace supple::music::detail
