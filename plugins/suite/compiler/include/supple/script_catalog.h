// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
#pragma once

#include <map>
#include <string>
#include "supple/script_program.h"

namespace supple::scriptc {

// Native products and standalone source exports use the same keys. The script
// compiler knows each member's spelling, which C++20 cannot recover at run time.
using TemplateFields = std::map<std::string, std::string>;

inline TemplateFields catalogFields(const Program& program, const std::string& file) {
    std::string names;
    const auto append = [&](const auto& members) {
        for (const auto& member : members) {
            if (!names.empty()) names += '\n';
            names += "                    {&s." + member.member + ", \"" + member.key + "\"},";
        }
    };
    append(program.params());
    append(program.files());
    append(program.sources());
    return {{"NAME", program.info().name},
            {"FILE", file},
            {"TYPE", program.typeName()},
            {"NAMES", std::move(names)},
            // An export assumes nothing its author's edits could make untrue
            // (NativeCode's defaults).
            {"STOCK", ""}};
}

// A stock build's STOCK, what the compiler found in the script it is made of:
// NativeCode's AudioState, assigning each of Program::audioStateMembers() (null
// for the whole struct), and its PrepareReads.
inline std::string stockArguments(const Program& program) {
    const auto& members = program.audioStateMembers();
    std::string text = ",\n            ";
    if (members.empty()) {
        text += "nullptr";
    } else {
        text += "[](Script& dst, const Script& src) {";
        for (const auto& member : members)
            text += "\n                dst." + member + " = src." + member + ";";
        text += "\n            }";
    }
    text += ",\n            std::vector<std::uint32_t>{";
    for (size_t i = 0; i < program.params().size(); ++i)
        if (program.prepareReads(i))
            text += "\n                " + std::to_string(program.params()[i].id) + "u,  // " +
                    program.params()[i].key;
    return text + "\n            }";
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
