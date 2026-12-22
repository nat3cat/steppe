// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include <mach-o/dyld.h>
#include <mach-o/loader.h>

#include <cstring>

#include "images.h"

namespace supple::diagctx::detail {

std::size_t loadedImages(Image* out) noexcept {
    std::size_t count = 0;
    const std::uint32_t loaded = _dyld_image_count();
    for (std::uint32_t i = 0; i < loaded && count < kMaxImages; ++i) {
        // An image unloaded since the count was taken leaves none here.
        const auto* header = reinterpret_cast<const mach_header_64*>(_dyld_get_image_header(i));
        if (!header || header->magic != MH_MAGIC_64) continue;
        Image image{};
        image.start = reinterpret_cast<std::uintptr_t>(header);
        const auto* at = reinterpret_cast<const unsigned char*>(header + 1);
        const auto* const end = at + header->sizeofcmds;
        for (std::uint32_t c = 0; c < header->ncmds; ++c) {
            load_command command;
            if (at + sizeof(command) > end) break;
            std::memcpy(&command, at, sizeof(command));
            if (command.cmdsize < sizeof(command) || at + command.cmdsize > end) break;
            if (command.cmd == LC_SEGMENT_64 && command.cmdsize >= sizeof(segment_command_64)) {
                segment_command_64 segment;
                std::memcpy(&segment, at, sizeof(segment));
                if (std::strncmp(segment.segname, SEG_TEXT, sizeof(segment.segname)) == 0) {
                    image.end = image.start + segment.vmsize;
                    image.bias = image.start - segment.vmaddr;
                }
            } else if (command.cmd == LC_UUID && command.cmdsize >= sizeof(uuid_command)) {
                uuid_command uuid;
                std::memcpy(&uuid, at, sizeof(uuid));
                image.build.length = sizeof(uuid.uuid);
                std::memcpy(image.build.bytes, uuid.uuid, sizeof(uuid.uuid));
            }
            at += command.cmdsize;
        }
        if (image.end > image.start) out[count++] = image;
    }
    return count;
}

}  // namespace supple::diagctx::detail
