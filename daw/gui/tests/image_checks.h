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
#include <vector>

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
// drivers). In a picture of a whole window that is more than a key takes up, so
// `tileShare`, when set, is what may be off in each kTile square of it.
// Elsewhere than Linux the drivers differ more, so the picture is only checked
// to hold something.
inline constexpr int kTile = 20;
inline void checkGolden(const gui::Image& image, const char* name, int tolerance = 48,
                        double share = 0.005, double tileShare = 1) {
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
    (void)tileShare;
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
    const int across = (w + kTile - 1) / kTile;
    std::vector<int> tiles(static_cast<std::size_t>(across * ((h + kTile - 1) / kTile)));
    for (std::size_t i = 0; i < image.rgba.size(); i += 4) {
        int d = 0;
        for (int c = 0; c < 3; ++c)
            d = std::max(d, std::abs(int(image.rgba[i + c]) - int(data[i + c])));
        if (d <= tolerance) continue;
        ++off;
        const int x = static_cast<int>(i / 4) % w, y = static_cast<int>(i / 4) / w;
        ++tiles[static_cast<std::size_t>(y / kTile * across + x / kTile)];
    }
    CHECK(static_cast<double>(off) <= share * static_cast<double>(image.rgba.size() / 4));
    const auto worst = std::ranges::max_element(tiles);
    const int at = static_cast<int>(worst - tiles.begin());
    INFO(name << ": the square at " << at % across * kTile << ", " << at / across * kTile);
    CHECK(*worst <= tileShare * kTile * kTile);
#endif
}

// The whole window, redrawn, against tests/golden/<name> (checkGolden).
inline void golden(ui::Root& root, const char* name, int tolerance = 48, double share = 0.005,
                   double tileShare = 1) {
    root.damageAll();
    root.frame(false);
    checkGolden(root.readBack(), name, tolerance, share, tileShare);
}
#endif

}  // namespace supple::gui::test
