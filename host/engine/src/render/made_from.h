// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// What a job made its result from, to tell when it is done whether that is still so.
#pragma once

#include <functional>
#include <optional>
#include <string>
#include <utility>

#include "supple/model/session.h"
#include "supple/model/versions.h"

namespace supple::engine {

class MadeFrom {
  public:
    // `fingerprint` of a session is equal in two of them while what the job read is.
    using Fingerprint = std::function<std::string(const model::Session&)>;
    MadeFrom(model::Session then, Fingerprint fingerprint)
        : then_(std::move(then)), of_(std::move(fingerprint)), was_(of_(then_)) {}

    // The fingerprint in `now` if what the job read is unchanged, else none. The hash of a
    // recording that arrived meanwhile is in it, but is no change: the file is what it was.
    std::optional<std::string> in(const model::Session& now) const {
        std::string is = of_(now);
        if (is == was_) return is;
        model::Session hashed = then_;
        hashed.media = model::withKnownHashes(then_.media, now.media);
        if (hashed.media.sameStorage(then_.media) || of_(hashed) != is) return std::nullopt;
        return is;
    }

  private:
    model::Session then_;
    Fingerprint of_;
    std::string was_;
};

}  // namespace supple::engine
