// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// With SUPPLE_TEST_DISK_AUDIO set, every test plays all of its audio from the
// disk, in pages so small that they come and go within a block or two: what it
// expects of the samples has to hold all the same, and a page that was not there
// when it was played fails the entry (CMakeLists.txt looks for the
// line it writes).
#include "disk/disk_audio.h"

#include <doctest/doctest.h>

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <optional>

#include "engine_fixture.h"

namespace {

using supple::engine::detail::DiskReader;

struct DiskAudio : doctest::IReporter {
    explicit DiskAudio(const doctest::ContextOptions&) {}
    void test_run_start() override {
        if (!std::getenv("SUPPLE_TEST_DISK_AUDIO")) return;
        folder.emplace("disk-audio-");
        auto& options = supple::engine::MediaCacheTestAccess::defaults();
        options.streamAbove = 0;
        options.folder = folder->path;
        options.reader = reader = std::make_shared<DiskReader>(disk_audio::tinyPages());
    }
    void test_case_start(const doctest::TestCaseData& test) override {
        current = &test;
        gaps = reader ? reader->stats().gaps : 0;
    }
    void test_case_end(const doctest::CurrentTestCaseStats&) override {
        if (reader && reader->stats().gaps != gaps)
            std::fprintf(stderr, "disk-audio: a gap in \"%s\"\n", current->m_name);
    }
    void report_query(const doctest::QueryData&) override {}
    void test_run_end(const doctest::TestRunStats&) override {
        if (!reader) return;
        std::fprintf(stderr, "disk-audio: %llu pages read\n",
                     static_cast<unsigned long long>(reader->stats().pagesRead));
        supple::engine::MediaCacheTestAccess::defaults() = {};
        reader.reset();
        folder.reset();
    }
    void test_case_reenter(const doctest::TestCaseData&) override {}
    void test_case_exception(const doctest::TestCaseException&) override {}
    void subcase_start(const doctest::SubcaseSignature&) override {}
    void subcase_end() override {}
    void log_assert(const doctest::AssertData&) override {}
    void log_message(const doctest::MessageData&) override {}
    void test_case_skipped(const doctest::TestCaseData&) override {}

    std::optional<engine_fixture::ProcessTempDir> folder;
    std::shared_ptr<DiskReader> reader;
    const doctest::TestCaseData* current = nullptr;
    std::uint64_t gaps = 0;
};

REGISTER_LISTENER("disk-audio", 1, DiskAudio);

}  // namespace
