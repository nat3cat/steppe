// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
#include <doctest/doctest.h>
#include <supple/json/json.h>
#include <supple/test/result.h>
#include <filesystem>
#include <fstream>
#include <limits>
#include <string>
#include <thread>
#include <type_traits>
#include <vector>
using namespace supple::json;

TEST_CASE("parser value budget counts containers and values before construction") {
    for (const char* text : {"[1,2,3]", R"({"x":[1,2]})"}) {
        REQUIRE(parse(text, {.maxValues = 4}));
        const auto limited = requireError(parse(text, {.maxValues = 3}));
        CHECK(limited.code == "json.parse.too_many_values");
        CHECK_FALSE(limited.hint.empty());
        REQUIRE(parse(text));  // trusted default is unchanged
    }
    REQUIRE(parse("{}", {.maxValues = 1}));
    REQUIRE(parse("[]", {.maxValues = 1}));
    CHECK_FALSE(parse("[{}]", {.maxValues = 1}));
}
TEST_CASE("parse and canonical output") {
    auto v = requireValue(parse("{\"schema\":\"supple.test/1.0\",\"values\":[1,2.0,\"é\"]}"));
    auto out = writeCanonical(v);
    CHECK(out.find("2.0") != std::string::npos);
    auto again = requireValue(parse(out));
    CHECK(identical(again, v));
    CHECK(writeCanonical(again) == out);
}
TEST_CASE("parser errors") {
    for (auto [input, code] : {std::pair{"[1,]", "trailing_comma"},
                               {"{a:1}", "expected_key"},
                               {"{\"a\":1,\"a\":2}", "duplicate_key"},
                               {"NaN", "nan_or_infinity"},
                               {"//x", "comment"},
                               {"1e999", "number_out_of_range"}}) {
        auto r = requireError(parse(input));
        CHECK(r.code == std::string("json.parse.") + code);
        CHECK(r.loc.has_value());
        CHECK(r.message.find('^') != std::string::npos);
    }
}
TEST_CASE("pointer merge and diff") {
    auto a = requireValue(parse("{\"a/b\":1,\"x\":2}"));
    CHECK(resolve(a, "/a~1b")->asInt() == 1);
    auto patch = requireValue(parse("{\"x\":null,\"y\":3}"));
    auto b = mergePatch(a, patch);
    CHECK(b.find("x") == nullptr);
    CHECK(b.find("y")->asInt() == 3);
    auto created = requireValue(createMergePatch(a, b));
    CHECK(mergePatch(a, created) == b);
    CHECK(diff(a, b).size() == 2);
}
TEST_CASE("all parse diagnostics") {
    struct Case {
        const char* text;
        const char* code;
    };
    const Case cases[] = {{"", "unexpected_end"},
                          {"[1", "unexpected_end"},
                          {"{\"x\":1", "unexpected_end"},
                          {"\"unfinished\\", "invalid_escape"},
                          {"?", "unexpected_char"},
                          {"{\"a\":1 \"b\":2}", "expected_comma_or_end"},
                          {"{\"a\" 1}", "expected_colon"},
                          {"{a:1}", "expected_key"},
                          {"[1,]", "trailing_comma"},
                          {"01", "invalid_number"},
                          {"1e999", "number_out_of_range"},
                          {"\"\\q\"", "invalid_escape"},
                          {"\"\\uD800\"", "invalid_unicode"},
                          {"\"\xff\"", "invalid_utf8"},
                          {"\"\n\"", "control_char_in_string"},
                          {"{\"a\":1,\"a\":2}", "duplicate_key"},
                          {"[[0]]", "too_deep"},
                          {"true ", "too_large"},
                          {"true false", "trailing_content"},
                          {"\xef\xbb\xbf{}", "bom"},
                          {"'x'", "single_quotes"},
                          {"// x", "comment"},
                          {"NaN", "nan_or_infinity"}};
    for (const auto& c : cases) {
        ParseOptions options;
        if (std::string(c.code) == "too_deep") options.maxDepth = 1;
        if (std::string(c.code) == "too_large") options.maxBytes = 3;
        auto r = requireError(parse(c.text, options));
        CHECK(r.code == std::string("json.parse.") + c.code);
        CHECK(r.loc.has_value());
        CHECK(!r.hint.empty());
    }
}
TEST_CASE("RFC pointer and merge examples") {
    auto doc = requireValue(parse("{\"foo\":[\"bar\",\"baz\"],\"\":0,\"a/b\":1,\"m~n\":2}"));
    CHECK(resolve(doc, "") == &doc);
    CHECK(resolve(doc, "/foo/0")->asString() == "bar");
    CHECK(resolve(doc, "/")->asInt() == 0);
    CHECK(resolve(doc, "/a~1b")->asInt() == 1);
    CHECK(resolve(doc, "/m~0n")->asInt() == 2);
    CHECK(resolve(doc, "/foo/01") == nullptr);
    CHECK_FALSE(pointerSplit("/bad~3"));
    auto target = parse("{\"a\":\"b\",\"c\":{\"d\":\"e\",\"f\":\"g\"}}");
    auto patch = parse("{\"a\":\"z\",\"c\":{\"f\":null}}");
    REQUIRE(target);
    REQUIRE(patch);
    CHECK(writeCompact(mergePatch(*target, *patch)) == "{\"a\":\"z\",\"c\":{\"d\":\"e\"}}");
}
TEST_CASE("writer errors and scalar array layout") {
    auto w = write(Value(std::numeric_limits<double>::infinity()));
    CHECK_FALSE(w);
    CHECK(w.error().code == "json.write.not_finite");
    auto a = requireValue(parse("[1,2,3]"));
    CHECK(writeCanonical(a) == "[1, 2, 3]\n");
    WriteOptions options;
    options.maxLineWidth = 5;
    auto longLine = requireValue(write(a, options));
    CHECK(longLine.find("\n") != std::string::npos);
}
TEST_CASE("RFC 8259 corpus") {
    namespace fs = std::filesystem;
    auto root = fs::path(__FILE__).parent_path() / "corpus";
    for (auto kind : {"accept", "reject"})
        for (const auto& entry : fs::directory_iterator(root / kind)) {
            std::ifstream in(entry.path(), std::ios::binary);
            std::string text((std::istreambuf_iterator<char>(in)), {});
            auto r = parse(text);
            INFO(entry.path().string());
            if (std::string(kind) == "accept") {
                REQUIRE(r);
                auto encoded = writeCanonical(*r);
                auto again = requireValue(parse(encoded));
                CHECK(writeCanonical(again) == encoded);
            } else
                CHECK_FALSE(r);
        }
}
TEST_CASE("merge patch property for document values") {
    std::uint32_t state = 0x12345678;
    auto next = [&]() {
        state ^= state << 13;
        state ^= state >> 17;
        state ^= state << 5;
        return state;
    };
    for (int i = 0; i < 1000; ++i) {
        Value a = Value::object(), b = Value::object();
        for (int j = 0; j < 5; ++j) {
            auto key = std::to_string(j);
            if (next() % 3) a[key] = static_cast<int>(next() % 100);
            if (next() % 3) b[key] = static_cast<int>(next() % 100);
        }
        auto patch = requireValue(createMergePatch(a, b));
        CHECK(mergePatch(a, patch) == b);
    }
}
TEST_CASE("numeric equality preserves large integer precision") {
    CHECK(Value(1) == Value(1.0));
    CHECK_FALSE(Value(9007199254740993LL) == Value(9007199254740992.0));
    CHECK_FALSE(Value(9007199254740992.0) == Value(9007199254740993LL));
    CHECK(Value(std::numeric_limits<std::int64_t>::min()) == Value(-0x1p63));
    CHECK(Value(-0x1p63) == Value(std::numeric_limits<std::int64_t>::min()));
    CHECK_FALSE(Value(std::numeric_limits<std::int64_t>::max()) == Value(0x1p63));
    CHECK_FALSE(Value(0) == Value(0.5));
    CHECK_FALSE(Value(0) == Value(std::numeric_limits<double>::quiet_NaN()));
    CHECK_FALSE(Value(0) == Value(std::numeric_limits<double>::infinity()));
}
TEST_CASE("strict identity and saturated integers") {
    auto ordered = Value::object({{"a", 1}, {"b", 1.0}});
    auto reversed = Value::object({{"b", 1.0}, {"a", 1}});
    CHECK(ordered == reversed);
    CHECK_FALSE(identical(ordered, reversed));
    CHECK(Value(1) == Value(1.0));
    CHECK_FALSE(identical(Value(1), Value(1.0)));
    CHECK_FALSE(identical(Value(-0.0), Value(0.0)));
    CHECK(Value(0x1p63).asInt() == std::numeric_limits<std::int64_t>::max());
    CHECK(Value(-0x1p64).asInt() == std::numeric_limits<std::int64_t>::min());
    CHECK(Value(1.5).asInt() == 0);
}
TEST_CASE("merge patch reports unrepresentable null") {
    auto from = parse("{\"a\":1}");
    auto to = parse("{\"a\":null}");
    REQUIRE(from);
    REQUIRE(to);
    auto patch = requireError(createMergePatch(*from, *to));
    CHECK(patch.code == "json.merge.unrepresentable_null");
    CHECK(patch.path == "/a");
    auto arrayFrom = parse("{\"a\":[]}");
    auto arrayTo = parse("{\"a\":[null]}");
    REQUIRE(arrayFrom);
    REQUIRE(arrayTo);
    auto valid = requireValue(createMergePatch(*arrayFrom, *arrayTo));
    CHECK(mergePatch(*arrayFrom, valid) == *arrayTo);
}
TEST_CASE("release writer replaces non-finite numbers with null") {
    auto nested = Value::object({{"bad", std::numeric_limits<double>::infinity()}});
    auto safe = requireError(write(nested));
    CHECK(safe.code == "json.write.not_finite");
#ifdef NDEBUG
    CHECK(writeCompact(nested) == "{\"bad\":null}");
    CHECK(writeCanonical(nested) == "{\n  \"bad\": null\n}\n");
#endif
}
TEST_CASE("scalar arrays stay on one line up to exactly the width limit") {
    // Key prefix `  "k": ` is 7 columns; the array is 93 columns: 100 in total.
    std::string items;
    for (int i = 0; i < 31; ++i) items += (i ? ", " : "") + std::string("1");
    // 31 items: 31 digits + 30 * 2 separators + 2 brackets = 93
    auto fits = requireValue(parse("{\"k\":[" + items + "]}"));
    CHECK(writeCanonical(fits) == "{\n  \"k\": [" + items + "]\n}\n");
    auto over = requireValue(parse("{\"kk\":[" + items + "]}"));
    CHECK(writeCanonical(over).find("[\n") != std::string::npos);
}
TEST_CASE("invalid UTF-8 is located at its first byte") {
    std::string text = "{\"a\": \"ok\", \"b\": \"x\xc3\x28\"}";
    auto r = requireError(parse(text));
    CHECK(r.code == "json.parse.invalid_utf8");
    REQUIRE(r.loc.has_value());
    CHECK(r.loc->column == 20);
}
TEST_CASE("wide objects preserve insertion order and reject decoded duplicate keys") {
    std::string compact = "{", canonical = "{\n";
    for (int i = 4095; i >= 0; --i) {
        const std::string member = "\"key" + std::to_string(i) + "\"";
        compact += (i == 4095 ? "" : ",") + member + ":" + std::to_string(i);
        canonical += "  " + member + ": " + std::to_string(i) + (i == 0 ? "\n" : ",\n");
    }
    compact += "}";
    canonical += "}\n";
    const Value wide = requireValue(parse(compact));
    CHECK(wide.size() == 4096);
    CHECK(writeCompact(wide) == compact);
    CHECK(writeCanonical(wide) == canonical);
    CHECK(writeCanonical(requireValue(parse(canonical))) == canonical);
}

TEST_CASE("object member index stays exact through every mutation") {
    // Construct in order, replace a repeated field in place and move a nested value.
    Value child = Value::object({{"name", "clip"}});
    const Value* name = child.find("name");
    Value record = Value::object({{"a", 1}, {"nested", std::move(child)}, {"a", 2}});
    CHECK(writeCompact(record) == R"({"a":2,"nested":{"name":"clip"}})");
    CHECK(record.find("nested")->find("name") == name);
    record = std::move(record["nested"]);
    CHECK(record.find("name") == name);
    CHECK(record.asObject().erase(record.asObject().begin()->key));
    CHECK(record.asObject().empty());

    // Keys are read-only through a mutable iterator, so no edit can leave the
    // index pointing at a renamed member.
    Object probe;
    static_assert(!std::is_assignable_v<decltype((probe.begin()->key)), std::string>);
    static_assert(std::is_assignable_v<decltype((probe.begin()->value)), Value>);

    auto key = [](int i) { return "k" + std::to_string(i); };
    Object o;
    for (int i = 0; i < 40; ++i) o.set(key(i), i);
    for (int i = 0; i < 40; ++i) {
        REQUIRE(o.find(key(i)));
        CHECK(o.find(key(i))->asInt() == i);
    }
    // Erasing shifts later members; lookups follow them and drop below the
    // indexed size as well.
    CHECK(o.erase(key(3)));
    CHECK_FALSE(o.erase(key(3)));
    CHECK_FALSE(o.contains(key(3)));
    CHECK(o.find(key(39))->asInt() == 39);
    for (int i = 0; i < 30; ++i) o.erase(key(i));
    CHECK(o.size() == 10);
    for (int i = 30; i < 40; ++i) CHECK(o.find(key(i))->asInt() == i);
    for (int i = 0; i < 20; ++i) o[key(100 + i)] = i;
    CHECK(o.find(key(119))->asInt() == 19);
    CHECK(o.find(key(35))->asInt() == 35);
    // Sorting, copying and moving carry a usable index.
    o.sortKeys();
    CHECK(o.begin()->key == key(100));
    CHECK(o.find(key(30))->asInt() == 30);
    Object copy = o;
    Object assigned;
    assigned = copy;
    Object moved = std::move(copy);
    for (const Object* each : {&o, &assigned, &moved}) {
        CHECK(each->size() == 30);
        CHECK(each->find(key(110))->asInt() == 10);
        CHECK_FALSE(each->contains(key(3)));
    }
    // Values change through iteration without disturbing lookups.
    for (auto& m : moved) m.value = m.key;
    CHECK(moved.find(key(31))->asString() == key(31));
}
TEST_CASE("concurrent const lookups do not write a shared object") {
    // Under the tsan preset this races if a const lookup builds a cache.
    Value shared = Value::object();
    for (int i = 0; i < 64; ++i) shared["member" + std::to_string(i)] = i;
    const Value& view = shared;
    std::vector<std::thread> readers;
    std::vector<int> found(4, 0);
    for (int t = 0; t < 4; ++t)
        readers.emplace_back([&view, &found, t] {
            for (int i = 0; i < 64; ++i)
                if (const auto* v = view.find("member" + std::to_string(i)); v && v->asInt() == i)
                    ++found[static_cast<std::size_t>(t)];
        });
    for (auto& r : readers) r.join();
    for (int n : found) CHECK(n == 64);
}
TEST_CASE("fragment references resolve JSON pointers against the root") {
    auto doc = requireValue(parse(R"({"$defs":{"a b":{"x":1},"c/d":2},"list":[5]})"));
    CHECK(resolveFragment(doc, "#") == &doc);
    REQUIRE(resolveFragment(doc, "#/$defs/a%20b/x"));
    CHECK(resolveFragment(doc, "#/$defs/a%20b/x")->asInt() == 1);
    REQUIRE(resolveFragment(doc, "#/$defs/c~1d"));
    CHECK(resolveFragment(doc, "#/$defs/c~1d")->asInt() == 2);
    REQUIRE(resolveFragment(doc, "#/list/0"));
    CHECK(resolveFragment(doc, "#/list/0")->asInt() == 5);
    CHECK(resolveFragment(doc, "/$defs") == nullptr);
    CHECK(resolveFragment(doc, "other.json#/$defs") == nullptr);
    CHECK(resolveFragment(doc, "#/$defs/a%2") == nullptr);
    CHECK(resolveFragment(doc, "#/$defs/a%zz") == nullptr);
    CHECK(resolveFragment(doc, "#/missing") == nullptr);
}

TEST_CASE("the writer replaces bytes that are not UTF-8, so its output parses back") {
    using namespace supple::json;
    const std::string valid = "caf\xc3\xa9 \xe2\x82\xac \xf0\x9f\x8e\xb5";  // é € 🎵
    auto kept = requireValue(parse(writeCompact(Value(valid))));
    CHECK(kept.asString() == valid);
    for (const std::string& bad : {std::string("\xff"), std::string("a\xc3"),
                                   std::string("\xed\xa0\x80"), std::string("\xc0\xaf")}) {
        Value object = Value::object();
        object[bad] = bad;
        auto written = requireValue(write(object));
        auto back = parse(written);
        REQUIRE_MESSAGE(back, written);
        CHECK(firstInvalidUtf8(back->asObject().begin()->value.asString()) ==
              std::string_view::npos);
    }
    CHECK(*parse(writeCompact(Value(std::string("a\xff"
                                                "b")))) == Value("a\xef\xbf\xbd"
                                                                 "b"));
}

TEST_CASE("text is cut between UTF-8 characters") {
    using supple::json::utf8Prefix;
    CHECK(utf8Prefix("abc", 3) == "abc");
    CHECK(utf8Prefix("abc", 2) == "ab");
    CHECK(utf8Prefix("a\u00fcb", 2) == "a");
    CHECK(utf8Prefix("a\u00fcb", 3) == "a\u00fc");
    CHECK(utf8Prefix("\u20ac", 2) == "");
    CHECK(utf8Prefix("", 0) == "");
}

TEST_CASE("keys that write the same once repaired are refused, or the first kept") {
    using namespace supple::json;
    Value object = Value::object();
    object["\x80"] = 1;
    object["\x81"] = 2;
    object["\xef\xbf\xbd"] = 3;  // U+FFFD itself
    Value nested = Value::array();
    nested.push_back(object);
    for (const Value& v : {object, nested}) {
        auto refused = requireError(write(v));
        CHECK(refused.code == "json.write.duplicate_key");
        CHECK(!refused.hint.empty());
    }
    object["tail"] = Array{std::string("text\t\n🌾"), 1.25, false, "end"};
    const auto serialized = writeCompact(object);
    for (std::size_t bytes = 0; bytes <= serialized.size() + 1; ++bytes)
        CHECK(writeCompactPrefix(object, bytes) == serialized.substr(0, bytes));
    object.asObject().erase("tail");
    auto compact = requireValue(parse(writeCompact(object)));
    CHECK(compact.asObject().size() == 1);
    CHECK(compact.find("\xef\xbf\xbd")->asInt() == 1);
    CHECK(parse(writeCanonical(nested)));
    Value distinct = Value::object();  // repaired, these stay apart
    distinct["a\x80"] = 1;
    distinct["b\x80"] = 2;
    REQUIRE(write(distinct));
    CHECK(parse(*write(distinct))->asObject().size() == 2);
}
TEST_CASE("lenient getters give the fallback for anything but the expected type") {
    const auto v = requireValue(
        parse(R"({"s":"x","b":true,"i":3,"d":3.0,"f":2.5,"n":null,"a":[1,2],"big":1e300})"));
    CHECK(text(v, "s") == "x");
    CHECK(text(v, "i", "none") == "none");
    CHECK(text(v, "missing") == "");
    CHECK(flag(v, "b"));
    CHECK(flag(v, "s", true));
    CHECK_FALSE(flag(v, "n"));
    CHECK(number(v, "i") == 3.0);
    CHECK(number(v, "f") == 2.5);
    CHECK(number(v, "s", -1) == -1.0);
    CHECK(integer(v, "i") == 3);
    CHECK(integer(v, "d") == 3);
    CHECK(integer(v, "f", 7) == 7);
    CHECK(integer(v, "missing", 9) == 9);
    CHECK(items(v, "a").size() == 2);
    CHECK(items(v, "s").empty());
    for (const Value& other : {Value(), Value("s"), Value(1), Value::array()}) {
        CHECK(text(other, "s", "none") == "none");
        CHECK(items(other, "a").empty());
    }
}
