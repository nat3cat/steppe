// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include <supple/imageid/image.h>

#include <algorithm>
#include <array>
#include <cstring>
#include <optional>
#include <system_error>

namespace supple::imageid {

namespace {

constexpr std::size_t kMaxProgramHeaders = 4096, kMaxNotes = 8, kMaxNoteBytes = 64 * 1024,
                      kMaxBuildIdBytes = 64;
constexpr std::size_t kMaxSlices = 8, kMaxLoadCommands = 4096, kMaxCommandBytes = 1 << 20;
constexpr std::size_t kMaxPeSections = 96, kMaxDebugEntries = 16;

template <class T>
T le(const std::uint8_t* p) {
    T value = 0;
    for (std::size_t i = 0; i < sizeof(T); ++i) value = static_cast<T>(value | T{p[i]} << (8 * i));
    return value;
}
template <class T>
T be(const std::uint8_t* p) {
    T value = 0;
    for (std::size_t i = 0; i < sizeof(T); ++i) value = static_cast<T>(value << 8 | T{p[i]});
    return value;
}

std::string hex(const std::uint8_t* bytes, std::size_t count) {
    static constexpr char digits[] = "0123456789abcdef";
    std::string text;
    for (std::size_t i = 0; i < count; ++i) {
        text += digits[bytes[i] >> 4];
        text += digits[bytes[i] & 15];
    }
    return text;
}
std::string bigEndianHex(std::uint32_t value, int bytes) {
    std::array<std::uint8_t, 4> out{};
    for (int i = 0; i < bytes; ++i)
        out[static_cast<std::size_t>(i)] =
            static_cast<std::uint8_t>(value >> (8 * (bytes - 1 - i)));
    return hex(out.data(), static_cast<std::size_t>(bytes));
}

bool within(const Source& source, std::uint64_t offset, std::uint64_t bytes) {
    return offset <= source.size() && bytes <= source.size() - offset;
}
// `bytes` bytes at `offset`, checked before anything is allocated; empty when they are not there.
std::vector<std::uint8_t> bytesAt(const Source& source, std::uint64_t offset, std::uint64_t bytes) {
    if (bytes == 0 || !within(source, offset, bytes)) return {};
    std::vector<std::uint8_t> out(static_cast<std::size_t>(bytes));
    if (!source.read(offset, out.data(), out.size())) out.clear();
    return out;
}

// ---- ELF ----------------------------------------------------------------------------------

std::string buildIdNote(const std::vector<std::uint8_t>& notes) {
    for (std::uint64_t at = 0; at + 12 <= notes.size();) {
        const auto nameSize = le<std::uint32_t>(&notes[at]);
        const auto idSize = le<std::uint32_t>(&notes[at + 4]);
        const auto kind = le<std::uint32_t>(&notes[at + 8]);
        const std::uint64_t name = at + 12;
        const std::uint64_t id = name + ((std::uint64_t{nameSize} + 3) & ~std::uint64_t{3});
        const std::uint64_t next = id + ((std::uint64_t{idSize} + 3) & ~std::uint64_t{3});
        if (next > notes.size()) break;
        if (kind == 3 && nameSize == 4 && std::memcmp(&notes[name], "GNU", 4) == 0 && idSize >= 1 &&
            idSize <= kMaxBuildIdBytes)
            return hex(&notes[id], idSize);
        at = next;
    }
    return {};
}

std::optional<Image> elfImage(const Source& source) {
    std::array<std::uint8_t, 64> header{};
    if (!source.read(0, header.data(), header.size()) ||
        std::memcmp(header.data(), "\177ELF", 4) != 0 || header[4] != 2 || header[5] != 1)
        return std::nullopt;
    const auto type = le<std::uint16_t>(&header[16]);
    if (type != 2 && type != 3) return std::nullopt;  // neither an executable nor a library
    Image image{Format::Elf, {}};
    const auto entry = le<std::uint16_t>(&header[54]), count = le<std::uint16_t>(&header[56]);
    if (entry != 56 || count > kMaxProgramHeaders) return image;
    const auto headers =
        bytesAt(source, le<std::uint64_t>(&header[32]), std::uint64_t{count} * entry);
    std::size_t notes = 0;
    for (std::size_t at = 0; at < headers.size() && notes < kMaxNotes; at += entry) {
        const auto size = le<std::uint64_t>(&headers[at + 32]);
        if (le<std::uint32_t>(&headers[at]) != 4 || size > kMaxNoteBytes) continue;  // PT_NOTE
        ++notes;
        image.id = buildIdNote(bytesAt(source, le<std::uint64_t>(&headers[at + 8]), size));
        if (!image.id.empty()) break;
    }
    return image;
}

// ---- Mach-O -------------------------------------------------------------------------------

std::optional<Image> machImage(const Source& source, std::uint64_t start, std::uint64_t length) {
    const auto header = bytesAt(source, start, 32);
    if (length < 32 || header.empty() || le<std::uint32_t>(header.data()) != 0xfeedfacfu)
        return std::nullopt;
    const auto count = le<std::uint32_t>(&header[16]), size = le<std::uint32_t>(&header[20]);
    if (count > kMaxLoadCommands || size > kMaxCommandBytes || size > length - 32)
        return std::nullopt;
    const auto commands = bytesAt(source, start + 32, size);
    Image image{Format::MachO, {}};
    std::size_t at = 0;
    for (std::uint32_t i = 0; i < count; ++i) {
        if (commands.size() - at < 8) return std::nullopt;
        const auto kind = le<std::uint32_t>(&commands[at]);
        const auto bytes = le<std::uint32_t>(&commands[at + 4]);
        if (bytes < 8 || bytes % 8 != 0 || bytes > commands.size() - at) return std::nullopt;
        if (kind == 0x1b && bytes >= 24) image.id = hex(&commands[at + 8], 16);  // LC_UUID
        at += bytes;
    }
    return image;
}

// The images of a universal file; none for any other.
std::vector<Image> universalImages(const Source& source) {
    const auto header = bytesAt(source, 0, 8);
    if (header.empty()) return {};
    const auto magic = be<std::uint32_t>(header.data()), count = be<std::uint32_t>(&header[4]);
    const bool wide = magic == 0xcafebabfu;
    // A Java class file has the same magic, and a version where the count is.
    if ((magic != 0xcafebabeu && !wide) || count > kMaxSlices) return {};
    const std::size_t entry = wide ? 32 : 20;
    std::vector<Image> images;
    const auto slices = bytesAt(source, 8, std::uint64_t{count} * entry);
    for (std::size_t at = 0; at < slices.size(); at += entry) {
        const auto* slice = &slices[at];
        const std::uint64_t offset =
            wide ? be<std::uint64_t>(slice + 8) : be<std::uint32_t>(slice + 8);
        const std::uint64_t length =
            wide ? be<std::uint64_t>(slice + 16) : be<std::uint32_t>(slice + 12);
        if (!within(source, offset, length)) continue;
        if (auto image = machImage(source, offset, length)) images.push_back(std::move(*image));
    }
    return images;
}

// ---- PE -----------------------------------------------------------------------------------

// The CodeView record's PDB identity as symbol servers spell it: the GUID's three numbers and
// eight bytes, then the age. The PDB's path, which follows, is not read.
std::string codeViewId(const Source& source, std::uint64_t offset) {
    const auto record = bytesAt(source, offset, 24);
    if (record.empty() || std::memcmp(record.data(), "RSDS", 4) != 0) return {};
    return bigEndianHex(le<std::uint32_t>(&record[4]), 4) +
           bigEndianHex(le<std::uint16_t>(&record[8]), 2) +
           bigEndianHex(le<std::uint16_t>(&record[10]), 2) + hex(&record[12], 8) +
           bigEndianHex(le<std::uint32_t>(&record[20]), 4);
}

std::optional<Image> peImage(const Source& source) {
    const auto dos = bytesAt(source, 0, 64);
    if (dos.empty() || le<std::uint16_t>(dos.data()) != 0x5a4d) return std::nullopt;
    const std::uint64_t start = le<std::uint32_t>(&dos[0x3c]);
    const auto coff = bytesAt(source, start, 24);
    if (coff.empty() || std::memcmp(coff.data(), "PE\0\0", 4) != 0) return std::nullopt;
    const auto sectionCount = le<std::uint16_t>(&coff[6]);
    const auto optionalSize = le<std::uint16_t>(&coff[20]);
    constexpr std::size_t kDebugDirectory = 112 + 6 * 8;
    if (sectionCount > kMaxPeSections || optionalSize < kDebugDirectory + 8) return std::nullopt;
    const auto optional = bytesAt(source, start + 24, optionalSize);
    if (optional.empty() || le<std::uint16_t>(optional.data()) != 0x20b) return std::nullopt;
    Image image{Format::Pe, {}};
    if (le<std::uint32_t>(&optional[108]) <= 6) return image;  // it lists no debug directory
    const auto directory = le<std::uint32_t>(&optional[kDebugDirectory]);
    const auto directorySize = le<std::uint32_t>(&optional[kDebugDirectory + 4]);
    const auto sections =
        bytesAt(source, start + 24 + optionalSize, std::uint64_t{sectionCount} * 40);
    constexpr std::size_t kEntry = 28;
    const std::size_t entries = std::min<std::size_t>(directorySize / kEntry, kMaxDebugEntries);
    for (std::size_t s = 0; s < sections.size(); s += 40) {
        const auto address = le<std::uint32_t>(&sections[s + 12]);
        const auto size = le<std::uint32_t>(&sections[s + 16]);  // in the file
        if (directory < address || directory - address >= size ||
            entries * kEntry > size - (directory - address))
            continue;
        const auto table = bytesAt(
            source, std::uint64_t{le<std::uint32_t>(&sections[s + 20])} + directory - address,
            entries * kEntry);
        for (std::size_t at = 0; at < table.size() && image.id.empty(); at += kEntry)
            if (le<std::uint32_t>(&table[at + 12]) == 2)  // CodeView
                image.id = codeViewId(source, le<std::uint32_t>(&table[at + 24]));
        break;
    }
    return image;
}

}  // namespace

bool MemorySource::read(std::uint64_t offset, void* out, std::size_t bytes) const {
    if (!within(*this, offset, bytes)) return false;
    if (bytes > 0) std::memcpy(out, bytes_.data() + offset, bytes);
    return true;
}

FileSource::FileSource(const std::filesystem::path& path) {
    std::error_code ec;
    if (!std::filesystem::is_regular_file(path, ec) || ec) return;
    const auto length = std::filesystem::file_size(path, ec);
    if (ec) return;
    file_.open(path, std::ios::binary);
    if (!file_) return;
    size_ = length;
    ok_ = true;
}
bool FileSource::read(std::uint64_t offset, void* out, std::size_t bytes) const {
    if (!ok_ || !within(*this, offset, bytes)) return false;
    if (bytes == 0) return true;
    file_.clear();
    file_.seekg(static_cast<std::streamoff>(offset));
    file_.read(static_cast<char*>(out), static_cast<std::streamsize>(bytes));
    return file_.good() && static_cast<std::size_t>(file_.gcount()) == bytes;
}

std::vector<Image> identify(const Source& source) {
    if (auto image = elfImage(source)) return {std::move(*image)};
    if (auto image = peImage(source)) return {std::move(*image)};
    if (auto image = machImage(source, 0, source.size())) return {std::move(*image)};
    return universalImages(source);
}

}  // namespace supple::imageid
