// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include <elf.h>
#include <link.h>

#include <algorithm>
#include <cstring>

#include "images.h"

namespace supple::diagctx::detail {
namespace {

// The GNU build id among the notes of one loaded segment.
void findBuildId(const unsigned char* notes, std::size_t size, std::size_t align, BuildId& out) {
    const auto padded = [align](std::size_t n) { return (n + align - 1) / align * align; };
    while (size >= sizeof(ElfW(Nhdr))) {
        ElfW(Nhdr) note;
        std::memcpy(&note, notes, sizeof(note));
        const std::size_t name = sizeof(note), description = padded(name + note.n_namesz);
        if (description > size || note.n_descsz > size - description) return;
        if (note.n_type == NT_GNU_BUILD_ID && note.n_namesz == 4 && note.n_descsz <= kMaxBuildId &&
            std::memcmp(notes + name, "GNU", 4) == 0) {
            out.length = static_cast<std::uint8_t>(note.n_descsz);
            std::memcpy(out.bytes, notes + description, note.n_descsz);
            return;
        }
        const std::size_t next = padded(description + note.n_descsz);
        if (next >= size) return;
        notes += next;
        size -= next;
    }
}

struct Listing {
    Image* out;
    std::size_t count;
};

int addImage(dl_phdr_info* info, std::size_t, void* context) {
    auto& listing = *static_cast<Listing*>(context);
    if (listing.count == kMaxImages) return 1;
    Image image{};
    image.bias = info->dlpi_addr;
    image.start = ~std::uint64_t{0};
    for (int i = 0; i < info->dlpi_phnum; ++i) {
        const auto& segment = info->dlpi_phdr[i];
        const std::uint64_t at = info->dlpi_addr + segment.p_vaddr;
        if (segment.p_type == PT_LOAD && (segment.p_flags & PF_X)) {
            image.start = std::min<std::uint64_t>(image.start, at);
            image.end = std::max<std::uint64_t>(image.end, at + segment.p_memsz);
        } else if (segment.p_type == PT_NOTE && image.build.length == 0) {
            findBuildId(reinterpret_cast<const unsigned char*>(static_cast<std::uintptr_t>(at)),
                        segment.p_memsz, segment.p_align == 8 ? 8 : 4, image.build);
        }
    }
    if (image.start < image.end) listing.out[listing.count++] = image;
    return 0;
}

}  // namespace

std::size_t loadedImages(Image* out) noexcept {
    Listing listing{out, 0};
    (void)::dl_iterate_phdr(&addImage, &listing);
    return listing.count;
}

}  // namespace supple::diagctx::detail
