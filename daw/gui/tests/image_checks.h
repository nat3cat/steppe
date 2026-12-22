// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// The pictures GUI tests take: snapshots for review and the golden images the
// window is checked against (tests/golden, SUPPLE_GUI_GOLDEN_DIR).
#pragma once
#include <doctest/doctest.h>
#include <stb_image.h>

#include <algorithm>
#include <cstdlib>
#include <filesystem>
#include <memory>

#include "supple/gui/png.h"
#include "supple/ui/root.h"

namespace supple::gui::test {

// SUPPLE_TEST_SNAPSHOTS=DIR writes `image` there as `name`, for review.
inline void snapshot(const gui::Image& image, const char* name) {
    if (const char* out = std::getenv("SUPPLE_TEST_SNAPSHOTS"))
        REQUIRE(gui::writePng(std::filesystem::path(out) / name, image));
}

// The whole window, redrawn, as snapshot(image, name) writes it.
inline void snapshot(ui::Root& root, const char* name) {
    if (!std::getenv("SUPPLE_TEST_SNAPSHOTS")) return;
    root.damageAll();
    root.frame(false);
    snapshot(root.readBack(), name);
}

#ifdef SUPPLE_GUI_GOLDEN_DIR
// `image` against tests/golden/<name>, which SUPPLE_UPDATE_GOLDEN=1 writes: a
// `share` of the pixels (1 in 200) may be off by more than `tolerance` in a
// channel (font rasterization and antialiasing differ a little between
// drivers). Elsewhere than Linux the drivers differ more, so the picture is
// only checked to hold something.
inline void checkGolden(const gui::Image& image, const char* name, int tolerance = 48,
                        double share = 0.005) {
#if !defined(__linux__)
    REQUIRE(image.width > 0);
    REQUIRE(image.height > 0);
    REQUIRE(image.rgba.size() == static_cast<std::size_t>(image.width * image.height * 4));
    bool varied = false;
    for (std::size_t i = 4; i < image.rgba.size() && !varied; i += 4)
        varied = image.rgba[i] != image.rgba[0] || image.rgba[i + 1] != image.rgba[1] ||
                 image.rgba[i + 2] != image.rgba[2];
    CHECK(varied);
    (void)name;
    (void)tolerance;
    (void)share;
#else
    const auto path = std::filesystem::path(SUPPLE_GUI_GOLDEN_DIR) / name;
    if (std::getenv("SUPPLE_UPDATE_GOLDEN")) {
        REQUIRE(gui::writePng(path, image));
        MESSAGE("golden written: " << path.string());
        return;
    }
    REQUIRE_MESSAGE(std::filesystem::exists(path),
                    path.string() << " is missing; SUPPLE_UPDATE_GOLDEN=1 writes it");
    int w = 0, h = 0, n = 0;
    std::unique_ptr<unsigned char[], decltype(&stbi_image_free)> data(
        stbi_load(path.string().c_str(), &w, &h, &n, 4), stbi_image_free);
    REQUIRE(data);
    REQUIRE(w == image.width);
    REQUIRE(h == image.height);
    std::size_t off = 0;
    for (std::size_t i = 0; i < image.rgba.size(); i += 4) {
        int d = 0;
        for (int c = 0; c < 3; ++c)
            d = std::max(d, std::abs(int(image.rgba[i + c]) - int(data[i + c])));
        off += d > tolerance;
    }
    CHECK(static_cast<double>(off) <= share * static_cast<double>(image.rgba.size() / 4));
#endif
}

// The whole window, redrawn, against tests/golden/<name> (checkGolden).
inline void golden(ui::Root& root, const char* name, int tolerance = 48, double share = 0.005) {
    root.damageAll();
    root.frame(false);
    checkGolden(root.readBack(), name, tolerance, share);
}
#endif

}  // namespace supple::gui::test
