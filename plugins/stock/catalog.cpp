// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
// Checks a stock script and writes the native adapter dsp.export writes, without
// starting a host:
//
//   stock-catalog <script> <Catalog.cpp.in> <Catalog.cpp> <name> <id> <version>
//
// A stock script may share code with others: #include "../../common/script/x.h",
// a file in the script language whose text belongs where the line is. C++ reads
// it there; the script compiler, which opens no files, is given the script with
// the text in place. That whole script is written beside Catalog.cpp, for a
// scratch library or an export, and Catalog.cpp.d lists the files it came from.
#include <algorithm>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <sstream>
#include <string>
#include <vector>

#include "supple/script_catalog.hpp"
#include "supple/script_compiler.hpp"

namespace fs = std::filesystem;

namespace {

std::string read(const fs::path& path) {
    std::ifstream file(path, std::ios::binary);
    return {std::istreambuf_iterator<char>(file), {}};
}

// Whether `path` now holds `text`; left alone when it already does, so that
// Ninja skips what depends on it (a change to the compiler reruns every
// product's generator).
bool write(const fs::path& path, const std::string& text) {
    if (read(path) == text) return true;
    std::ofstream out(path, std::ios::binary);
    out << text;
    out.close();
    if (!out) std::cerr << path.string() << ": cannot write\n";
    return static_cast<bool>(out);
}

// The script with the text of each part it includes in place of the line. A
// part is included inside the script's namespace, once, and includes nothing.
struct WholeScript {
    struct Origin {
        std::size_t file;
        int line;
    };
    std::string text;
    std::vector<fs::path> files;  // the script, then its parts
    std::vector<Origin> lines;    // where each line of the text came from

    bool add(const fs::path& path) {
        const std::size_t index = files.size();
        files.push_back(path);
        const std::string source = read(path);
        if (source.empty()) {
            std::cerr << path.string() << ": cannot read\n";
            return false;
        }
        std::istringstream in(source);
        std::string line;
        for (int number = 1; std::getline(in, line); ++number) {
            constexpr std::string_view kInclude = "#include \"";
            if (line.starts_with(kInclude)) {
                const auto name = line.substr(kInclude.size(), line.rfind('"') - kInclude.size());
                if (!add((path.parent_path() / name).lexically_normal())) return false;
            } else {
                text += line + "\n";
                lines.push_back({index, number});
            }
        }
        return true;
    }
};

// A path in a dependency file, its spaces escaped.
std::string dependency(const fs::path& path) {
    std::string out;
    for (const char c : path.generic_string()) out += c == ' ' ? "\\ " : std::string(1, c);
    return out;
}

}  // namespace

int main(int argc, char** argv) {
    if (argc != 7) return 1;
    const auto script = fs::path(argv[1]);
    WholeScript whole;
    if (!whole.add(script)) return 1;
    auto result = supple::scriptc::compile(whole.text, {.interpret = true});
    if (!result.program) {
        for (auto message : result.diagnostics) {
            const auto at = static_cast<std::size_t>(std::max(message.line, 1)) - 1;
            const auto origin = at < whole.lines.size() ? whole.lines[at] : whole.lines.back();
            message.line = origin.line;
            std::cerr << supple::scriptc::toText({message}, whole.files[origin.file].string());
        }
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
    auto source = read(fs::path(argv[2]));
    if (source.empty()) return 1;
    source = supple::scriptc::substitute(std::move(source), fields) + R"(
#include "ProductInfo.h"
namespace product::info {
const char* const kName = Script::info.name;
const char* const kVendor = Script::info.vendor;
}
)";
    const auto output = fs::path(argv[3]);
    std::string depends = dependency(output) + ":";
    for (const auto& file : whole.files) depends += " " + dependency(file);
    return write(output, source) && write(output.parent_path() / script.filename(), whole.text) &&
                   write(fs::path(argv[3] + std::string(".d")), depends + "\n")
               ? 0
               : 1;
}
