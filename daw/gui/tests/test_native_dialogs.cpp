// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// NativeDialogs with stand-ins for the system's dialogs: when an answer
// reaches its window, and what is said when there is no dialog.
#include <doctest/doctest.h>

#include <functional>
#include <memory>
#include <string>
#include <vector>

#include "shell/native_dialogs.h"

using namespace supple;

TEST_CASE("native dialogs: an answer comes on a later pass, and not once the app has gone") {
    gui::Notices notices;
    std::vector<std::function<void()>> posted;
    auto dialogs = std::make_unique<gui::NativeDialogs>(
        nullptr, [&](auto work) { posted.push_back(std::move(work)); }, notices);
    gui::NativeDialogs::Answer answer;
    dialogs->onShow = [&](const auto&, auto a) { answer = std::move(a); };
    int answers = 0;
    dialogs->show({}, [&](const auto& paths) {
        CHECK(paths == gui::NativeDialogs::Paths{"song.json"});
        ++answers;
    });
    REQUIRE(answer);
    const gui::NativeDialogs::Paths chosen{"song.json"};
    SUBCASE("answered") {
        answer(chosen);
        CHECK(answers == 0);
        REQUIRE(posted.size() == 1);
        posted.front()();
        CHECK(answers == 1);
    }
    SUBCASE("cancelled") {
        answer(gui::NativeDialogs::Paths{});
        CHECK(posted.empty());
    }
    SUBCASE("the app went before the system answered") {
        dialogs.reset();
        answer(chosen);
        CHECK(posted.empty());
    }
    SUBCASE("the app went before the answer's pass") {
        answer(chosen);
        dialogs.reset();
        REQUIRE(posted.size() == 1);
        posted.front()();
        CHECK(answers == 0);
    }
}

TEST_CASE("native dialogs: work posted from the answer runs at once without waiting on itself") {
    gui::Notices notices;
    gui::NativeDialogs dialogs(nullptr, [](auto work) { work(); }, notices);
    dialogs.onShow = [](const auto&, auto answer) {
        answer(gui::NativeDialogs::Paths{"song.json"});
    };
    int answers = 0;
    dialogs.show({}, [&](const auto&) { ++answers; });
    CHECK(answers == 1);
}

TEST_CASE("native dialogs: a dialog the system cannot show is said") {
    gui::Notices notices;
    std::string said;
    notices.onError = [&](const std::string& text) { said = text; };
    gui::NativeDialogs dialogs(nullptr, [](auto work) { work(); }, notices);
    dialogs.onShow = [](const auto&, auto answer) {
        answer(Error("dialog.native", "no portal is running"));
    };
    dialogs.show({}, [](const auto&) { FAIL_CHECK("there is no answer"); });
    CHECK(said == "The file dialog could not be shown: no portal is running");
}
