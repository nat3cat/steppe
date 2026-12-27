// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
//
// What the runtime's files share.
#pragma once

#include <new>

namespace supple::script {

namespace detail {
// The sample rate of the instance whose hook is running; 48 kHz outside any (a
// test, a constant).
double rate();
class PristineCopy;
// The one that this thread is inside, or null.
PristineCopy* pristineCopy();
}  // namespace detail

// Each object's state lives in the storage its class declares in script.h.
template <class T, class Storage>
T& as(Storage& storage) {
    static_assert(sizeof(T) <= sizeof(storage),
                  "a built-in object's storage in script.h is too small");
    static_assert(alignof(T) <= 8, "a built-in object needs more alignment than script.h gives it");
    return *std::launder(reinterpret_cast<T*>(&storage));
}
template <class T, class Storage>
const T& as(const Storage& storage) {
    return *std::launder(reinterpret_cast<const T*>(&storage));
}

}  // namespace supple::script
