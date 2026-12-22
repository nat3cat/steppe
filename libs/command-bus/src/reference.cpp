// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include <supple/cmd/reference.h>
#include <cctype>
#include <fstream>
#include <optional>
#include <set>
#include "bus_detail.h"

namespace supple::cmd {
using detail::exposureName;
using detail::kindName;

namespace {
// The type a table row shows: the schema's own, or the types of its alternatives.
std::string typeColumn(const json::Value& schema) {
    if (auto* type = schema.find("type"); type && type->isString()) return type->asString();
    for (const char* key : {"oneOf", "anyOf"}) {
        auto* variants = schema.find(key);
        if (!variants || !variants->isArray()) continue;
        std::vector<std::string> names;
        for (std::size_t i = 0; i < variants->size(); ++i) {
            const auto& variant = variants->at(i);
            auto* type = variant.find("type");
            std::string name = type && type->isString()     ? type->asString()
                               : variant.find("properties") ? "object"
                                                            : "value";
            if (std::find(names.begin(), names.end(), name) == names.end())
                names.push_back(std::move(name));
        }
        std::string joined;
        for (const auto& name : names) joined += (joined.empty() ? "" : " or ") + name;
        if (!joined.empty()) return joined;
    }
    return "value";
}

void argumentRow(std::string& text, const std::string& key, const json::Value& schema) {
    auto* unit = schema.find("x-unit");
    auto* minimum = schema.find("minimum");
    auto* maximum = schema.find("maximum");
    if (auto* variants = schema.find("anyOf");
        variants && variants->isArray() && variants->size()) {
        minimum = variants->at(0).find("minimum");
        maximum = variants->at(0).find("maximum");
    }
    auto* fallback = schema.find("default");
    auto* description = schema.find("description");
    std::string range;
    if (minimum) range += json::writeCompact(*minimum);
    if (minimum || maximum) range += "..";
    if (maximum) range += json::writeCompact(*maximum);
    std::string about = description && description->isString() ? description->asString() : "";
    // A pattern that spells out its values exports no label (core-schema); the reader sees it here,
    // its bars escaped for the table.
    if (auto* pattern = schema.find("pattern"); about.empty() && pattern && pattern->isString()) {
        about = "Matches `";
        for (char c : pattern->asString())
            about += c == '|' ? std::string("\\|") : std::string(1, c);
        about += "`.";
    }
    if (auto* choices = schema.find("enum"); choices && choices->isArray() && choices->size()) {
        std::string list;
        for (std::size_t i = 0; i < choices->size(); ++i)
            list +=
                (i ? ", " : "") + (choices->at(i).isString() ? choices->at(i).asString()
                                                             : json::writeCompact(choices->at(i)));
        about += (about.empty() ? "" : " ") + std::string("One of: ") + list + ".";
    }
    text += "| `" + key + "` | " + typeColumn(schema) + " | " +
            (unit && unit->isString() ? unit->asString() : "") + " | " + range + " | " +
            (fallback ? json::writeCompact(*fallback) : "") + " | " + about + " |\n";
}

// The members of an object-valued argument, one level down: `target.fx`, and `ops[].op` for an
// array of objects. An argument that is one of several shapes lists the members of each.
void nestedRows(std::string& text, const std::string& key, const json::Value& schema) {
    std::vector<std::pair<std::string, const json::Value*>> objects;
    auto collect = [&](const std::string& prefix, const json::Value& s) {
        if (auto* properties = s.find("properties"); properties && properties->isObject())
            objects.emplace_back(prefix, &s);
    };
    auto walk = [&](const std::string& prefix, const json::Value& s) {
        collect(prefix, s);
        for (const char* alternatives : {"oneOf", "anyOf"})
            if (auto* variants = s.find(alternatives); variants && variants->isArray())
                for (std::size_t i = 0; i < variants->size(); ++i) collect(prefix, variants->at(i));
    };
    walk(key, schema);
    if (auto* items = schema.find("items"); items && items->isObject()) walk(key + "[]", *items);
    std::set<std::string> seen;
    for (const auto& [prefix, object] : objects)
        for (const auto& member : object->find("properties")->asObject()) {
            const std::string name = prefix + "." + member.key;
            if (!seen.insert(name).second) continue;
            argumentRow(text, name, member.value);
        }
}
}  // namespace

namespace {
constexpr const char* kReferenceNotes =
    "\nSuccessful replies may include `warnings`: command warnings followed by bus "
    "diagnostics `{code: string, message: string, path: string}`, with `reason: string`, a fixed "
    "word for the cause, where the code names its causes. Paths are retained as "
    "supplied by the decoder or "
    "handler. "
    "Batch steps carry their own warnings in `results[i].warnings`. A non-object "
    "result with bus warnings is `{result: <value>, warnings: [...]}`. "
    "Replies without bus warnings keep their original shape.\n"
    "\nIn an argument table, a member of an object argument is listed under it as "
    "`argument.member` (`argument[].member` for a list of objects).\n";

// The anchor a Markdown renderer (GitHub's rule) gives a heading: lower case, letters, digits,
// '-' and '_' kept, spaces made '-', everything else dropped. "`music.check@1`" -> musiccheck1.
std::string headingAnchor(std::string_view heading) {
    std::string anchor;
    for (char c : heading) {
        const auto u = static_cast<unsigned char>(c);
        if (std::isalnum(u))
            anchor += static_cast<char>(std::tolower(u));
        else if (c == '-' || c == '_')
            anchor += c;
        else if (c == ' ')
            anchor += '-';
    }
    return anchor;
}
std::string commandHeading(const CommandInfo* info) {
    return "`" + info->name + "@" + std::to_string(info->version) + "`";
}
// Table cells stay on one line, their bars escaped.
std::string tableCell(std::string_view text) {
    std::string cell;
    for (char c : text) {
        if (c == '|')
            cell += "\\|";
        else if (c == '\n' || c == '\r')
            cell += ' ';
        else
            cell += c;
    }
    return cell;
}
// A result field's type: typeColumn, with `type` lists joined and an array naming its items.
std::string resultType(const json::Value& schema) {
    std::string type;
    if (auto* types = schema.find("type"); types && types->isArray()) {
        for (std::size_t i = 0; i < types->size(); ++i)
            if (types->at(i).isString()) type += (i ? " or " : "") + types->at(i).asString();
    }
    if (type.empty()) type = typeColumn(schema);
    if (auto* items = schema.find("items"); type == "array" && items && items->isObject())
        type += " of " + resultType(*items);
    return type;
}
// What a result row says of a field: its description, then unit, range, pattern and choices.
std::string resultNotes(const json::Value& schema) {
    auto* description = schema.find("description");
    std::string about = description && description->isString() ? description->asString() : "";
    const auto add = [&](const std::string& more) { about += (about.empty() ? "" : " ") + more; };
    if (auto* unit = schema.find("x-unit"); unit && unit->isString())
        add("Unit: " + unit->asString() + ".");
    auto* minimum = schema.find("minimum");
    auto* maximum = schema.find("maximum");
    if (minimum && maximum)
        add("Range: " + json::writeCompact(*minimum) + ".." + json::writeCompact(*maximum) + ".");
    else if (minimum)
        add("At least " + json::writeCompact(*minimum) + ".");
    else if (maximum)
        add("At most " + json::writeCompact(*maximum) + ".");
    if (auto* pattern = schema.find("pattern"); !description && pattern && pattern->isString())
        add("Matches `" + pattern->asString() + "`.");
    if (auto* constant = schema.find("const")) add("Always " + json::writeCompact(*constant) + ".");
    if (auto* choices = schema.find("enum"); choices && choices->isArray() && choices->size()) {
        std::string list;
        for (std::size_t i = 0; i < choices->size(); ++i)
            list +=
                (i ? ", " : "") + (choices->at(i).isString() ? choices->at(i).asString()
                                                             : json::writeCompact(choices->at(i)));
        add("One of: " + list + ".");
    }
    return tableCell(about);
}
bool requiredIn(const json::Value& object, const std::string& key) {
    if (auto* required = object.find("required"); required && required->isArray())
        for (std::size_t i = 0; i < required->size(); ++i)
            if (required->at(i).isString() && required->at(i).asString() == key) return true;
    return false;
}
// The shapes a result may take: each alternative of a top-level oneOf/anyOf, else the schema.
std::vector<const json::Value*> resultShapes(const json::Value& schema) {
    std::vector<const json::Value*> shapes;
    if (!schema.find("properties"))
        for (const char* key : {"oneOf", "anyOf"})
            if (auto* variants = schema.find(key); variants && variants->isArray()) {
                for (std::size_t i = 0; i < variants->size(); ++i)
                    shapes.push_back(&variants->at(i));
                break;
            }
    if (shapes.empty()) shapes.push_back(&schema);
    return shapes;
}
// A shape's heading line: its title and type, then its own description (the job form says
// "With job true...").
std::string shapeLine(const json::Value& shape, std::size_t index, std::size_t count) {
    auto* title = shape.find("title");
    std::string line =
        count > 1 ? "Shape " + std::to_string(index + 1) + " of " + std::to_string(count) + ": "
                  : std::string();
    line += "**`" + (title && title->isString() ? title->asString() : std::string("result")) +
            "`** (" + resultType(shape) + ")";
    if (auto* description = shape.find("description"); description && description->isString())
        line += ". " + description->asString();
    return line + "\n";
}
constexpr const char* kResultTableHead =
    "| Field | Type | Required | Description |\n| --- | --- | --- | --- |\n";
void resultRow(std::string& text, const std::string& path, const json::Value& schema,
               bool required) {
    text += "| `" + path + "` | " + resultType(schema) + " | " + (required ? "yes" : "") + " | " +
            resultNotes(schema) + " |\n";
}
// Every field below `prefix`, depth first: object members as `prefix.member`, list items as
// `prefix[]`, alternatives merged (each path once, its first appearance kept).
void resultFieldRows(std::string& text, const std::string& prefix, const json::Value& schema,
                     std::set<std::string>& seen, int depth) {
    if (depth > 16) return;
    if (auto* properties = schema.find("properties"); properties && properties->isObject())
        for (const auto& member : properties->asObject()) {
            const auto path = prefix.empty() ? member.key : prefix + "." + member.key;
            if (!seen.insert(path).second) continue;
            resultRow(text, path, member.value, requiredIn(schema, member.key));
            resultFieldRows(text, path, member.value, seen, depth + 1);
        }
    for (const char* key : {"oneOf", "anyOf"})
        if (auto* variants = schema.find(key); variants && variants->isArray())
            for (std::size_t i = 0; i < variants->size(); ++i)
                resultFieldRows(text, prefix, variants->at(i), seen, depth + 1);
    if (auto* items = schema.find("items"); items && items->isObject())
        resultFieldRows(text, prefix + "[]", *items, seen, depth + 1);
    if (auto* values = schema.find("additionalProperties"); values && values->isObject())
        resultFieldRows(text, prefix + ".<key>", *values, seen, depth + 1);
}
bool largeResult(const CommandInfo* info, std::size_t budget) {
    return json::writeCanonical(info->resultSchema).size() > budget;
}
std::string resultsFile(std::string_view group) { return std::string(group) + ".results.md"; }

// A group file's Result section for a schema over the budget: each shape's top-level fields,
// then a link to every field in <group>.results.md. The exact schema stays in registry.describe,
// the registry export and `registry --markdown`.
void appendCompactResult(std::string& text, const CommandInfo* info) {
    const auto group = Registry::groupOf(info->name);
    const auto bytes = json::writeCanonical(info->resultSchema).size();
    const auto shapes = resultShapes(info->resultSchema);
    text += "\n### Result\n\nThe result schema is " + std::to_string((bytes + 512) / 1024) +
            " KB, so this lists " +
            (shapes.size() > 1 ? "each of its " + std::to_string(shapes.size()) + " shapes' "
                               : std::string("its ")) +
            "top-level fields. Every nested field: [" + commandHeading(info) + " in `" +
            resultsFile(group) + "`](" + resultsFile(group) + "#" +
            headingAnchor(commandHeading(info)) +
            "). The exact JSON Schema: `registry.describe {command: \"" + info->name + "@" +
            std::to_string(info->version) + "\"}` or `registry --markdown`.\n";
    for (std::size_t i = 0; i < shapes.size(); ++i) {
        const auto& shape = *shapes[i];
        text += "\n" + shapeLine(shape, i, shapes.size());
        auto* properties = shape.find("properties");
        if (!properties || !properties->isObject() || properties->asObject().empty()) continue;
        text += std::string("\n") + kResultTableHead;
        for (const auto& member : properties->asObject())
            resultRow(text, member.key, member.value, requiredIn(shape, member.key));
    }
}
// The reference is the agent's: internal commands (the GUI's own plumbing) are left out, as from
// the group index, `describe` and the MCP tools. They stay registered and callable, and
// `registry.list`, `registry.describe` and the registry export still show them. With a budget, a
// result schema over it is summarized (appendCompactResult); without, it is printed whole.
void appendCommandMarkdown(std::string& text, const CommandInfo* info,
                           std::optional<std::size_t> resultBudget = std::nullopt) {
    if (info->exposure == Exposure::Internal) return;
    text += "\n## " + commandHeading(info) + "\n\n";
    text += info->summary + "\n\n" + info->description + "\n\n";
    text += "Kind: `" + kindName(info->kind) + "`. Exposure: `" + exposureName(info->exposure) +
            "`.\n\n";
    text += "### Arguments\n\n| Field | Type | Unit | Range | Default | Description |\n";
    text += "| --- | --- | --- | --- | --- | --- |\n";
    if (auto* properties = info->argsSchema.find("properties");
        properties && properties->isObject())
        for (const auto& field : properties->asObject()) {
            argumentRow(text, field.key, field.value);
            nestedRows(text, field.key, field.value);
        }
    if (resultBudget && largeResult(info, *resultBudget))
        appendCompactResult(text, info);
    else
        text += "\n### Result\n\n```json\n" + json::writeCanonical(info->resultSchema) + "\n```\n";
    if (!info->errors.empty()) {
        text += "\n### Errors\n\n";
        for (const auto& error : info->errors)
            text += "- `" + error.code + "`: " + error.when + " Hint: " + error.hint + "\n";
    }
    text += "\n### Examples\n";
    for (const auto& example : info->examples)
        text += "\n**" + example.title + "** (`" + example.fixture + "`)\n\n```json\n" +
                json::writeCanonical(example.args) + "\n```\n\nResult:\n\n```json\n" +
                json::writeCanonical(example.result) + "\n```\n";
}
}  // namespace

std::string markdownReference(const Registry& registry) {
    std::string text =
        std::string("# Command reference\n\nGenerated from the command registry.\n") +
        kReferenceNotes;
    for (auto* info : registry.all()) appendCommandMarkdown(text, info);
    return text;
}
std::string markdownGroup(const Registry& registry, std::string_view group,
                          std::size_t resultBudget) {
    const auto line = registry.groups().find(std::string(group));
    std::string text = "# `" + std::string(group) + "` commands\n\n" +
                       (line == registry.groups().end() ? std::string() : line->second + "\n\n") +
                       "Generated from the command registry; `index.md` lists the groups.\n" +
                       kReferenceNotes;
    for (auto* info : registry.all())
        if (Registry::groupOf(info->name) == group) appendCommandMarkdown(text, info, resultBudget);
    return text;
}
std::string markdownGroupResults(const Registry& registry, std::string_view group,
                                 std::size_t resultBudget) {
    std::string text;
    for (auto* info : registry.all()) {
        if (info->exposure == Exposure::Internal || Registry::groupOf(info->name) != group ||
            !largeResult(info, resultBudget))
            continue;
        text += "\n## " + commandHeading(info) + "\n\nBack to [" + commandHeading(info) + "](" +
                std::string(group) + ".md#" + headingAnchor(commandHeading(info)) + ").\n";
        const auto shapes = resultShapes(info->resultSchema);
        for (std::size_t i = 0; i < shapes.size(); ++i) {
            const auto& shape = *shapes[i];
            text += "\n" + shapeLine(shape, i, shapes.size());
            std::string rows;
            std::set<std::string> seen;
            resultFieldRows(rows, "", shape, seen, 0);
            if (!rows.empty()) text += std::string("\n") + kResultTableHead + rows;
        }
    }
    if (text.empty()) return text;
    return "# `" + std::string(group) +
           "` result fields\n\nGenerated from the command registry. Every field of the results "
           "too large to print whole in [`" +
           std::string(group) + ".md`](" + std::string(group) +
           ".md), one table per shape: an object's members as `field.member`, a list's items as "
           "`field[]` (`field[].member`), a map's values as `field.<key>`. Required is relative "
           "to the enclosing object. The exact JSON Schema: `registry.describe {command}` or "
           "`registry --markdown`.\n" +
           text;
}
std::string markdownIndex(const Registry& registry, std::size_t resultBudget) {
    std::string text =
        "# Command groups\n\nGenerated from the command registry. Read this index, then the file "
        "of "
        "the group you need (`<group>.md`: every command of the group with its arguments, result, "
        "errors and examples). The live `describe` tool gives the same walk: groups, a group's "
        "commands, one command.\n\n| Group | Commands | What it is |\n| --- | --- | --- |\n";
    for (const auto& group : registry.groupInfos()) {
        std::string results;
        for (auto* info : registry.all())
            if (info->exposure != Exposure::Internal &&
                Registry::groupOf(info->name) == group.name && largeResult(info, resultBudget)) {
                results = " ([result fields](" + resultsFile(group.name) + "))";
                break;
            }
        text += "| [`" + group.name + "`](" + group.name + ".md)" + results + " | " +
                std::to_string(group.commands) + " | " + group.summary + " |\n";
    }
    return text;
}
Status writeMarkdownDirectory(const Registry& registry, const std::filesystem::path& directory,
                              std::size_t resultBudget) {
    std::error_code ec;
    std::filesystem::create_directories(directory, ec);
    if (ec)
        return Error("io.write", "cannot create " + directory.string() + ": " + ec.message(),
                     "/directory", "choose a directory that can be created");
    const auto write = [&](const std::string& file, const std::string& text) -> Status {
        std::ofstream out(directory / file, std::ios::binary);
        out << text;
        if (!out.good())
            return Error("io.write", "cannot write " + (directory / file).string(), "/directory",
                         "check the directory is writable");
        return {};
    };
    SUPPLE_TRY(write("index.md", markdownIndex(registry, resultBudget)));
    for (const auto& group : registry.groupInfos()) {
        SUPPLE_TRY(write(group.name + ".md", markdownGroup(registry, group.name, resultBudget)));
        // A group's result fields file exists exactly when it has a large result: one left from
        // an earlier run is removed, so rerunning into the same directory gives the same tree.
        const auto results = markdownGroupResults(registry, group.name, resultBudget);
        if (!results.empty())
            SUPPLE_TRY(write(resultsFile(group.name), results));
        else if (std::filesystem::remove(directory / resultsFile(group.name), ec); ec)
            return Error("io.write",
                         "cannot remove " + (directory / resultsFile(group.name)).string() + ": " +
                             ec.message(),
                         "/directory", "check the directory is writable");
    }
    return {};
}

}  // namespace supple::cmd
