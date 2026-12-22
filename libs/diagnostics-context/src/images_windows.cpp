// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
// After windows.h, whose types it uses (tools/ci/windows_includes.py).
#include <psapi.h>

#include <algorithm>
#include <cstring>

#include "images.h"

namespace supple::diagctx::detail {
namespace {

void bigEndian(std::uint8_t* out, std::uint32_t value, int bytes) {
    for (int i = 0; i < bytes; ++i)
        out[i] = static_cast<std::uint8_t>(value >> (8 * (bytes - 1 - i)));
}

// The CodeView record's PDB identity, as symbol servers spell it: the GUID's three numbers and
// eight bytes, then the age. The PDB's path, which follows, is not read.
void findBuildId(const unsigned char* base, const IMAGE_NT_HEADERS64& nt, BuildId& out) {
    const auto& optional = nt.OptionalHeader;
    if (optional.NumberOfRvaAndSizes <= IMAGE_DIRECTORY_ENTRY_DEBUG) return;
    const auto& directory = optional.DataDirectory[IMAGE_DIRECTORY_ENTRY_DEBUG];
    const auto inImage = [&](std::uint64_t rva, std::uint64_t bytes) {
        return rva != 0 && rva + bytes <= optional.SizeOfImage;
    };
    if (!inImage(directory.VirtualAddress, directory.Size)) return;
    const std::size_t entries = directory.Size / sizeof(IMAGE_DEBUG_DIRECTORY);
    for (std::size_t i = 0; i < std::min<std::size_t>(entries, 16); ++i) {
        IMAGE_DEBUG_DIRECTORY entry;
        std::memcpy(&entry, base + directory.VirtualAddress + i * sizeof(entry), sizeof(entry));
        struct {
            char signature[4];
            GUID guid;
            DWORD age;
        } record;
        static_assert(sizeof(record) == 24);
        if (entry.Type != IMAGE_DEBUG_TYPE_CODEVIEW || entry.SizeOfData < sizeof(record) ||
            !inImage(entry.AddressOfRawData, sizeof(record)))
            continue;
        std::memcpy(&record, base + entry.AddressOfRawData, sizeof(record));
        if (std::memcmp(record.signature, "RSDS", 4) != 0) continue;
        out.length = 20;
        bigEndian(out.bytes, record.guid.Data1, 4);
        bigEndian(out.bytes + 4, record.guid.Data2, 2);
        bigEndian(out.bytes + 6, record.guid.Data3, 2);
        std::memcpy(out.bytes + 8, record.guid.Data4, 8);
        bigEndian(out.bytes + 16, record.age, 4);
        return;
    }
}

}  // namespace

std::size_t loadedImages(Image* out) noexcept {
    static HMODULE modules[kMaxImages];
    DWORD needed = 0;
    if (!K32EnumProcessModules(GetCurrentProcess(), modules, sizeof(modules), &needed)) return 0;
    const std::size_t loaded = std::min<std::size_t>(needed / sizeof(HMODULE), kMaxImages);
    std::size_t count = 0;
    for (std::size_t i = 0; i < loaded; ++i) {
        // Held while it is read: another thread may be unloading it.
        HMODULE held = nullptr;
        if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS,
                                reinterpret_cast<LPCWSTR>(modules[i]), &held))
            continue;
        const auto* base = reinterpret_cast<const unsigned char*>(held);
        IMAGE_DOS_HEADER dos;
        std::memcpy(&dos, base, sizeof(dos));
        IMAGE_NT_HEADERS64 nt;
        std::memcpy(&nt, base + dos.e_lfanew, sizeof(nt));
        if (nt.OptionalHeader.Magic == IMAGE_NT_OPTIONAL_HDR64_MAGIC) {
            Image image{};
            // An offset in the image is its RVA: the loader wrote the address it chose over
            // the image's preferred one.
            image.start = image.bias = reinterpret_cast<std::uintptr_t>(base);
            image.end = image.start + nt.OptionalHeader.SizeOfImage;
            findBuildId(base, nt, image.build);
            out[count++] = image;
        }
        FreeLibrary(held);
    }
    return count;
}

}  // namespace supple::diagctx::detail
