// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
#include <supple/schema/schema.h>

#include <mutex>
#include <regex>

namespace supple::schema {

std::string quantityPattern(Unit unit) {
    std::string suffix;
    switch (unit) {
        case Unit::Hz:
            suffix = "(?:[hH][zZ]|[kK][hH][zZ]|[kK])";
            break;
        case Unit::ms:
            suffix = "(?:ms|s|sec|us|µs)";
            break;
        case Unit::dB:
            suffix = "(?:dB|db)";
            break;
        case Unit::LUFS:
            suffix = "(?:LUFS|LKFS)";
            break;
        case Unit::LU:
            suffix = "LU";
            break;
        case Unit::st:
            suffix = "(?:st|semi|semitones)";
            break;
        case Unit::ct:
            suffix = "(?:ct|cent|cents)";
            break;
        case Unit::oct:
            suffix = "(?:oct|octave|octaves)";
            break;
        case Unit::percent:
            suffix = "%";
            break;
        case Unit::ratio:
            suffix = "(?::1|ratio)";
            break;
        case Unit::x:
            suffix = "(?:x|×)";
            break;
        case Unit::deg:
            suffix = "(?:deg|°)";
            break;
        case Unit::bpm:
            suffix = "bpm";
            break;
        case Unit::beats:
            suffix = "(?:beats|qn)";
            break;
        case Unit::samples:
            suffix = "(?:samples|smp)";
            break;
        case Unit::m:
            suffix = "(?:m|meters|metres|cm|ft)";
            break;
        case Unit::none:
            suffix.clear();
            break;
    }
    const std::string number = "[+-]?(?:[0-9]+(?:\\.[0-9]*)?|\\.[0-9]+)(?:[eE][+-]?[0-9]+)?";
    return "^\\s*" + number + (suffix.empty() ? "" : "(?:\\s*" + suffix + ")?") + "\\s*$";
}
json::Value generatedExample(const json::Value& exported) {
    if (const auto* choices = exported.find("enum");
        choices && choices->isArray() && choices->size())
        return choices->at(0);
    const auto* type = exported.find("type");
    if (type && type->isString()) {
        if (type->asString() == "boolean") return true;
        if (type->asString() == "string") return "text";
        if (type->asString() == "array") return json::Value::array();
        if (type->asString() == "object") return json::Value::object();
        if (type->asString() == "integer") {
            if (const auto* minimum = exported.find("minimum"))
                return static_cast<long long>(minimum->asInt());
            return 0;
        }
    }
    if (const auto* minimum = exported.find("minimum")) return *minimum;
    for (const char* choice : {"anyOf", "oneOf"})
        if (const auto* choices = exported.find(choice);
            choices && choices->isArray() && choices->size())
            return generatedExample(choices->at(0));
    return 0.0;
}
std::string generatedExampleText(const json::Value& exported) {
    const auto* type = exported.find("type");
    if (type && type->isString()) {
        if (type->asString() == "object") return "{…}";
        if (type->asString() == "array") return "[…]";
    }
    return json::writeCompact(generatedExample(exported));
}
std::string listNames(std::span<const std::string_view> names) {
    std::string result;
    for (std::size_t i = 0; i < std::min<std::size_t>(names.size(), 12); ++i) {
        if (!result.empty()) result += ", ";
        result += names[i];
    }
    if (names.size() > 12) result += ", …";
    return result;
}

Schema<bool> boolean() {
    return {"boolean",
            [](const json::Value& v, bool& out, DecodeCtx& c, const std::string& p) {
                if (!v.isBool()) {
                    wrongType(c, p, "boolean");
                    return false;
                }
                out = v.asBool();
                return true;
            },
            [](bool v) { return json::Value(v); }, typeExport("boolean")};
}
Schema<std::string> string() {
    return {"string",
            [](const json::Value& v, std::string& out, DecodeCtx& c, const std::string& p) {
                if (!v.isString()) {
                    wrongType(c, p, "string");
                    return false;
                }
                out = v.asString();
                return true;
            },
            [](const std::string& v) { return json::Value(v); }, typeExport("string")};
}
const Schema<json::Value>& any() {
    static const Schema<json::Value> schema{
        "value",
        [](const json::Value& v, json::Value& out, DecodeCtx&, const std::string&) {
            out = v;
            return true;
        },
        [](const json::Value& v) { return v; }, json::Value::object()};
    return schema;
}
const Schema<json::Value>& anyObject() {
    static const Schema<json::Value> schema{
        "object",
        [](const json::Value& v, json::Value& out, DecodeCtx& c, const std::string& p) {
            if (!v.isObject()) {
                wrongType(c, p, "object");
                return false;
            }
            out = v;
            return true;
        },
        [](const json::Value& v) { return v; }, typeExport("object")};
    return schema;
}
Schema<double> number() {
    return {"number",
            [](const json::Value& v, double& out, DecodeCtx& c, const std::string& p) {
                if (v.isNumber()) {
                    out = v.asDouble();
                    return true;
                }
                wrongType(c, p, "number");
                return false;
            },
            [](double v) { return json::Value(v); }, typeExport("number")};
}
Schema<std::int64_t> integer() {
    return {"integer",
            [](const json::Value& v, std::int64_t& out, DecodeCtx& c, const std::string& p) {
                if (v.isInt()) {
                    out = v.asInt();
                    return true;
                }
                if (v.isDouble() && c.options.coerceIntegralDoubles &&
                    std::isfinite(v.asDouble()) && std::trunc(v.asDouble()) == v.asDouble() &&
                    v.asDouble() >= -0x1p63 && v.asDouble() < 0x1p63) {
                    out = static_cast<std::int64_t>(v.asDouble());
                    return true;
                }
                if (v.isNumber())
                    c.error("schema.integer_required", "expected an integer", p,
                            "nearest integer: " + std::to_string(std::round(v.asDouble())));
                else
                    wrongType(c, p, "integer");
                return false;
            },
            [](std::int64_t v) { return json::Value(static_cast<long long>(v)); },
            typeExport("integer")};
}

json::Value detail::SchemaInfo::jsonSchema() const {
    if (!unit_) return export_;
    json::Value result = json::Value::object();
    auto numeric = json::Value::object({{"type", "number"}});
    for (const auto& member : export_.asObject()) {
        if (member.key == "minimum" || member.key == "maximum" ||
            member.key == "exclusiveMinimum" || member.key == "exclusiveMaximum")
            numeric[member.key] = member.value;
    }
    auto quantity = json::Value::object({{"type", "string"}, {"pattern", quantityPattern(*unit_)}});
    result["anyOf"] = json::Array{std::move(numeric), std::move(quantity)};
    for (const auto& member : export_.asObject()) {
        if (member.key == "type" || member.key == "minimum" || member.key == "maximum" ||
            member.key == "exclusiveMinimum" || member.key == "exclusiveMaximum")
            continue;
        result[member.key] = member.value;
    }
    const auto* description = result.find("description");
    result["description"] = (description ? description->asString() + " " : std::string{}) +
                            "Quantity strings are range-checked by the server.";
    return result;
}

void detail::SchemaInfo::explainType(DecodeCtx& c, std::size_t previous,
                                     const std::string& path) const {
    for (std::size_t i = previous; i < c.errors.size(); ++i)
        if (c.errors[i].code == "schema.type" && c.errors[i].path == path)
            c.errors[i].hint =
                "expected " + title_ + "; example: " +
                (example_ ? json::writeCompact(*example_) : generatedExampleText(export_));
}

// Most schemas are only exported or described. Compile a rule on first use,
// then share it across copies, including concurrent users of a registry.
struct detail::SchemaInfo::Pattern {
    std::string expression, label;
    bool describes = false;  // the label is the exported description (no doc line, see setPattern)
    mutable std::once_flag once;
    mutable std::optional<std::regex> compiled;

    Pattern(std::string e, std::string l) : expression(std::move(e)), label(std::move(l)) {}
    bool matches(const std::string& text) const {
        std::call_once(once, [&] { compiled.emplace(expression); });
        return std::regex_match(text, *compiled);
    }
};

namespace {
// A pattern that spells out its values (literal words, or a prefix and digits: ^tr_[0-9]+$,
// ^(main|input)$, ^project$|^rg_[0-9]+$) already says what its label would.
bool spellsOut(const std::string& pattern) {
    static const std::regex literal(
        R"(\^\(?[a-z_]+(\|[a-z_]+)*\)?(_\[0-9\]\+)?\$(\|\^\(?[a-z_]+(\|[a-z_]+)*\)?(_\[0-9\]\+)?\$)*)");
    return std::regex_match(pattern, literal);
}
}  // namespace

void detail::SchemaInfo::setPattern(std::string pattern, std::string label, bool key) {
    auto& exported = key ? export_["propertyNames"] : export_;
    exported["pattern"] = pattern;
    // The label names what matches: in error hints and, where no doc line describes the value and
    // the pattern does not spell its values out, as its exported description (reference tables,
    // MCP tool schemas). A map's key names carry their own. A later pattern replaces a
    // description that was the earlier pattern's label, but not a doc line that repeats it.
    auto& previous = key ? keyPattern_ : pattern_;
    const auto* described = exported.find("description");
    const bool relabel = !described || (previous && previous->describes && described->isString() &&
                                        described->asString() == previous->label);
    auto next = std::make_shared<Pattern>(std::move(pattern), label);
    if (relabel) {
        next->describes = !spellsOut(next->expression);
        if (next->describes)
            exported["description"] = std::move(label);
        else if (described)
            exported.asObject().erase("description");
    }
    previous = std::move(next);
}

void detail::SchemaInfo::setDoc(std::string text) {
    export_["description"] = std::move(text);
    if (pattern_ && pattern_->describes)
        pattern_ = std::make_shared<Pattern>(pattern_->expression, pattern_->label);
}

bool detail::SchemaInfo::checkString(const std::string& out, DecodeCtx& c,
                                     const std::string& path) const {
    if (minLength_ || maxLength_) {
        // In characters (code points), as JSON Schema's minLength/maxLength.
        const auto length =
            static_cast<std::size_t>(std::count_if(out.begin(), out.end(), [](char ch) {
                return (static_cast<unsigned char>(ch) & 0xc0) != 0x80;
            }));
        if ((minLength_ && length < *minLength_) || (maxLength_ && length > *maxLength_)) {
            std::string hint;
            if (minLength_ && maxLength_)
                hint = "length must be " + std::to_string(*minLength_) + " .. " +
                       std::to_string(*maxLength_) + " characters";
            else if (minLength_)
                hint = *minLength_ == 1
                           ? "use a nonempty string"
                           : "use at least " + std::to_string(*minLength_) + " characters";
            else
                hint = "use at most " + std::to_string(*maxLength_) +
                       (*maxLength_ == 1 ? " character" : " characters");
            c.error("schema.length", "string length is outside limits", path, std::move(hint));
            return false;
        }
    }
    if (pattern_ && !pattern_->matches(out)) {
        c.error("schema.pattern", "string does not match pattern", path, "use " + pattern_->label);
        return false;
    }
    return true;
}

bool detail::SchemaInfo::checkKey(const std::string& key, DecodeCtx& c,
                                  const std::string& path) const {
    if (keyPattern_->matches(key)) return true;
    c.error("schema.key", "map key does not match pattern", json::pointerJoin(path, key),
            "use " + keyPattern_->label);
    return false;
}

Schema<float> detail::floatSchema(Schema<double> schema) {
    return Schema<float>(
        schema.title(),
        [schema](const json::Value& value, float& out, DecodeCtx& ctx, const std::string& path) {
            double decoded = 0;
            if (!schema.decodeInto(value, decoded, ctx, path)) return false;
            if (decoded < -static_cast<double>(std::numeric_limits<float>::max()) ||
                decoded > static_cast<double>(std::numeric_limits<float>::max())) {
                ctx.error("schema.out_of_range", "number outside float range", path,
                          "use a finite float value");
                return false;
            }
            out = static_cast<float>(decoded);
            return true;
        },
        [schema](float value) { return schema.encode(static_cast<double>(value)); },
        schema.jsonSchema());
}

json::Value detail::ObjectLayout::jsonSchema() const {
    json::Value ex = typeExport("object");
    ex["title"] = title;
    if (!doc.empty()) ex["description"] = doc;
    json::Value props = json::Value::object(), required = json::Value::array();
    for (const auto& f : fields) {
        props[f.name] = f.binding->info().jsonSchema();
        if (!f.binding->optional && !f.fallback) required.push_back(f.name);
        if (f.fallback) props[f.name]["default"] = *f.fallback;
    }
    ex["properties"] = std::move(props);
    if (required.size()) ex["required"] = std::move(required);
    ex["additionalProperties"] = policy.value_or(UnknownMembers::Error) != UnknownMembers::Error;
    return ex;
}

bool detail::ObjectLayout::decode(const json::Value& v, void* out, DecodeCtx& c,
                                  const std::string& p) const {
    if (!v.isObject()) {
        wrongType(c, p, "object");
        return false;
    }
    const auto before = c.errors.size();
    // Our encoders write in schema order. When an input follows it, even
    // with optional fields omitted, each key need only be visited once.
    const auto& members = v.asObject();
    auto next = members.begin();
    for (const auto& f : fields) {
        const Binding& b = *f.binding;
        const auto* value =
            next != members.end() && next->key == f.name ? &(next++)->value : v.find(f.name);
        if (!value) {
            if (f.fallback) {
                DecodeCtx defaults;
                b.read(*f.fallback, out, defaults, "");
            } else if (!b.optional) {
                const auto* description = b.info().export_.find("description");
                std::string hint = "add " + f.name + " (" + b.info().title_ + ")";
                if (description && !description->asString().empty())
                    hint += ": " + description->asString();
                else if (b.info().pattern_)  // a pattern that spells out its values
                    hint += ": " + b.info().pattern_->label;
                c.error("schema.required", "missing required member \"" + f.name + "\"",
                        json::pointerJoin(p, f.name), std::move(hint));
            }
            continue;
        }
        const auto previous = c.errors.size();
        b.read(*value, out, c, json::pointerJoin(p, f.name));
        if (c.errors.size() > previous && f.fallback && !b.info().export_.find("examples"))
            for (std::size_t i = previous; i < c.errors.size(); ++i)
                if (c.errors[i].code == "schema.type")
                    c.errors[i].hint = "expected " + b.info().title_ +
                                       "; example: " + json::writeCompact(*f.fallback);
    }
    for (; next != members.end(); ++next) {
        const auto& m = *next;
        if (std::any_of(fields.begin(), fields.end(),
                        [&](const Field& f) { return f.name == m.key; }))
            continue;
        auto path = json::pointerJoin(p, m.key);
        if (policy.value_or(c.options.unknownMembers) == UnknownMembers::Ignore) {
            if (c.warnings)
                c.warnings->push_back({"schema.unknown_member", "ignored unknown member", path});
            continue;
        }
        std::vector<std::string_view> names;
        for (const auto& f : fields) names.push_back(f.name);
        auto hint = "valid members: " + listNames(names);
        auto match = closestMatch(m.key, names);
        if (!match.empty()) hint = "did you mean \"" + match + "\"? " + hint;
        for (const auto& [member, where] : elsewhere)
            if (member == m.key) hint = where + "; " + hint;
        c.error("schema.unknown_member", "unknown member \"" + m.key + "\"", path, hint);
    }
    return c.errors.size() == before;
}

json::Value detail::ObjectLayout::encode(const void* object) const {
    json::Value v = json::Value::object();
    for (const auto& f : fields) {
        auto x = f.binding->write(object);
        if (x && !(f.omitDefault && f.fallback && *x == *f.fallback)) v[f.name] = std::move(*x);
    }
    return v;
}

}  // namespace supple::schema
