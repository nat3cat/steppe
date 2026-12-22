// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// Internal: values to bytes and back, for two processes of one build on one machine. A struct
// travels as the members its `fields` names, in that order; the same list writes it, reads it
// and refuses bytes that are not exactly one.
#pragma once

#include <cstdint>
#include <cstring>
#include <optional>
#include <span>
#include <string>
#include <tuple>
#include <type_traits>
#include <vector>

#include "supple/base/result.h"

namespace supple::host::bridge {

using Bytes = std::vector<std::uint8_t>;

// The first argument of `fields` and `acceptable`, which makes the compiler find the overloads
// for types of other namespaces that are declared in this one.
struct Wire {};

inline auto fields(Wire, Error& e) {
    return std::tie(e.code, e.message, e.path, e.hint, e.details);
}

// Whether a value that arrived is one its sender may send. Overloads for a type say more.
template <class T>
constexpr bool acceptable(Wire, const T&) {
    return true;
}

namespace codec {
template <class T>
inline constexpr bool isVector = false;
template <class T>
inline constexpr bool isVector<std::vector<T>> = true;
template <class T>
inline constexpr bool isOptional = false;
template <class T>
inline constexpr bool isOptional<std::optional<T>> = true;
// Text and blobs: a length, then the bytes themselves.
template <class T>
inline constexpr bool isBytes = std::is_same_v<T, std::string> || std::is_same_v<T, Bytes>;
}  // namespace codec

class Writer {
  public:
    template <class T>
    void put(T& value) {
        if constexpr (std::is_same_v<T, bool>) {
            bytes_.push_back(value ? 1 : 0);
        } else if constexpr (std::is_arithmetic_v<T> || std::is_enum_v<T>) {
            raw(&value, sizeof(value));
        } else if constexpr (codec::isBytes<T>) {
            count(value.size());
            raw(value.data(), value.size());
        } else if constexpr (codec::isVector<T>) {
            count(value.size());
            for (auto& item : value) put(item);
        } else if constexpr (codec::isOptional<T>) {
            bool present = value.has_value();
            put(present);
            if (present) put(*value);
        } else {
            std::apply([&](auto&... member) { (put(member), ...); }, fields(Wire{}, value));
        }
    }
    Bytes take() { return std::move(bytes_); }

  private:
    void count(std::size_t n) {
        auto v = static_cast<std::uint32_t>(n);
        put(v);
    }
    void raw(const void* data, std::size_t size) {
        if (!size) return;
        const auto* from = static_cast<const std::uint8_t*>(data);
        bytes_.insert(bytes_.end(), from, from + size);
    }
    Bytes bytes_;
};

// Reads what a Writer wrote. The bytes may come from a process a plug-in has corrupted, so
// every length is checked against what is left, and depth is bounded.
class Reader {
  public:
    explicit Reader(std::span<const std::uint8_t> bytes) : left_(bytes) {}
    template <class T>
    void get(T& value) {
        if constexpr (std::is_same_v<T, bool>) {
            std::uint8_t v = 0;
            raw(&v, 1);
            ok_ = ok_ && v <= 1;
            value = v == 1;
        } else if constexpr (std::is_arithmetic_v<T> || std::is_enum_v<T>) {
            raw(&value, sizeof(value));
        } else if constexpr (codec::isBytes<T>) {
            value.resize(count());
            raw(value.data(), value.size());
        } else if constexpr (codec::isVector<T>) {
            const std::size_t items = count();
            const Nested nested(*this);
            for (std::size_t i = 0; i < items && ok_; ++i) get(value.emplace_back());
        } else if constexpr (codec::isOptional<T>) {
            bool present = false;
            get(present);
            if (present && ok_) get(value.emplace());
        } else {
            std::apply([&](auto&... member) { (get(member), ...); }, fields(Wire{}, value));
        }
        if (ok_) ok_ = acceptable(Wire{}, value);
    }
    // Everything was read and nothing was wrong.
    bool done() const { return ok_ && left_.empty(); }

  private:
    // A list inside a list inside a list: an error's details have details.
    static constexpr int kMaxDepth = 32;
    struct Nested {
        explicit Nested(Reader& r) : reader(r) {
            if (++reader.depth_ > kMaxDepth) reader.ok_ = false;
        }
        ~Nested() { --reader.depth_; }
        Nested(const Nested&) = delete;
        Nested& operator=(const Nested&) = delete;
        Reader& reader;
    };
    // A length. No item is shorter than a byte, so one beyond what is left is a lie.
    std::size_t count() {
        std::uint32_t n = 0;
        raw(&n, sizeof(n));
        if (n > left_.size()) ok_ = false;
        return ok_ ? n : 0;
    }
    void raw(void* to, std::size_t size) {
        if (left_.size() < size) ok_ = false;
        if (!ok_ || !size) return;
        std::memcpy(to, left_.data(), size);
        left_ = left_.subspan(size);
    }
    std::span<const std::uint8_t> left_;
    int depth_ = 0;
    bool ok_ = true;
};

template <class T>
Bytes encode(T value) {
    Writer w;
    w.put(value);
    return w.take();
}

// Nothing unless `bytes` are exactly one T that its sender may send.
template <class T>
std::optional<T> decode(std::span<const std::uint8_t> bytes) {
    std::optional<T> value(std::in_place);
    Reader r(bytes);
    r.get(*value);
    if (!r.done()) value.reset();
    return value;
}

}  // namespace supple::host::bridge
