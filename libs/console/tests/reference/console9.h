// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#pragma once
#include <memory>
#include "supple/console/console9.h"

namespace supple::console9::test {
class Reference {
  public:
    virtual ~Reference() = default;
    // Prime endpoints without running audio or changing the dither streams.
    virtual void set(float fader, float pan, Seeds seeds) = 0;
    virtual void process(float** in, float** out, int32_t n) = 0;
    virtual void process(double** in, double** out, int32_t n) = 0;
};
std::unique_ptr<Reference> channelReference();
std::unique_ptr<Reference> bussReference();
}  // namespace supple::console9::test
