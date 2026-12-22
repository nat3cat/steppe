// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
//
// Types: resolving each as it is written, the layout of every struct, and the
// values an instance starts with.
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <map>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "sema.h"

namespace supple::scriptc {

namespace {

constexpr int kMaxStructBytes = 64 << 20;  // a plugin's whole state; Buffers hold the big data

}  // namespace

std::string Sema::typeName(const QualType& q) const {
    if (!q.type) return "?";
    return (q.isConst ? "const " : "") + q.type->name + (q.isRef ? "&" : "");
}

// `form` is what the script writes: Array, SharedArray, Group, or a module's
// Params, Inputs and Outputs, which name no element type.
const Type* Sema::arrayType(const Type* element, int count, const std::string& form) {
    const bool members = form == "Params" || form == "Inputs" || form == "Outputs";
    const std::string name =
        form + "<" + (members ? "" : element->name + ", ") + std::to_string(count) + ">";
    auto it = arrays_.find(name);
    if (it != arrays_.end()) return it->second;
    auto t = std::make_unique<Type>();
    t->kind = TypeKind::Array;
    t->name = name;
    t->element = element;
    t->count = count;
    t->shared = form == "SharedArray";
    t->group = form == "Group";
    t->members = members;
    t->align = members ? std::max(8, element->align) : element->align;
    const long long bytes = static_cast<long long>(element->size) * (count + 1) +
                            (members ? 8 : 0);  // spare element and sample
    t->size = bytes > kMaxStructBytes ? kMaxStructBytes + 1 : static_cast<int>(bytes);
    Type* raw = t.get();
    unit_.types.push_back(std::move(t));
    arrays_[name] = raw;
    return raw;
}

// Group<Pad, 16>.
const Type* Sema::groupType(TypeSpec* spec) {
    const std::string example =
        "struct Pad { Param level = decibels(...); };  and in the plugin  "
        "Group<Pad, 16> pads = group(\"Pad\");";
    const bool written = spec->typeArgs.size() == 1 && spec->valueArgs.size() == 1 &&
                         !spec->argIsType.empty() && spec->argIsType[0];
    const TypeSpec* of = written ? spec->typeArgs[0] : nullptr;
    StructDecl* s = of && of->path.size() == 1 ? findStruct(of->path[0]) : nullptr;
    if (!s || of->isRef || of->isConst || !s->holdsParams) {
        error(spec->loc, "script.group.element", "a Group repeats a struct of parameters", example);
        return nullptr;
    }
    std::int64_t n = 0;
    if (!constantInt(spec->valueArgs[0], n) || n < 1 || n > 64) {
        error(spec->loc, "script.group.size", "a Group has 1 to 64 elements",
              "Group<" + of->path[0] + ", 4>, with a literal or a constexpr int");
        return nullptr;
    }
    declaredBefore(s, of->loc);
    s->grouped = true;
    layout(s);
    return s->type ? arrayType(s->type, static_cast<int>(n), "Group") : nullptr;
}

// Whether a value of this type would be a copy of parameters.
bool Sema::holdsParams(const Type* t) {
    return t && (t->group || (t->kind == TypeKind::Struct && t->structDecl->holdsParams));
}

const Type* Sema::bufferType(const Type* element) {
    return b_.cls("Buffer<" + element->name + ">")->type;
}

const Type* Sema::resolve(TypeSpec* spec, bool allowVoid) {
    if (!spec) return nullptr;
    if (spec->resolved) return spec->resolved;
    const Type* t = nullptr;
    std::vector<std::string> path = spec->path;
    while (path.size() > 1 && (path[0] == "supple" || path[0] == "script"))
        path.erase(path.begin());
    const std::string first = path.empty() ? std::string() : path[0];
    if (spec->unsupported) return nullptr;
    // A name the script declares is the script's, whatever the runtime calls
    // by it; supple::script:: in front asks for the runtime's.
    const bool runtimes = path.size() != spec->path.size();
    StructDecl* ownStruct = runtimes ? nullptr : findStruct(first);
    EnumDecl* ownEnum = runtimes || ownStruct ? nullptr : findEnum(first);
    if ((ownStruct || ownEnum) && !(spec->typeArgs.empty() && spec->valueArgs.empty())) {
        error(spec->loc, "script.unsupported.template",
              "'" + first + "' is this script's own type here, not the runtime's template",
              "give your " + std::string(ownStruct ? "struct" : "enum") +
                  " another name to use the runtime's " + first);
        return nullptr;
    }
    if (!runtimes && !ownStruct && !ownEnum && b_.typeNames().count(first) &&
        (functions_.count(first) || globals_.count(first))) {
        const std::string what = functions_.count(first) ? "function" : "constant";
        error(spec->loc, "script.name.hidden",
              "'" + first + "' is this script's own " + what + ", which hides the runtime's type",
              "give your " + what + " another name");
        return nullptr;
    }
    if (path.size() == 1) {
        if (ownStruct) {
            declaredBefore(ownStruct, spec->loc);
            layout(ownStruct);
            t = ownStruct->type;
        } else if (ownEnum) {
            declaredBefore(ownEnum, spec->loc);
            t = ownEnum->type;
        } else if (first == "const char*")
            t = b_.stringType();
        else if (first == "Params" || first == "Inputs" || first == "Outputs") {
            if (!spec->typeArgs.empty() || spec->valueArgs.size() != 1) {
                error(spec->loc, "script.module.array_size",
                      "a declaration array takes one constant size",
                      "write " + first + "<16> or use a constexpr int");
                return nullptr;
            }
            std::int64_t n = 0;
            const int limit = first == "Params" ? 256 : 32;
            if (!constantInt(spec->valueArgs[0], n) || n < 1 || n > limit) {
                error(spec->loc, "script.module.array_size",
                      "a declaration array size is 1.." + std::to_string(limit),
                      "use a positive literal or constexpr int within the module's declaration "
                      "limits");
                return nullptr;
            }
            const auto* element = b_.cls(first == "Params"   ? "Param"
                                         : first == "Inputs" ? "Input"
                                                             : "Output")
                                      ->type;
            t = arrayType(element, static_cast<int>(n), first);
        } else if (first == "Group") {
            t = groupType(spec);
            if (!t) return nullptr;
        } else if (first == "Shared") {
            const Type* value = spec->typeArgs.size() == 1 && spec->valueArgs.empty()
                                    ? resolve(spec->typeArgs[0])
                                    : nullptr;
            const BuiltinClass* c = value ? b_.shared(value) : nullptr;
            if (!c) {
                if (spec->typeArgs.size() != 1 || value)
                    error(spec->loc, "script.shared.type",
                          "a Shared holds one double, float, int or bool",
                          "Shared<double> level;  (and SharedArray<float, 256> for many)");
                return nullptr;
            }
            t = c->type;
        } else if (first == "void")
            t = b_.voidType();
        else if (first == "bool")
            t = b_.boolType();
        else if (first == "int")
            t = b_.intType();
        else if (first == "float")
            t = b_.floatType();
        else if (first == "double")
            t = b_.doubleType();
        else if (first == "Array" || first == "Buffer" || first == "ScratchBuffer" ||
                 first == "SharedArray") {
            const bool isArray = first == "Array" || first == "SharedArray";
            if (spec->typeArgs.empty() || (isArray && spec->valueArgs.size() != 1) ||
                (!isArray && spec->typeArgs.size() != 1) || spec->argIsType.empty() ||
                !spec->argIsType[0]) {
                error(spec->loc, "script.type.template",
                      first == "SharedArray"
                          ? "write SharedArray<type, size>, such as SharedArray<float, 256>"
                      : isArray ? "write Array<type, size>, such as Array<float, 512>"
                      : first == "ScratchBuffer" ? "write ScratchBuffer<double>"
                                                 : "write Buffer<type>, such as Buffer<float>",
                      "an Array has a fixed size; a Buffer is sized in prepare()");
                return nullptr;
            }
            const Type* element = resolve(spec->typeArgs[0]);
            if (!element) return nullptr;
            if (element->members) {
                error(
                    spec->loc, "script.module.array_location",
                    "declaration arrays are direct members",
                    "declare Params<N>, Inputs<N> or Outputs<N> directly in the plugin or module, "
                    "one per line");
                return nullptr;
            }
            if (spec->typeArgs[0]->isRef || spec->typeArgs[0]->isConst) {
                error(spec->loc, "script.type.template",
                      "an " + first + "'s elements are plain values, not const or references",
                      "drop the const or &: " + first +
                          (first == "Array" ? "<float, 8>" : "<float>"));
                return nullptr;
            }
            if (first == "SharedArray" &&
                !(element->kind == TypeKind::Double || element->kind == TypeKind::Float ||
                  element->kind == TypeKind::Int || element->kind == TypeKind::Bool)) {
                error(spec->loc, "script.shared.type",
                      "a SharedArray holds double, float, int or bool",
                      "SharedArray<float, 256> scope;");
                return nullptr;
            }
            if (isArray && Builtins::isShared(element)) {
                error(spec->loc, "script.shared.array",
                      "an Array of Shared values is a SharedArray",
                      "SharedArray<" + element->builtin->sharedValue->name + ", N> name;");
                return nullptr;
            }
            if (isArray) {
                if (element->kind == TypeKind::Object && element->builtin == b_.param()) {
                    error(spec->loc, "script.param.array", "parameters are declared one by one",
                          "Param band1Gain = decibels(...); Param band2Gain = ...;");
                    return nullptr;
                }
                if (b_.isSource(element)) {
                    error(spec->loc, "script.source.array", "sources are declared one by one",
                          "Source lfo1 = voiceSource(\"LFO 1\"); Source lfo2 = ...;");
                    return nullptr;
                }
                if (b_.isFile(element)) {
                    error(spec->loc, "script.file.array", "files are declared one by one",
                          element->name + " kick = audioFile(\"Kick\"); " + element->name +
                              " snare = ...;");
                    return nullptr;
                }
                if (element->kind == TypeKind::Object && !element->builtin->declarable) {
                    error(spec->loc, "script.type.template",
                          "an Array cannot hold " + element->name,
                          "keep " + element->name +
                              " as a member of its own, or hold numbers in the Array");
                    return nullptr;
                }
                std::int64_t n = 0;
                if (!constantInt(spec->valueArgs[0], n) || n <= 0) {
                    error(spec->valueArgs[0]->loc, "script.type.array_size",
                          "an Array's size must be a positive constant int",
                          "Array<float, 512>, or a constexpr int");
                    return nullptr;
                }
                if (n > (1 << 24)) {
                    error(spec->valueArgs[0]->loc, "script.type.array_size",
                          "an Array of " + std::to_string(n) +
                              " elements is too large to live in the plugin",
                          "use a Buffer<T> and resize it in prepare()");
                    return nullptr;
                }
                t = arrayType(element, static_cast<int>(n), first);
                if (t->size > kMaxStructBytes)
                    error(spec->loc, "script.type.array_size", t->name + " is larger than 64 MiB",
                          "use a Buffer<T> and resize it in prepare()");
            } else {
                if (!(element->kind == TypeKind::Double || element->kind == TypeKind::Float ||
                      element->kind == TypeKind::Int)) {
                    error(spec->loc, "script.type.buffer", "a Buffer holds double, float or int",
                          "Buffer<float>, Buffer<double> or Buffer<int>; an Array<T, N> holds "
                          "other types");
                    return nullptr;
                }
                if (first == "ScratchBuffer" && element->kind != TypeKind::Double) {
                    error(spec->loc, "script.type.buffer", "a ScratchBuffer holds double",
                          "ScratchBuffer<double>, or a Buffer<T> for other numbers");
                    return nullptr;
                }
                t = first == "ScratchBuffer" ? b_.cls("ScratchBuffer<double>")->type
                                             : bufferType(element);
            }
        } else if (const BuiltinClass* c = b_.cls(first)) {
            t = c->type;
        } else if (const Type* named = b_.enumNamed(first)) {
            t = named;
        }
    } else if (path.size() >= 2) {
        // Outer::Inner, Oscillator::Shape.
        if (ownStruct) {
            declaredBefore(ownStruct, spec->loc);
            StructDecl* cur = ownStruct;
            for (size_t i = 1; i < path.size() && cur; ++i) {
                StructDecl* inner = nullptr;
                for (StructDecl* n : cur->nested)
                    if (n->name == path[i]) inner = n;
                if (inner) {
                    cur = inner;
                    if (i + 1 == path.size()) {
                        layout(cur);
                        t = cur->type;
                    }
                    continue;
                }
                for (EnumDecl* e : cur->enums)
                    if (e->name == path[i] && i + 1 == path.size()) t = e->type;
                break;
            }
        } else if (const BuiltinClass* c = ownEnum ? nullptr : b_.cls(first);
                   c && path.size() == 2) {
            auto it = c->nestedTypes.find(path[1]);
            if (it != c->nestedTypes.end()) t = it->second;
        }
    }
    if (!t) {
        std::string full;
        for (const auto& p : spec->path) full += (full.empty() ? "" : "::") + p;
        std::string hint;
        if (full == "Smoother")
            hint =
                "parameters glide by themselves: declare it with .smoothed(ms) and read it with "
                ".at(i)";
        else if (full == "SmoothedValue")
            hint = "declare the parameter with .smoothed(ms) and read it with .at(i)";
        else if (full == "AudioBuffer" || full == "ProcessContext")
            hint = "process() takes Block& io: io[channel][frame]";
        error(spec->loc, "script.type.unknown", "unknown type '" + full + "'", hint);
        return nullptr;
    }
    if (t->isVoid() && !allowVoid) {
        error(spec->loc, "script.type.void", "void is only a function's result",
              "give it a value's type: double, float, int or bool");
        return nullptr;
    }
    if (t->kind == TypeKind::Struct && holdsParams(t) && !spec->isRef) {
        error(spec->loc, "script.param.location",
              "'" + t->name + "' holds parameters, which a Group makes and nothing copies",
              "Group<" + t->name + ", 4> name = group(\"" + t->name +
                  "\"); and hand one on as const " + t->name + "&");
        return nullptr;
    }
    spec->resolved = t;
    return t;
}

bool Sema::copyable(const Type* t) const {
    if (!t) return true;
    switch (t->kind) {
        case TypeKind::Object:
            return !t->builtin->resource;
        case TypeKind::Buffer:
            return false;
        case TypeKind::Array:
            return copyable(t->element);
        case TypeKind::Struct:
            for (FieldDecl* f : t->structDecl->fields)
                if (!f->isStatic && !copyable(f->qt.type)) return false;
            return true;
        default:
            return true;
    }
}

bool Sema::declarable(const Type* t) const {
    if (!t) return true;
    switch (t->kind) {
        case TypeKind::Object:
            return t->builtin->declarable && !t->builtin->resource && t->builtin != b_.param() &&
                   !b_.isFile(t) && !b_.isSource(t);
        case TypeKind::Buffer:
            return false;
        case TypeKind::Array:
            return declarable(t->element);
        case TypeKind::Struct:
            for (FieldDecl* f : t->structDecl->fields)
                if (!f->isStatic && !declarable(f->qt.type)) return false;
            return true;
        default:
            return true;
    }
}

void collectObjects(const Type* type, int base, std::vector<ObjectSlot>& out) {
    if (!type) return;
    switch (type->kind) {
        case TypeKind::Object:
        case TypeKind::Buffer:
            if (type->builtin->construct) out.push_back({base, type->builtin});
            break;
        case TypeKind::Array:
            for (int i = 0; i <= type->count; ++i)
                collectObjects(type->element, base + i * type->element->size, out);
            break;
        case TypeKind::Struct:
            for (FieldDecl* f : type->structDecl->fields)
                if (!f->isStatic) collectObjects(f->qt.type, base + f->offset, out);
            break;
        default:
            break;
    }
}

void Sema::layout(StructDecl* s) {
    if (s->laidOut) return;
    if (s->layingOut) {
        error(s->loc, "script.type.recursive", "struct " + s->name + " contains itself",
              "a struct cannot hold a value of its own type");
        return;
    }
    s->layingOut = true;
    auto t = std::make_unique<Type>();
    t->kind = TypeKind::Struct;
    t->name = s->name;
    t->structDecl = s;
    s->type = t.get();
    unit_.types.push_back(std::move(t));
    const InStruct scope(*this, s, false);
    int offset = s->base != PluginKind::None ? b_.pluginBaseSize() : 0;
    int align = s->base != PluginKind::None ? 8 : 1;
    for (FieldDecl* f : s->fields) {
        const Type* ft = resolve(f->spec);
        if (!ft) continue;
        f->qt = QualType{ft, f->spec->isConst || f->spec->isConstexpr, false};
        if (f->spec->isRef) {
            error(f->loc, "script.type.reference_member", "a member cannot be a reference",
                  "hold the value itself, or an index into an Array");
            continue;
        }
        const bool params = ft->members && ft->element->builtin == b_.param();
        if (ft->members &&
            ((s->base != PluginKind::Module && !(params && s->base != PluginKind::None)) ||
             f->isStatic || !f->oneDeclarator))
            error(f->loc, "script.module.array_location",
                  params ? "Params<N> is a member of the plugin struct itself, declared by itself"
                         : "declaration arrays are direct Module members, declared separately",
                  "declare one Params<N>, Inputs<N> or Outputs<N> member per line");
        const Type* held = ft;
        while (held->kind == TypeKind::Array || held->kind == TypeKind::Buffer)
            held = held->element;
        if (b_.isPort(held)) {
            if (s->base != PluginKind::Module || (held != ft && !ft->members) || f->isStatic)
                error(f->loc, "script.module.port_location", "ports are direct members of a module",
                      "declare Input or Output one by one in the struct deriving from Module");
            if (!f->oneDeclarator)
                error(f->loc, "script.module.port_declaration", "declare each port separately",
                      "write Input a = audioIn(\"A\"); Input b = audioIn(\"B\");");
        }
        if (s->base == PluginKind::Module && b_.isSource(held))
            error(f->loc, "script.module.source",
                  "modules use cable inputs instead of Source members",
                  "declare a cvIn() or unipolarIn() Input and connect it with a cable");
        if (s->base == PluginKind::Module && b_.isFile(held))
            error(f->loc, "script.module.file", "file members are not yet in modules",
                  "use a plugin for AudioFile or Convolver; modules currently use cable inputs");
        if (f->isStatic) {
            if (!f->spec->isConstexpr && !f->spec->isConst) {
                error(f->loc, "script.type.static_member",
                      "a static member would be shared by every instance of the plugin",
                      "make it a plain member, or a constant: static constexpr");
            }
            if (!(ft->isScalar() ||
                  (ft->kind == TypeKind::Object &&
                   (ft->builtin == b_.info() || ft->builtin == b_.cls("ModuleInfo"))))) {
                error(f->loc, "script.type.static_member",
                      "static constexpr members are numbers (or the plugin's Info)",
                      "make it a plain member, set in prepare()");
            }
            continue;
        }
        if (f->spec->isConst || f->spec->isConstexpr) {
            error(f->loc, "script.type.const_member", "a const member has no use in a script",
                  "make it static constexpr (a constant shared by all) or a plain member");
        }
        if (ft->kind == TypeKind::Object &&
            (ft->builtin == b_.info() || ft->builtin == b_.cls("ModuleInfo"))) {
            const bool module = ft->builtin == b_.cls("ModuleInfo");
            const std::string identity = module ? "ModuleInfo" : "Info";
            error(f->loc, module ? "script.module.info" : "script.plugin.info",
                  identity + " is declared static constexpr",
                  "static constexpr " + identity + " info = {.name = \"...\", .id = \"...\"};");
            continue;
        }
        if (s->holdsParams && ft->builtin != b_.param()) {
            error(f->loc, "script.group.member",
                  s->name + " holds parameters, and then nothing else",
                  "keep '" + f->name + "' in a struct of its own: Array<" + s->name + "State, 16>");
            continue;
        }
        if (ft->group && s->base == PluginKind::None) {
            error(f->loc, "script.param.location",
                  "a Group is a member of the plugin struct itself",
                  "move '" + f->name + "' into the struct that derives from Effect");
            continue;
        }
        if (b_.isFile(ft) && s->base == PluginKind::None) {
            error(f->loc, "script.file.location", "files are members of the plugin struct itself",
                  "move '" + f->name + "' into the struct that derives from Effect");
            continue;
        }
        if (b_.isSource(ft) && s->base == PluginKind::None) {
            error(f->loc, "script.source.location",
                  "sources are members of the plugin struct itself",
                  "move '" + f->name + "' into the struct that derives from Instrument or Effect");
            continue;
        }
        if (ft->kind == TypeKind::Object && !ft->builtin->declarable && ft->builtin != b_.param()) {
            error(f->loc, "script.type.member",
                  ft->name + " is the runtime's to make; it cannot be a member",
                  ft->builtin == b_.block()
                      ? "process() receives it: void process(Block& io)"
                      : "use the one the runtime passes in, such as process()'s Block& io");
            continue;
        }
        if (ft->kind == TypeKind::Struct) layout(ft->structDecl);
        const int a = std::max(1, ft->align);
        offset = (offset + a - 1) / a * a;
        f->offset = offset;
        offset += ft->size;
        align = std::max(align, a);
        if (offset > kMaxStructBytes) {
            error(f->loc, "script.type.size", s->name + " is larger than 64 MiB",
                  "keep large data in Buffers, sized in prepare()");
            offset = kMaxStructBytes;
        }
    }
    s->type->size = std::max(1, (offset + align - 1) / align * align);
    s->type->align = align;
    s->laidOut = true;
    s->layingOut = false;
}

void Sema::enumTypes() {
    for (EnumDecl* e : allEnums_) {
        auto t = std::make_unique<Type>();
        t->kind = TypeKind::Enum;
        t->name = e->outer ? e->outer->name + "::" + e->name : e->name;
        t->size = 4;
        t->align = 4;
        t->enumDecl = e;
        e->type = t.get();
        unit_.types.push_back(std::move(t));
    }
}

void Sema::checkStructs() {
    for (StructDecl* s : allStructs_) layout(s);
    for (StructDecl* s : allStructs_)
        for (FieldDecl* f : s->fields)
            if (s->holdsParams && !s->grouped && f->qt.type && f->qt.type->builtin == b_.param())
                error(f->loc, "script.param.location",
                      "parameters are members of the plugin struct itself, or of a Group's struct",
                      "move '" + f->name +
                          "' into the struct that derives from Effect, or repeat " + s->name +
                          " there: Group<" + s->name + ", 4> name = group(\"" + s->name + "\");");
    // Static constants and default member initializers.
    for (StructDecl* s : allStructs_) {
        const InStruct scope(*this, s, true);
        for (FieldDecl* f : s->fields) {
            if (!f->qt.type) continue;
            const Type* t = f->qt.type;
            if (f->isStatic) {
                if (t->kind == TypeKind::Object) continue;  // Info: the plugin's
                if (!f->init) {
                    error(f->loc, "script.constant.required",
                          "a static constexpr member needs its value",
                          "give it one where it is declared: static constexpr double kMax = 1.0;");
                    continue;
                }
                constantOf(f);
                continue;
            }
            if (t->members) {
                if (!f->init)
                    error(f->loc, "script.module.array_declaration",
                          "a declaration array needs a factory spec",
                          "Params<16> pitch = semitones(\"Pitch\", -24, 24, 0);");
                continue;
            }
            if (t->group) {
                if (!f->init)
                    error(f->loc, "script.group.declaration", "a Group is declared with its name",
                          t->name + " " + f->name + " = group(\"" + t->element->name + "\");");
                continue;  // evaluated with the plugin
            }
            if (t->kind == TypeKind::Object && t->builtin == b_.param()) {
                if (!f->init)
                    error(f->loc, "script.param.declaration",
                          "a parameter is declared with its description",
                          "Param " + f->name + " = decibels(\"Gain\", -24, 24, 0);");
                continue;  // evaluated with the plugin
            }
            if (b_.isPort(t)) {
                if (!f->init)
                    error(f->loc, "script.module.port_declaration", "a port needs its description",
                          "Input in = audioIn(\"In\"); Output out = audioOut(\"Out\");");
                continue;
            }
            if (Builtins::isShared(t)) {
                if (s->base == PluginKind::None)
                    error(f->loc, "script.shared.where",
                          "Shared members belong to the plugin struct",
                          "declare '" + f->name +
                              "' in the struct that derives from Effect or Instrument");
                else if (f->init)
                    error(f->init->loc, "script.shared.initial",
                          "'" + f->name + "' starts at zero; the audio code sets it",
                          "declare it as " + t->name + " " + f->name +
                              "; and set() it in prepare() or process()");
                continue;
            }
            if (t->kind == TypeKind::String) {
                error(f->loc, "script.text.member",
                      "text lasts only while the editor draws, so it is not a member",
                      "keep the number, and format it in draw(): format(\"%.1f\", x)");
                continue;
            }
            // An Array of text, or of Arrays of it, is text all the same (and
            // a member's starting state would drop its words).
            const Type* held = t;
            while (held->kind == TypeKind::Array) held = held->element;
            if (held->kind == TypeKind::String) {
                error(f->loc, "script.text.member",
                      t->name +
                          " holds text, which lasts only while the editor draws, so it is "
                          "not a member",
                      "declare it in the function that draws the words: " + t->name + " " +
                          f->name + " = {...}; or draw each from a switch that calls g.fillText()");
                continue;
            }
            if (b_.isSource(t)) {
                if (!f->init)
                    error(f->loc, "script.source.declaration", "a source is declared with its name",
                          "Source " + f->name + " = voiceSource(\"LFO 1\");");
                continue;  // evaluated with the plugin
            }
            if (b_.isFile(t)) {
                if (!f->init)
                    error(f->loc, "script.file.declaration", "a file is declared with its name",
                          t->builtin == b_.convolver()
                              ? "Convolver " + f->name + " = impulseResponse(\"Room\");"
                              : "AudioFile " + f->name + " = audioFile(\"Sample\");");
                continue;  // evaluated with the plugin
            }
            if (!f->init) {
                if (t->isScalar())
                    error(f->loc, "script.member.initial",
                          "give '" + f->name +
                              "' a starting value (C++ leaves an unset member undefined)",
                          t->kind == TypeKind::Bool ? "bool " + f->name + " = false;"
                          : t->kind == TypeKind::Enum
                              ? t->name + " " + f->name + " = " + t->name + "::...;"
                              : t->name + " " + f->name + " = 0;");
                continue;
            }
            if (t->kind == TypeKind::Object || t->kind == TypeKind::Buffer) {
                if (f->init->kind != ExprKind::InitList ||
                    !static_cast<InitListExpr*>(f->init)->items.empty())
                    error(f->init->loc, "script.member.initial",
                          t->name + " starts empty; set it up in prepare()",
                          "declare it as " + t->name + " " + f->name + ";");
                continue;
            }
            const bool braced = f->init->kind == ExprKind::InitList;
            f->init = convert(check(f->init), QualType{t, false, false}, f->init->loc,
                              "the starting value of '" + f->name + "'", braced);
            if (t->isScalar() && !f->init->constant)
                error(f->init->loc, "script.member.constant",
                      "a member's starting value must be a constant",
                      "compute it in prepare() (sampleRate() is known there)");
        }
    }
}

void Sema::checkGlobals() {
    for (VarDecl* v : out_.globals) {
        const Type* t = resolve(v->spec);
        if (!t) continue;
        if (!(v->spec->isConst || v->spec->isConstexpr)) {
            error(v->loc, "script.global.mutable",
                  "a variable outside the plugin struct would be shared by every instance of the "
                  "plugin",
                  "make it a member of the plugin struct, or a constant: constexpr double " +
                      v->name + " = ...;");
            continue;
        }
        if (!t->isScalar()) {
            error(v->loc, "script.global.type", "constants outside structs are numbers",
                  "put tables inside the plugin struct, filled in prepare()");
            continue;
        }
        if (!v->init) {
            error(v->loc, "script.constant.required",
                  "the constant '" + v->name + "' needs a value",
                  "give it a value where it is declared: constexpr int " + v->name + " = 4;");
            continue;
        }
        constantOf(v);
    }
}

// Starting values for a value of `type` at `base`, from its initializer (or
// the type's own defaults).
void Sema::initialValues(const Type* type, int base, Expr* init) {
    PluginModel& p = out_.plugin;
    if (!type) return;
    if (type->isScalar()) {
        if (init && init->constant && init->type()) {
            const Type* it = init->type();
            InitialValue v;
            v.offset = base;
            v.kind = type->kind;
            v.value = (it->isFloating()) ? init->constValue : static_cast<double>(init->constInt);
            if (v.value != 0.0 || std::signbit(v.value)) p.initial.push_back(v);
        }
        return;
    }
    if (type->kind == TypeKind::Array) {
        if (init && init->kind == ExprKind::InitList) {
            auto* list = static_cast<InitListExpr*>(init);
            for (size_t i = 0; i < list->items.size(); ++i)
                initialValues(type->element, base + static_cast<int>(i) * type->element->size,
                              list->items[i].value);
            for (int i = static_cast<int>(list->items.size()); i < type->count; ++i)
                initialValues(type->element, base + i * type->element->size, nullptr);
        } else {
            for (int i = 0; i < type->count; ++i)
                initialValues(type->element, base + i * type->element->size, nullptr);
        }
        // The spare element keeps its type's defaults too.
        initialValues(type->element, base + type->count * type->element->size, nullptr);
        return;
    }
    if (type->kind == TypeKind::Struct) {
        StructDecl* s = type->structDecl;
        std::map<std::string, Expr*> given;
        if (init && init->kind == ExprKind::InitList)
            for (auto& item : static_cast<InitListExpr*>(init)->items)
                given[item.designator] = item.value;
        for (FieldDecl* f : s->fields) {
            if (f->isStatic || !f->qt.type) continue;
            auto it = given.find(f->name);
            Expr* value = it != given.end() ? it->second : f->init;
            if (b_.isSource(f->qt.type)) {
                if (f->sourceIndex >= 0) {
                    const SourceModel& sm = p.sources[static_cast<size_t>(f->sourceIndex)];
                    p.sourceSlots.push_back({base + f->offset, sm.perVoice, sm.bipolar});
                }
                continue;
            }
            if (f->qt.type->kind == TypeKind::Object && f->qt.type->builtin == b_.param()) {
                continue;
            }
            initialValues(f->qt.type, base + f->offset, value);
        }
        return;
    }
}

void Sema::buildConstruction() {
    PluginModel& p = out_.plugin;
    if (!p.decl || !p.decl->type) return;
    p.size = p.decl->type->size;
    p.align = std::max(8, p.decl->type->align);
    p.initial.clear();
    p.objects.clear();
    p.paramSlots.clear();
    p.sourceSlots.clear();
    initialValues(p.decl->type, 0, nullptr);
    for (size_t i = 0; i < p.params.size(); ++i) {
        const ParamModel& pm = p.params[i];
        const bool percent = pm.unit == ParamModel::Unit::Percent;
        p.paramSlots.push_back({pm.offset, static_cast<int>(i), percent ? pm.def * 0.01 : pm.def,
                                percent ? pm.min * 0.01 : pm.min, pm.offAtMinimum});
    }
    for (FieldDecl* f : p.decl->fields) {
        const Type* t = f->qt.type;
        if (f->isStatic || !t || t->kind != TypeKind::Array) continue;
        const int spare = f->offset + t->count * t->element->size;
        if (t->members) p.memberSpares.push_back({spare, f->offset, t->element->builtin});
        if (t->group)
            for (const FieldDecl* m : t->element->structDecl->fields)
                if (!m->isStatic) p.paramSlots.push_back({spare + m->offset, -1});
    }
    collectObjects(p.decl->type, 0, p.objects);
}

}  // namespace supple::scriptc
