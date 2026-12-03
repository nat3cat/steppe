// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#pragma once
#include <memory>
#include "supple/everyconsole/everyconsole.h"

namespace supple::everyconsole::test {
// One unmodified upstream processor at its default settings (unity trims).
class Reference {
  public:
    virtual ~Reference() = default;
    virtual void reset(Seeds seeds) = 0;
    virtual void process(float** in, float** out, int32_t n) = 0;
    virtual void process(double** in, double** out, int32_t n) = 0;
};
std::unique_ptr<Reference> console6Channel();
std::unique_ptr<Reference> console6Buss();
std::unique_ptr<Reference> purestConsole3Channel();
std::unique_ptr<Reference> purestConsole3Buss();
// EveryConsole with ConType A (InTrim and OutTrim at their 0.5 defaults, ×1).
std::unique_ptr<Reference> everyConsole(float type);
}  // namespace supple::everyconsole::test
