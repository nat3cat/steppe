// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
// Generate the same native adapter as dsp.export, without starting a host.
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <string>

#include "supple/script_catalog.hpp"
#include "supple/script_compiler.hpp"

namespace {
std::string read(const std::filesystem::path& path) {
    std::ifstream file(path, std::ios::binary);
    return {std::istreambuf_iterator<char>(file), {}};
}
}  // namespace

int main(int argc, char** argv) {
    if (argc != 7) return 1;
    const auto script = std::filesystem::path(argv[1]);
    auto result = supple::scriptc::compile(read(script), {.interpret = true});
    if (!result.program) {
        std::cerr << supple::scriptc::toText(result.diagnostics, argv[1]);
        return 1;
    }
    const auto& info = result.program->info();
    if (info.name != argv[4] || info.id != argv[5] || info.version != argv[6]) {
        std::cerr << argv[1] << ": expected " << argv[4] << " (" << argv[5] << ' ' << argv[6]
                  << "), found " << info.name << " (" << info.id << ' ' << info.version << ")\n";
        return 1;
    }

    auto fields = supple::scriptc::catalogFields(*result.program, script.filename().string());
    fields.insert({{"LICENSE", "MIT"}, {"HOLDER", info.vendor}, {"YEAR", "2026"}});
    // Stock scripts change only with a rebuild, so reset() copies back just
    // the members audio code can change.
    fields["AUDIO_STATE"] = supple::scriptc::audioStateCopy(*result.program);
    auto source = read(std::filesystem::path(argv[2]));
    if (source.empty()) return 1;
    source = supple::scriptc::substitute(std::move(source), fields) + R"(
#include "ProductInfo.h"
namespace product::info {
const char* const kName = Script::info.name;
const char* const kVendor = Script::info.vendor;
}
)";
    // Changes to the compiler rerun every generator. Let Ninja skip unchanged products.
    const auto output = std::filesystem::path(argv[3]);
    if (read(output) == source) return 0;
    std::ofstream out(output, std::ios::binary);
    out << source;
    out.close();
    if (!out) std::cerr << argv[3] << ": cannot write catalog\n";
    return out ? 0 : 1;
}
