// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "supple/gui/png.h"

#include "supple/base/files.h"
#include "supple/png/encode.h"

namespace supple::gui {

std::vector<std::uint8_t> encodePng(const Image& image) {
    return png::encode(image.width, image.height, image.rgba);
}

Image opaque(Image image) {
    for (std::size_t i = 3; i < image.rgba.size(); i += 4) image.rgba[i] = 255;
    return image;
}

Status writePng(const std::filesystem::path& path, const Image& image) {
    const auto bytes = encodePng(image);
    if (bytes.empty())
        return Error("gui.png", "cannot encode the image", {},
                     "provide positive dimensions and exactly width * height * 4 RGBA bytes");
    return writeFileAtomic(path, bytes);
}

}  // namespace supple::gui
