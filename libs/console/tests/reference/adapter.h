// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// Include after one upstream effect header, with `private` opened for the
// RNG state only (see the including files).
#pragma once
#include "everyconsole.h"

namespace supple::everyconsole::test {
template <class Effect>
class Adapter final : public Reference {
  public:
    Effect effect{nullptr};
    void reset(Seeds seeds) override {
        effect.fpdL = seeds.left;
        effect.fpdR = seeds.right;
    }
    void process(float** in, float** out, int32_t n) override {
        effect.processReplacing(in, out, n);
    }
    void process(double** in, double** out, int32_t n) override {
        effect.processDoubleReplacing(in, out, n);
    }
};
}  // namespace supple::everyconsole::test
