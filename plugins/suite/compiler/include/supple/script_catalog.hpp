// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
#pragma once

#include <map>
#include <string>
#include "supple/script_program.hpp"

namespace supple::scriptc {

// Native products and standalone source exports use the same keys. The script
// compiler knows each member's spelling, which C++20 cannot recover at run time.
using TemplateFields = std::map<std::string, std::string>;

inline TemplateFields catalogFields(const Program& program, const std::string& file) {
    std::string params, files;
    const auto append = [](std::string& keys, const auto& members) {
        for (const auto& member : members) {
            if (!keys.empty()) keys += '\n';
            keys += "                {&Script::" + member.member + ", \"" + member.key + "\"},";
        }
    };
    append(params, program.params());
    append(files, program.files());
    append(files, program.sources());
    return {{"NAME", program.info().name},
            {"FILE", file},
            {"TYPE", program.typeName()},
            {"KEYS", std::move(params)},
            {"FILE_KEYS", std::move(files)}};
}

inline std::string substitute(std::string text, const TemplateFields& fields) {
    for (const auto& [key, value] : fields) {
        const std::string mark = "@" + key + "@";
        for (size_t at = text.find(mark); at != std::string::npos;
             at = text.find(mark, at + value.size()))
            text.replace(at, mark.size(), value);
    }
    return text;
}

}  // namespace supple::scriptc
