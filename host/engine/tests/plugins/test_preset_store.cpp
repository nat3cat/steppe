// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "project/preset_store.h"

#include <supple/base/files.h>
#include <supple/test/result.h>

#include "app_test_support.h"

using namespace app_test;

namespace {
struct Folder {
    Root dir;
    PresetStore store{dir.path / "presets",
                      {"test preset", "bad", "exists", "unknown", "test.list"}};
};
const json::Value kDocument = json::Value::object({{"n", 1}});
}  // namespace

TEST_CASE("a preset is saved, listed, replaced and removed by name") {
    Folder f;
    CHECK(requireValue(f.store.files()).empty());
    CHECK(requireError(f.store.find("Tone")).code == "unknown");
    const auto file = requireValue(f.store.save("Tone", kDocument, false));
    CHECK(requireValue(f.store.find("Tone")) == file);
    CHECK(requireError(f.store.save("Tone", kDocument, false)).code == "exists");
    CHECK(f.store.save("Tone", json::Value::object(), true).ok());
    requireValue(f.store.save("Bass", kDocument, false));
    const auto files = requireValue(f.store.files());
    REQUIRE(files.size() == 2);
    CHECK(PresetStore::nameOf(files[0]) == "Bass");
    CHECK(PresetStore::nameOf(files[1]) == "Tone");
    CHECK(requireValue(f.store.remove("Tone")) == file);
    CHECK(requireError(f.store.remove("Tone")).code == "unknown");
}

TEST_CASE("a new preset's name works on every platform; an older one still loads") {
    Folder f;
    for (const char* name : {"", ".", "..", "a/b", "a\\b", "a\nb"}) {
        CAPTURE(name);
        CHECK(requireError(f.store.checkNewName(name)).code == "bad");
        CHECK(requireError(f.store.find(name)).code == "bad");
        CHECK(requireError(f.store.remove(name)).code == "bad");
    }
    for (const char* name : {"Loud?", "Trail ", "con", ".hidden"}) {
        CAPTURE(name);
        CHECK(requireError(f.store.save(name, kDocument, false)).code == "bad");
    }
#ifndef _WIN32
    REQUIRE(writeFileAtomic(f.dir.path / "presets" / "Loud?.json", "{}"));
    CHECK(f.store.find("Loud?").ok());
    CHECK(f.store.remove("Loud?").ok());
#endif
}
