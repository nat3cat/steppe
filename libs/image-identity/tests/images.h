// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// Builders for tiny ELF, Mach-O and PE images: the headers the reader looks at, and little else.
#pragma once
#include <array>
#include <cstdint>
#include <cstring>
#include <string>
#include <vector>

namespace images {

class Bytes {
  public:
    std::vector<std::uint8_t> data;
    void at(std::size_t offset, std::size_t size) {
        if (data.size() < offset + size) data.resize(offset + size, 0);
    }
    void u8(std::size_t o, unsigned v) {
        at(o, 1);
        data[o] = static_cast<std::uint8_t>(v);
    }
    void u16(std::size_t o, unsigned v) { put(o, v, 2, false); }
    void u32(std::size_t o, std::uint64_t v) { put(o, v, 4, false); }
    void u64(std::size_t o, std::uint64_t v) { put(o, v, 8, false); }
    void be32(std::size_t o, std::uint64_t v) { put(o, v, 4, true); }
    void be64(std::size_t o, std::uint64_t v) { put(o, v, 8, true); }
    void text(std::size_t o, const std::string& s, bool nul = true) {
        at(o, s.size() + 1);
        std::memcpy(&data[o], s.data(), s.size());
        if (nul) data[o + s.size()] = 0;
    }
    void bytes(std::size_t o, const std::vector<std::uint8_t>& b) {
        at(o, b.size());
        if (!b.empty()) std::memcpy(&data[o], b.data(), b.size());
    }
    std::size_t size() const { return data.size(); }

  private:
    void put(std::size_t o, std::uint64_t v, std::size_t n, bool big) {
        at(o, n);
        for (std::size_t i = 0; i < n; ++i)
            data[o + (big ? n - 1 - i : i)] = static_cast<std::uint8_t>((v >> (8 * i)) & 0xff);
    }
};

struct ElfSpec {
    std::vector<std::uint8_t> buildId{0xde, 0xad, 0xbe, 0xef, 0x01, 0x02, 0x03, 0x04};
    // A size that disagrees with the bytes the note really holds (0: the true size).
    std::uint32_t noteDescsz = 0;
};
// A library whose one segment is its build-id note.
inline std::vector<std::uint8_t> elf(const ElfSpec& spec) {
    Bytes b;
    const std::size_t segment = 64, note = segment + 56,
                      noteSize = (12 + 4 + spec.buildId.size() + 3) & ~std::size_t{3};
    b.text(0, "\177ELF", false);
    b.u8(4, 2);
    b.u8(5, 1);
    b.u16(16, 3);
    b.u64(32, segment);
    b.u16(54, 56);
    b.u16(56, 1);
    b.u32(segment, 4);
    b.u64(segment + 8, note);
    b.u64(segment + 32, noteSize);
    b.u32(note, 4);
    b.u32(note + 4, spec.noteDescsz != 0 ? spec.noteDescsz : spec.buildId.size());
    b.u32(note + 8, 3);
    b.text(note + 12, "GNU");
    b.bytes(note + 16, spec.buildId);
    b.at(0, note + noteSize);
    return b.data;
}

struct MachSpec {
    std::vector<std::uint8_t> uuid{1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16};
};
// An executable with an empty __TEXT segment and its UUID.
inline std::vector<std::uint8_t> macho(const MachSpec& spec) {
    Bytes b;
    const std::size_t text = 32, textSize = 72, uuid = text + textSize, uuidSize = 24;
    b.u32(0, 0xfeedfacf);
    b.u32(4, 0x0100000c);
    b.u32(12, 2);
    b.u32(16, 2);
    b.u32(20, textSize + uuidSize);
    b.u32(text, 0x19);
    b.u32(text + 4, textSize);
    b.text(text + 8, "__TEXT");
    b.u32(uuid, 0x1b);
    b.u32(uuid + 4, uuidSize);
    b.bytes(uuid + 8, spec.uuid);
    return b.data;
}
inline std::vector<std::uint8_t> fat(const std::vector<std::vector<std::uint8_t>>& slices,
                                     bool wide = false) {
    Bytes b;
    b.be32(0, wide ? 0xcafebabfu : 0xcafebabeu);
    b.be32(4, slices.size());
    const std::size_t entry = wide ? 32 : 20;
    std::size_t offset = (8 + entry * slices.size() + 0x3fff) & ~std::size_t{0x3fff};
    for (std::size_t i = 0; i < slices.size(); ++i) {
        const std::size_t e = 8 + i * entry;
        b.be32(e, 0x0100000c);
        if (wide) {
            b.be64(e + 8, offset);
            b.be64(e + 16, slices[i].size());
        } else {
            b.be32(e + 8, offset);
            b.be32(e + 12, slices[i].size());
        }
        b.bytes(offset, slices[i]);
        offset = (offset + slices[i].size() + 0x3fff) & ~std::size_t{0x3fff};
    }
    return b.data;
}

struct PeSpec {
    std::array<std::uint8_t, 16> guid{0x78, 0x56, 0x34, 0x12, 0xbc, 0x9a, 0xf0, 0xde,
                                      0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x07, 0x08};
    std::uint32_t age = 0x2a;
    bool debug = true;
};
// Two sections; the second, at 0x600 in the file and 0x2000 in memory, holds the debug directory.
inline std::vector<std::uint8_t> pe(const PeSpec& spec) {
    Bytes b;
    const std::size_t start = 0x80, optional = start + 24, optionalSize = 240,
                      sections = optional + optionalSize, directory = 0x600, record = 0x640;
    b.u16(0, 0x5a4d);
    b.u32(0x3c, start);
    b.text(start, "PE", false);
    b.u16(start + 4, 0x8664);
    b.u16(start + 6, 2);
    b.u16(start + 20, optionalSize);
    b.u16(optional, 0x20b);
    b.u32(optional + 108, 16);
    const auto section = [&](std::size_t i, const char* name, std::uint32_t address,
                             std::uint32_t file) {
        const std::size_t s = sections + i * 40;
        b.text(s, name);
        b.u32(s + 8, 0x1000);
        b.u32(s + 12, address);
        b.u32(s + 16, 0x200);
        b.u32(s + 20, file);
    };
    section(0, ".text", 0x1000, 0x400);
    section(1, ".rdata", 0x2000, 0x600);
    if (spec.debug) {
        b.u32(optional + 112 + 6 * 8, 0x2000);
        b.u32(optional + 112 + 6 * 8 + 4, 28);
        b.u32(directory + 12, 2);
        b.u32(directory + 16, 24 + 6);
        b.u32(directory + 24, record);
        b.text(record, "RSDS", false);
        for (std::size_t i = 0; i < spec.guid.size(); ++i) b.u8(record + 4 + i, spec.guid[i]);
        b.u32(record + 20, spec.age);
        b.text(record + 24, "x.pdb");
    }
    b.at(0, 0x800);
    return b.data;
}

}  // namespace images
