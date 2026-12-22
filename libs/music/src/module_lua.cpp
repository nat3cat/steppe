// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// module(name, component, ports) in music code
// (docs/specs/music-components.md#exported-modules): a pure declaration that a component
// can become a rack module. Evaluating it checks the declaration and records
// it in the plan; it schedules nothing, builds no signal and installs
// nothing. The music.module command turns a recorded export into a module.
#include <algorithm>
#include <cmath>
#include <exception>
#include <string>
#include <string_view>
#include <vector>

#include "compiler.h"
#include "module_export.h"

namespace supple::music::detail {
namespace {

constexpr const char* kExample =
    "use module('Clay', clay, {inputs = {x = 'audio', heat = 'cv'}, output = 'audio'})";
constexpr std::size_t kMaxText = 200;  // help and description, bytes
constexpr std::size_t kMaxKeys = 16;   // in one table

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

// The arguments of one call. Any fault is raised as the Lua error the
// program reports.
class Declaration {
  public:
    explicit Declaration(lua_State* state) : L(state), b_(builder(state)), line_(line(state)) {}

    ExportRecord read() {
        arity(L, 3, 3, kExample);
        if (lua_type(L, 1) != LUA_TSTRING)
            stop("music.arguments", "module() needs a name for the module first",
                 "name the module first, e.g. module('Clay', clay, {...})");
        const int index = component();
        if (!lua_istable(L, 3))
            stop("music.arguments", "module() needs a table of ports third", kExample);
        const auto& c = b_.plan.components[static_cast<std::size_t>(index)];

        ModuleExport info;
        info.name = text(1);
        if (!validName(info.name))
            refuse("'" + shown(info.name) + "' is not a module name",
                   "use 1 to 63 letters, digits, spaces, '-' or '_', starting with a letter, "
                   "e.g. module('Clay', ...)");
        for (const auto& key : keys(3))
            if (key != "inputs" && key != "output" && key != "description")
                refuse("module() does not take '" + shown(key) + "'", unsupported(key, c.name));
        info.component = c.name;
        info.inputs = inputs(c);
        if (lua_getfield(L, 3, "output") != LUA_TNIL) {
            const auto port = this->port("output", false);
            info.output = port.kind;
            info.outputHelp = port.help;
        }
        lua_pop(L, 1);
        if (const int type = lua_getfield(L, 3, "description"); type == LUA_TSTRING)
            info.description = plainText("the description");
        else if (type != LUA_TNIL)
            refuse("description is a sentence in quotes",
                   "description = 'A soft saturator that warms with heat.'");
        lua_pop(L, 1);
        info.slug = slug(info.name);
        info.outputKey = outputKey(info.inputs);
        info.line = line_;
        info.states = c.fields.size();
        info.instructions = c.instructionCount();
        info.delays = c.delays.size();
        info.canonical = c.canonical;
        return {std::move(info), index};
    }

  private:
    lua_State* L;
    Builder& b_;
    int line_;

    [[noreturn]] void stop(const char* code, std::string message, std::string hint) const {
        fail(L, Error(code, std::move(message), "/source", std::move(hint)).withLoc({line_, 1}));
        std::terminate();  // fail() throws
    }
    [[noreturn]] void refuse(std::string message, std::string hint) const {
        stop(kModuleExportCode, std::move(message), std::move(hint));
    }

    std::string text(int index) const {
        std::size_t size = 0;
        const char* bytes = lua_tolstring(L, index, &size);
        return {bytes, size};
    }
    std::string plainText(const std::string& what) const {
        auto out = text(-1);
        if (out.size() > kMaxText || !printable(out))
            refuse(what + " is not a short line of plain text",
                   "use at most 200 printable ASCII characters");
        return out;
    }
    // In byte order, so that the first fault does not depend on Lua's.
    std::vector<std::string> keys(int table) const {
        chargeTable(L, table);
        table = lua_absindex(L, table);
        std::vector<std::string> out;
        for (lua_pushnil(L); lua_next(L, table);) {
            lua_pop(L, 1);
            if (lua_type(L, -1) != LUA_TSTRING)
                refuse("module()'s ports are named by strings",
                       "name each input after a process() parameter: inputs = {x = 'audio'}");
            if (out.size() == kMaxKeys)
                refuse("module()'s table lists more than 16 names",
                       "list each process() parameter once");
            out.push_back(text(-1));
        }
        std::sort(out.begin(), out.end());
        return out;
    }

    int component() const {
        const int index = componentFunction(L, 2);
        if (index >= 0) return index;
        if (luaL_testudata(L, 2, kSignal))
            refuse("module() exports a component, not a signal",
                   "pass the function component [[...]] returned (clay), not a signal "
                   "made by calling it (clay(x, heat))");
        if (lua_isfunction(L, 2))
            refuse("module() exports a component, not a Lua function or built-in signal",
                   "only a component can become a module: pass the function "
                   "component [[...]] returned, or move the code into the component");
        refuse("module() exports a component made with component [[...]]",
               "local clay = component [[struct Clay : Processor { ... };]], then "
               "module('Clay', clay, {...})");
    }

    // Each process() parameter once, in process() order.
    std::vector<RackModulePort> inputs(const Component& c) const {
        std::string names;
        for (const auto& input : c.inputs) names += (names.empty() ? "" : ", ") + input;
        std::vector<RackModulePort> ports(c.inputs.size());
        if (const int type = lua_getfield(L, 3, "inputs"); type == LUA_TTABLE) {
            for (const auto& input : keys(-1)) {
                const auto at = std::find(c.inputs.begin(), c.inputs.end(), input);
                if (at == c.inputs.end())
                    refuse(c.name + " has no input '" + shown(input) + "'",
                           "inputs are named after its process() parameters: " + names);
                lua_getfield(L, -1, input.c_str());
                auto& p = ports[static_cast<std::size_t>(at - c.inputs.begin())];
                p = port("input " + input, true);
                p.input = input;
                lua_pop(L, 1);
            }
        } else if (type != LUA_TNIL) {
            refuse("inputs is a table of process() parameters and their kinds",
                   "inputs = {x = 'audio', heat = 'cv'}");
        }
        lua_pop(L, 1);
        for (std::size_t k = 0; k < ports.size(); ++k) {
            if (ports[k].input.empty())
                refuse("inputs does not give a kind for " + c.inputs[k],
                       "name every process() parameter of " + c.name + ": " + names);
            ports[k].key = keyOf(ports[k].input);
            if (!validKey(ports[k].key))
                refuse("input " + ports[k].input + " makes no port key",
                       "port keys are lower case letters, digits and '_' from a letter: "
                       "rename the process() parameter, e.g. without a leading '_'");
            for (std::size_t j = 0; j < k; ++j)
                if (ports[j].key == ports[k].key)
                    refuse("inputs " + ports[j].input + " and " + ports[k].input +
                               " make the same port key " + ports[k].key,
                           "rename one process() parameter");
        }
        return ports;
    }

    // A kind ('cv') or a table {kind = 'cv', normal = 0.5, help = '...'} at
    // the top of the stack. An output has no normal.
    RackModulePort port(const std::string& what, bool input) const {
        const auto needsKind = [&] {
            refuse(what + " needs a kind",
                   "give one of " + kindList() +
                       (input ? ", or {kind = 'cv', normal = 0, help = '...'}" : ""));
        };
        RackModulePort out;
        std::string kind;
        if (lua_type(L, -1) == LUA_TSTRING) {
            kind = text(-1);
        } else {
            if (!lua_istable(L, -1)) needsKind();
            for (const auto& field : keys(-1))
                if (field != "kind" && field != "help" && (!input || field != "normal"))
                    refuse(what + " does not take '" + shown(field) + "'",
                           input ? "an input takes kind, normal and help"
                                 : "the output takes kind and help");
            if (lua_getfield(L, -1, "kind") != LUA_TSTRING) needsKind();
            kind = text(-1);
            lua_pop(L, 1);
            if (const int type = lua_getfield(L, -1, "normal"); type != LUA_TNIL) {
                out.normal = lua_tonumber(L, -1);
                if (type != LUA_TNUMBER || !std::isfinite(out.normal))
                    refuse(what + "'s normal is not a finite number",
                           "normal is what the port reads with no cable, e.g. normal = 0.5");
            }
            lua_pop(L, 1);
            if (lua_getfield(L, -1, "help") == LUA_TSTRING) out.help = plainText(what + "'s help");
            lua_pop(L, 1);
        }
        const auto known = portKindNamed(kind);
        if (!known) refuse(what + " has no kind '" + shown(kind) + "'", "use one of " + kindList());
        out.kind = *known;
        return out;
    }

    // The library form of a display name, unlike every other export's.
    std::string slug(const std::string& name) const {
        auto out = slugOf(name);
        for (const auto& [other, unused] : b_.plan.exports) {
            if (other.slug != out) continue;
            refuse(other.name == name ? "module '" + name + "' is already exported (line " +
                                            std::to_string(other.line) + ")"
                                      : "modules '" + other.name + "' and '" + name +
                                            "' would share the library name " + out,
                   "export each module once, outside loops, under its own name");
        }
        if (b_.plan.exports.size() >= kMaxModuleExports)
            refuse("use at most " + std::to_string(kMaxModuleExports) + " module exports",
                   "export the components you mean to install; one program can declare 16");
        return out;
    }

    static std::string outputKey(const std::vector<RackModulePort>& inputs) {
        for (const char* key : {"out", "output", "out_1", "out_2", "out_3"})
            if (std::none_of(inputs.begin(), inputs.end(),
                             [&](const RackModulePort& p) { return p.key == key; }))
                return key;
        return "out_4";
    }
};

int declare(lua_State* L) {
    auto record = Declaration(L).read();
    builder(L).plan.exports.push_back(std::move(record));
    return 0;
}

}  // namespace

void bindModuleExports(lua_State* L) { lua_register(L, "module", declare); }

}  // namespace supple::music::detail
