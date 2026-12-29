// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
#pragma once

#include <vector>

namespace supple::rack {

// The strongly connected components of a graph, whose node i leads to the nodes in next[i]: each
// node's component, from 0. Two modules of one component feed each other.
std::vector<int> components(const std::vector<std::vector<int>>& next);

// Each node's place in the order that the nodes of its component run in: a cable to one that is not
// further on carries the previous frame. That is the order of the nodes, but one that only passes
// on what it hears (`passes`, an Align module) comes right behind what leads to it before the first
// of the nodes that it can lead on to. So it can be put into a cable of a loop without a frame of
// delay. One that hears nothing before what it leads to stays where it is.
std::vector<int> runOrder(const std::vector<std::vector<int>>& next,
                          const std::vector<int>& component, const std::vector<bool>& passes);

}  // namespace supple::rack
