// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
#pragma once
#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

namespace supple::json {
enum class Type : std::uint8_t { Null, Bool, Int, Double, String, Array, Object };
class Value;
struct Member;
using Array = std::vector<Value>;

// Members keep insertion order. Objects with many members carry a key index
// that every mutating operation maintains eagerly; const operations never
// write, so a const Object is safe to read from several threads.
class Object {
  public:
    Object();
    Object(const Object&);
    Object(Object&& other) noexcept;
    Object& operator=(Object other) noexcept;
    ~Object();
    std::size_t size() const;
    bool empty() const;
    void reserve(std::size_t capacity);
    const Value* find(std::string_view key) const;
    Value* find(std::string_view key);
    bool contains(std::string_view key) const;
    Value& set(std::string key, Value v);
    bool erase(std::string_view key);
    Value& operator[](std::string_view key);
    auto begin();
    auto end();
    auto begin() const;
    auto end() const;
    void sortKeys();

  private:
    // Members are never move-assigned (the key is const), so growth and
    // removal rebuild the vector by construction instead.
    std::vector<Member> members_;
    // Open addressing, at most half full. A slot holds the position + 1
    // (zero is vacant). The only copy of the key lives in members_.
    std::unique_ptr<std::size_t[]> index_;
    std::size_t slot(std::string_view key) const;
    Value& append(std::string key, Value v);
    void rebuildIndex();
};

class Value {
  public:
    Value();
    Value(std::nullptr_t);
    Value(bool v);
    Value(int v);
    Value(long v);
    Value(long long v);
    Value(unsigned v);
    Value(unsigned long v);
    Value(unsigned long long v);
    Value(double v);
    Value(const char* v);
    Value(std::string v);
    Value(std::string_view v);
    Value(Array v);
    Value(Object v);
    Value(const Value&);
    Value& operator=(Value other) noexcept;
    Value(Value&&) noexcept;
    ~Value();
    static Value array();
    static Value object();
    // An rvalue array lets nested objects move into place. The elements of
    // an initializer_list are const, which would deep-copy every value.
    template <std::size_t N>
    static Value object(Member (&&fields)[N]) {
        return fromFields(fields, N);
    }
    Type type() const;
    bool isNull() const;
    bool isBool() const;
    bool isInt() const;
    bool isDouble() const;
    bool isNumber() const;
    bool isString() const;
    bool isArray() const;
    bool isObject() const;
    bool asBool() const;
    std::int64_t asInt() const;
    double asDouble() const;
    const std::string& asString() const;
    const Array& asArray() const;
    Array& asArray();
    const Object& asObject() const;
    Object& asObject();
    const Value* find(std::string_view key) const;
    Value& operator[](std::string_view key);
    const Value& at(std::size_t i) const;
    void push_back(Value v);
    std::size_t size() const;
    friend bool operator==(const Value&, const Value&);

  private:
    using Storage =
        std::variant<std::monostate, bool, std::int64_t, double, std::string, Array, Object>;
    static Value fromFields(Member* fields, std::size_t count);
    Storage data_;
};

// An object member. The key is const: iterating a mutable Object gives
// write access to values only, so the member index can never go stale.
struct Member {
    const std::string key;
    Value value;
};
inline auto Object::begin() { return members_.begin(); }
inline auto Object::begin() const { return members_.begin(); }
inline auto Object::end() { return members_.end(); }
inline auto Object::end() const { return members_.end(); }
// Unlike operator==, compares JSON types, object order, and double bits.
bool identical(const Value& a, const Value& b);
std::string_view typeName(Type type);
}  // namespace supple::json
