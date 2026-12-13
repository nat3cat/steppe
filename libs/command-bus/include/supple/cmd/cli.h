// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#pragma once

#include <supple/cmd/bus.h>

namespace supple::cmd::cli {
std::vector<std::string> arguments(int argc, char** argv);
int inputDescriptor();
int outputDescriptor();
void print(const json::Value&);
void print(const Error&);
int showRegistry(const Registry&, const std::vector<std::string>& args, int (*usage)());
// The host checks for an object before opening a session.
Result<json::Value> execute(Dispatcher&, json::Value request, const char* example);
}  // namespace supple::cmd::cli
