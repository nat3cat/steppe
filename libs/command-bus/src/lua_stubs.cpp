// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// The annotations the script bindings (libs/lua-bus) have: `q` and its
// namespaces, one class per command's arguments and result. Everything here is
// generated from the same JSON Schema an agent sees through `describe`, so it
// cannot drift from the bus.
#include <supple/cmd/reference.h>
#include <supple/product.h>
#include <algorithm>
#include <map>

namespace supple::cmd {
namespace {
std::string luaIdentifier(std::string_view name) {
    std::string out;
    for (char ch : name) out += (ch == '.' || ch == '-') ? '_' : ch;
    return out;
}
// A dotted table key becomes ["quoted"] when it is not a Lua identifier.
std::string luaFieldName(std::string_view name) {
    bool plain = !name.empty() && !(name.front() >= '0' && name.front() <= '9');
    for (char ch : name)
        if (!((ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z') || (ch >= '0' && ch <= '9') ||
              ch == '_'))
            plain = false;
    return plain ? std::string(name) : "[\"" + std::string(name) + "\"]";
}
std::string oneLine(std::string_view text) {
    std::string out;
    bool space = false;
    for (char ch : text) {
        const bool blank = ch == '\n' || ch == '\r' || ch == '\t' || ch == ' ';
        if (blank) {
            space = !out.empty();
            continue;
        }
        if (space) out += ' ';
        space = false;
        out += ch;
    }
    return out;
}
std::string quoteLua(std::string_view text) {
    std::string out = "\"";
    for (char ch : text) {
        if (ch == '"' || ch == '\\') out += '\\';
        out += ch;
    }
    out += '"';
    return out;
}
const std::string kLuaNamespace = luaIdentifier(product::kName);

// JSON Schema → a LuaLS type expression. Nested objects collapse to `table`:
// naming every anonymous sub-object is not worth the noise.
std::string luaType(const json::Value& schema, const json::Value& root,
                    const json::Value* scope = nullptr, int depth = 0) {
    if (depth >= 32) return "any";
    if (schema.find("$defs")) scope = &schema;
    if (!schema.isObject()) return "any";
    if (const auto* ref = schema.find("$ref"); ref && ref->isString()) {
        auto target = json::resolveFragment(root, ref->asString());
        if (!target && scope) target = json::resolveFragment(*scope, ref->asString());
        return target ? luaType(*target, root, scope, depth + 1) : "any";
    }
    if (const auto* choices = schema.find("enum");
        choices && choices->isArray() && choices->size()) {
        std::string out;
        for (const auto& choice : choices->asArray()) {
            if (!out.empty()) out += "|";
            out += choice.isString() ? quoteLua(choice.asString()) : "string";
        }
        return out;
    }
    if (const auto* variants = schema.find("oneOf"); variants && variants->isArray()) {
        bool allObjects = true;
        for (const auto& alternative : variants->asArray()) {
            const auto* type = alternative.find("type");
            if (!type || !type->isString() || type->asString() != "object") allObjects = false;
        }
        return allObjects ? "table" : "string|table";
    }
    if (const auto* variants = schema.find("anyOf"); variants && variants->isArray()) {
        std::vector<std::string> types;
        for (const auto& alternative : variants->asArray()) {
            auto type = luaType(alternative, root, scope, depth + 1);
            if (type == "any") return type;
            if (std::find(types.begin(), types.end(), type) == types.end())
                types.push_back(std::move(type));
        }
        std::string out;
        for (const auto& type : types) {
            if (!out.empty()) out += "|";
            out += type;
        }
        return out.empty() ? "any" : out;
    }
    const auto* type = schema.find("type");
    if (!type) return "any";
    if (type->isArray()) {
        std::string out;
        for (const auto& alternative : type->asArray()) {
            if (!alternative.isString()) continue;
            if (!out.empty()) out += "|";
            out += alternative.asString();
        }
        return out.empty() ? "any" : out;
    }
    if (!type->isString()) return "any";
    const std::string& name = type->asString();
    if (name == "array") {
        const auto* items = schema.find("items");
        auto itemType = items ? luaType(*items, root, scope, depth + 1) : std::string("any");
        if (itemType.find('|') != std::string::npos) itemType = "(" + itemType + ")";
        return itemType + "[]";
    }
    if (name == "object") {
        if (const auto* extra = schema.find("additionalProperties"); extra && extra->isObject())
            return "table<string, " + luaType(*extra, root, scope, depth + 1) + ">";
        return "table";
    }
    if (name == "integer" || name == "number" || name == "string" || name == "boolean") return name;
    return "any";
}
bool hasProperties(const json::Value& schema) {
    const auto* properties = schema.find("properties");
    if (!properties || !properties->isObject() || properties->size() == 0) return false;
    // Common metadata alone must not narrow an otherwise open result table
    // (registry.list, for example, still has arbitrary business fields).
    const auto* additional = schema.find("additionalProperties");
    if (properties->size() == 1 && properties->find("warnings") &&
        (!additional || !additional->isBool() || additional->asBool()))
        return false;
    return true;
}
std::string fieldDoc(const json::Value& schema) {
    std::string doc;
    if (const auto* description = schema.find("description");
        description && description->isString())
        doc = oneLine(description->asString());
    if (const auto* fallback = schema.find("default"))
        doc += (doc.empty() ? "" : " ") + std::string("(default: ") +
               json::writeCompact(*fallback) + ")";
    return doc;
}
// One class per object schema: the arguments or the result of a command.
std::string luaClass(const std::string& name, const json::Value& schema) {
    std::string out = "---@class " + name + "\n";
    const auto* required = schema.find("required");
    auto isRequired = [&](const std::string& field) {
        if (!required || !required->isArray()) return false;
        for (const auto& item : required->asArray())
            if (item.isString() && item.asString() == field) return true;
        return false;
    };
    if (const auto* properties = schema.find("properties"); properties && properties->isObject())
        for (const auto& field : properties->asObject()) {
            out += "---@field " + luaFieldName(field.key) + (isRequired(field.key) ? " " : "? ") +
                   luaType(field.value, schema);
            const std::string doc = fieldDoc(field.value);
            if (!doc.empty()) out += " " + doc;
            out += "\n";
        }
    return out;
}
// The `fun(...): R` signature of one command.
std::string luaSignature(const CommandInfo& info) {
    std::string args;
    if (hasProperties(info.argsSchema)) {
        bool anyRequired = false;
        if (const auto* required = info.argsSchema.find("required");
            required && required->isArray())
            anyRequired = required->size() > 0;
        args = "args" + std::string(anyRequired ? ": " : "?: ") + kLuaNamespace + "." +
               luaIdentifier(info.name) + "_args";
    } else if (const auto* properties = info.argsSchema.find("properties");
               properties && properties->isObject() && properties->size() > 0) {
        args = "args?: table";
    }
    const std::string result = hasProperties(info.resultSchema)
                                   ? kLuaNamespace + "." + luaIdentifier(info.name) + "_result"
                                   : "table";
    return "fun(" + args + "): " + result;
}
}  // namespace

std::string luaStubs(const Registry& registry) {
    std::string text = "---@meta\n";
    text += "-- " + std::string(product::kName) + " " + std::string(product::kVersion) +
            " scripting reference, generated from the command registry.\n";
    text +=
        "-- Do not edit: `<slug>-engine registry --lua` writes it, "
        "tools/gen/update-generated.sh regenerates it.\n";
    text +=
        "-- Successful replies can include .warnings: command warnings then {code,message,path}\n"
        "-- (and reason, where the code names its causes)\n";
    text +=
        "-- bus diagnostics. Non-object results with bus warnings become "
        "{result=...,warnings=...}.\n";
    text += "-- The `q` table of a script (libs/lua-bus, ADR-0006): every command is a\n";
    text +=
        "-- function, `q.run(name, args)` reaches any of them by name, "
        "`q.batch(label, body)`\n";
    text += "-- is one transaction, and `q.on(topic, handler)` subscribes to bus events.\n\n";
    text += "---@type " + kLuaNamespace + "\nq = nil\n\n";

    // Arguments and results first, in registry order (name, then version).
    for (auto* info : registry.all()) {
        if (info->name == "batch") continue;              // q.batch is the transaction
        if (registry.find(info->name) != info) continue;  // only the newest version
        if (hasProperties(info->argsSchema))
            text += luaClass(kLuaNamespace + "." + luaIdentifier(info->name) + "_args",
                             info->argsSchema) +
                    "\n";
        if (hasProperties(info->resultSchema))
            text += luaClass(kLuaNamespace + "." + luaIdentifier(info->name) + "_result",
                             info->resultSchema) +
                    "\n";
    }

    // One class per namespace of the bindings: q.fx.param.set is a field of
    // product.fx.param. The names come from the command names, so a namespace
    // and a command of the same name would collide (none does today).
    std::map<std::string, std::vector<const CommandInfo*>> namespaces;
    std::vector<const CommandInfo*> roots;
    for (auto* info : registry.all()) {
        if (info->name == "batch") continue;
        if (registry.find(info->name) != info) continue;
        const auto dot = info->name.rfind('.');
        if (dot == std::string::npos) {
            roots.push_back(info);
            continue;
        }
        const std::string path = info->name.substr(0, dot);
        namespaces[path].push_back(info);
        // A namespace that holds only other namespaces is a class as well.
        for (auto at = path.rfind('.'); at != std::string::npos; at = path.rfind('.', at - 1))
            namespaces.try_emplace(path.substr(0, at));
    }
    // The namespaces directly below `parent` ("" for q itself) as fields.
    const auto nested = [&](const std::string& parent) {
        std::string fields;
        const std::string prefix = parent.empty() ? "" : parent + ".";
        for (const auto& [path, commands] : namespaces)
            if (path.starts_with(prefix) && path.find('.', prefix.size()) == std::string::npos &&
                path != parent)
                fields += "---@field " + luaFieldName(path.substr(prefix.size())) + " " +
                          kLuaNamespace + "." + path + " Commands named " + path + ".*\n";
        return fields;
    };
    for (const auto& [path, commands] : namespaces) {
        text += "---@class " + kLuaNamespace + "." + path + "\n";
        for (const auto* info : commands)
            text += "---@field " + luaFieldName(info->name.substr(info->name.rfind('.') + 1)) +
                    " " + luaSignature(*info) + " " + oneLine(info->summary) + "\n";
        text += nested(path) + "\n";
    }

    text += "---@class " + kLuaNamespace + "\n" + nested("");
    for (const auto* info : roots)
        text += "---@field " + luaFieldName(info->name) + " " + luaSignature(*info) + " " +
                oneLine(info->summary) + "\n";
    text +=
        "---@field run fun(name: string, args?: table): any Run any registered command by "
        "name, e.g. the ones whose names are not Lua identifiers.\n";
    text +=
        "---@field batch fun(label: string, body: fun()) Run the calls inside body as one "
        "transaction: one undo step, rolled back when one of them fails.\n";
    text +=
        "---@field on fun(topic: string, handler: fun(payload: table, topic: string), "
        "filter?: table): integer Subscribe to bus events; returns a handle for q.off.\n";
    text += "---@field off fun(handle: integer) Drop a subscription.\n";
    text += "---@field log fun(...) Print a line to the script's log (the same as print).\n";
    text += "---@field null any The JSON null: Lua tables cannot hold nil.\n";
    text += "---@field name string The name this script runs under (its origin is `lua:<name>`).\n";
    return text;
}
}  // namespace supple::cmd
