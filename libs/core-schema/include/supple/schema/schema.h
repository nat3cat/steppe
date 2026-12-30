// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
#pragma once
#include <supple/base/closest.h>
#include <supple/base/units.h>
#include <supple/json/json.h>
#include <algorithm>
#include <any>
#include <cmath>
#include <compare>
#include <functional>
#include <limits>
#include <map>
#include <memory>
#include <optional>
#include <span>
#include <type_traits>
#include <variant>
namespace supple::schema {
using units::dimensionName;
using units::formatQuantity;
using units::parseQuantity;
using units::Unit;
using units::unitName;
enum class UnknownMembers { Error, Ignore };
struct DecodeOptions {
    UnknownMembers unknownMembers = UnknownMembers::Error;
    bool acceptUnitStrings = true;
    bool coerceIntegralDoubles = true;
    std::size_t maxErrors = 50;
};
struct Warning {
    std::string code, message, path;
    // Where the code names its causes: a short fixed word for this one
    // (command-bus.md); empty, and left out of the reply, otherwise.
    std::string reason = {};
};
struct CheckCtx {
    std::vector<Error>* errors = nullptr;
    std::string path;
    std::size_t maxErrors = 50;
    void error(std::string code, std::string message, std::string hint) {
        if (errors && errors->size() < maxErrors)
            errors->emplace_back(std::move(code), std::move(message), path, std::move(hint));
    }
};
struct DecodeCtx {
    DecodeOptions options;
    std::vector<Error> errors;
    std::vector<Warning>* warnings = nullptr;
    void error(std::string code, std::string message, std::string path, std::string hint = {}) {
        if (errors.size() < options.maxErrors)
            errors.emplace_back(std::move(code), std::move(message), std::move(path),
                                std::move(hint));
    }
};
std::string quantityPattern(Unit unit);
json::Value generatedExample(const json::Value& exported);
std::string generatedExampleText(const json::Value& exported);
std::string listNames(std::span<const std::string_view> names);
template <class T>
struct IsOptional : std::false_type {};
template <class T>
struct IsOptional<std::optional<T>> : std::true_type {};

namespace detail {
// Shared, immutable after construction. Fluent modifiers copy just this
// definition and keep all child schemas shared.
struct SchemaInfo {
    std::string title_;
    json::Value export_;
    std::optional<json::Value> example_;
    std::optional<double> minimum_, maximum_, exclusiveMinimum_, exclusiveMaximum_;
    std::optional<Unit> unit_;
    std::optional<std::size_t> minLength_, maxLength_, minItems_, maxItems_;
    bool unique_ = false;
    struct Pattern;
    std::shared_ptr<const Pattern> pattern_, keyPattern_;

    void setPattern(std::string pattern, std::string label, bool key);
    void setDoc(std::string text);

    json::Value jsonSchema() const;
    void explainType(DecodeCtx& c, std::size_t previous, const std::string& path) const;
    bool checkString(const std::string& value, DecodeCtx& c, const std::string& path) const;
    bool checkKey(const std::string& key, DecodeCtx& c, const std::string& path) const;
};
}  // namespace detail

template <class T>
class Schema;
const Schema<json::Value>& any();
// Any JSON object, its members unchecked.
const Schema<json::Value>& anyObject();

template <class T>
class Schema {
  public:
    using Decoder = std::function<bool(const json::Value&, T&, DecodeCtx&, const std::string&)>;
    using Encoder = std::function<json::Value(const T&)>;

  private:
    template <class>
    friend class ObjectBuilder;
    struct Definition : detail::SchemaInfo {
        Decoder decoder_;
        Encoder encoder_;
        std::vector<std::function<void(const T&, CheckCtx&)>> checks_;
    };
    std::shared_ptr<const Definition> data_;
    Schema(std::shared_ptr<Definition> d) : data_(std::move(d)) {}
    auto copy() const { return std::make_shared<Definition>(*data_); }
    bool isAny() const {
        if constexpr (std::is_same_v<T, json::Value>) {
            const Schema& raw = any();
            return data_ == raw.data_;
        }
        return false;
    }

  public:
    Schema() : data_(std::make_shared<Definition>()) {}
    Schema(std::string title, Decoder d, Encoder e, json::Value s) {
        auto data = std::make_shared<Definition>();
        data->title_ = std::move(title);
        data->decoder_ = std::move(d);
        data->encoder_ = std::move(e);
        data->export_ = std::move(s);
        data_ = std::move(data);
    }
    bool decodeInto(const json::Value& v, T& out, DecodeCtx& c, const std::string& path) const {
        const auto previousErrors = c.errors.size();
        bool ok = false;
        if constexpr (std::is_floating_point_v<T>) {
            if (data_->unit_ && v.isString() && c.options.acceptUnitStrings) {
                auto q = parseQuantity(v.asString(), *data_->unit_);
                if (q) {
                    out = static_cast<T>(*q);
                    ok = true;
                } else {
                    auto e = q.error();
                    c.error(e.code, e.message, path, e.hint);
                    return false;
                }
            } else
                ok = data_->decoder_(v, out, c, path);
        } else
            ok = data_->decoder_(v, out, c, path);
        if (!ok) data_->explainType(c, previousErrors, path);
        if (ok) {
            ok = constraints(v, out, c, path);
            CheckCtx check{&c.errors, path, c.options.maxErrors};
            for (const auto& f : data_->checks_) f(out, check);
        }
        return ok;
    }
    Result<T> decode(const json::Value& v, const DecodeOptions& options = {},
                     std::vector<Warning>* warnings = nullptr) const {
        DecodeCtx c{options, {}, warnings};
        T out{};
        decodeInto(v, out, c, "");
        if (c.errors.size() >= options.maxErrors)
            c.errors.emplace_back("schema.too_many_errors", "too many validation errors");
        if (c.errors.empty()) return out;
        if (c.errors.size() == 1) return c.errors.front();
        Error e("schema.invalid",
                std::to_string(c.errors.size()) + " problems in " + data_->title_);
        e.details = std::move(c.errors);
        return e;
    }
    json::Value encode(const T& v) const { return data_->encoder_(v); }
    // A raw JSON reply is already encoded. Only the unmodified any() schema
    // can bypass the codec. Adding a check creates a different definition.
    json::Value encode(T&& v) const
        requires std::is_same_v<T, json::Value>
    {
        if (isAny()) return std::move(v);
        return encode(v);
    }
    Status validate(const json::Value& v, const DecodeOptions& o = {}) const {
        if (o.maxErrors && isAny()) return {};
        auto r = decode(v, o);
        return r ? Status{} : Status{r.error()};
    }
    json::Value jsonSchema() const { return data_->jsonSchema(); }
    Schema doc(std::string text) const {
        auto s = copy();
        s->setDoc(std::move(text));
        return s;
    }
    // An argument that only the recorded step has: whoever gives the command leaves it out, so
    // what offers a command (the MCP tools) doesn't show it.
    Schema recorded(const std::string& text) const {
        auto s = doc("Recorded in history: " + text).copy();
        s->export_["x-recorded"] = true;
        return s;
    }
    Schema example(T value) const {
        auto s = copy();
        s->example_ = encode(value);
        s->export_["examples"] = json::Array{s->example_.value()};
        return s;
    }
    Schema deprecated(std::string text) const {
        auto s = copy();
        s->export_["deprecated"] = true;
        s->export_["x-deprecated-message"] = std::move(text);
        return s;
    }
    Schema min(double v) const {
        auto s = copy();
        s->minimum_ = v;
        s->export_["minimum"] = v;
        return s;
    }
    Schema max(double v) const {
        auto s = copy();
        s->maximum_ = v;
        s->export_["maximum"] = v;
        return s;
    }
    Schema range(double lo, double hi) const { return min(lo).max(hi); }
    Schema exclusiveMin(double v) const {
        auto s = copy();
        s->exclusiveMinimum_ = v;
        s->export_["exclusiveMinimum"] = v;
        return s;
    }
    Schema exclusiveMax(double v) const {
        auto s = copy();
        s->exclusiveMaximum_ = v;
        s->export_["exclusiveMaximum"] = v;
        return s;
    }
    Schema unit(Unit u) const {
        auto s = copy();
        s->unit_ = u;
        s->export_["x-unit"] = std::string(unitName(u));
        s->export_["x-unit-strings"] = true;
        s->export_["type"] = json::Array{std::string("number"), std::string("string")};
        return s;
    }
    Schema minLength(std::size_t n) const {
        auto s = copy();
        s->minLength_ = n;
        s->export_["minLength"] = static_cast<unsigned long long>(n);
        return s;
    }
    Schema maxLength(std::size_t n) const {
        auto s = copy();
        s->maxLength_ = n;
        s->export_["maxLength"] = static_cast<unsigned long long>(n);
        return s;
    }
    Schema pattern(std::string p, std::string label) const {
        auto s = copy();
        s->setPattern(std::move(p), std::move(label), false);
        return s;
    }
    Schema format(std::string f) const {
        auto s = copy();
        s->export_["format"] = std::move(f);
        return s;
    }
    Schema minItems(std::size_t n) const {
        auto s = copy();
        s->minItems_ = n;
        s->export_["minItems"] = static_cast<unsigned long long>(n);
        return s;
    }
    Schema maxItems(std::size_t n) const {
        auto s = copy();
        s->maxItems_ = n;
        s->export_["maxItems"] = static_cast<unsigned long long>(n);
        return s;
    }
    Schema uniqueItems() const {
        auto s = copy();
        s->unique_ = true;
        s->export_["uniqueItems"] = true;
        return s;
    }
    Schema keyPattern(std::string p, std::string label) const {
        auto s = copy();
        s->setPattern(std::move(p), std::move(label), true);
        return s;
    }
    Schema check(std::function<void(const T&, CheckCtx&)> f) const {
        auto s = copy();
        s->checks_.push_back(std::move(f));
        return s;
    }
    const std::string& title() const { return data_->title_; }

  private:
    // Compare integral values without rounding them to double. The power-of-two
    // limits guard the cast, including the unrepresentable positive int64 limit.
    static std::partial_ordering compareBound(T value, double bound) {
        if constexpr (std::is_integral_v<T>) {
            if (std::isnan(bound)) return std::partial_ordering::unordered;
            const double upper = std::ldexp(1.0, std::numeric_limits<T>::digits);
            const double lower = std::is_signed_v<T> ? -upper : 0.0;
            if (bound >= upper) return std::partial_ordering::less;
            if (bound < lower) return std::partial_ordering::greater;
            const T whole = static_cast<T>(bound);
            if (value < whole) return std::partial_ordering::less;
            if (value > whole) return std::partial_ordering::greater;
            return std::trunc(bound) <=> bound;
        } else {
            using Common = std::common_type_t<T, double>;
            return static_cast<Common>(value) <=> static_cast<Common>(bound);
        }
    }

  public:
    bool constraints(const json::Value& v, T& out, DecodeCtx& c, const std::string& path) const {
        if constexpr (std::is_arithmetic_v<T> && !std::is_same_v<T, bool>) {
            if constexpr (std::is_floating_point_v<T>) {
                if (!std::isfinite(out)) {
                    c.error("schema.not_finite", "number must be finite", path);
                    return false;
                }
            }
            if ((data_->minimum_ && compareBound(out, *data_->minimum_) < 0) ||
                (data_->maximum_ && compareBound(out, *data_->maximum_) > 0) ||
                (data_->exclusiveMinimum_ && compareBound(out, *data_->exclusiveMinimum_) <= 0) ||
                (data_->exclusiveMaximum_ && compareBound(out, *data_->exclusiveMaximum_) >= 0)) {
                std::string hint =
                    "valid range: " +
                    (data_->minimum_            ? std::to_string(*data_->minimum_)
                     : data_->exclusiveMinimum_ ? std::to_string(*data_->exclusiveMinimum_)
                                                : "-infinity") +
                    " .. " +
                    (data_->maximum_            ? std::to_string(*data_->maximum_)
                     : data_->exclusiveMaximum_ ? std::to_string(*data_->exclusiveMaximum_)
                                                : "infinity");
                if (data_->unit_) hint += " " + std::string(unitName(*data_->unit_));
                c.error("schema.out_of_range", "number outside valid range", path, hint);
                return false;
            }
        }
        if constexpr (std::is_same_v<T, std::string>) return data_->checkString(out, c, path);
        if constexpr (requires(T t) {
                          t.size();
                          typename T::value_type;
                      } && !std::is_same_v<T, std::string>) {
            if ((data_->minItems_ && out.size() < *data_->minItems_) ||
                (data_->maxItems_ && out.size() > *data_->maxItems_)) {
                c.error(
                    "schema.items", "container size is outside limits", path,
                    "item count must be " + std::to_string(data_->minItems_.value_or(0)) + " .. " +
                        std::to_string(
                            data_->maxItems_.value_or(std::numeric_limits<std::size_t>::max())));
                return false;
            }
            if constexpr (requires(T t) { t[std::size_t{}]; })
                if (data_->unique_) {
                    auto encoded = data_->encoder_(out);
                    for (std::size_t i = 0; i < encoded.size(); ++i)
                        for (std::size_t j = 0; j < i; ++j)
                            if (encoded.at(i) == encoded.at(j)) {
                                c.error("schema.unique", "duplicate array item",
                                        json::pointerJoin(path, i),
                                        "first duplicate at index " + std::to_string(j));
                                return false;
                            }
                }
        }
        if constexpr (requires(T t) {
                          typename T::mapped_type;
                          requires std::is_convertible_v<typename T::key_type, std::string>;
                      })
            if (data_->keyPattern_)
                for (const auto& [key, item] : out) {
                    (void)item;
                    if (!data_->checkKey(key, c, path)) return false;
                }
        (void)v;
        return true;
    }
};
inline json::Value typeExport(std::string_view type) {
    return json::Value::object({{"type", std::string(type)}});
}
inline void wrongType(DecodeCtx& c, const std::string& path, std::string expected,
                      const std::optional<json::Value>& example = {}) {
    c.error("schema.type", "expected " + expected, path,
            "expected " + expected +
                (example ? "; example: " + json::writeCompact(*example)
                         : "; use a valid " + expected + " value"));
}
Schema<bool> boolean();
Schema<std::string> string();
Schema<double> number();
Schema<std::int64_t> integer();
template <class I>
Schema<I> integerOf() {
    auto base = integer();
    return {"integer",
            [base](const json::Value& v, I& out, DecodeCtx& c, const std::string& p) {
                std::int64_t n = 0;
                if (!base.decodeInto(v, n, c, p)) return false;
                if constexpr (std::is_unsigned_v<I>) {
                    if (n < 0 || static_cast<std::uint64_t>(n) > std::numeric_limits<I>::max()) {
                        c.error(
                            "schema.out_of_range", "integer outside target range", p,
                            "valid range: 0 .. " + std::to_string(std::numeric_limits<I>::max()));
                        return false;
                    }
                } else if (n < std::numeric_limits<I>::min() || n > std::numeric_limits<I>::max()) {
                    c.error("schema.out_of_range", "integer outside target range", p,
                            "valid range: " + std::to_string(std::numeric_limits<I>::min()) +
                                " .. " + std::to_string(std::numeric_limits<I>::max()));
                    return false;
                }
                out = static_cast<I>(n);
                return true;
            },
            [](I v) { return json::Value(static_cast<long long>(v)); }, typeExport("integer")};
}
template <class E>
Schema<E> enumeration(std::span<const std::pair<E, std::string_view>> choices) {
    auto list = std::make_shared<std::vector<std::pair<E, std::string>>>();
    list->reserve(choices.size());
    json::Array names;
    names.reserve(choices.size());
    for (const auto& [e, s] : choices) {
        list->emplace_back(e, s);
        names.emplace_back(std::string(s));
    }
    auto ex = typeExport("string");
    ex["enum"] = std::move(names);
    return {"enum",
            [list](const json::Value& v, E& out, DecodeCtx& c, const std::string& p) {
                if (!v.isString()) {
                    wrongType(c, p, "string enum");
                    return false;
                }
                for (const auto& [e, s] : *list)
                    if (s == v.asString()) {
                        out = e;
                        return true;
                    }
                std::vector<std::string_view> opts;
                std::string all;
                for (const auto& [e, s] : *list) {
                    (void)e;
                    opts.push_back(s);
                }
                all = listNames(opts);
                auto match = closestMatch(v.asString(), opts);
                c.error(
                    "schema.enum", "unknown enum choice", p,
                    (match.empty() ? "" : "did you mean \"" + match + "\"? ") + "choices: " + all);
                return false;
            },
            [list](const E& v) {
                for (const auto& [e, s] : *list)
                    if (e == v) return json::Value(s);
                return json::Value();
            },
            std::move(ex)};
}
template <class E>
Schema<E> enumeration(std::initializer_list<std::pair<E, std::string_view>> choices) {
    return enumeration<E>(std::span(choices));
}
template <class T>
Schema<std::optional<T>> optional(Schema<T> inner) {
    auto ex = inner.jsonSchema();
    auto in = std::move(inner);
    return {"optional",
            [in](const json::Value& v, std::optional<T>& out, DecodeCtx& c, const std::string& p) {
                if (v.isNull()) {
                    out.reset();
                    return true;
                }
                T tmp{};
                bool ok = in.decodeInto(v, tmp, c, p);
                if (ok) out = std::move(tmp);
                return ok;
            },
            [in](const std::optional<T>& v) { return v ? in.encode(*v) : json::Value(); }, ex};
}
// A field that a set command leaves alone when it is absent, clears when it is
// null, and otherwise sets.
template <class T>
using Clearable = std::optional<std::optional<T>>;
template <class T>
Schema<Clearable<T>> clearable(Schema<T> inner) {
    auto null = json::Value::object();
    null["type"] = "null";
    auto ex = json::Value::object();
    ex["anyOf"] = json::Value::array();
    ex["anyOf"].push_back(inner.jsonSchema());
    ex["anyOf"].push_back(std::move(null));
    return {"clearable",
            [inner](const json::Value& v, Clearable<T>& out, DecodeCtx& c, const std::string& p) {
                std::optional<T> value;
                if (!v.isNull() && !inner.decodeInto(v, value.emplace(), c, p)) return false;
                out = std::move(value);
                return true;
            },
            [inner](const Clearable<T>& v) { return v && *v ? inner.encode(**v) : json::Value(); },
            std::move(ex)};
}
template <class T>
Schema<std::vector<T>> arrayOf(Schema<T> item) {
    auto ex = typeExport("array");
    ex["items"] = item.jsonSchema();
    auto it = std::move(item);
    return {"array",
            [it](const json::Value& v, std::vector<T>& out, DecodeCtx& c, const std::string& p) {
                if (!v.isArray()) {
                    wrongType(c, p, "array");
                    return false;
                }
                out.clear();
                bool ok = true;
                for (std::size_t i = 0; i < v.size(); ++i) {
                    T x{};
                    if (it.decodeInto(v.at(i), x, c, json::pointerJoin(p, i)))
                        out.push_back(std::move(x));
                    else
                        ok = false;
                }
                return ok;
            },
            [it](const std::vector<T>& v) {
                json::Value out = json::Value::array();
                for (const auto& x : v) out.push_back(it.encode(x));
                return out;
            },
            ex};
}
template <class T>
Schema<std::map<std::string, T>> mapOf(Schema<T> value) {
    auto ex = typeExport("object");
    ex["additionalProperties"] = value.jsonSchema();
    auto val = std::move(value);
    return {"map",
            [val](const json::Value& v, std::map<std::string, T>& out, DecodeCtx& c,
                  const std::string& p) {
                if (!v.isObject()) {
                    wrongType(c, p, "object");
                    return false;
                }
                bool ok = true;
                for (const auto& m : v.asObject()) {
                    T x{};
                    if (val.decodeInto(m.value, x, c, json::pointerJoin(p, m.key)))
                        out[m.key] = std::move(x);
                    else
                        ok = false;
                }
                return ok;
            },
            [val](const std::map<std::string, T>& v) {
                json::Value out = json::Value::object();
                for (const auto& [k, x] : v) out[k] = val.encode(x);
                return out;
            },
            ex};
}

namespace detail {
// Only the binding of a field to its C++ member depends on the containing
// type. The field list, defaults, diagnostics and JSON traversal do not.
struct Binding {
    bool optional;
    virtual const SchemaInfo& info() const = 0;

    virtual ~Binding() = default;
    virtual void read(const json::Value&, void*, DecodeCtx&, const std::string&) const = 0;
    virtual std::optional<json::Value> write(const void*) const = 0;
    virtual json::Value encodeDefault(const std::any&) const = 0;
};

struct ObjectLayout {
    struct Field {
        std::string name;
        std::shared_ptr<const Binding> binding;
        std::optional<json::Value> fallback;
        bool omitDefault = false;
    };

    std::string title, doc;
    std::optional<UnknownMembers> policy;
    std::vector<std::pair<std::string, std::string>> elsewhere;
    std::vector<Field> fields;

    json::Value jsonSchema() const;
    bool decode(const json::Value& v, void* out, DecodeCtx& c, const std::string& path) const;
    json::Value encode(const void* object) const;
};

Schema<float> floatSchema(Schema<double> schema);

// Unconstrained fields follow the member type. Supply an explicit schema for
// units, bounds, IDs, enums, objects, or a different wire representation.
template <class T>
const Schema<T>& fieldSchema() {
    static const Schema<T> schema = [] {
        if constexpr (std::is_same_v<T, bool>)
            return boolean();
        else if constexpr (std::is_same_v<T, std::string>)
            return string();
        else if constexpr (std::is_same_v<T, json::Value>)
            return any();
        else if constexpr (std::is_same_v<T, double>)
            return number();
        else if constexpr (std::is_same_v<T, std::int64_t>)
            return integer();
        else if constexpr (std::is_integral_v<T>)
            return integerOf<T>();
        else if constexpr (IsOptional<T>::value)
            return optional(fieldSchema<typename T::value_type>());
        else {
            using Item = typename T::value_type;
            static_assert(std::is_same_v<T, std::vector<Item>>, "supply an explicit field schema");
            return arrayOf(fieldSchema<Item>());
        }
    }();
    return schema;
}
}  // namespace detail

template <class T>
class ObjectBuilder {
    // Only build() supplies the object pointer, always from a T reference.
    template <class M>
    struct Member final : detail::Binding {
        M T::* member;
        Schema<M> codec;

        Member(M T::* m, Schema<M> s) : member(m), codec(std::move(s)) {
            optional = IsOptional<M>::value;
        }
        const detail::SchemaInfo& info() const override { return *codec.data_; }
        void read(const json::Value& v, void* out, DecodeCtx& c,
                  const std::string& path) const override {
            codec.decodeInto(v, static_cast<T*>(out)->*member, c, path);
        }
        std::optional<json::Value> write(const void* object) const override {
            const auto& value = static_cast<const T*>(object)->*member;
            if constexpr (IsOptional<M>::value) {
                if (!value) return std::nullopt;
            }
            return codec.encode(value);
        }
        json::Value encodeDefault(const std::any& value) const override {
            return codec.encode(std::any_cast<const M&>(value));
        }
    };

    struct Retired final : detail::Binding {
        Schema<json::Value> codec =
            any().deprecated("Ignored. Files from earlier versions have it.");

        Retired() { optional = true; }
        const detail::SchemaInfo& info() const override { return *codec.data_; }
        void read(const json::Value&, void*, DecodeCtx&, const std::string&) const override {}
        std::optional<json::Value> write(const void*) const override { return std::nullopt; }
        json::Value encodeDefault(const std::any&) const override { return {}; }
    };

  public:
    explicit ObjectBuilder(std::string title) { layout_.title = std::move(title); }
    ObjectBuilder& doc(std::string text) {
        layout_.doc = std::move(text);
        return *this;
    }
    ObjectBuilder& unknownMembers(UnknownMembers p) {
        layout_.policy = p;
        return *this;
    }
    ObjectBuilder& elsewhere(std::string member, std::string hint) {
        layout_.elsewhere.emplace_back(std::move(member), std::move(hint));
        return *this;
    }
    // A member of T, or of an unambiguous public base of T.
    template <class M, class Owner = T>
        requires std::is_convertible_v<M Owner::*, M T::*>
    ObjectBuilder& field(std::string name, M Owner::* member,
                         Schema<M> schema = detail::fieldSchema<M>()) {
        M T::* const own = member;  // the base's member as one of T
        layout_.fields.push_back(
            {std::move(name), std::make_shared<Member<M>>(own, std::move(schema)), {}});
        return *this;
    }
    template <class M, class Owner = T>
        requires std::is_convertible_v<std::optional<M> Owner::*, std::optional<M> T::*>
    ObjectBuilder& field(std::string name, std::optional<M> Owner::* member, Schema<M> schema) {
        return field(std::move(name), member, optional(std::move(schema)));
    }
    ObjectBuilder& field(std::string name, float T::* member, Schema<double> schema) {
        return field(std::move(name), member, detail::floatSchema(std::move(schema)));
    }
    // A member T no longer has. Saved values are accepted without a warning,
    // ignored, and never written again.
    ObjectBuilder& retired(std::string name) {
        layout_.fields.push_back({std::move(name), std::make_shared<Retired>(), {}});
        return *this;
    }
    template <class M>
    ObjectBuilder& defaultValue(M value) {
        auto& field = layout_.fields.back();
        if constexpr (std::is_constructible_v<json::Value, M>)
            field.fallback.emplace(std::move(value));
        else
            field.fallback = field.binding->encodeDefault(std::any(std::move(value)));
        return *this;
    }
    ObjectBuilder& omitIfDefault() {
        layout_.fields.back().omitDefault = true;
        return *this;
    }
    ObjectBuilder& check(std::function<void(const T&, CheckCtx&)> f) {
        checks_.push_back(std::move(f));
        return *this;
    }
    Schema<T> build() const {
        auto fields = std::make_shared<const detail::ObjectLayout>(layout_);
        Schema<T> result(
            fields->title,
            [fields](const json::Value& v, T& out, DecodeCtx& c, const std::string& p) {
                return fields->decode(v, &out, c, p);
            },
            [fields](const T& object) { return fields->encode(&object); }, fields->jsonSchema());
        for (const auto& check : checks_) result = result.check(check);
        return result;
    }

  private:
    detail::ObjectLayout layout_;
    std::vector<std::function<void(const T&, CheckCtx&)>> checks_;
};
template <class T>
ObjectBuilder<T> object(std::string_view title) {
    return ObjectBuilder<T>(std::string(title));
}

template <class V>
class VariantBuilder {
    struct Alternative {
        std::string tag;
        std::function<bool(const json::Value&, V&, DecodeCtx&, const std::string&)> decode;
        std::function<std::optional<json::Value>(const V&)> encode;
        json::Value schema;
    };

  public:
    VariantBuilder(std::string title, std::string tag)
        : title_(std::move(title)), tag_(std::move(tag)) {}
    template <class A>
    VariantBuilder& alternative(std::string tag, Schema<A> schema) {
        Alternative alt;
        alt.tag = std::move(tag);
        alt.schema = schema.jsonSchema();
        auto shared = std::move(schema);
        alt.decode = [shared](const json::Value& v, V& out, DecodeCtx& c, const std::string& p) {
            A x{};
            bool ok = shared.decodeInto(v, x, c, p);
            if (ok) out = std::move(x);
            return ok;
        };
        alt.encode = [shared](const V& v) -> std::optional<json::Value> {
            if (!std::holds_alternative<A>(v)) return std::nullopt;
            return shared.encode(std::get<A>(v));
        };
        alts_.push_back(std::move(alt));
        return *this;
    }
    Schema<V> build() const {
        json::Value ex = json::Value::object();
        ex["title"] = title_;
        ex["discriminator"]["propertyName"] = tag_;
        json::Value one = json::Value::array();
        for (const auto& a : alts_) {
            auto s = a.schema;
            s["properties"][tag_]["const"] = a.tag;
            s["required"].push_back(tag_);
            one.push_back(std::move(s));
        }
        ex["oneOf"] = std::move(one);
        auto alts = std::make_shared<const std::vector<Alternative>>(alts_);
        auto tag = tag_;
        auto decoder = [alts, tag](const json::Value& v, V& out, DecodeCtx& c,
                                   const std::string& p) {
            if (!v.isObject()) {
                wrongType(c, p, "object");
                return false;
            }
            const auto* t = v.find(tag);
            std::vector<std::string_view> names;
            for (const auto& a : *alts) {
                names.push_back(a.tag);
            }
            const auto all = listNames(names);
            if (!t || !t->isString()) {
                c.error("schema.missing_tag", "missing variant tag", json::pointerJoin(p, tag),
                        "add \"" + tag + "\" with one of: " + all);
                return false;
            }
            for (const auto& a : *alts)
                if (a.tag == t->asString()) {
                    json::Value without = v;
                    without.asObject().erase(tag);
                    return a.decode(without, out, c, p);
                }
            auto match = closestMatch(t->asString(), names);
            c.error(
                "schema.unknown_variant", "unknown variant tag", json::pointerJoin(p, tag),
                (match.empty() ? "" : "did you mean \"" + match + "\"? ") + "valid tags: " + all);
            return false;
        };
        auto encoder = [alts, tag](const V& v) {
            json::Value out = json::Value::object();
            for (const auto& a : *alts) {
                auto x = a.encode(v);
                if (x) {
                    out[tag] = a.tag;
                    if (x->isObject())
                        for (const auto& m : x->asObject()) out[m.key] = m.value;
                    break;
                }
            }
            return out;
        };
        return Schema<V>(title_, decoder, encoder, ex);
    }

  private:
    std::string title_, tag_;
    std::vector<Alternative> alts_;
};
template <class V>
VariantBuilder<V> variant(std::string_view title, std::string_view tag = "type") {
    return VariantBuilder<V>(std::string(title), std::string(tag));
}
template <class T>
Schema<T> named(std::string_view name, Schema<T> s) {
    auto ex = json::Value::object();
    ex["$ref"] = "#/$defs/" + std::string(name);
    ex["$defs"][std::string(name)] = s.jsonSchema();
    const auto title = s.title();
    auto shared = std::move(s);
    return Schema<T>(
        title,
        [shared](const json::Value& v, T& out, DecodeCtx& c, const std::string& p) {
            return shared.decodeInto(v, out, c, p);
        },
        [shared](const T& v) { return shared.encode(v); }, ex);
}
}  // namespace supple::schema
