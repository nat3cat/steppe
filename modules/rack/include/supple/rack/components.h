// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
#pragma once

#include <vector>

namespace supple::rack {

// The strongly connected components of a graph, whose node i leads to the nodes in next[i]: each
// node's component, from 0, after every component it leads to. Two modules of one component feed
// each other.
std::vector<int> components(const std::vector<std::vector<int>>& next);

}  // namespace supple::rack
