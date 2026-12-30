// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// IdMap<T>: an immutable, ID-ordered collection of shared immutable objects
// (docs/specs/session-model.md#changing-a-session). A transaction or loader edits a private vector
// until a snapshot shares it. The next write detaches the vector, leaving all published entries and
// every untouched object shared. Revisions record the last edit to each object for merge conflict
// detection.
#pragma once

#include <algorithm>
#include <cstdint>
#include <iterator>
#include <memory>
#include <vector>

#include "supple/model/ids.h"

namespace supple::model {

template <class T>
class IdMap {
  public:
    struct Entry {
        Id id;
        std::uint64_t rev = 0;
        std::shared_ptr<const T> value;
    };

    IdMap() : data_(emptyData()) {}

    std::size_t size() const { return data_->size(); }
    bool empty() const { return data_->empty(); }
    auto begin() const { return data_->cbegin(); }
    auto end() const { return data_->cend(); }

    const Entry* entry(Id id) const {
        auto it = lower(*data_, id);
        return it != data_->end() && it->id == id ? &*it : nullptr;
    }
    const T* find(Id id) const {
        const Entry* e = entry(id);
        return e ? e->value.get() : nullptr;
    }
    bool contains(Id id) const { return entry(id) != nullptr; }

    // True when both maps share storage (then they are equal) — lets diffs
    // skip untouched collections in O(1).
    bool sameStorage(const IdMap& other) const { return data_ == other.data_; }

    // Without the entries that `keep` does not hold for.
    template <class Keep>
    IdMap where(Keep&& keep) const {
        IdMap result;
        result.data_ = std::make_shared<Vec>();
        std::copy_if(begin(), end(), std::back_inserter(*result.data_), keep);
        return result;
    }

    // Loaders assemble a collection without an EditTxn.
    class Builder {
      public:
        explicit Builder(const IdMap& base) : draft_(base) {}
        const Entry* entry(Id id) const { return draft_.entry(id); }
        const T* find(Id id) const { return draft_.find(id); }
        const std::vector<Entry>& entries() const { return *draft_.data_; }
        void put(Id id, std::uint64_t rev, std::shared_ptr<const T> value) {
            draft_.put(id, rev, std::move(value));
        }
        bool erase(Id id) { return draft_.erase(id); }
        IdMap build() const { return draft_; }

      private:
        IdMap draft_;
    };

    IdMap with(Id id, std::uint64_t rev, std::shared_ptr<const T> value) const {
        auto result = *this;
        result.put(id, rev, std::move(value));
        return result;
    }

  private:
    friend class EditTxn;
    using Vec = std::vector<Entry>;

    // Only the model thread owns a draft. A session handed to readers is a
    // separate IdMap, and cannot reach this mutable interface.
    Vec& edit() {
        if (data_.use_count() != 1) data_ = std::make_shared<Vec>(*data_);
        return *data_;
    }
    void put(Id id, std::uint64_t rev, std::shared_ptr<const T> value) {
        auto& entries = edit();
        auto it = lower(entries, id);
        Entry next{id, rev, std::move(value)};
        if (it != entries.end() && it->id == id)
            *it = std::move(next);
        else
            entries.insert(it, std::move(next));
    }
    bool erase(Id id) {
        if (!contains(id)) return false;
        auto& entries = edit();
        entries.erase(lower(entries, id));
        return true;
    }
    static typename Vec::iterator lower(Vec& v, Id id) {
        return std::lower_bound(v.begin(), v.end(), id,
                                [](const Entry& e, Id x) { return e.id < x; });
    }
    static std::shared_ptr<Vec> emptyData() {
        static const auto empty = std::make_shared<Vec>();
        return empty;
    }
    std::shared_ptr<Vec> data_;
};

// Compares two persistent collections entry by entry: the same IDs in the
// same order, and `same(id, old, new)` for every entry whose object changed.
template <class T, class F>
bool entriesMatch(const IdMap<T>& a, const IdMap<T>& b, F&& same) {
    if (a.sameStorage(b)) return true;
    if (a.size() != b.size()) return false;
    for (auto x = a.begin(), y = b.begin(); x != a.end(); ++x, ++y) {
        if (x->id != y->id) return false;
        if (x->value != y->value && !same(x->id, *x->value, *y->value)) return false;
    }
    return true;
}

}  // namespace supple::model
