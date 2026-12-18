// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// module(name, component, ports) in music code
// (docs/specs/music-module-export.md): a pure declaration that a component
// can become a rack module. Evaluating it checks the declaration and records
// it in the plan; it schedules nothing, builds no signal and installs
// nothing. The music.module command turns a recorded export into a module.
#include <algorithm>
#include <array>
#include <cmath>
#include <string>
#include <string_view>

#include "compiler.h"
#include "module_export.h"

namespace supple::music::detail {
namespace {

constexpr const char* kExample =
    "use module('Clay', clay, {inputs = {x = 'audio', heat = 'cv'}, output = 'audio'})";
constexpr std::size_t kMaxText = 200;  // help and description, bytes
constexpr int kMaxEntries = 16;        // inputs read before giving up

// A Lua string as the argument table holds it. The table stays on the
// stack for the whole call, so the bytes stay valid.
struct Text {
    const char* data = nullptr;
    std::size_t size = 0;
    bool given() const { return data != nullptr; }
    std::string_view view() const { return {data ? data : "", size}; }
};

// One entry of `inputs` (or the output), read from Lua without allocating
// any C++ object: the binding raises Lua errors while reading, and a Lua
// error unwinds without running destructors.
struct Entry {
    Text name, kind, help;
    double normal = 0;
    bool hasNormal = false;
    bool badNormal = false;  // normal is not a finite number
    bool badValue = false;   // neither a kind nor a table
    Text badField;           // the first field of a table form it does not take
};

struct Declaration {
    Text name, description;
    int component = -1;
    int line = 1;
    std::array<Entry, kMaxEntries> inputs{};
    int inputCount = 0;
    bool tooManyInputs = false;
    bool inputsNotTable = false;
    Entry output{};
    bool outputGiven = false;
    Text badKey;                // the first unknown field of the ports table
    bool nonStringKey = false;  // an input or field not named by a string
    bool descriptionNotString = false;
};

// The first string in byte order, for a stable choice among several faults
// whatever order the table iterates in.
void keepFirst(Text& kept, Text candidate) {
    if (!kept.given() || candidate.view() < kept.view()) kept = candidate;
}

Text stringAt(lua_State* L, int index) {
    Text t;
    t.data = lua_tolstring(L, index, &t.size);
    return t;
}

// A port: a kind ('cv') or a table {kind = 'cv', normal = 0.5, help = '...'}.
// The value is at the top of the stack.
void readPort(lua_State* L, Entry& e, bool input) {
    if (lua_type(L, -1) == LUA_TSTRING) {
        e.kind = stringAt(L, -1);
        return;
    }
    if (!lua_istable(L, -1)) {
        e.badValue = true;
        return;
    }
    const int table = lua_gettop(L);
    lua_pushnil(L);
    while (lua_next(L, table)) {
        lua_pop(L, 1);
        if (lua_type(L, -1) != LUA_TSTRING) {
            keepFirst(e.badField, Text{"?", 1});
            continue;
        }
        const Text field = stringAt(L, -1);
        const auto f = field.view();
        if (f != "kind" && f != "help" && (!input || f != "normal")) keepFirst(e.badField, field);
    }
    if (lua_getfield(L, table, "kind") == LUA_TSTRING) e.kind = stringAt(L, -1);
    lua_pop(L, 1);
    if (lua_getfield(L, table, "help") == LUA_TSTRING) e.help = stringAt(L, -1);
    lua_pop(L, 1);
    if (input) {
        const int type = lua_getfield(L, table, "normal");
        if (type != LUA_TNIL) {
            e.hasNormal = true;
            e.normal = lua_tonumber(L, -1);
            e.badNormal = type != LUA_TNUMBER || !std::isfinite(e.normal);
        }
        lua_pop(L, 1);
    }
}

// Reads the call's arguments. Raises only Lua errors, before any C++
// object exists.
void read(lua_State* L, Declaration& d) {
    auto& b = builder(L);
    arity(L, 3, 3, kExample);
    d.line = line(L);
    if (lua_type(L, 1) != LUA_TSTRING) {
        b.errorHint = "name the module first, e.g. module('Clay', clay, {...})";
        fail(L, "music.arguments", "module() needs a name for the module first");
    }
    d.name = stringAt(L, 1);
    d.component = componentFunction(L, 2);
    if (d.component < 0) {
        b.errorPath = "/source";
        if (luaL_testudata(L, 2, kSignal)) {
            b.errorHint =
                "pass the function component [[...]] returned (clay), not a signal "
                "made by calling it (clay(x, heat))";
            fail(L, kModuleExportCode, "module() exports a component, not a signal");
        }
        if (lua_isfunction(L, 2)) {
            b.errorHint =
                "only a component can become a module: pass the function "
                "component [[...]] returned, or move the code into the component";
            fail(L, kModuleExportCode,
                 "module() exports a component, not a Lua function or built-in signal");
        }
        b.errorHint =
            "local clay = component [[struct Clay : Processor { ... };]], then "
            "module('Clay', clay, {...})";
        fail(L, kModuleExportCode, "module() exports a component made with component [[...]]");
    }
    if (!lua_istable(L, 3)) {
        b.errorHint = kExample;
        fail(L, "music.arguments", "module() needs a table of ports third");
    }
    lua_settop(L, 3);
    lua_pushnil(L);
    while (lua_next(L, 3)) {
        lua_pop(L, 1);
        if (lua_type(L, -1) != LUA_TSTRING) {
            d.nonStringKey = true;
            continue;
        }
        const Text key = stringAt(L, -1);
        const auto k = key.view();
        if (k != "inputs" && k != "output" && k != "description") keepFirst(d.badKey, key);
    }
    if (const int type = lua_getfield(L, 3, "inputs"); type == LUA_TTABLE) {
        const int inputs = lua_gettop(L);
        lua_pushnil(L);
        while (lua_next(L, inputs)) {
            if (lua_type(L, -2) != LUA_TSTRING) {
                d.nonStringKey = true;
                lua_pop(L, 1);
                continue;
            }
            if (d.inputCount == kMaxEntries) {
                d.tooManyInputs = true;
                lua_pop(L, 1);
                continue;
            }
            Entry& e = d.inputs[static_cast<std::size_t>(d.inputCount++)];
            e.name = stringAt(L, -2);
            readPort(L, e, true);
            lua_settop(L, inputs + 1);  // the key, for lua_next
        }
    } else if (type != LUA_TNIL) {
        d.inputsNotTable = true;
    }
    lua_settop(L, 3);
    if (lua_getfield(L, 3, "output") != LUA_TNIL) {
        d.outputGiven = true;
        readPort(L, d.output, false);
    }
    lua_settop(L, 3);
    if (const int type = lua_getfield(L, 3, "description"); type == LUA_TSTRING)
        d.description = stringAt(L, -1);
    else if (type != LUA_TNIL)
        d.descriptionNotString = true;
    lua_settop(L, 3);
}

bool printable(std::string_view text) {
    return std::all_of(text.begin(), text.end(), [](char ch) { return ch >= 0x20 && ch < 0x7f; });
}

// Text the musician typed, fit for a message: printable ASCII, at most 64
// bytes; anything else is shown as '?'.
std::string shown(std::string_view text) {
    std::string out;
    for (char ch : text.substr(0, 64)) out += ch >= 0x20 && ch < 0x7f ? ch : '?';
    return text.size() > 64 ? out + "..." : out;
}

bool validName(std::string_view name) {
    if (name.empty() || name.size() > 63) return false;
    if (!((name[0] >= 'A' && name[0] <= 'Z') || (name[0] >= 'a' && name[0] <= 'z'))) return false;
    return std::all_of(name.begin(), name.end(), [](char ch) {
        return (ch >= 'A' && ch <= 'Z') || (ch >= 'a' && ch <= 'z') || (ch >= '0' && ch <= '9') ||
               ch == ' ' || ch == '-' || ch == '_';
    });
}

// The library form of a display name: lower case, every other run of
// characters one '-'.
std::string slugOf(std::string_view name) {
    std::string out;
    for (char ch : name) {
        if (ch >= 'A' && ch <= 'Z') ch = static_cast<char>(ch - 'A' + 'a');
        const bool keep = (ch >= 'a' && ch <= 'z') || (ch >= '0' && ch <= '9');
        if (keep)
            out += ch;
        else if (!out.empty() && out.back() != '-')
            out += '-';
    }
    while (!out.empty() && out.back() == '-') out.pop_back();
    return out;
}

// A port key from a process() parameter, as the module compiler derives
// keys from member names: snake_case.
std::string keyOf(const std::string& name) {
    auto lower = [](char c) { return c >= 'a' && c <= 'z'; };
    auto upper = [](char c) { return c >= 'A' && c <= 'Z'; };
    auto digit = [](char c) { return c >= '0' && c <= '9'; };
    std::string out;
    for (std::size_t i = 0; i < name.size(); ++i) {
        const char c = name[i];
        if (upper(c)) {
            if (i > 0 && name[i - 1] != '_' &&
                (lower(name[i - 1]) || digit(name[i - 1]) ||
                 (i + 1 < name.size() && lower(name[i + 1]))))
                out += '_';
            out += static_cast<char>(c - 'A' + 'a');
        } else {
            out += c;
        }
    }
    return out;
}

bool validKey(std::string_view k) {
    if (k.empty() || !(k[0] >= 'a' && k[0] <= 'z')) return false;
    return std::all_of(k.begin(), k.end(), [](char c) {
        return (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_';
    });
}

std::string kindList() {
    std::string out;
    for (auto kind : {PortKind::Audio, PortKind::Cv, PortKind::Pitch, PortKind::Gate,
                      PortKind::Unipolar, PortKind::Phase})
        out += (out.empty() ? "" : ", ") + std::string(portKindName(kind));
    return out;
}

// Why a ports-table field is not taken, for the fields a musician might
// reasonably expect.
std::string unsupported(std::string_view key, const std::string& component) {
    if (key == "outputs")
        return "a module export has one output, what " + component +
               "'s process() returns: give output = 'audio' (or another kind)";
    if (key == "params" || key == "knobs" || key == "controls" || key == "parameters")
        return "exported modules have no knobs yet: keep the value an input of " + component +
               " and patch a knob or cable into that port";
    if (key == "stereo" || key == "channels" || key == "poly" || key == "voices" ||
        key == "polyphonic")
        return "every exported port is already polyphonic (up to 16 channels), and each channel "
               "runs its own state: remove " +
               std::string(key);
    if (key == "id" || key == "vendor" || key == "name" || key == "version" || key == "library")
        return "the module's " + std::string(key) +
               " is chosen when installing it: music.module {export, name, id}";
    if (key == "tags" || key == "width" || key == "height" || key == "panel")
        return "exported modules take their tags and the automatic layout";
    return "the ports table takes inputs, output and description";
}

// Checks the declaration and records it. Returns false with b.sourceError
// set. Raises no Lua error.
bool admit(Builder& b, const Declaration& d) {
    const auto failed = [&](std::string message, std::string hint) {
        b.sourceError = Error(kModuleExportCode, std::move(message), "/source", std::move(hint))
                            .withLoc({d.line, 1});
        return false;
    };
    const auto& c = b.plan.components[static_cast<std::size_t>(d.component)];
    const std::string name(d.name.view());
    if (!validName(name))
        return failed("'" + shown(name) + "' is not a module name",
                      "use 1 to 63 letters, digits, spaces, '-' or '_', starting with a letter, "
                      "e.g. module('Clay', ...)");
    if (d.badKey.given())
        return failed("module() does not take '" + shown(d.badKey.view()) + "'",
                      unsupported(d.badKey.view(), c.name));
    if (d.nonStringKey)
        return failed("module()'s ports are named by strings",
                      "name each input after a process() parameter: inputs = {x = 'audio'}");
    if (d.inputsNotTable)
        return failed("inputs is a table of process() parameters and their kinds",
                      "inputs = {x = 'audio', heat = 'cv'}");
    if (d.descriptionNotString)
        return failed("description is a sentence in quotes",
                      "description = 'A soft saturator that warms with heat.'");
    if (d.tooManyInputs)
        return failed(c.name + " has " + std::to_string(c.inputs.size()) +
                          " inputs, and inputs lists far more",
                      "list each process() parameter once");
    // Each process() parameter once, in process() order.
    std::vector<RackModulePort> ports(c.inputs.size());
    std::vector<bool> seen(c.inputs.size(), false);
    std::string inputs;
    for (const auto& input : c.inputs) inputs += (inputs.empty() ? "" : ", ") + input;
    std::array<const Entry*, kMaxEntries> order{};
    for (int i = 0; i < d.inputCount; ++i) order[static_cast<std::size_t>(i)] = &d.inputs[i];
    std::sort(order.begin(), order.begin() + d.inputCount,
              [](const Entry* x, const Entry* y) { return x->name.view() < y->name.view(); });
    for (int i = 0; i < d.inputCount; ++i) {
        const Entry& e = *order[static_cast<std::size_t>(i)];
        const std::string input(e.name.view());
        const auto at = std::find(c.inputs.begin(), c.inputs.end(), input);
        if (at == c.inputs.end())
            return failed(c.name + " has no input '" + shown(input) + "'",
                          "inputs are named after its process() parameters: " + inputs);
        const auto k = static_cast<std::size_t>(at - c.inputs.begin());
        if (e.badValue || !e.kind.given())
            return failed(
                "input " + input + " needs a kind",
                "give one of " + kindList() + ", or {kind = 'cv', normal = 0, help = '...'}");
        if (e.badField.given())
            return failed("input " + input + " does not take '" + shown(e.badField.view()) + "'",
                          "an input takes kind, normal and help");
        const auto kind = portKindNamed(e.kind.view());
        if (!kind)
            return failed("input " + input + " has no kind '" + shown(e.kind.view()) + "'",
                          "use one of " + kindList());
        if (e.badNormal)
            return failed("input " + input + "'s normal is not a finite number",
                          "normal is what the port reads with no cable, e.g. normal = 0.5");
        if (e.help.size > kMaxText || !printable(e.help.view()))
            return failed("input " + input + "'s help is not a short line of plain text",
                          "use at most 200 printable ASCII characters");
        RackModulePort& p = ports[k];
        p.input = input;
        p.kind = *kind;
        p.normal = e.hasNormal ? e.normal : 0.0;
        p.help = std::string(e.help.view());
        seen[k] = true;
    }
    for (std::size_t k = 0; k < c.inputs.size(); ++k)
        if (!seen[k])
            return failed("inputs does not give a kind for " + c.inputs[k],
                          "name every process() parameter of " + c.name + ": " + inputs);
    for (std::size_t k = 0; k < ports.size(); ++k) {
        ports[k].key = keyOf(ports[k].input);
        if (!validKey(ports[k].key))
            return failed("input " + ports[k].input + " makes no port key",
                          "port keys are lower case letters, digits and '_' from a letter: "
                          "rename the process() parameter, e.g. without a leading '_'");
        for (std::size_t j = 0; j < k; ++j)
            if (ports[j].key == ports[k].key)
                return failed("inputs " + ports[j].input + " and " + ports[k].input +
                                  " make the same port key " + ports[k].key,
                              "rename one process() parameter");
    }
    PortKind output = PortKind::Audio;
    std::string outputHelp;
    if (d.outputGiven) {
        if (d.output.badValue || !d.output.kind.given())
            return failed("output needs a kind", "give one of " + kindList());
        if (d.output.badField.given())
            return failed("output does not take '" + shown(d.output.badField.view()) + "'",
                          "the output takes kind and help");
        const auto kind = portKindNamed(d.output.kind.view());
        if (!kind)
            return failed("output has no kind '" + shown(d.output.kind.view()) + "'",
                          "use one of " + kindList());
        if (d.output.help.size > kMaxText || !printable(d.output.help.view()))
            return failed("output's help is not a short line of plain text",
                          "use at most 200 printable ASCII characters");
        output = *kind;
        outputHelp = std::string(d.output.help.view());
    }
    if (d.description.size > kMaxText || !printable(d.description.view()))
        return failed("the description is not a short line of plain text",
                      "use at most 200 printable ASCII characters");
    ModuleExport info;
    info.name = name;
    info.slug = slugOf(name);
    for (const auto& other : b.plan.exports)
        if (other.info.slug == info.slug)
            return failed(other.info.name == name
                              ? "module '" + name + "' is already exported (line " +
                                    std::to_string(other.info.line) + ")"
                              : "modules '" + other.info.name + "' and '" + name +
                                    "' would share the library name " + info.slug,
                          "export each module once, outside loops, under its own name");
    if (b.plan.exports.size() >= kMaxModuleExports)
        return failed("use at most " + std::to_string(kMaxModuleExports) + " module exports",
                      "export the components you mean to install; one program can declare 16");
    info.component = c.name;
    info.inputs = std::move(ports);
    info.output = output;
    for (const char* key : {"out", "output", "out_1", "out_2", "out_3", "out_4"})
        if (std::none_of(info.inputs.begin(), info.inputs.end(),
                         [&](const RackModulePort& p) { return p.key == key; })) {
            info.outputKey = key;
            break;
        }
    info.description = std::string(d.description.view());
    info.line = d.line;
    info.states = c.fields.size();
    info.instructions = c.instructionCount();
    info.delays = c.delays.size();
    info.canonical = c.canonical;
    info.outputHelp = std::move(outputHelp);
    b.plan.exports.push_back(ExportRecord{std::move(info), d.component});
    return true;
}

int declare(lua_State* L) {
    Declaration d;
    read(L, d);
    if (!admit(builder(L), d)) {
        lua_pushliteral(L, "music source error");
        return lua_error(L);
    }
    return 0;
}

}  // namespace

void bindModuleExports(lua_State* L) { lua_register(L, "module", declare); }

}  // namespace supple::music::detail
