#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Supple Audio
"""Writes random DSP scripts as C++ for the differential test.

generate_scripts.py FIRST COUNT OUT.cpp

Each seed gives one script: arithmetic with every conversion, references,
nested structs and arrays, loops, switches and calls, always within the
subset and never C++ undefined behaviour the compiler would refuse. OUT
includes each script twice: as C++ in a namespace of its own, and as the text
the script compiler gets. test_fuzz.cpp runs both and compares every bit.
"""

import random
import sys

NUMBERS = ["double", "float", "int"]
TYPES = NUMBERS + ["bool"]


class Unusable(Exception):
    """The statement being built needs a variable that is not in scope."""


class Script:
    def __init__(self, seed):
        self.random = random.Random(seed)
        self.names = 0
        self.scope = []  # (name, type, writable)
        self.loops = 0
        self.indexing = False
        self.pure = False  # a const member function: only its own locals change
        self.pure_functions = []  # callable inside expressions: (name, type, parameter types)

    # --- choices. random() is the one method every Python version agrees on.

    def chance(self, p):
        return self.random.random() < p

    def below(self, n):
        return int(self.random.random() * n)

    def pick(self, options):
        return options[self.below(len(options))]

    def between(self, low, high):
        return low + self.below(high - low + 1)

    def fresh(self, prefix):
        self.names += 1
        return f"{prefix}{self.names}"

    # --- expressions

    def literal(self, type_):
        if type_ == "bool":
            return self.pick(["true", "false"])
        if type_ == "int":
            return str(self.pick([0, 1, 2, 3, -1, -7, 5, 13, 100, self.between(-50, 50)]))
        value = self.pick(["0.0", "1.0", "-1.0", "0.5", "0.1", "3.25", "-0.0", "1e10", "1e-10",
                           "123.456", f"{self.random.random() * 10 - 5:.6f}"])
        return value + ("f" if type_ == "float" else "")

    def index(self, size):
        """In range by construction, wrapped, or anything: out of range is defined."""
        k = self.random.random()
        if k < 0.5 or self.indexing:
            return str(self.below(size))
        self.indexing = True
        e = self.expression("int", 1)
        self.indexing = False
        return f"wrap({e}, {size})" if k < 0.8 else e

    def place(self, type_, writable=False):
        """An lvalue: a local, a member, or part of one."""
        places = [n for n, t, w in self.scope if t == type_ and w]
        if writable and self.pure:
            if not places:
                raise Unusable
            return self.pick(places)
        index = self.index
        places += {
            "double": ["mD", f"ps[{index(3)}].x", f"aD[{index(4)}]", "q.p.x", f"bD[{index(6)}]"],
            "float": ["mF", f"aF[{index(3)}]", f"ps[{index(3)}].f", f"bF[{index(5)}]"],
            "int": ["mI", f"aI[{index(5)}]", f"ps[{index(3)}].n", f"aa[{index(2)}][{index(3)}]"],
            "bool": ["mB", f"aB[{index(3)}]", "q.p.b"],
        }[type_]
        return self.pick(places)

    def target(self, type_):
        return self.place(type_, writable=True)

    def value(self, type_):
        if self.chance(0.3):
            return self.literal(type_)
        names = [n for n, t, _ in self.scope if t == type_]
        return self.pick(names) if names and self.chance(0.6) else self.place(type_)

    def call(self, function, depth):
        name, _, parameters = function
        return f"{name}({', '.join(self.expression(p, depth) for p in parameters)})"

    def expression(self, type_, depth):
        if depth <= 0:
            return self.value(type_)
        e = lambda t: self.expression(t, depth - 1)
        any_of = lambda *types: e(self.pick(types))
        k = self.random.random()
        if k < 0.12:
            return f"({e('bool')} ? {e(type_)} : {e(type_)})"
        if k < 0.2:
            candidates = [f for f in self.pure_functions if f[1] == type_]
            if candidates:
                return self.call(self.pick(candidates), depth - 1)
        k = self.random.random()
        if type_ == "bool":
            if k < 0.2:
                return f"(!{e('bool')})"
            if k < 0.45:
                return f"({e('bool')} {self.pick(['&&', '||', '==', '!='])} {e('bool')})"
            compare = self.pick(["<", ">", "<=", ">=", "==", "!="])
            return f"({any_of(*NUMBERS)} {compare} {any_of(*TYPES)})"
        if type_ == "int":
            if k < 0.5:
                op = self.pick(["+", "-", "*", "&", "|", "^"])
                return f"({e('int')} {op} {any_of('int', 'int', 'bool')})"
            if k < 0.6:
                return f"({e('int')} {self.pick('/%')} {self.pick([1, 2, 3, 7, 8, 100])})"
            if k < 0.7:
                return f"({e('int')} {self.pick(['<<', '>>'])} {self.below(32)})"
            if k < 0.82:
                return f"({self.pick('-~')} {e('int')})"
            if k < 0.88:
                convert = self.pick(["toInt", "floorToInt", "ceilToInt", "roundToInt"])
                return f"{convert}({any_of('double', 'float')})"
            if k < 0.92:
                return f"{self.pick(['idiv', 'imod', 'wrap'])}({e('int')}, {e('int')})"
            if k < 0.96:
                return f"static_cast<int>({e('bool')})"
            return f"{self.pick(['min', 'max'])}({e('int')}, {e('int')})"
        if type_ == "double":
            if k < 0.6:
                return f"({e('double')} {self.pick('+-*/')} {any_of(*TYPES)})"
            if k < 0.7:
                return f"(- {e('double')})"
            if k < 0.8:
                return f"static_cast<double>({any_of(*TYPES)})"
            if k < 0.9:
                function = self.pick(["abs", "floor", "ceil", "sqrt", "trunc", "round"])
                return f"{function}({e('double')})"
            return f"{self.pick(['min', 'max', 'fmod', 'pow'])}({e('double')}, {e('double')})"
        if k < 0.65:
            return f"({e('float')} {self.pick('+-*/')} {any_of('float', 'int', 'bool')})"
        if k < 0.75:
            return f"(- {e('float')})"
        return f"static_cast<float>({any_of('double', 'int', 'bool')})"

    # --- statements

    def statement(self, depth, indent):
        while True:
            scope, loops = len(self.scope), self.loops
            try:
                return self.try_statement(depth, indent)
            except Unusable:
                del self.scope[scope:]
                self.loops = loops

    def block(self, depth, indent):
        scope = len(self.scope)
        text = "".join(self.statement(depth, indent) for _ in range(self.between(1, 4)))
        del self.scope[scope:]
        return text

    def loop_body(self, variable, depth, indent):
        self.scope.append(variable)
        self.loops += 1
        body = self.block(depth, indent)
        self.loops -= 1
        self.scope.pop()
        return body

    def try_statement(self, depth, indent):
        pad = "  " * indent
        k = self.random.random()
        t = self.pick(TYPES)
        if k < 0.2:
            name, constant = self.fresh("v"), self.chance(0.3)
            value = f"static_cast<{t}>({self.expression(t, 3)})"
            self.scope.append((name, t, not constant))
            return f"{pad}{'const ' if constant else ''}{self.pick([t, 'auto'])} {name} = {value};\n"
        if k < 0.26:
            target, name = self.target(t), self.fresh("r")
            self.scope.append((name, t, True))
            return f"{pad}{self.pick([t, 'auto'])}& {name} = {target};\n"
        if k < 0.45:
            source = self.pick(TYPES) if t in ("double", "float") else t
            value = self.expression(source, 3)
            return f"{pad}{self.target(t)} = {value};\n"
        if k < 0.58:
            t = self.pick(NUMBERS)
            op = self.pick(["+=", "-=", "*="] + (["&=", "|=", "^="] if t == "int" else ["/="]))
            source = self.pick(["int", "bool"] if t == "int" else TYPES)
            return f"{pad}{self.target(t)} {op} {self.expression(source, 2)};\n"
        if k < 0.63:
            step = self.pick(["++{}", "--{}", "{}++", "{}--"])
            return pad + step.format(self.target(self.pick(NUMBERS))) + ";\n"
        if depth > 0 and k < 0.75:
            text = f"{pad}if ({self.expression('bool', 3)}) {{\n{self.block(depth - 1, indent + 1)}{pad}}}"
            if self.chance(0.5):
                text += f" else {{\n{self.block(depth - 1, indent + 1)}{pad}}}"
            return text + "\n"
        if depth > 0 and k < 0.83:
            i = self.fresh("i")
            body = self.loop_body((i, "int", False), depth - 1, indent + 1)
            step = self.pick([f"++{i}", f"{i}++", f"{i} += 2"])
            if not self.pure and self.chance(0.4):
                step += self.pick([f", ps[{self.index(3)}] = q.p", ", mI += 3", ", mD = mF"])
            return f"{pad}for (int {i} = 0; {i} < {self.between(1, 5)}; {step}) {{\n{body}{pad}}}\n"
        if depth > 0 and k < 0.87:
            i = self.fresh("w")
            body = self.loop_body((i, "int", False), depth - 1, indent + 2)
            return (f"{pad}{{\n{pad}  int {i} = 0;\n{pad}  while ({i}++ < {self.between(1, 4)}) {{\n"
                    f"{body}{pad}  }}\n{pad}}}\n")
        if depth > 0 and k < 0.92:
            on = self.expression("int", 2)
            text = f"{pad}switch ({self.pick([on, f'wrap({on}, 5)'])}) {{\n"
            cases = sorted(range(-2, 6), key=lambda _: self.random.random())[: self.between(1, 4)]
            for case in cases:
                text += f"{pad}  case {case}: {{\n{self.block(depth - 1, indent + 2)}{pad}  }}"
                text += " break;\n" if self.chance(0.7) else "\n"
            if self.chance(0.6):
                text += f"{pad}  default: {{\n{self.block(depth - 1, indent + 2)}{pad}  }} break;\n"
            return f"{text}{pad}}}\n"
        if self.pure:
            raise Unusable
        if depth > 0 and k < 0.95:
            e = self.fresh("e")
            t, array = self.pick([("double", "aD"), ("float", "aF"), ("int", "aI"), ("bool", "aB")])
            body = self.loop_body((e, t, True), depth - 1, indent + 1)
            return f"{pad}for (auto& {e} : {array}) {{\n{body}{pad}}}\n"
        if k < 0.97:
            return f"{pad}ps[{self.index(3)}] = {self.pick([f'ps[{self.index(3)}]', 'q.p'])};\n"
        if k < 0.98:
            return pad + self.pick([
                f"q.p = ps[{self.index(3)}];", "aD = q.a;", "q.a = aD;",
                f"set({self.expression('double', 2)}, q);",
                f"mF = static_cast<float>(measure(ps[{self.index(3)}]));"]) + "\n"
        if self.loops:
            leave = self.pick(["break", "continue"])
            return f"{pad}if ({self.expression('bool', 2)}) {leave};\n"
        return f"{pad}aI[{self.index(5)}] = {self.expression('int', 3)};\n"

    # --- the whole script

    def functions(self):
        text, made = "", []
        for i in range(self.between(1, 4)):
            result = self.pick(TYPES)
            parameters = [self.pick(TYPES) for _ in range(self.below(4))]
            self.pure = i < 2
            self.scope = [(f"a{j}", p, True) for j, p in enumerate(parameters)]
            body = "".join(self.statement(2, 2) for _ in range(self.between(1, 4)))
            declared = ", ".join(f"{p} a{j}" for j, p in enumerate(parameters))
            text += (f"  {result} f{i}({declared}){' const' if self.pure else ''} {{\n{body}"
                     f"    return {self.expression(result, 3)};\n  }}\n")
            made.append((f"f{i}", result, parameters))
            if self.pure:
                self.pure_functions.append(made[-1])
        self.pure = False
        return text, made

    def text(self):
        functions, made = self.functions()
        self.scope = [("i", "int", False)]
        body = "".join(self.statement(3, 3) for _ in range(self.between(4, 10)))
        for function in made:
            # In a statement of its own: the function may change mD.
            result = self.fresh("c")
            body += (f"      const double {result} = static_cast<double>({self.call(function, 2)});\n"
                     f"      mD += {result};\n")
        return f"""#include <supple/script.h>
struct Point {{ double x = 1.5; float f = 0.25f; int n = 3; bool b = true; }};
struct Pair {{ Point p; Array<double, 4> a = {{0.1, 0.2, 0.3, 0.4}}; }};
struct T : Effect {{
  static constexpr Info info = {{.name = "T", .id = "com.example.t"}};
  double mD = 0.3; float mF = 0.7f; int mI = 11; bool mB = false;
  Array<double, 4> aD = {{1.0, -2.0, 0.5}};
  Array<float, 3> aF = {{0.1f, 0.2f}};
  Array<int, 5> aI = {{5, 4, 3}};
  Array<bool, 3> aB = {{true}};
  Array<Array<int, 3>, 2> aa;
  Array<Point, 3> ps;
  Pair q;
  Buffer<double> bD;
  Buffer<float> bF;
  void prepare() {{ bD.resize(6); bF.resize(5); }}
  void set(double v, Pair& z) {{ z.p.x = v; z.a[1] = z.p.x; }}
  double measure(const Point& z) {{ Point w = z; w.x += 1; return w.x * z.f + z.x; }}
{functions}
  void process(Block& io) {{
    for (int i = 0; i < io.frames; ++i) {{
      mD = io[0][i];
{body}      double left = mD + mF + mI + (mB ? 1 : 0);
      for (int k = 0; k < 4; ++k) left += aD[k] + bD[k];
      double right = q.p.x + q.a[1];
      for (int k = 0; k < 3; ++k)
        right = right * 0.5 + ps[k].x + ps[k].f + ps[k].n + (ps[k].b ? 2 : 0) + aF[k] + aI[k]
              + (aB[k] ? 1 : 0) + aa[0][k] + aa[1][k] + bF[k];
      io[0][i] = left;
      io[1][i] = right;
    }}
  }}
}};
"""


def main():
    first, count, out = int(sys.argv[1]), int(sys.argv[2]), sys.argv[3]
    seeds = range(first, first + count)
    scripts = {seed: Script(seed).text() for seed in seeds}
    with open(out, "w", encoding="utf-8", newline="\n") as f:
        f.write("// Generated by generate_scripts.py. Do not edit.\n"
                '#include "fuzz.h"\n\nnamespace supple::script {\n')
        for seed, text in scripts.items():
            f.write(f"namespace seed_{seed} {{\n{text}}}\n")
        f.write("}  // namespace supple::script\n\n"
                "const std::vector<supple::scripttest::Fuzzed>& supple::scripttest::fuzzed() {\n"
                "    static const std::vector<Fuzzed> all = {\n")
        for seed, text in scripts.items():
            # In pieces: MSVC limits one string literal's length.
            pieces = [text[i:i + 8000] for i in range(0, len(text), 8000)]
            literal = "\n".join(f'R"script({piece})script"' for piece in pieces)
            f.write(f"        {{{seed}, std::string({literal}), &native<script::seed_{seed}::T>}},\n")
        f.write("    };\n    return all;\n}\n")


if __name__ == "__main__":
    main()
