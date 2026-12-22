// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#pragma once

#include "supple/model/session.h"

namespace supple::model {

// The take an item or a clip plays; none for an empty one, or for null.
template <class ItemOrClip>
const Take* activeTake(const Session& s, const ItemOrClip* holder) {
    return holder && holder->activeTake ? s.takes.find(*holder->activeTake) : nullptr;
}

}  // namespace supple::model
