// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// The module types racks use, as commands name and describe them (rack.md#modules-as-files).
#pragma once

#include <memory>
#include <string>
#include <string_view>
#include <utility>

#include "supple/base/result.h"
#include "supple/json/value.h"
#include "supple/model/session.h"
#include "supple/rack/module_type.h"

namespace supple::engine {
class EngineApp;

const rack::Catalog& moduleCatalog(EngineApp& app);
// The last part of a type's id: "vca".
std::string moduleKey(const rack::ModuleType& t);
// A type by id, or by its short name ("vco", "out", "VCO"); null when none or
// several have it.
const rack::Catalog::Entry* findModuleType(const rack::Catalog& catalog, std::string_view name);
Result<std::shared_ptr<const rack::ModuleType>> moduleTypeOf(EngineApp& app, std::string_view name,
                                                             const char* path);
// A module's type, if it is installed.
std::shared_ptr<const rack::ModuleType> typeOfModule(EngineApp& app, const model::RackModule& m);

// "in, cv": the keys a cable or a command can name, for messages.
std::string moduleKeys(const rack::ModuleType& t, bool inputs, bool outputs, bool params);
// What module.describe returns.
json::Value describeModuleType(const rack::ModuleType& t);

// What a module's face measures (its type's layout), or a small default.
std::pair<double, double> moduleSize(const rack::ModuleType* t);
// Within the space a rack has.
double clampPlace(double v);
// A free place in `rack`: right of its modules.
std::pair<double, double> freeRackPlace(EngineApp& app, const model::Session& s, model::Id rack);

}  // namespace supple::engine
