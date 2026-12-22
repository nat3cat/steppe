// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// Internal: the documents a plug-in writes for the host, read and checked. A plug-in is not
// trusted to keep its contract, so nothing passes on what these refuse.
#pragma once

#include <span>
#include <string>
#include <string_view>

#include "supple/host/instance.h"

namespace supple::host::documents {

// The schema of the semantic view (docs/specs/semantic-params-extension.md): one entry for each of
// the plug-in's parameters and no other. False if it is anything else.
bool validSemanticSchema(const json::Value& schema, std::span<const ParamInfo> params);
// What the plug-in said about `what` it refused: its own error when it gave one, else all.
Error rejection(std::string_view text, std::string_view what);
// supple.plugin-status/1.0
Result<json::Value> status(std::string_view text);
// supple.factory-patches/1.0; returns the patches.
Result<json::Value> factoryPatches(std::string_view text);
// supple.trace/1.0; `plugin` names it in the error.
Result<json::Value> trace(std::string_view text, const std::string& plugin);
// com.suppleaudio.editor-picture/1: width and height, then the pixels.
Result<Instance::Picture> picture(std::string_view bytes, const std::string& plugin);

}  // namespace supple::host::documents
