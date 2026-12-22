// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#pragma once
#include <string>
#include <utility>
#include <vector>

#include "supple/schema/schema.h"

namespace supple::model {
// Collects what opening a project had to say, if anyone asked (`out` null: no one did).
class ProjectWarnings {
  public:
    explicit ProjectWarnings(std::vector<schema::Warning>* out) : out_(out) {}
    void operator()(std::string code, std::string message, std::string path) const {
        if (out_) out_->push_back({std::move(code), std::move(message), std::move(path)});
    }

  private:
    std::vector<schema::Warning>* out_;
};
}  // namespace supple::model
