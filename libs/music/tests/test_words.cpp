// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include <supple/music/music.h>

#include <doctest/doctest.h>
#include <supple/test/result.h>
#include <algorithm>
#include <string>
#include <utility>
#include <vector>

using namespace supple;
namespace {

struct Stage {
    time::TimeMap map;
    music::Context context{map, {}, 48000, 0, 4, 1, {}};

    music::Program score(const std::string& source) const {
        return requireValue(music::compile(source, context));
    }
    // Every refusal says where it is and what to do about it.
    Error fault(const std::string& source) const {
        CAPTURE(source);
        auto error = requireError(music::compile(source, context));
        INFO(error.toString());
        CHECK(error.path == "/source");
        CHECK_FALSE(error.hint.empty());
        CHECK(error.loc.has_value());
        return error;
    }
};

// Throat is control 0, Vowel 1, Fog 2. Idle and Rate never reach the sound.
const std::string sound = R"lua(
local throat,vowel,fog=knob('Throat',.25,0,2),knob('Vowel',0,0,1),knob('Fog',.1,0,1)
local idle,rate=knob('Idle',0,0,1),control('Rate',.5,0,1)
local tone=(sine(pitch*(1+throat*.1))+triangle(pitch*2)*vowel+noise()*fog)*adsr(.002,0,1,.03)
)lua";

std::string pane(const std::string& words) {
    return sound + "local v=instrument('Pane',tone,{words=" + words + "})\n";
}
const std::string voice =
    pane("{ping={},oh={Throat=1},ah={Throat=1,Vowel=1},frost={Throat=.45,Fog=.2}}");

using Words = std::vector<std::string>;

Words wordsOf(const music::Program& p) {
    Words result;
    for (const auto& event : p.score().events) result.push_back(event.word);
    return result;
}

void checkTurn(const music::Event& event, std::size_t control, double base, double amount) {
    CAPTURE(control);
    REQUIRE(event.turn(control));
    CHECK(event.turn(control)->base == base);
    CHECK(event.turn(control)->amount == amount);
    CHECK(event.turn(control)->value == base + amount);
    CHECK_FALSE(event.turn(control)->clamped);
}

bool mentions(const Error& error, const std::string& text) {
    return error.message.find(text) != std::string::npos ||
           error.hint.find(text) != std::string::npos;
}

std::string unmarked(std::string text) {
    for (auto open = text.find('('); open != text.npos; open = text.find('(', open))
        text.erase(open, text.find(')', open) - open + 1);
    return text;
}

TEST_CASE("music words: a sung line, a struck key and an unpitched hit say their words") {
    Stage s;
    const auto p = s.score(voice + R"lua(
play(v,phrase([[1: mf C#5:q.(ping) E5:e(oh) F#5:q(ah) r:q]]),{gain=.2})
play(v,3,60,.5,{word='ah',gain=.1})
emit(v,3.5,.25,{word='frost'})
play(v,3.75,62,.25)
)lua");
    CHECK(wordsOf(p) == Words{"ping", "oh", "ah", "ah", "frost", ""});
    const auto& e = p.score().events;
    CHECK(e[0].pitch == 73);
    CHECK(e[0].duration == 1.5);
    CHECK(e[0].turns.empty());  // an empty word is still a word
    CHECK(e[1].beat == 1.5);
    CHECK(e[1].turns.size() == 1);
    CHECK(e[2].turns.size() == 2);
    checkTurn(e[2], 0, .25, 1);
    checkTurn(e[2], 1, 0, 1);
    CHECK(e[3].turns.size() == 2);
    CHECK(e[4].turns.size() == 2);
    checkTurn(e[4], 0, .25, .45);
    checkTurn(e[4], 2, .1, .2);
    CHECK(e[5].turns.empty());
}

TEST_CASE("music words: borrow another word for one noisy unison at its exact touch") {
    Stage s;
    const auto line = [](const std::string& name) {
        return voice +
               "play(v,.125,61.23,.62,{gain=.18,velocity=.8,word='ping'})\n"
               "play(v,.125,61.23,.37,{gain=.15,velocity=.37,pan=-.3,turn={Fog=.12}" +
               (name.empty() ? "" : ",word='" + name + "'") + "})";
    };
    const auto original = s.score(line("ah"));
    for (const std::string word : {"oh", "ping", "", "ah"}) {
        CAPTURE(word);
        const auto written = s.score(line(word));
        Stage trial;
        trial.context.tryWord = music::WordTrial{1, word};
        const auto heard = trial.score(line("ah"));
        const auto& e = heard.score().events.at(1);
        CHECK(e.word == word);
        CHECK(e.velocity == .37);
        CHECK(e.duration == .37);
        CHECK(e.pan == -.3);
        CHECK(e.cents == doctest::Approx(23.));
        REQUIRE(e.turn(2));
        CHECK(e.turn(2)->amount == .12);
        CHECK(requireValue(music::renderEvent(heard, 0)).channels ==
              requireValue(music::renderEvent(original, 0)).channels);
        CHECK(requireValue(music::renderEvent(heard, 1)).channels ==
              requireValue(music::renderEvent(written, 1)).channels);
    }
    s.context.tryWord = music::WordTrial{1, "frost"};
    auto overlap = requireError(music::compile(line("ah"), s.context));
    CHECK(overlap.code == "music.turn");
    CHECK(overlap.path == "/word");
    CHECK(mentions(overlap, "Fog"));
}

TEST_CASE("music words: plain is an ordinary strike, with or without a vocabulary") {
    Stage s;
    for (const auto& source : {std::string("note(0,60,1)"), std::string("play(sine(pitch),0,60,1)"),
                               voice + "play(v,phrase('1: G4:w'))"}) {
        const auto base = s.score(source);
        Stage trial;
        trial.context.tryWord = music::WordTrial{0, "", true};
        const auto plain = trial.score(source);
        CHECK(plain.score().events == base.score().events);
        CHECK_FALSE(base.score().wordEdit);
        REQUIRE(plain.score().wordEdit);
        CHECK_FALSE(plain.score().wordEdit->reason.empty());
    }
}

TEST_CASE("music words: prove a change beyond the outline at the full note limit") {
    Stage s;
    s.context.length = 512;
    s.context.sampleRate = 8000;
    s.context.inspectOnly = true;
    // 16 keys, eight chords per bar. All the origins and words have to fit
    // in the normal Lua allocation and notation work budgets in both runs.
    const std::string chord = "[C3 D3 E3 F3 G3 A3 B3 C4 D4 E4 F4 G4 A4 B4 C5 D5]:e(oh)";
    auto source = voice + "play(v,phrase([[\n1:";
    for (int i = 0; i < 8; ++i) source += " " + chord;
    source += "\n2-128 = 1\n]]))";
    s.context.tryWord = music::WordTrial{16383, "ah", true};
    const auto p = s.score(source);
    REQUIRE(p.score().events.size() == 16384);
    REQUIRE(p.score().wordEdit);
    const auto& change = *p.score().wordEdit;
    INFO(change.reason);
    REQUIRE(change.reason.empty());
    REQUIRE(change.events.size() == 2048);
    CHECK(change.events.front() == 112);
    CHECK(change.events.back() == 16383);
    CHECK(change.before == chord);
    CHECK(change.after == chord.substr(0, chord.size() - 4) + "(ah)");
    CHECK(change.offset == source.rfind(chord));
}

TEST_CASE("music words: checking the change can be cancelled and cannot exceed the source limit") {
    Stage s;
    auto source = voice + "play(v,phrase('1: D4:w'))\n--";
    s.context.tryWord = music::WordTrial{0, "oh", false};
    int checks = 0;
    auto first = requireValue(music::compile(source, s.context, [&] {
        ++checks;
        return false;
    }));
    CHECK_FALSE(first.score().wordEdit);
    s.context.tryWord->suggestEdit = true;
    int budget = checks;
    auto error = requireError(music::compile(source, s.context, [&] { return --budget < 0; }));
    CHECK(error.code == "job.cancelled");
    source.resize(65536, ' ');
    const auto p = s.score(source);
    REQUIRE(p.score().wordEdit);
    CHECK_FALSE(p.score().wordEdit->reason.empty());
    CHECK(p.score().events[0].word == "oh");
}

TEST_CASE("music words: chords and repeated bars match written turns to the last bit") {
    Stage s;
    s.context.length = 16;
    const std::string text = R"(
1: f [C4 E4 G4]:q(ah) C5:e(ping) D5:e r:q A3:q:70>(frost)
2: {Am7}:h(oh) G4:q~(ah) G4:q
3-4 = 1-2
)";
    const auto spoken = voice + "play(v,phrase([[" + text + "]]),{gain=.2})";
    const auto turned =
        sound + "local v=instrument('Pane',tone)\nlocal p=phrase([[" + unmarked(text) + R"lua(]])
local t={ping={},oh={Throat=1},ah={Throat=1,Vowel=1},frost={Throat=.45,Fog=.2}}
local said={'ah','ah','ah','ping','none','frost','oh','oh','oh','oh','ah'}
assert(#p==2*#said)
for i,n in ipairs(p) do play(v,n,{gain=.2,turn=t[said[(i-1)%#said+1]]}) end
)lua";
    const Words bars{"ah", "ah", "ah", "ping", "", "frost", "oh", "oh", "oh", "oh", "ah"};
    // The second pass moves a knob under the words. They add to its new stop.
    for (const double base : {.25, .5}) {
        CAPTURE(base);
        s.context.controls["Throat"] = base;
        const auto p = s.score(spoken), ref = s.score(turned);
        const auto &a = p.score().events, &b = ref.score().events;
        REQUIRE(a.size() == 2 * bars.size());
        REQUIRE(b.size() == a.size());
        for (std::size_t i = 0; i < a.size(); ++i) {
            CAPTURE(i);
            CHECK(a[i].word == bars[i % bars.size()]);
            CHECK(b[i].word.empty());
            CHECK(a[i].pitch == b[i].pitch);
            CHECK(a[i].start == b[i].start);
            CHECK(a[i].end == b[i].end);
            CHECK(a[i].gain == b[i].gain);
            REQUIRE(a[i].turns.size() == b[i].turns.size());
            for (std::size_t j = 0; j < a[i].turns.size(); ++j) {
                CHECK(a[i].turns[j].control == b[i].turns[j].control);
                CHECK(a[i].turns[j].value == b[i].turns[j].value);
            }
        }
        checkTurn(a[0], 0, base, 1);
        CHECK(a[10].duration == 2);  // one tied attack, one word
        const auto heard = requireValue(music::render(p)).channels;
        CHECK(heard == requireValue(music::render(ref)).channels);
        const auto plain = s.score(voice + "play(v,phrase([[" + unmarked(text) + "]]),{gain=.2})");
        CHECK(heard != requireValue(music::render(plain)).channels);
    }
}

TEST_CASE("music words: the note table shows each word and lets a loop rewrite it") {
    Stage s;
    const auto p = s.score(voice + R"lua(
local p=phrase([[1: C4:e:90>(ah) D4:e'(oh) E4:q~(frost) E4:e F4:e [G4 B4]:q&(ping) r:q]])
local said={'ah','oh','frost',nil,'ping','ping'}
assert(#p==6)
for i=1,6 do assert(p[i].word==said[i]) end
assert(p[3].duration==1.5)
p[1].word='oh'
p[2].word=nil
p[4].word='ah'
play(v,p)
)lua");
    CHECK(wordsOf(p) == Words{"oh", "", "frost", "ah", "ping", "ping"});
    CHECK(p.score().events[0].turns.size() == 1);
    CHECK(p.score().events[1].turns.empty());
}

TEST_CASE("music words: a word for the list fills only the unmarked notes") {
    Stage s;
    const std::string line = "local p=phrase('1: C4:q(oh) D4:q E4:q(ping) F4:q')\n";
    CHECK(wordsOf(s.score(voice + line + "play(v,p,{word='ah'})")) ==
          Words{"oh", "ah", "ping", "ah"});
    const auto p = s.score(voice + line + "play(v,p[1],{word='ah'}) play(v,p[2],{word='ah'})");
    CHECK(wordsOf(p) == Words{"oh", "ah"});
    CHECK(p.score().events[0].turns.size() == 1);
}

TEST_CASE("music words: unisons merge only when they say the same word") {
    Stage s;
    const auto said = [&](const std::string& a, const std::string& b) {
        auto words = wordsOf(s.score(voice + "play(v,phrase([[\nvoice a ch 1\n1: C4:w" + a +
                                     "\nvoice b ch 1\n1: C4:w" + b + "\n]]))"));
        std::sort(words.begin(), words.end());
        return words;
    };
    CHECK(said("(oh)", "(oh)") == Words{"oh"});
    CHECK(said("(oh)", "(ah)") == Words{"ah", "oh"});
    CHECK(said("", "(ping)") == Words{"", "ping"});
}

TEST_CASE("music words: an additional turn joins a word but never doubles one of its knobs") {
    Stage s;
    const auto p = s.score(voice + R"lua(
play(v,0,60,1,{word='oh',turn={Fog=.3}})
play(v,phrase([[1: r:h C4:q(ah) D4:q]]),{turn={Fog=.2}})
)lua");
    const auto& e = p.score().events;
    REQUIRE(e.size() == 3);
    REQUIRE(e[0].turns.size() == 2);
    CHECK(e[0].turns[0].control == 0);  // declaration order, whichever table it came from
    CHECK(e[0].turns[1].control == 2);
    CHECK(e[1].turns.size() == 3);
    checkTurn(e[1], 2, .1, .2);
    CHECK(e[2].turns.size() == 1);

    const auto direct = s.fault(voice + "play(v,0,60,1,{word='ah',turn={Vowel=.1}})");
    CHECK(direct.code == "music.turn");
    CHECK(mentions(direct, "Vowel"));
    CHECK(s.fault(voice + "emit(v,0,1,{word='oh',turn={Throat=-.1}})").code == "music.turn");
    // Only the second written note has the knob already in use.
    CHECK(s.fault(voice + "play(v,phrase('1: C4:h(oh) D4:h(ah)'),{turn={Vowel=.1}})").code ==
          "music.turn");

    const auto nine = [](int extra) {
        return "local x,word,turn=sine(pitch),{},{}\nfor i=1,9 do local k='k'..i\n"
               "x=x*knob(k,1,0,2) if i<7 then word[k]=.1 elseif i<7+" +
               std::to_string(extra) +
               " then turn[k]=.1 end end\n"
               "local v=instrument('Nine',x,{words={six=word}})\n"
               "play(v,0,60,1,{word='six',turn=turn})";
    };
    CHECK(s.score(nine(2)).score().events[0].turns.size() == 8);
    CHECK(s.fault(nine(3)).code == "music.turn");
}

TEST_CASE("music words: each word is checked and kept where the instrument declares it") {
    Stage s;
    // None of these words is ever played.
    for (const std::string turn : {"1", "'Throat'", "{1}", "{Deep=1}", "{throat=1}", "{Idle=.5}",
                                   "{Rate=.5}", "{Throat='1'}", "{Throat=1/0}", "{Throat=0/0}"}) {
        const auto error = s.fault(pane("{ok={},bad=" + turn + "}") + "play(v,0,60,1)");
        CHECK(error.code == "music.turn");
        REQUIRE(error.loc);
        CHECK(error.loc->line == 5);
    }
    // A later edit to the tables cannot change a declared word.
    const auto p = s.score(sound + R"lua(
local oh={Throat=1}
local words={oh=oh}
local v=instrument('Pane',tone,{words=words})
oh.Throat=.5
words.oh=nil
play(v,0,60,1,{word='oh'})
)lua");
    checkTurn(p.score().events.at(0), 0, .25, 1);
    const auto high = s.score(pane("{top={Throat=9}}") + "play(v,0,60,1,{word='top'})");
    REQUIRE(high.score().events[0].turn(0));
    CHECK(high.score().events[0].turn(0)->value == 2);
    CHECK(high.score().events[0].turn(0)->clamped);
}

TEST_CASE("music words: names are case-sensitive, readable in notation and bounded") {
    Stage s;
    const std::string a32(32, 'a');
    std::string accents;
    for (int i = 0; i < 16; ++i) accents += "\xc3\xa9";
    for (const auto& name : Words{"a", "Ah", "oh-2", "a_b", "\xc3\xa9t\xc3\xa9", a32, accents}) {
        CAPTURE(name);
        const auto p =
            s.score(pane("{['" + name + "']={Throat=1},AH={}}") + "play(v,phrase('1: C4:h(" + name +
                    ") r:h'))\n" + "play(v,2,60,1,{word='" + name + "'})");
        CHECK(wordsOf(p) == Words{name, name});
    }
    for (const auto& key : Words{"''", "'1a'", "'-a'", "'_a'", "'a b'", "'a.b'", "'a(b'", "'a\\0b'",
                                 "'\\255'", "1", "true", "'" + a32 + "a'", "'" + accents + "a'"}) {
        s.fault(pane("{[" + key + "]={Throat=1}}") + "play(v,0,60,1)");
        CHECK(s.fault(voice + "play(v,0,60,1,{word=" + key + "})").code == "music.word");
    }
    const auto many = [](int n) {
        return sound + "local w={} for i=1," + std::to_string(n) +
               " do w['w'..i]={Throat=i/100} end\n"
               "local v=instrument('Pane',tone,{words=w}) play(v,0,60,1,{word='w32'})";
    };
    CHECK(s.score(many(32)).score().events[0].word == "w32");
    s.fault(many(33));
}

TEST_CASE("music words: an unknown word points into its notation and offers the real ones") {
    Stage s;
    const auto source = voice + "local p=phrase([[\n1: C4:h(oh) D4:h\n2: E4:q'(ping) " +
                        "[F4 A4]:q>(Oh) r:h\n]])\nplay(v,p)";
    s.context.length = 8;
    const auto error = s.fault(source);
    CHECK(error.code == "music.word");
    REQUIRE(error.loc);
    CHECK(error.loc->line == 8);
    CHECK(error.loc->column == 27);
    for (const char* name : {"Oh", "ping", "oh", "ah", "frost"}) CHECK(mentions(error, name));

    const auto direct = s.fault(voice + "\nemit(v,0,1,{word='moo'})");
    CHECK(direct.code == "music.word");
    REQUIRE(direct.loc);
    CHECK(direct.loc->line == 7);
    CHECK(mentions(direct, "frost"));
    CHECK(s.fault(voice + "play(v,phrase('1: C4:w'),{word='moo'})").code == "music.word");
    CHECK(s.fault(voice + "play(v,phrase('1: C4:w(oh)'),{word='moo'})").code == "music.word");
    const auto edited =
        s.fault(voice + "local p=phrase([[\n1: C4:h D4:h\n]])\np[2].word='moo'\nplay(v,p)");
    CHECK(edited.code == "music.word");
    REQUIRE(edited.loc);
    CHECK(edited.loc->line == 7);
    s.fault(voice + "local p=phrase('1: C4:w') p[1].word=7 play(v,p)");
    // A voice with no vocabulary, named or not, cannot guess one.
    CHECK(s.fault("play(sine(pitch),0,60,1,{word='ah'})").code == "music.word");
    CHECK(s.fault("play(instrument('Mute',sine(pitch)),phrase('1: C4:w(ah)'))").code ==
          "music.word");
}

TEST_CASE("music words: the fault finds a field in an inline table, or the call that used one") {
    Stage s;
    const auto error = s.fault(pane(R"lua({
        -- huh={Throat=.4}, hush={Fog=.2}
        bright={Throat=.1},
        hush={Fog=true},
        joy={Vowel="wrong"}
    })lua"));
    CHECK(error.code == "music.turn");
    CHECK(error.message.find("Pane word 'hush'") != std::string::npos);
    REQUIRE(error.loc);
    CHECK(error.loc->line == 8);
    CHECK(error.loc->column == 9);
    const auto elsewhere = s.fault(sound +
                                   "local bad={hush={Low=.1}}\n"
                                   "local v=instrument('Pane',tone,{words=bad})\n"
                                   "local w=instrument('Other',tone*1,{words={hush={}}})");
    CHECK(mentions(elsewhere, "hush"));
    CHECK(mentions(elsewhere, "Low"));
    REQUIRE(elsewhere.loc);
    CHECK(elsewhere.loc->line == 6);
    CHECK(elsewhere.loc->column == 1);
    const auto first = s.fault(pane("{['so soft']={},['too quiet']={}}"));
    const auto next = s.fault(pane("{['too quiet']={},['so soft']={}}"));
    CHECK(first.message == next.message);
    CHECK(mentions(first, "so soft"));
    CHECK(mentions(s.fault(pane("{['bad\\255\\0']={}}")), "bad\\xff\\x00"));
    CHECK(s.fault(pane("{['" + std::string(1000, 'w') + "']={}}")).message.size() < 140);
    const auto same = s.fault(voice + "instrument('Echo',tone,{words={oh={Fog=.1}}})");
    CHECK(same.code == "music.instrument");
    CHECK(mentions(same, "Pane"));
    CHECK(mentions(same, "Echo"));
    const auto separate = s.score(voice +
                                  "local echo=instrument('Echo',tone*1,{words={oh={Fog=.1}}})\n"
                                  "play(echo,0,60,1,{word='oh'})");
    REQUIRE(separate.score().events[0].turn(2));
    CHECK(separate.score().events[0].turn(2)->amount == .1);
}

TEST_CASE("music words: bad placement gives the example at the opening parenthesis") {
    Stage s;
    for (const std::string bar : {"C4:w (oh)", "C4(oh):w", "C4 (oh):w", "[C4(oh) E4(ah)]:w"}) {
        const auto error = s.fault(voice + "play(v,phrase([[\n1: " + bar + "\n]]))");
        CHECK(mentions(error, "C4:q(oh)"));
        REQUIRE(error.loc);
        CHECK(error.loc->line == 7);
        CHECK(error.loc->column == 4 + static_cast<int>(bar.find('(')));
    }
}

TEST_CASE("music words: one finished word belongs to one attack") {
    Stage s;
    for (const std::string bar :
         {"C4:h~ C4:h(ah)", "C4:h~(ah) C4:h(ah)", "C4:h r:h(ah)", "C4:h r:*(ah)", "C4:w(ah)(oh)",
          "C4:w()", "C4:w(ah", "C4:w ah)", "C4:w(1a)", "C4:w(a.b)", "C4:w(ah)x"}) {
        const auto error = s.fault(voice + "play(v,phrase([[\n1: " + bar + "\n]]))");
        REQUIRE(error.loc);
        CHECK(error.loc->line == 7);
    }
}

TEST_CASE("music words: plain MIDI notes refuse a word only in the chosen voice") {
    Stage s;
    const std::string pair =
        "local p=phrase([[\nvoice lead\n1: C5:w(ah)\nvoice bass\n1: C3:w\n]])\n";
    CHECK(s.fault(pair + "note(p)").code == "music.word");
    CHECK(s.fault(pair + "note(p,{voice='lead'})").code == "music.word");
    const auto p = s.score(pair + "note(p,{voice='bass'})");
    CHECK(wordsOf(p) == Words{""});
    CHECK(p.score().events[0].pitch == 48);
}

TEST_CASE("music words: table order and emptied tables change neither the fault nor the cost") {
    Stage s;
    const std::vector<std::pair<std::string, std::string>> orders{
        {"{zed={Nope=1},alpha={Missing=1},mid={}}", "{mid={},alpha={Missing=1},zed={Nope=1}}"},
        {"{['1x']={},['2x']={},ok={Nope=1}}", "{ok={Nope=1},['2x']={},['1x']={}}"}};
    for (const auto& [first, second] : orders) {
        const auto expected = s.fault(pane(first));
        for (int i = 0; i < 10; ++i) {
            const auto error = s.fault(pane(i % 2 ? first : second));
            CHECK(error.code == expected.code);
            CHECK(error.message == expected.message);
        }
    }
    const std::string holes = sound + R"lua(
local x={Throat=.5}
for i=1,200000 do x[i]=1 end
for i=1,200000 do x[i]=nil end
)lua";
    // A word is read once, when declared, however often it is then played.
    const auto p = s.score(holes +
                           "local v=instrument('Pane',tone,{words={oh=x}})\n"
                           "for i=1,1000 do play(v,0,60,.01,{word='oh'}) end");
    CHECK(p.score().events.size() == 1000);
    const auto dense = requireError(music::compile(holes + R"lua(
local w={} for i=1,32 do w['w'..i]=x end
instrument('Pane',tone,{words=w})
)lua",
                                                   s.context));
    CHECK(dense.code == "music.limit");
    CHECK(dense.message.find("table slots") != std::string::npos);
}

}  // namespace
