// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// Trying a word on a strike offers the one token to rewrite. The offer has to keep its promise
// when recompiled, so each one here is applied and compared with the audition and the old score.
#include <algorithm>
#include <string>
#include <utility>
#include <vector>

#include "music/music_fixture.h"

namespace {
using namespace supple;
using namespace music_fixture;

const std::string kTone = R"lua(local lip,air=knob("Lip",.2,0,1),knob("Air",0,0,1)
local tone=(sine(pitch)*lip+triangle(pitch*2)*air)*adsr(0,0,1,.02)
local say={strike={},mm={Lip=.25},cry={Lip=.6},["été"]={Lip=.4}}
)lua";
const std::string kVoice = kTone + "local v=instrument('Pane',tone,{words=say})\n";
const std::string kPair = kVoice + "local w=instrument('Glass',tone*1,{words=say})\n";

std::string bars(const std::string& notation) {
    return kVoice + "play(v,phrase([[\n" + notation + "\n]]))";
}

std::string replaced(std::string text, const std::string& from, const std::string& to) {
    for (std::size_t at = 0; (at = text.find(from, at)) != text.npos; at += to.size())
        text.replace(at, from.size(), to);
    return text;
}

// Count for ourselves: CR, LF and either pair end one line, columns are bytes from 1.
std::size_t offsetOf(const std::string& text, std::int64_t line, std::int64_t column) {
    std::int64_t row = 1, col = 1;
    for (std::size_t i = 0; i < text.size(); ++i) {
        if (row == line && col == column) return i;
        ++col;
        if (text[i] != '\r' && text[i] != '\n') continue;
        if (i + 1 < text.size() && text[i + 1] != text[i] &&
            (text[i + 1] == '\r' || text[i + 1] == '\n'))
            ++i;
        ++row;
        col = 1;
    }
    return text.npos;
}

struct WordRig : Rig {
    double length = 4;

    Result<Value> send(const std::string& command, Value args) {
        return bus->execute({command, std::move(args), origin});
    }
    Value ask(const std::string& command, Value args) {
        return requireValue(send(command, std::move(args)));
    }
    Value from(const std::string& source) const {
        return Value::object({{"source", source}, {"length", length}});
    }
    Result<Value> listen(Value args) {
        args["preview"] = false;
        args["include_audio"] = false;
        return send("music.preview", std::move(args));
    }
    Value solo(Value args, int event) {
        args["event"] = event;
        return requireValue(listen(std::move(args)));
    }
    Value attempt(Value args, int event, const std::string& word) {
        args["word"] = word;
        auto heard = solo(std::move(args), event);
        CHECK((heard["solo"].find("word") ? heard["solo"]["word"].asString() : "") == word);
        REQUIRE(heard.find("word_edit"));
        return heard;
    }
    Value outline(Value args) {
        args["outline"] = true;
        args["include_source"] = true;
        return ask("music.check", std::move(args));
    }

    // Either outcome is allowed. A patch must do exactly what it says.
    Value honest(const std::string& source, int event, const std::string& word) {
        INFO(source << "\nevent " << event << " as '" << word << "'");
        auto edit = attempt(from(source), event, word)["word_edit"];
        if (edit.find("reason")) {
            CHECK_FALSE(edit["reason"].asString().empty());
            CHECK_FALSE(edit.find("patch"));
            CHECK_FALSE(edit.find("events"));
            return edit;
        }
        REQUIRE(edit.find("patch"));
        REQUIRE(edit["patch"].size() == 1);
        auto change = edit["patch"].at(0);
        const auto before = change["old"].asString(), after = change["new"].asString();
        const auto line = change["line"].asInt(), column = change["column"].asInt();
        const auto at = offsetOf(source, line, column);
        REQUIRE(at != source.npos);
        REQUIRE(source.substr(at, before.size()) == before);
        auto text = source;
        text.replace(at, before.size(), after);
        auto args = from(source);
        auto was = outline(args);
        args["patch"] = edit["patch"];
        auto now = outline(args);
        CHECK(now["source"] == text);
        for (const char* same : {"voice_costs", "node_samples", "instrument_words", "controls"}) {
            INFO(same);
            CHECK(now[same] == was[same]);
        }
        REQUIRE(now["outline"].size() == was["outline"].size());
        std::vector<int> changed;
        for (std::size_t i = 0; i < was["outline"].size(); ++i) {
            CAPTURE(i);
            auto a = was["outline"].at(i), b = now["outline"].at(i);
            // Tokens further along this line move with the length of the word.
            if (a.find("column") && a["line"] == line && a["column"].asInt() > column)
                a["column"] = a["column"].asInt() + static_cast<std::int64_t>(after.size()) -
                              static_cast<std::int64_t>(before.size());
            if (a == b) continue;
            changed.push_back(static_cast<int>(i + 1));
            CHECK((b.find("word") ? b["word"].asString() : "") == word);
            for (const char* own : {"word", "turn"}) {
                a.asObject().erase(own);
                b.asObject().erase(own);
            }
            CHECK(a == b);
        }
        CHECK(std::count(changed.begin(), changed.end(), event) == 1);
        CHECK(edit["events"] == Value(json::Array(changed.begin(), changed.end())));
        // Each copy sounds as it would if this word were tried there. Files are named by content.
        for (int n : changed) {
            CAPTURE(n);
            auto trial = attempt(from(source), n, word);
            auto written = solo(args, n);
            CHECK(written["solo"] == trial["solo"]);
            CHECK(written["path"] == trial["path"]);
            CHECK(trial["word_edit"] == edit);
        }
        return edit;
    }

    // In a marked source, @ stands on either side of the token to change.
    void offers(const std::string& marked, int event, const std::string& word,
                const std::string& token, const std::vector<int>& events) {
        const auto at = marked.find('@'), end = marked.find('@', at + 1);
        REQUIRE(end != marked.npos);
        const auto source = replaced(marked, "@", "");
        auto edit = honest(source, event, word);
        INFO(source << "\n" << json::writeCompact(edit));
        REQUIRE(edit.find("patch"));
        auto change = edit["patch"].at(0);
        CHECK(change["old"] == source.substr(at, end - at - 1));
        CHECK(change["new"] == token);
        CHECK(offsetOf(source, change["line"].asInt(), change["column"].asInt()) == at);
        CHECK(edit["events"] == Value(json::Array(events.begin(), events.end())));
    }
    void refuses(const std::string& source, int event, const std::string& word) {
        auto edit = honest(source, event, word);
        INFO(source << "\n" << json::writeCompact(edit));
        CHECK(edit.find("reason"));
    }
};

TEST_CASE("music word edit: replace, add or remove a word and keep the rest of the token") {
    WordRig r;
    r.offers(bars("1: @C4:q(strike)@ D4:q(mm) [C4 E4]:h(cry)"), 1, "mm", "C4:q(mm)", {1});
    r.offers(bars("1: C4:q @D4:q(mm)@ E4:h(cry)"), 2, "", "D4:q", {2});
    r.offers(bars("1: f C4:q @D4:q:90'>@ E4:h"), 2, "cry", "D4:q:90'>(cry)", {2});
    // The spaces inside a chord are the musician's. All its notes speak together.
    r.offers(bars("1: @[C4   E4 G4]:h:70>(mm)@ D4:h"), 2, "cry", "[C4   E4 G4]:h:70>(cry)",
             {1, 2, 3});
    r.offers(bars("1: r:h @{Am7}:h(mm)@"), 3, "", "{Am7}:h", {1, 2, 3, 4});
    r.offers(bars("1: @F#4:h~(mm)@ F#4:q r:q"), 1, "cry", "F#4:h~(cry)", {1});
    r.offers(bars("1: @C4:w&@ E4:w(mm)"), 1, "été", "C4:w&(été)", {1});
    // The wanted token is neither the first of its kind nor the only one on the line.
    r.offers(bars("1: C4:q(mm) C4:q(mm) @C4:q(mm)@ C4:q(mm) # C4:q(mm)"), 3, "cry", "C4:q(cry)",
             {3});
    r.offers(bars("voice a ch 1\n1: C4:w(mm)\nvoice b ch 1\n1: @C4:w(cry)@"), 2, "strike",
             "C4:w(strike)", {2});
    r.length = 8;
    r.offers(bars("1: r:h @F4:h~@ | F4:w"), 1, "mm", "F4:h~(mm)", {1});
}

TEST_CASE("music word edit: count every strike written by a copied bar or a loop") {
    WordRig r;
    r.length = 12;
    r.offers(bars("1: C4:h @D4:h(mm)@\n2-3 = 1"), 4, "cry", "D4:h(cry)", {2, 4, 6});
    r.offers(kVoice +
                 "local p=phrase([[1: C4:h @[D4 F4]:h(mm)@]])\n"
                 "for i=0,1 do play(v,p,{at=4*i,transpose=5*i,gain=.1+.1*i}) end",
             5, "", "[D4 F4]:h", {2, 3, 5, 6});
    r.offers(kVoice + "for i=1,3 do play(v,phrase('1: @C4:w@',i)) end", 2, "mm", "C4:w(mm)",
             {1, 2, 3});
    r.offers(kVoice + "for i,n in ipairs(phrase('1: C4:h(mm) @D4:h(mm)@')) do play(v,n) end", 2,
             "cry", "D4:h(cry)", {2});
    // A default or a separate turn stays where it is.
    r.offers(kVoice + "play(v,phrase('1: C4:h @D4:h@'),{word='mm',turn={Air=.1}})", 2, "cry",
             "D4:h(cry)", {2});
    // Two instruments can share the text if each plays its own part of it.
    r.offers(kPair +
                 "local p=phrase([[\nvoice lead\n1: C5:h @D5:h(mm)@\nvoice bass\n"
                 "1: D3:w(mm)\n]])\nplay(v,p,{voice='lead'}) play(w,p,{voice='bass'})",
             2, "cry", "D5:h(cry)", {2});
}

TEST_CASE("music word edit: addresses survive accents, long brackets and any line ending") {
    WordRig r;
    r.length = 8;
    const auto score = kVoice +
                       "-- D4:q(mm) près du lac\n\n"
                       "local title='湖 été' play(v,phrase([==[\n"
                       "1: C4:q(été) @D4:q(mm)@ D4:q(mm) r:q # D4:q(mm) é\n"
                       "2: D4:q(mm) r:*\n]==]))";
    const auto quoted = kVoice + "\nlocal title='湖 été' play(v,phrase('1: D4:h(mm) @D4:h(mm)@'))";
    for (const std::string newline : {"\n", "\r\n", "\r", "\n\r"}) {
        r.offers(replaced(score, "\n", newline), 2, "été", "D4:q(été)", {2});
        r.offers(replaced(score, "\n", newline), 2, "", "D4:q", {2});
        r.offers(replaced(quoted, "\n", newline), 2, "cry", "D4:h(cry)", {2});
    }
    auto check = r.outline(r.from(replaced(replaced(score, "@", ""), "\n", "\r\n")));
    const std::vector<std::pair<int, int>> places{{8, 4}, {8, 16}, {8, 25}, {9, 4}};
    REQUIRE(check["outline"].size() == places.size());
    for (std::size_t i = 0; i < places.size(); ++i) {
        auto strike = check["outline"].at(i);
        CHECK(strike["line"] == places[i].first);
        REQUIRE(strike.find("column"));
        CHECK(strike["column"] == places[i].second);
    }
}

TEST_CASE("music word edit: refuse when no written token decides the word") {
    WordRig r;
    r.length = 8;
    const auto refuse = [&](const std::string& body, int event, const std::string& word) {
        r.refuses(kVoice + body, event, word);
    };
    refuse("play(v,phrase('1: C4:w'..'(mm)'))", 1, "cry");
    // An unused literal happens to spell the generated text. Editing it does nothing.
    refuse("local draft='1: C4:w(mm)'\nplay(v,phrase('1: C4:w'..'(mm)'))", 1, "cry");
    refuse("play(v,phrase('1: C4:w(mm)'))\nplay(v,phrase('1: C4:w(mm)',2))", 2, "cry");
    refuse("play(v,0,60,1,{word='mm'})", 1, "cry");
    refuse("emit(v,0,1,{word='mm'})", 1, "");
    refuse("play(v,{beat=0,key=60,duration=1,word='mm'})", 1, "cry");
    refuse("local p=phrase('1: C4:h(mm) D4:h')\np[1].word='cry' play(v,p)", 1, "strike");
    refuse(
        "local p=phrase('1: C4:w(mm)')\nfor i=0,1 do if i==1 then p[1].word='cry' end\n"
        "play(v,p,{at=4*i}) end",
        2, "strike");
    // D4 borrows its word from C4: one token changes both, the other changes neither.
    for (int event : {1, 2})
        refuse("local p=phrase('1: C4:h(mm) D4:h')\np[2].word=p[1].word play(v,p)", event, "cry");
    // A handmade note can quote a real token's address without taking its word.
    refuse(
        "local p=phrase('1: C4:w(mm)')\nplay(v,{beat=0,key=60,duration=4,word='mm',"
        "line=p[1].line,word_column=p[1].word_column})",
        1, "cry");
    refuse("play(v,phrase('1: C4:h D4:h(cry)'),{word='mm'})", 2, "");
    // One row of steps is many hits and has no place for a word.
    refuse("play(v,phrase([[\nvoice kit grid q\n1: kick x.x.\n]]))", 1, "mm");
}

TEST_CASE("music word edit: refuse when the same text reaches beyond these strikes") {
    WordRig r;
    r.length = 8;
    const auto twins = [](const std::string& a, const std::string& b) {
        return bars("voice a ch 1\n1: C4:w" + a + "\nvoice b ch 1\n1: C4:w" + b);
    };
    r.refuses(twins("(mm)", "(cry)"), 1, "cry");
    r.refuses(twins("(mm)", "(cry)"), 2, "mm");
    r.refuses(twins("(mm)", ""), 1, "");
    r.refuses(twins("(mm)", "(mm)"), 1, "cry");  // and a collapsed pair would come apart
    const std::string both = "local p=phrase('1: C4:w(mm)')\nplay(v,p) play(w,p,{at=4})";
    r.refuses(kPair + both, 1, "cry");
    r.refuses(kVoice + "local w=instrument('Glass',tone*1,{words={mm={}}})\n" + both, 1, "cry");
    // The second pass already turns this knob, so only the first could say the word.
    const auto clash = kVoice +
                       "local p=phrase('1: C4:w(strike)')\n"
                       "play(v,p) play(v,p,{at=4,turn={Lip=.1}})";
    r.refuses(clash, 1, "mm");
    auto args = r.from(clash);
    args["event"] = 2;
    args["word"] = "mm";
    CHECK(requireError(r.listen(args)).code == "music.turn");
}

TEST_CASE("music word edit: refuse when the program reads the word to decide something else") {
    WordRig r;
    r.length = 8;
    const std::string notes = "local p=phrase('1: C4:h(mm) D4:h(mm)')\nlocal mm=p[1].word=='mm'\n";
    for (const std::string body :
         {"for _,n in ipairs(p) do play(v,n,{gain=n.word=='mm' and .1 or .3}) end",
          "play(v,p[1]) play(v,p[2],{pan=mm and -.5 or .5})",
          "play(v,p) if mm then play(v,4,72,1) end", "play(v,p) if not mm then play(v,4,72,1) end",
          "play(v,p,{at=mm and 0 or 1})", "play(v,p[mm and 1 or 2]) play(v,p[mm and 2 or 1])",
          "play(v,p) assert(mm)",
          // These leave the dry note alone and change only the arrangement around it.
          "play(v,p) if mm then room(1,.3) end", "play(v,p) echo(.2,.3,mm and .2 or .4)",
          "play(v,p) master(mm and .5 or .8)"})
        r.refuses(kVoice + notes + body, 1, "cry");
    const std::string finish = "local v=instrument('Pane',tone,{words=say})\nplay(v,p)";
    for (const std::string body :
         {"tone=tone*(mm and 1 or .5)\n", "tone=mm and tone or lowpass(tone,900)\n",
          "say.mm={Lip=mm and .25 or .5}\n"})
        r.refuses(kTone + notes + body + finish, 1, "cry");
    r.refuses(notes + replaced(kTone, "\"Lip\",.2", "\"Lip\",mm and .2 or .3") + finish, 1, "cry");
}

TEST_CASE("music word edit: awkward layouts and swapped addresses never edit another note") {
    WordRig r;
    r.length = 8;
    r.refuses(kVoice +
                  "local p=phrase('1: C4:h(mm) D4:h(mm)')\n"
                  "if p[1].word=='cry' then p[2].column=nil end play(v,p)",
              1, "cry");
    r.refuses(kVoice + "play(v,phrase('1: C4:w(mm)')) play(v,phrase('1: C4:w(mm)\\z'),{at=4})", 1,
              "cry");
    // A chord can run across lines, which is hard to count past. The next D4 looks the same.
    for (const std::string newline : {"\n", "\r\n"})
        for (int event = 1; event <= 5; ++event)
            r.honest(replaced(bars("1: [C4\nE4]:h(mm) D4:h\n2: D4:h C4:h"), "\n", newline), event,
                     "cry");
    for (int event : {1, 2})
        r.honest(kVoice +
                     "local p=phrase('1: C4:h(mm) D4:h(mm)')\n"
                     "p[1].word_column,p[2].word_column=p[2].word_column,p[1].word_column\n"
                     "play(v,p)",
                 event, "cry");
}

TEST_CASE("music word edit: an offer changes nothing until the musician writes it") {
    WordRig r;
    auto place = r.from(bars("1: C4:h(strike) D4:h(mm)\n2 = 1"));
    place["length"] = 8;
    place["new_track"] = true;
    const auto item = r.ask("music.write", place)["item"];
    const auto ref = Value::object({{"item", item}});
    const auto version = r.app->head().version;
    const auto saved = r.ask("music.get", ref);
    auto trial = r.attempt(ref, 4, "cry");
    REQUIRE(trial["word_edit"].find("patch"));
    CHECK(trial["word_edit"]["events"] == Value(json::Array{2, 4}));
    auto change = ref;
    change["patch"] = trial["word_edit"]["patch"];
    CHECK(r.outline(change)["outline"].at(3).find("word")->asString() == "cry");
    CHECK(r.solo(change, 4)["path"] == trial["path"]);
    // Only a word tried on a strike makes an offer.
    CHECK_FALSE(r.solo(ref, 4).find("word_edit"));
    CHECK_FALSE(requireValue(r.listen(ref)).find("word_edit"));
    CHECK_FALSE(r.outline(ref).find("word_edit"));
    auto key = Value::object({{"item", item}, {"key", 60}, {"word", "cry"}});
    CHECK_FALSE(requireValue(r.listen(key)).find("word_edit"));
    // An impossible word is still an error rather than a refused edit.
    auto bad = Value::object({{"item", item}, {"event", 4}, {"word", "gone"}});
    auto error = requireError(r.listen(bad));
    CHECK(error.code == "music.word");
    CHECK(error.path == "/args/word");
    bad = r.from(kVoice + "play(v,phrase('1: C4:w'),{turn={Lip=.1}})");
    bad["event"] = 1;
    bad["word"] = "mm";
    error = requireError(r.listen(bad));
    CHECK(error.code == "music.turn");
    CHECK(error.path == "/args/word");
    CHECK(r.app->head().version == version);
    CHECK(r.ask("music.get", ref) == saved);
    r.ask("music.write", change);
    CHECK(r.app->head().version == version + 1);
    CHECK(r.solo(ref, 4)["path"] == trial["path"]);
}
}  // namespace
