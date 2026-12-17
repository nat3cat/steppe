// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "component.h"
#include <supple/base/chars.h>
#include <supple/script_scalar.h>
#include <algorithm>
#include <bit>
#include <charconv>
#include <cmath>
#include <optional>

namespace supple::music::detail {
namespace {
using Fn = Component::Fn;
using std::string;
using std::string_view;

struct Builtin {
    string_view name;
    Fn fn;
    int arity;
};
// Script Player's double math (plugins/suite/runtime/include/supple/script.h).
constexpr Builtin kBuiltins[] = {
    {"sin", Fn::Sin, 1},     {"cos", Fn::Cos, 1},   {"tan", Fn::Tan, 1},
    {"asin", Fn::Asin, 1},   {"acos", Fn::Acos, 1}, {"atan", Fn::Atan, 1},
    {"atan2", Fn::Atan2, 2}, {"sinh", Fn::Sinh, 1}, {"cosh", Fn::Cosh, 1},
    {"tanh", Fn::Tanh, 1},   {"exp", Fn::Exp, 1},   {"exp2", Fn::Exp2, 1},
    {"log", Fn::Log, 1},     {"log2", Fn::Log2, 1}, {"log10", Fn::Log10, 1},
    {"pow", Fn::Pow, 2},     {"sqrt", Fn::Sqrt, 1}, {"cbrt", Fn::Cbrt, 1},
    {"floor", Fn::Floor, 1}, {"ceil", Fn::Ceil, 1}, {"trunc", Fn::Trunc, 1},
    {"round", Fn::Round, 1}, {"fmod", Fn::Fmod, 2}, {"hypot", Fn::Hypot, 2},
    {"abs", Fn::Abs, 1},     {"min", Fn::Min, 2},   {"max", Fn::Max, 2},
    {"clamp", Fn::Clamp, 3}, {"lerp", Fn::Lerp, 3}, {"sign", Fn::Sign, 1},
    {"mtof", Fn::Mtof, 1},   {"ftom", Fn::Ftom, 1}};

const Builtin* builtin(string_view name) {
    for (const auto& b : kBuiltins)
        if (b.name == name) return &b;
    return nullptr;
}
string_view fnName(Fn fn) {
    for (const auto& b : kBuiltins)
        if (b.fn == fn) return b.name;
    return {};
}

// Words a name may not take: C++ keywords and the names the subset gives meaning.
constexpr string_view kReserved[] = {
    "alignas",   "alignof",   "and",       "asm",      "auto",     "bool",      "break",
    "case",      "catch",     "char",      "class",    "const",    "consteval", "constexpr",
    "constinit", "continue",  "decltype",  "default",  "delete",   "do",        "double",
    "else",      "enum",      "explicit",  "export",   "extern",   "false",     "float",
    "for",       "friend",    "goto",      "if",       "inline",   "int",       "long",
    "mutable",   "namespace", "new",       "noexcept", "not",      "nullptr",   "operator",
    "or",        "private",   "protected", "public",   "register", "return",    "short",
    "signed",    "sizeof",    "static",    "struct",   "switch",   "template",  "this",
    "throw",     "true",      "try",       "typedef",  "typename", "union",     "unsigned",
    "using",     "virtual",   "void",      "volatile", "while",    "rate",      "pi",
    "twoPi",     "process",   "Processor", "isFinite"};

bool reserved(string_view name) {
    if (builtin(name)) return true;
    if (name.size() >= 2 && name[0] == '_' &&
        (name[1] == '_' || (name[1] >= 'A' && name[1] <= 'Z')))
        return true;
    return std::find(std::begin(kReserved), std::end(kReserved), name) != std::end(kReserved);
}

bool alpha(char c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_'; }
bool digit(char c) { return c >= '0' && c <= '9'; }

// Shortest text that reads back as the same double, always with a point or
// exponent so Script Player sees a double literal.
string real(double x) {
    char buffer[64];
    const auto r = std::to_chars(buffer, buffer + sizeof buffer, x, std::chars_format::general);
    string out(buffer, r.ptr);
    if (out.find_first_of(".eE") == string::npos) out += ".0";
    return out;
}

struct Stop {};

enum class Tok { End, Ident, Number, Punct };
struct Token {
    Tok kind = Tok::End;
    string_view text;
    SourceLoc loc;
    double value = 0;
};

class Parser {
  public:
    explicit Parser(string_view text) : src_(text) {}

    Component run() {
        advance();
        expectWord("struct", "start with: struct Name : Processor { ... };");
        c_.name = declareName("component");
        expect(":", "write `struct " + c_.name + " : Processor {`");
        expectWord("Processor", "a component derives from Processor");
        expect("{", "open the component body with {");
        grow(tok_.loc, "struct " + c_.name + " : Processor {\n");
        fields();
        method(typed_);
        expect("}", "close the component with };");
        const auto close = tok_.loc;
        expect(";", "close the component with };");
        grow(close, "};\n", 0);
        if (tok_.kind != Tok::End)
            fail(tok_.loc, "unexpected text after the component",
                 "a component is one struct ending in };");
        c_.canonical = std::move(out_);
        return std::move(c_);
    }

    Error error;

  private:
    // --- errors --------------------------------------------------------------
    [[noreturn]] void fail(SourceLoc at, string message, string hint) {
        error = Error(kComponentCode, std::move(message), {}, std::move(hint)).withLoc(at);
        throw Stop{};
    }
    // Canonical text must itself be valid component text, so it may not
    // outgrow kMaxSource even when the original fits (1 becomes 1.0, every
    // statement gets its own indented line). `closing` keeps room for the
    // text still to come ("    }\n};\n" at most) so the failure points at
    // the declaration or statement that grew it.
    void grow(SourceLoc at, const string& text, std::size_t closing = 9) {
        out_ += text;
        if (out_.size() + closing > Component::kMaxSource)
            fail(at,
                 "component's checked text grows past the " +
                     std::to_string(Component::kMaxSource) + "-byte limit here",
                 "the stored form spells numbers in full and puts each statement on its own "
                 "indented line; shorten names or combine statements");
    }

    // --- lexer ---------------------------------------------------------------
    SourceLoc here() const { return {line_, static_cast<int>(pos_ - lineStart_) + 1}; }
    char peekChar(std::size_t ahead = 0) const {
        return pos_ + ahead < src_.size() ? src_[pos_ + ahead] : '\0';
    }
    void newline() {
        if (src_[pos_] == '\r' && peekChar(1) == '\n') ++pos_;
        ++pos_;
        ++line_;
        lineStart_ = pos_;
    }
    void skipSpace() {
        while (pos_ < src_.size()) {
            const char ch = src_[pos_];
            if (ch == '\n' || ch == '\r') {
                newline();
            } else if (ch == ' ' || ch == '\t' || ch == '\f' || ch == '\v') {
                ++pos_;
            } else if (ch == '/' && peekChar(1) == '/') {
                while (pos_ < src_.size() && src_[pos_] != '\n' && src_[pos_] != '\r') ++pos_;
            } else if (ch == '/' && peekChar(1) == '*') {
                const auto start = here();
                pos_ += 2;
                while (true) {
                    if (pos_ >= src_.size())
                        fail(start, "comment is never closed", "end a /* comment with */");
                    if (src_[pos_] == '*' && peekChar(1) == '/') {
                        pos_ += 2;
                        break;
                    }
                    if (src_[pos_] == '\n' || src_[pos_] == '\r')
                        newline();
                    else
                        ++pos_;
                }
            } else {
                break;
            }
        }
    }

    void advance() {
        skipSpace();
        tok_ = {};
        tok_.loc = here();
        if (pos_ >= src_.size()) return;
        const std::size_t start = pos_;
        const char ch = src_[pos_];
        if (alpha(ch)) {
            while (pos_ < src_.size() && (alpha(src_[pos_]) || digit(src_[pos_]))) ++pos_;
            tok_.kind = Tok::Ident;
            tok_.text = src_.substr(start, pos_ - start);
            return;
        }
        if (digit(ch) || (ch == '.' && digit(peekChar(1)))) {
            number(start);
            return;
        }
        static constexpr string_view kTwo[] = {"+=", "-=", "*=", "/="};
        for (auto two : kTwo)
            if (src_.substr(pos_, 2) == two) {
                pos_ += 2;
                tok_.kind = Tok::Punct;
                tok_.text = two;
                return;
            }
        if (src_.substr(pos_, 2) == "++" || src_.substr(pos_, 2) == "--")
            fail(tok_.loc, "increment and decrement are not supported",
                 "write y += 1 or y -= 1 for a state field");
        if (string_view("{}();,:=+-*/").find(ch) != string_view::npos) {
            ++pos_;
            tok_.kind = Tok::Punct;
            tok_.text = src_.substr(start, 1);
            return;
        }
        badChar(ch);
    }

    [[noreturn]] void badChar(char ch) {
        const auto at = tok_.loc;
        const auto u = static_cast<unsigned char>(ch);
        if (u >= 0x80)
            fail(at, "component text must be ASCII", "spell names and comments in plain ASCII");
        switch (ch) {
            case '?':
            case '<':
            case '>':
            case '!':
            case '&':
            case '|':
                fail(at, string("'") + ch + "' is not supported: components are straight-line code",
                     "choose with min, max, clamp or sign instead of comparisons and conditions");
            case '%':
                fail(at, "'%' is not supported", "use fmod(x, y)");
            case '[':
            case ']':
                fail(at, "arrays are not supported", "declare separate double fields");
            case '#':
                fail(at, "preprocessor lines are not supported",
                     "math functions such as exp and tanh need no include");
            case '"':
            case '\'':
                fail(at, "text literals are not supported", "components work only with doubles");
            case '.':
                fail(at, "member access is not supported", "use field names directly");
            default:
                break;
        }
        if (u < 32 || u == 127) fail(at, "control character in component text", "remove it");
        fail(at, string("unexpected character '") + ch + "'",
             "components use + - * /, parentheses and function calls");
    }

    void number(std::size_t start) {
        const auto at = tok_.loc;
        while (digit(peekChar())) ++pos_;
        if (peekChar() == '.') {
            ++pos_;
            while (digit(peekChar())) ++pos_;
        }
        if (peekChar() == 'e' || peekChar() == 'E') {
            std::size_t ahead = 1;
            if (peekChar(1) == '+' || peekChar(1) == '-') ahead = 2;
            if (!digit(peekChar(ahead)))
                fail(at, "number has an incomplete exponent", "write an exponent like 1e-3");
            pos_ += ahead;
            while (digit(peekChar())) ++pos_;
        }
        if (alpha(peekChar()) || digit(peekChar()) || peekChar() == '.')
            fail(at, "number has a suffix or extra characters",
                 "write plain decimal doubles like 0.5 or 2e3, without f or hex");
        const auto text = src_.substr(start, pos_ - start);
        double value = 0;
        const auto r = fromChars(text.data(), text.data() + text.size(), value);
        if (r.ec == std::errc::result_out_of_range || !std::isfinite(value))
            fail(at, "number is too large or too small for a double",
                 "keep constants between 1e-300 and 1e300 in magnitude");
        if (r.ec != std::errc() || r.ptr != text.data() + text.size())
            fail(at, "number could not be read", "write plain decimal doubles like 0.5 or 2e3");
        tok_.kind = Tok::Number;
        tok_.text = text;
        tok_.value = value;
    }

    // --- token helpers -------------------------------------------------------
    bool isPunct(string_view p) const { return tok_.kind == Tok::Punct && tok_.text == p; }
    bool isWord(string_view w) const { return tok_.kind == Tok::Ident && tok_.text == w; }
    string describe() const {
        if (tok_.kind == Tok::End) return "the end of the text";
        return "'" + string(tok_.text) + "'";
    }
    void expect(string_view p, string hint) {
        if (!isPunct(p))
            fail(tok_.loc, "expected '" + string(p) + "' but found " + describe(), hint);
        advance();
    }
    void expectWord(string_view w, string hint) {
        if (!isWord(w))
            fail(tok_.loc, "expected '" + string(w) + "' but found " + describe(), hint);
        advance();
    }

    string declareName(string_view what) {
        if (tok_.kind != Tok::Ident)
            fail(tok_.loc, "expected a " + string(what) + " name but found " + describe(),
                 "names start with a letter and use letters, digits and _");
        const string word(tok_.text);
        if (word.size() > Component::kMaxName)
            fail(tok_.loc, "name '" + word.substr(0, 16) + "...' is too long",
                 "use at most 63 characters");
        if (reserved(word))
            fail(tok_.loc, "'" + word + "' is reserved and cannot name a " + string(what),
                 "choose another name");
        if (std::find(taken_.begin(), taken_.end(), word) != taken_.end())
            fail(tok_.loc, "'" + word + "' is already declared", "give each name one meaning");
        taken_.push_back(word);
        advance();
        return word;
    }

    // --- declarations --------------------------------------------------------
    void fields() {
        while (isWord("double")) {
            advance();
            if (isWord("process")) {
                typed_ = true;
                return;
            }
            const auto at = tok_.loc;
            if (static_cast<int>(c_.fields.size()) == Component::kMaxState)
                fail(at, "too many state fields", "a component keeps at most 16 doubles");
            const auto field = declareName("state field");
            if (isPunct("("))
                fail(at, "only process() may be declared as a method",
                     "put all the work in double process(...)");
            expect("=", "give the field a starting value, e.g. double " + field + " = 0;");
            bool negative = false;
            if (isPunct("-")) {
                negative = true;
                advance();
            }
            if (tok_.kind != Tok::Number)
                fail(tok_.loc, "a field starts from a number literal",
                     "write double " + field + " = 0; and compute in process()");
            const double value = negative ? -tok_.value : tok_.value;
            advance();
            expect(";", "end the field with ;");
            c_.fields.push_back(field);
            c_.init.push_back(value);
            current_.push_back(
                static_cast<std::uint8_t>(Component::kStateBase + c_.fields.size() - 1));
            grow(at, "    double " + field + " = " + real(value) + ";\n");
        }
        if (tok_.kind == Tok::Ident && (tok_.text == "float" || tok_.text == "int" ||
                                        tok_.text == "auto" || tok_.text == "bool"))
            fail(tok_.loc, "'" + string(tok_.text) + "' is not supported",
                 "components use double only");
        if (!isPunct("}") && !isWord("double"))
            fail(tok_.loc, "expected a double field or double process(...) but found " + describe(),
                 "declare fields like double y = 0; then double process(double in) { ... }");
    }

    void method(bool started = false) {
        if (!started) {
            if (!isWord("double"))
                fail(tok_.loc, "expected double process(...) but found " + describe(),
                     "a component needs double process(double in) { ... return ...; }");
            advance();
        }
        if (!isWord("process"))
            fail(tok_.loc, "expected process but found " + describe(),
                 "the method is named process");
        advance();
        const auto open = tok_.loc;
        expect("(", "write process(double in)");
        string header = "    double process(";
        while (true) {
            const auto at = tok_.loc;
            if (isWord("const")) advance();
            if (!isWord("double"))
                fail(tok_.loc, "expected a double input but found " + describe(),
                     "inputs are written double name");
            advance();
            if (static_cast<int>(c_.inputs.size()) == Component::kMaxInputs)
                fail(at, "too many inputs", "process takes 1 to 4 double inputs");
            const auto input = declareName("input");
            if (!c_.inputs.empty()) header += ", ";
            header += "double " + input;
            c_.inputs.push_back(input);
            if (isPunct(",")) {
                advance();
                continue;
            }
            expect(")", "close the input list with )");
            break;
        }
        grow(open, header + ") {\n");
        expect("{", "open the process body with {");
        while (!isWord("return")) statement();
        advance();
        const auto at = tok_.loc;
        const auto value = expression();
        expect(";", "end return with ;");
        if (!isPunct("}"))
            fail(tok_.loc, "nothing may follow return",
                 "make return the last statement of process");
        advance();
        grow(at, "        return " + value.text + ";\n    }\n", 3);
        c_.result = value.reg;
        c_.next = current_;
        if (!isPunct("}"))
            fail(tok_.loc, "expected '}' after process but found " + describe(),
                 "declare fields before process; process is the last member");
    }

    void statement() {
        const auto at = tok_.loc;
        if (tok_.kind == Tok::End || isPunct("}"))
            fail(at, "process must end with return", "add return value; as the last statement");
        if (isWord("const")) {
            advance();
            expectWord("double", "write const double name = value;");
            const auto local = declareName("local");
            expect("=", "give the local a value: const double " + local + " = ...;");
            const auto value = expression();
            expect(";", "end the statement with ;");
            locals_.push_back({local, value.reg});
            grow(at, "        const double " + local + " = " + value.text + ";\n");
            return;
        }
        if (isWord("double"))
            fail(at, "locals must be const",
                 "write const double name = value; or declare a state field");
        if (tok_.kind == Tok::Ident) {
            static constexpr string_view kKeywords[] = {"if",    "else", "for",
                                                        "while", "do",   "switch"};
            for (auto k : kKeywords)
                if (tok_.text == k)
                    fail(at,
                         "'" + string(k) + "' is not supported: components are straight-line code",
                         "choose with min, max, clamp or sign; unroll fixed repeats by hand");
            const string target(tok_.text);
            const auto field = std::find(c_.fields.begin(), c_.fields.end(), target);
            if (field == c_.fields.end()) {
                if (std::find(c_.inputs.begin(), c_.inputs.end(), target) != c_.inputs.end())
                    fail(at, "input '" + target + "' is read-only",
                         "copy it into a const double local or a state field");
                for (const auto& l : locals_)
                    if (l.name == target)
                        fail(at, "local '" + target + "' is const",
                             "declare a state field to change it");
                fail(at, "'" + target + "' is not a state field",
                     "statements declare a const double or assign to a field");
            }
            const auto index = static_cast<std::size_t>(field - c_.fields.begin());
            advance();
            if (tok_.kind != Tok::Punct ||
                (tok_.text != "=" && tok_.text != "+=" && tok_.text != "-=" && tok_.text != "*=" &&
                 tok_.text != "/="))
                fail(tok_.loc, "expected an assignment but found " + describe(),
                     "write " + target + " = value; or " + target + " += value;");
            const string op(tok_.text);
            advance();
            const auto value = expression();
            expect(";", "end the statement with ;");
            auto reg = value.reg;
            if (op != "=") {
                const Fn fn = op == "+="   ? Fn::Add
                              : op == "-=" ? Fn::Sub
                              : op == "*=" ? Fn::Mul
                                           : Fn::Div;
                reg = emit(at, {fn, current_[index], value.reg});
            }
            current_[index] = reg;
            grow(at, "        " + target + " " + op + " " + value.text + ";\n");
            return;
        }
        fail(at, "expected a statement but found " + describe(),
             "write const double name = value; field = value; or return value;");
    }

    // --- expressions ---------------------------------------------------------
    struct Value {
        string text;
        int prec = 4;  // 1 sum, 2 product, 3 sign, 4 atom
        std::uint8_t reg = 0;
        // Nesting levels that reading `text` back costs, counted as depth_
        // counts them. Canonical text can need more than the original
        // (- -x is written -(-x)), so whole expressions are checked on it.
        int need = 0;
    };
    // A parenthesised operand costs one more level: "(" opens an expr.
    static int wrapped(const Value& v, bool parens) { return v.need + (parens ? 1 : 0); }

    // One full expression of a statement, checked so its canonical text
    // reads back within kMaxDepth too.
    Value expression() {
        const auto at = tok_.loc;
        auto v = expr();
        if (1 + v.need > Component::kMaxDepth)
            fail(at, "expression nests too deeply once written out",
                 "each - - pair is written -(-x); split it with const double locals");
        return v;
    }

    std::uint8_t emit(SourceLoc at, Component::Instruction in) {
        if (in.fn == Fn::Const)
            for (std::size_t i = 0; i < c_.code.size(); ++i)
                if (c_.code[i].fn == Fn::Const && std::bit_cast<std::uint64_t>(c_.code[i].value) ==
                                                      std::bit_cast<std::uint64_t>(in.value))
                    return static_cast<std::uint8_t>(Component::kTempBase + i);
        if (static_cast<int>(c_.code.size()) == Component::kMaxInstructions)
            fail(at, "component is too long to run every sample",
                 "keep process to at most 128 operations, constants included");
        c_.code.push_back(in);
        return static_cast<std::uint8_t>(Component::kTempBase + c_.code.size() - 1);
    }

    Value expr() {
        if (++depth_ > Component::kMaxDepth)
            fail(tok_.loc, "expression nests too deeply", "split it with const double locals");
        auto left = term();
        while (isPunct("+") || isPunct("-")) {
            const auto at = tok_.loc;
            const bool add = tok_.text == "+";
            advance();
            auto right = term();
            left = binary(at, add ? Fn::Add : Fn::Sub, add ? " + " : " - ", 1, left, right);
        }
        --depth_;
        return left;
    }
    Value term() {
        auto left = unary();
        while (isPunct("*") || isPunct("/")) {
            const auto at = tok_.loc;
            const bool mul = tok_.text == "*";
            advance();
            auto right = unary();
            left = binary(at, mul ? Fn::Mul : Fn::Div, mul ? " * " : " / ", 2, left, right);
        }
        return left;
    }
    Value binary(SourceLoc at, Fn fn, string_view op, int prec, const Value& l, const Value& r) {
        Value v;
        v.prec = prec;
        v.text = (l.prec < prec ? "(" + l.text + ")" : l.text) + string(op) +
                 (r.prec <= prec ? "(" + r.text + ")" : r.text);
        v.need = std::max(wrapped(l, l.prec < prec), wrapped(r, r.prec <= prec));
        v.reg = emit(at, {fn, l.reg, r.reg});
        return v;
    }
    Value unary() {
        const auto at = tok_.loc;
        if (isPunct("-") || isPunct("+")) {
            const bool minus = tok_.text == "-";
            if (++depth_ > Component::kMaxDepth)
                fail(at, "expression nests too deeply", "split it with const double locals");
            advance();
            auto inner = unary();
            --depth_;
            if (!minus) return inner;  // +x is x
            Value v;
            v.prec = 3;
            v.text = "-" + (inner.prec < 4 ? "(" + inner.text + ")" : inner.text);
            v.need = 1 + wrapped(inner, inner.prec < 4);
            v.reg = emit(at, {Fn::Neg, inner.reg});
            return v;
        }
        return primary();
    }
    Value primary() {
        const auto at = tok_.loc;
        if (isPunct("(")) {
            advance();
            auto inner = expr();
            expect(")", "close the parenthesis");
            return inner;
        }
        if (tok_.kind == Tok::Number) {
            Value v;
            v.text = real(tok_.value);
            v.reg = emit(at, {Fn::Const, 0, 0, 0, tok_.value});
            advance();
            return v;
        }
        if (tok_.kind != Tok::Ident)
            fail(at, "expected a value but found " + describe(),
                 "values are numbers, names, function calls or parenthesised expressions");
        const string word(tok_.text);
        advance();
        if (isPunct("(")) return call(at, word);
        Value v;
        v.text = word;
        if (word == "rate") {
            v.reg = Component::kRate;
        } else if (word == "pi") {
            v.reg = emit(at, {Fn::Const, 0, 0, 0, 3.14159265358979323846});
        } else if (word == "twoPi") {
            v.reg = emit(at, {Fn::Const, 0, 0, 0, 6.28318530717958647692});
        } else if (auto r = lookup(word)) {
            v.reg = *r;
        } else if (builtin(word)) {
            fail(at, "'" + word + "' is a function", "call it: " + word + "(x)");
        } else {
            fail(at, "unknown name '" + word + "'",
                 "use an input, a state field, an earlier const local, rate, pi or twoPi");
        }
        return v;
    }
    std::optional<std::uint8_t> lookup(const string& word) const {
        for (std::size_t i = 0; i < c_.inputs.size(); ++i)
            if (c_.inputs[i] == word) return static_cast<std::uint8_t>(Component::kInputBase + i);
        for (std::size_t i = 0; i < c_.fields.size(); ++i)
            if (c_.fields[i] == word) return current_[i];
        for (const auto& l : locals_)
            if (l.name == word) return l.reg;
        return std::nullopt;
    }
    Value call(SourceLoc at, const string& word) {
        if (word == "delay") return delay(at);
        const auto* b = builtin(word);
        if (!b) {
            if (word == "isFinite")
                fail(at, "isFinite is not available", "non-finite state is reset automatically");
            fail(at, "unknown function '" + word + "'",
                 "available: sin cos tan asin acos atan atan2 sinh cosh tanh exp exp2 log log2 "
                 "log10 pow sqrt cbrt floor ceil trunc round fmod hypot abs min max clamp lerp "
                 "sign mtof ftom delay");
        }
        if (++depth_ > Component::kMaxDepth)
            fail(at, "expression nests too deeply", "split it with const double locals");
        advance();  // (
        std::vector<Value> args;
        if (!isPunct(")"))
            while (true) {
                if (static_cast<int>(args.size()) == b->arity)
                    fail(tok_.loc,
                         word + " takes " + std::to_string(b->arity) + " argument" +
                             (b->arity == 1 ? "" : "s"),
                         "remove the extra argument");
                args.push_back(expr());
                if (!isPunct(",")) break;
                advance();
            }
        if (static_cast<int>(args.size()) != b->arity)
            fail(tok_.loc,
                 word + " takes " + std::to_string(b->arity) + " argument" +
                     (b->arity == 1 ? "" : "s") + ", not " + std::to_string(args.size()),
                 "check the call to " + word);
        expect(")", "close the call with )");
        --depth_;
        Value v;
        v.text = word + "(";
        Component::Instruction in{b->fn};
        std::uint8_t* slots[] = {&in.a, &in.b, &in.c};
        for (std::size_t i = 0; i < args.size(); ++i) {
            if (i) v.text += ", ";
            v.text += args[i].text;
            v.need = std::max(v.need, 1 + 1 + args[i].need);  // the call, then each arg's expr
            *slots[i] = args[i].reg;
        }
        v.text += ")";
        v.reg = emit(at, in);
        return v;
    }

    // delay(in, seconds, maxSeconds[, feedback]): its own lane of delay
    // memory, read `seconds` back (at most the literal maxSeconds) before
    // `in` (plus the clamped feedback times what was read) is pushed.
    // `delay` is special only when called: it may still name an input, a
    // field, a local or the component.
    Value delay(SourceLoc at) {
        if (static_cast<int>(c_.delays.size()) == Component::kMaxDelays)
            fail(at, "too many delays",
                 "a component calls delay at most 8 times; each call keeps its own line");
        if (++depth_ > Component::kMaxDepth)
            fail(at, "expression nests too deeply", "split it with const double locals");
        advance();  // (
        const auto arguments = [&](std::size_t found) {
            fail(tok_.loc, "delay takes 3 or 4 arguments, not " + std::to_string(found),
                 "write delay(in, seconds, maxSeconds[, feedback]), maxSeconds a number like "
                 "0.1");
        };
        if (isPunct(")")) arguments(0);
        const auto input = expr();
        if (!isPunct(",")) arguments(1);
        advance();
        const auto seconds = expr();
        if (!isPunct(",")) arguments(2);
        advance();
        const auto limitAt = tok_.loc;
        if (tok_.kind != Tok::Number)
            fail(limitAt, "delay's maxSeconds must be a number literal",
                 "write the longest delay in seconds, like 0.1, up to 0.25");
        const double most = tok_.value;
        if (!(most > 0.0) || most > Component::kMaxDelaySeconds)
            fail(limitAt, "delay's maxSeconds must be above 0 and at most 0.25",
                 "write the longest delay in seconds, like 0.1, up to 0.25");
        advance();
        std::optional<Value> feedback;
        if (isPunct(",")) {
            advance();
            feedback = expr();
            if (isPunct(",")) arguments(5);
        }
        expect(")", "close the call with )");
        --depth_;
        const auto lane = static_cast<std::uint8_t>(c_.delays.size());
        Value v;
        v.text = "delay(" + input.text + ", " + seconds.text + ", " + real(most);
        v.need = std::max(2 + input.need, 2 + seconds.need);
        Component::Instruction in{Fn::Delay, input.reg, seconds.reg, lane, most};
        if (feedback) {
            v.text += ", " + feedback->text;
            v.need = std::max(v.need, 2 + feedback->need);
            in.feedback = feedback->reg;
        }
        v.text += ")";
        v.reg = emit(at, in);
        c_.delays.push_back(most);
        return v;
    }

    string_view src_;
    std::size_t pos_ = 0, lineStart_ = 0;
    int line_ = 1;
    int depth_ = 0;
    bool typed_ = false;  // fields() already read the `double` of process
    Token tok_;
    Component c_;
    string out_;
    std::vector<string> taken_;
    struct Local {
        string name;
        std::uint8_t reg;
    };
    std::vector<Local> locals_;
    std::vector<std::uint8_t> current_;
};

// Exactly the operations of supple/script.h: abs, min, max, clamp, lerp,
// sign, isFinite, mtof and ftom come from the header it takes them from
// (MIT, <supple/script_scalar.h>), so the two cannot drift. The rest are std's,
// which script.h's runtime also calls.
namespace scalar = ::supple::scalar;
inline double exp2Of(double x) { return std::exp2(x); }
inline double log2Of(double x) { return std::log2(x); }

double apply(const Component::Instruction& in, const double* r) noexcept {
    const double a = r[in.a], b = r[in.b], c = r[in.c];
    switch (in.fn) {
        case Fn::Const:
            return in.value;
        case Fn::Add:
            return a + b;
        case Fn::Sub:
            return a - b;
        case Fn::Mul:
            return a * b;
        case Fn::Div:
            return a / b;
        case Fn::Neg:
            return -a;
        case Fn::Sin:
            return std::sin(a);
        case Fn::Cos:
            return std::cos(a);
        case Fn::Tan:
            return std::tan(a);
        case Fn::Asin:
            return std::asin(a);
        case Fn::Acos:
            return std::acos(a);
        case Fn::Atan:
            return std::atan(a);
        case Fn::Atan2:
            return std::atan2(a, b);
        case Fn::Sinh:
            return std::sinh(a);
        case Fn::Cosh:
            return std::cosh(a);
        case Fn::Tanh:
            return std::tanh(a);
        case Fn::Exp:
            return std::exp(a);
        case Fn::Exp2:
            return std::exp2(a);
        case Fn::Log:
            return std::log(a);
        case Fn::Log2:
            return std::log2(a);
        case Fn::Log10:
            return std::log10(a);
        case Fn::Pow:
            return std::pow(a, b);
        case Fn::Sqrt:
            return std::sqrt(a);
        case Fn::Cbrt:
            return std::cbrt(a);
        case Fn::Floor:
            return std::floor(a);
        case Fn::Ceil:
            return std::ceil(a);
        case Fn::Trunc:
            return std::trunc(a);
        case Fn::Round:
            return std::round(a);
        case Fn::Fmod:
            return std::fmod(a, b);
        case Fn::Hypot:
            return std::hypot(a, b);
        case Fn::Abs:
            return scalar::abs(a);
        case Fn::Min:
            return scalar::min(a, b);
        case Fn::Max:
            return scalar::max(a, b);
        case Fn::Clamp:
            return scalar::clamp(a, b, c);
        case Fn::Lerp:
            return scalar::lerp(a, b, c);
        case Fn::Sign:
            return scalar::sign(a);
        case Fn::Mtof:
            return scalar::mtof(a, exp2Of);
        case Fn::Ftom:
            return scalar::ftom(a, log2Of);
        case Fn::Delay:
            break;  // needs the caller's lanes: see runDelay
    }
    return 0.0;
}

// Delay length in samples, the same arithmetic writeBody prints: bounded to
// [0, maxSeconds * rate], and 0 when not finite.
double delaySamples(double seconds, double most, double rate) noexcept {
    const double s = scalar::max(scalar::min(seconds * rate, most * rate), 0.0);
    return scalar::isFinite(s) ? s : 0.0;
}

double runDelay(const Component::Instruction& in, const double* r,
                const Component::DelayLanes& lanes) noexcept {
    const std::size_t lane = lanes.base + in.c;
    const double out =
        lanes.read(lanes.context, lane, delaySamples(r[in.b], in.value, r[Component::kRate]));
    double x = r[in.a];
    if (in.feedback >= 0)
        x = x +
            scalar::clamp(r[in.feedback], -Component::kMaxFeedback, Component::kMaxFeedback) * out;
    lanes.push(lanes.context, lane, scalar::isFinite(x) ? x : 0.0);
    return out;
}

bool identifier(string_view s) {
    if (s.empty() || s.size() > 128 || !alpha(s[0])) return false;
    return std::all_of(s.begin(), s.end(), [](char ch) { return alpha(ch) || digit(ch); });
}
// a.b.c with identifier parts: a field of the generated voice state.
bool lvalue(string_view s) {
    std::size_t start = 0;
    while (true) {
        const auto dot = s.find('.', start);
        if (!identifier(
                s.substr(start, dot == string_view::npos ? string_view::npos : dot - start)))
            return false;
        if (dot == string_view::npos) return true;
        start = dot + 1;
    }
}
// Generated arithmetic only: names, numbers, + - * / , . and matched () [].
bool simpleExpression(string_view s) {
    if (s.empty() || s.size() > 512) return false;
    char open[64];
    std::size_t depth = 0;
    for (char ch : s) {
        if (ch == '(' || ch == '[') {
            if (depth == sizeof open) return false;
            open[depth++] = ch == '(' ? ')' : ']';
        } else if (ch == ')' || ch == ']') {
            if (depth == 0 || open[--depth] != ch) return false;
        } else if (!(alpha(ch) || digit(ch) || ch == ' ' || ch == '.' || ch == ',' || ch == '+' ||
                     ch == '-' || ch == '*' || ch == '/')) {
            return false;
        }
    }
    return depth == 0 && s.find("//") == string_view::npos && s.find("/*") == string_view::npos &&
           s.find("*/") == string_view::npos;
}
}  // namespace

Result<Component> parseComponent(std::string_view source) {
    if (source.size() > Component::kMaxSource)
        return Error(kComponentCode,
                     "component text is " + std::to_string(source.size()) + " bytes, over the " +
                         std::to_string(Component::kMaxSource) + "-byte limit",
                     {}, "keep one small processor per component")
            .withLoc({1, 1});
    Parser parser(source);
    try {
        return parser.run();
    } catch (const Stop&) {
        return std::move(parser.error);
    }
}

void Component::reset(std::span<double> state) const noexcept {
    const auto n = std::min(state.size(), init.size());
    for (std::size_t i = 0; i < n; ++i) state[i] = init[i];
}

double Component::step(std::span<double> state, std::span<const double> in, double sampleRate,
                       const DelayLanes* lanes) const noexcept {
    if (!delays.empty() && (!lanes || !lanes->read || !lanes->push)) {
        // No delay memory to use: fail closed, as a non-finite sample would.
        const auto fieldCount = std::min(state.size(), init.size());
        for (std::size_t i = 0; i < fieldCount; ++i)
            state[i] = scalar::abs(init[i]) < kTiny ? 0.0 : init[i];
        return 0.0;
    }
    std::array<double, kRegisters> r{};
    const auto inputCount = std::min(in.size(), inputs.size());
    for (std::size_t i = 0; i < inputCount; ++i) r[kInputBase + i] = in[i];
    const auto fieldCount = std::min(state.size(), init.size());
    for (std::size_t i = 0; i < fieldCount; ++i) r[kStateBase + i] = state[i];
    r[kRate] = sampleRate;
    for (std::size_t i = 0; i < code.size(); ++i)
        r[kTempBase + i] = code[i].fn == Fn::Delay ? runDelay(code[i], r.data(), *lanes)
                                                   : apply(code[i], r.data());
    double out = r[result];
    bool ok = scalar::isFinite(out);
    for (std::size_t i = 0; i < fieldCount; ++i)
        if (next[i] != kStateBase + i) ok = ok && scalar::isFinite(r[next[i]]);
    if (!ok) out = 0.0;
    for (std::size_t i = 0; i < fieldCount; ++i) {
        double v = ok ? r[next[i]] : init[i];
        if (scalar::abs(v) < kTiny) v = 0.0;
        state[i] = v;
    }
    return out;
}

Result<std::string> Component::writeBody(const Names& names, std::string_view indent) const {
    const auto bad = [](string message) {
        return Error(kComponentCode, std::move(message), "/names",
                     "pass generated identifiers and simple arithmetic only");
    };
    if (names.inputs.size() != inputs.size())
        return bad("expected " + std::to_string(inputs.size()) + " input expressions, got " +
                   std::to_string(names.inputs.size()));
    if (names.state.size() != fields.size())
        return bad("expected " + std::to_string(fields.size()) + " state names, got " +
                   std::to_string(names.state.size()));
    if (!identifier(names.prefix)) return bad("prefix is not an identifier");
    if (!identifier(names.output)) return bad("output is not an identifier");
    if (!simpleExpression(names.rate)) return bad("rate is not a simple expression");
    for (const auto& e : names.inputs)
        if (!simpleExpression(e)) return bad("an input is not a simple expression");
    for (const auto& s : names.state)
        if (!lvalue(s)) return bad("a state name is not an identifier or field path");
    if (std::any_of(indent.begin(), indent.end(), [](char ch) { return ch != ' ' && ch != '\t'; }))
        return bad("indent may hold only spaces and tabs");
    if (!delays.empty()) {
        if (names.delays.empty()) return bad("component uses delay but no delay memory is named");
        if (!lvalue(names.delays)) return bad("delay memory is not an identifier or field path");
        if (!lvalue(names.voice)) return bad("delay voice is not an identifier or field path");
        if (names.delayBase > (std::size_t{1} << 30)) return bad("delay base lane is too large");
    }

    const string& p = names.prefix;
    const auto ref = [&](int reg) -> string {
        if (reg >= kTempBase) {
            const auto& in = code[static_cast<std::size_t>(reg - kTempBase)];
            if (in.fn == Fn::Const) return real(in.value);
            return p + std::to_string(reg - kTempBase);
        }
        if (reg == kRate) return p + "rate";
        if (reg >= kStateBase) return names.state[static_cast<std::size_t>(reg - kStateBase)];
        return p + "in" + std::to_string(reg - kInputBase);
    };
    string out;
    const auto line = [&](const string& text) {
        out += indent;
        out += text;
        out += '\n';
    };
    for (std::size_t i = 0; i < inputs.size(); ++i)
        line("const double " + p + "in" + std::to_string(i) + " = (" + names.inputs[i] + ");");
    line("const double " + p + "rate = (" + names.rate + ");");
    for (std::size_t i = 0; i < code.size(); ++i) {
        const auto& in = code[i];
        if (in.fn == Fn::Const) continue;
        if (in.fn == Fn::Delay) {
            // Same order as step(): read this lane, then push into it.
            const string lane = std::to_string(names.delayBase + in.c);
            const string d = p + "d" + std::to_string(in.c);
            const string x = names.delays, v = names.voice;
            const string read = p + std::to_string(i);
            line("const double " + d + " = max(min(" + ref(in.b) + " * " + p + "rate, " +
                 real(in.value) + " * " + p + "rate), 0.0);");
            line("const double " + read + " = " + x + ".read(" + v + ", " + lane + ", isFinite(" +
                 d + ") ? " + d + " : 0.0);");
            string a = ref(in.a);
            if (in.feedback >= 0) {
                // Feedback: the pushed value is in + clamp(feedback) * read.
                a = p + "w" + std::to_string(in.c);
                line("const double " + a + " = " + ref(in.a) + " + clamp(" + ref(in.feedback) +
                     ", " + real(-kMaxFeedback) + ", " + real(kMaxFeedback) + ") * " + read + ";");
            }
            line(x + ".push(" + v + ", " + lane + ", isFinite(" + a + ") ? " + a + " : 0.0);");
            continue;
        }
        const auto a = ref(in.a), b = ref(in.b), c = ref(in.c);
        string e;
        switch (in.fn) {
            case Fn::Add:
                e = a + " + " + b;
                break;
            case Fn::Sub:
                e = a + " - " + b;
                break;
            case Fn::Mul:
                e = a + " * " + b;
                break;
            case Fn::Div:
                e = a + " / " + b;
                break;
            case Fn::Neg:
                e = "-(" + a + ")";
                break;
            default: {
                const auto* bi = builtin(fnName(in.fn));
                e = string(fnName(in.fn)) + "(" + a;
                if (bi->arity > 1) e += ", " + b;
                if (bi->arity > 2) e += ", " + c;
                e += ")";
            }
        }
        line("const double " + p + std::to_string(i) + " = " + e + ";");
    }
    string ok = "isFinite(" + ref(result) + ")";
    for (std::size_t i = 0; i < fields.size(); ++i)
        if (next[i] != kStateBase + i) ok += " && isFinite(" + ref(next[i]) + ")";
    line("const bool " + p + "ok = " + ok + ";");
    line("const double " + names.output + " = " + p + "ok ? " + ref(result) + " : 0.0;");
    // Every new value is read before any field is stored: a field's new
    // value may be another field's value from before this sample (b = a).
    for (std::size_t i = 0; i < fields.size(); ++i)
        line("const double " + p + "s" + std::to_string(i) + " = " + p + "ok ? " + ref(next[i]) +
             " : (" + real(init[i]) + ");");
    for (std::size_t i = 0; i < fields.size(); ++i) {
        const string v = p + "s" + std::to_string(i);
        line(names.state[i] + " = abs(" + v + ") < 1e-30 ? 0.0 : " + v + ";");
    }
    return out;
}

std::string Component::luaLiteral() const {
    string out = "\"";
    for (char ch : canonical) {
        const auto u = static_cast<unsigned char>(ch);
        if (ch == '\\' || ch == '"') {
            out += '\\';
            out += ch;
        } else if (ch == '\n') {
            out += "\\n";
        } else if (u < 32 || u >= 127) {
            // Never in canonical text; a three-digit escape keeps it safe anyway.
            const char digits[] = {'\\', char('0' + u / 100), char('0' + u / 10 % 10),
                                   char('0' + u % 10), '\0'};
            out += digits;
        } else {
            out += ch;
        }
    }
    return out + "\"";
}

}  // namespace supple::music::detail
