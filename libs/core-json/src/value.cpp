// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
#include <supple/json/value.h>
#include <algorithm>
#include <bit>
#include <cassert>
#include <cmath>
#include <functional>
#include <limits>
#include <utility>
namespace supple::json {
Value::Value() = default;
Value::Value(std::nullptr_t) {}
Value::Value(bool v) : data_(v) {}
Value::Value(int v) : data_(static_cast<std::int64_t>(v)) {}
Value::Value(long v) : data_(static_cast<std::int64_t>(v)) {}
Value::Value(long long v) : data_(static_cast<std::int64_t>(v)) {}
Value::Value(unsigned v) : Value(static_cast<unsigned long long>(v)) {}
Value::Value(unsigned long v) : Value(static_cast<unsigned long long>(v)) {}
Value::Value(unsigned long long v) {
    if (v <= static_cast<unsigned long long>(std::numeric_limits<std::int64_t>::max()))
        data_ = static_cast<std::int64_t>(v);
    else
        data_ = static_cast<double>(v);
}
Value::Value(double v) : data_(v) {}
Value::Value(const char* v) : data_(std::string(v)) {}
Value::Value(std::string v) : data_(std::move(v)) {}
Value::Value(std::string_view v) : data_(std::string(v)) {}
Value::Value(Array v) : data_(std::move(v)) {}
Value::Value(Object v) : data_(std::move(v)) {}
Value::Value(const Value&) = default;
Value::Value(Value&&) noexcept = default;
Value& Value::operator=(Value other) noexcept {
    data_ = std::move(other.data_);
    return *this;
}
Value::~Value() = default;
Value Value::array() { return Array{}; }
Value Value::object() { return Object{}; }
Value Value::fromFields(Member* fields, std::size_t count) {
    Object out;
    out.reserve(count);
    for (std::size_t i = 0; i < count; ++i) out.set(fields[i].key, std::move(fields[i].value));
    return out;
}
Type Value::type() const { return static_cast<Type>(data_.index()); }
bool Value::isNull() const { return type() == Type::Null; }
bool Value::isBool() const { return type() == Type::Bool; }
bool Value::isInt() const { return type() == Type::Int; }
bool Value::isDouble() const { return type() == Type::Double; }
bool Value::isNumber() const { return isInt() || isDouble(); }
bool Value::isString() const { return type() == Type::String; }
bool Value::isArray() const { return type() == Type::Array; }
bool Value::isObject() const { return type() == Type::Object; }
bool Value::asBool() const {
    assert(isBool());
    return isBool() ? std::get<bool>(data_) : false;
}
std::int64_t Value::asInt() const {
    assert(isNumber());
    if (isInt()) return std::get<std::int64_t>(data_);
    if (isDouble()) {
        double d = std::get<double>(data_);
        if (std::isfinite(d) && std::trunc(d) == d) {
            if (d >= 0x1p63) return std::numeric_limits<std::int64_t>::max();
            if (d < -0x1p63) return std::numeric_limits<std::int64_t>::min();
            return static_cast<std::int64_t>(d);
        }
    }
    return 0;
}
double Value::asDouble() const {
    assert(isNumber());
    return isInt()      ? static_cast<double>(std::get<std::int64_t>(data_))
           : isDouble() ? std::get<double>(data_)
                        : 0.0;
}
const std::string& Value::asString() const {
    assert(isString());
    static const std::string empty;
    return isString() ? std::get<std::string>(data_) : empty;
}
const Array& Value::asArray() const {
    assert(isArray());
    static const Array empty;
    return isArray() ? std::get<Array>(data_) : empty;
}
Array& Value::asArray() {
    assert(isArray());
    static Array empty;
    return isArray() ? std::get<Array>(data_) : empty;
}
const Object& Value::asObject() const {
    assert(isObject());
    static const Object empty;
    return isObject() ? std::get<Object>(data_) : empty;
}
Object& Value::asObject() {
    assert(isObject());
    static Object empty;
    return isObject() ? std::get<Object>(data_) : empty;
}
const Value* Value::find(std::string_view key) const {
    return isObject() ? asObject().find(key) : nullptr;
}
Value& Value::operator[](std::string_view key) {
    if (isNull()) *this = object();
    assert(isObject());
    return asObject()[key];
}
const Value& Value::at(std::size_t i) const {
    assert(isArray() && i < asArray().size());
    static const Value empty;
    return isArray() && i < asArray().size() ? asArray()[i] : empty;
}
void Value::push_back(Value v) {
    if (isNull()) *this = array();
    assert(isArray());
    if (isArray()) asArray().push_back(std::move(v));
}
std::size_t Value::size() const {
    return isArray() ? asArray().size() : isObject() ? asObject().size() : 0;
}
namespace {
constexpr std::size_t kIndexMin = 16;
}
Object::Object() = default;
Object::Object(const Object& other) : members_(other.members_) {
    if (other.index_) {
        const auto n = std::bit_ceil(size() * 2);
        index_ = std::make_unique_for_overwrite<std::size_t[]>(n);
        std::copy_n(other.index_.get(), n, index_.get());
    }
}
Object::Object(Object&&) noexcept = default;
Object::~Object() = default;
Object& Object::operator=(Object other) noexcept {
    members_.swap(other.members_);
    index_.swap(other.index_);
    return *this;
}
std::size_t Object::size() const { return members_.size(); }
bool Object::empty() const { return members_.empty(); }
std::size_t Object::slot(std::string_view key) const {
    const auto mask = std::bit_ceil(size() * 2) - 1;
    auto pos = mask & std::hash<std::string_view>{}(key);
    while (index_[pos] && members_[index_[pos] - 1].key != key) pos = (pos + 1) & mask;
    return pos;
}
void Object::rebuildIndex() {
    index_.reset();
    if (size() < kIndexMin) return;
    index_ = std::make_unique<std::size_t[]>(std::bit_ceil(size() * 2));
    for (std::size_t i = 0; i < size(); ++i) index_[slot(members_[i].key)] = i + 1;
}
void Object::reserve(std::size_t capacity) {
    if (capacity <= members_.capacity()) return;
    // vector's own reallocation copies (a const key can't move noexcept),
    // deep-copying all member values. Only the keys need to be copied.
    std::vector<Member> grown;
    grown.reserve(capacity);
    for (auto& m : members_) grown.emplace_back(std::move(m));
    members_.swap(grown);
}
Value& Object::append(std::string key, Value v) {
    if (size() == members_.capacity()) reserve(std::max<std::size_t>(4, size() * 2));
    members_.emplace_back(std::move(key), std::move(v));
    if (size() >= kIndexMin) {
        if (!index_ || std::has_single_bit(size() - 1))
            rebuildIndex();
        else
            index_[slot(members_.back().key)] = size();
    }
    return members_.back().value;
}
const Value* Object::find(std::string_view key) const {
    if (index_) {
        const auto entry = index_[slot(key)];
        return entry ? &members_[entry - 1].value : nullptr;
    }
    for (const auto& m : members_)
        if (m.key == key) return &m.value;
    return nullptr;
}
Value* Object::find(std::string_view key) {
    return const_cast<Value*>(std::as_const(*this).find(key));
}
bool Object::contains(std::string_view key) const { return find(key) != nullptr; }
Value& Object::set(std::string key, Value v) {
    if (auto* p = find(key)) {
        *p = std::move(v);
        return *p;
    }
    return append(std::move(key), std::move(v));
}
bool Object::erase(std::string_view key) {
    auto it = std::find_if(members_.begin(), members_.end(),
                           [key](const Member& m) { return m.key == key; });
    if (it == members_.end()) return false;
    const auto pos = static_cast<std::size_t>(it - members_.begin());
    std::vector<Member> kept;
    kept.reserve(members_.capacity());
    for (std::size_t i = 0; i < members_.size(); ++i)
        if (i != pos) kept.emplace_back(std::move(members_[i]));
    members_.swap(kept);
    rebuildIndex();
    return true;
}
Value& Object::operator[](std::string_view key) {
    if (auto* p = find(key)) return *p;
    return append(std::string(key), {});
}
void Object::sortKeys() {
    std::vector<std::size_t> order(members_.size());
    for (std::size_t i = 0; i < order.size(); ++i) order[i] = i;
    std::sort(order.begin(), order.end(),
              [this](std::size_t a, std::size_t b) { return members_[a].key < members_[b].key; });
    std::vector<Member> sorted;
    sorted.reserve(members_.capacity());
    for (auto i : order) sorted.emplace_back(std::move(members_[i]));
    members_.swap(sorted);
    rebuildIndex();
}
bool operator==(const Value& a, const Value& b) {
    if (a.isNumber() && b.isNumber()) {
        if (a.isInt() && b.isInt()) return a.asInt() == b.asInt();
        if (!a.isInt() && !b.isInt()) return a.asDouble() == b.asDouble();
        const auto integer = a.isInt() ? a.asInt() : b.asInt();
        const double number = a.isInt() ? b.asDouble() : a.asDouble();
        // long double has only 53 significant bits on Apple ARM64 and Windows.
        // Check range/integrality before converting the double, so comparison
        // neither rounds the integer nor invokes an out-of-range conversion.
        return number >= -0x1p63 && number < 0x1p63 && std::trunc(number) == number &&
               integer == static_cast<std::int64_t>(number);
    }
    if (a.type() != b.type()) return false;
    switch (a.type()) {
        case Type::Null:
            return true;
        case Type::Bool:
            return a.asBool() == b.asBool();
        case Type::Int:
            return a.asInt() == b.asInt();
        case Type::Double:
            return a.asDouble() == b.asDouble();
        case Type::String:
            return a.asString() == b.asString();
        case Type::Array:
            return a.asArray() == b.asArray();
        case Type::Object:
            if (a.size() != b.size()) return false;
            for (const auto& m : a.asObject()) {
                const auto* p = b.find(m.key);
                if (!p || !(m.value == *p)) return false;
            }
            return true;
    }
    return false;
}
bool identical(const Value& a, const Value& b) {
    if (a.type() != b.type()) return false;
    switch (a.type()) {
        case Type::Null:
            return true;
        case Type::Bool:
            return a.asBool() == b.asBool();
        case Type::Int:
            return a.asInt() == b.asInt();
        case Type::Double:
            return std::bit_cast<std::uint64_t>(a.asDouble()) ==
                   std::bit_cast<std::uint64_t>(b.asDouble());
        case Type::String:
            return a.asString() == b.asString();
        case Type::Array:
            if (a.size() != b.size()) return false;
            for (std::size_t i = 0; i < a.size(); ++i)
                if (!identical(a.at(i), b.at(i))) return false;
            return true;
        case Type::Object: {
            if (a.size() != b.size()) return false;
            auto left = a.asObject().begin();
            auto right = b.asObject().begin();
            for (; left != a.asObject().end(); ++left, ++right)
                if (left->key != right->key || !identical(left->value, right->value)) return false;
            return true;
        }
    }
    return false;
}
std::string_view typeName(Type t) {
    constexpr std::string_view names[] = {"null",   "boolean", "integer", "number",
                                          "string", "array",   "object"};
    return names[static_cast<std::size_t>(t)];
}
}  // namespace supple::json
