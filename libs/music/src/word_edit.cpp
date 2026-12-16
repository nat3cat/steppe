// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio

#include "compiler.h"

namespace supple::music::detail {
namespace {
// Inputs, tempo, part, seed and knob overrides come from the same Context.
// Compare both the playable voices and their original signal paths. Lua can
// branch on a word to change any of these. Report text can legitimately tell
// us which word just played and the source hash will necessarily differ.
bool sameInstrumentsAndMix(const Plan& a, const Plan& b) {
    const auto& x = a.score;
    const auto& y = b.score;
    return !y.midi && y.curve.empty() && x.master == y.master && x.controls == y.controls &&
           x.instruments == y.instruments && x.keyboards == y.keyboards &&
           x.instrumentMaterial == y.instrumentMaterial && x.instrumentKeys == y.instrumentKeys &&
           x.instrumentWords == y.instrumentWords && a.instruments == b.instruments &&
           a.wiring->nodes == b.wiring->nodes && a.voices == b.voices && a.maps == b.maps &&
           a.eventVoice == b.eventVoice && a.unison == b.unison && a.noteOff == b.noteOff &&
           a.separateSend == b.separateSend && a.masterSet == b.masterSet &&
           a.echoTime == b.echoTime && a.echoFeedback == b.echoFeedback && a.echoWet == b.echoWet &&
           a.roomTime == b.roomTime && a.roomWet == b.roomWet;
}

void refuse(WordEdit& edit, std::string reason) {
    edit = {};
    edit.reason = std::move(reason);
}
}  // namespace

// A line and column can come from edited Lua fields, or even an unrelated
// literal that happened to match a computed phrase. Never offer this change
// without checking the performance that actually results.
void proposeWordEdit(Builder& b, const WordTrial& trial) {
    auto& score = b.plan.score;
    if (trial.event >= score.events.size()) return;  // tryWord reports the bad index
    const auto& e = score.events[trial.event];
    auto& edit = score.wordEdit.emplace();
    if (e.word == trial.word) return refuse(edit, "This note already plays that sound.");
    const auto token = b.attacks.find({e.line, e.column});
    if (token == b.attacks.end() || !e.column || e.line < 1 ||
        static_cast<std::size_t>(e.line) > b.lineStarts.size())
        return refuse(edit, "This note has no single spelling in the phrase. Edit it in the code.");
    const auto& attack = token->second;
    const auto at = b.lineStarts[e.line - 1] + static_cast<std::size_t>(e.column - 1);
    const auto suffix = attack.word.empty() ? std::string{} : "(" + attack.word + ")";
    if (at >= b.source.size() || attack.bytes > b.source.size() - at)
        return refuse(edit, "Couldn't locate this note in the phrase.");
    const auto text = b.source.substr(at, attack.bytes);
    if (text.size() <= suffix.size() || !text.ends_with(suffix) ||
        text.find_first_of("\r\n") != text.npos)
        return refuse(edit, "Couldn't locate this note in the phrase.");
    if (trial.word.empty() && suffix.empty())
        return refuse(edit, "The word comes from the performance. Change its default in the code.");

    edit.at = {e.line, e.column};
    edit.offset = at;
    edit.before = text;
    edit.after = text.substr(0, text.size() - suffix.size());
    if (!trial.word.empty()) edit.after += "(" + trial.word + ")";
}

// One more bounded compile, after the first VM closes. A failed proposal
// never takes away a successful audition. Cancellation stops the whole job.
Status checkWordEdit(Plan& plan, std::string_view source, const Context& context,
                     const std::function<bool()>& cancelled) {
    auto& score = plan.score;
    auto& edit = *score.wordEdit;
    const auto target = context.tryWord->event;
    const auto& heard = score.events[target];
    auto refuseEdit = [&](std::string reason) -> Status {
        refuse(edit, std::move(reason));
        return {};
    };
    std::string revised(source);
    revised.replace(edit.offset, edit.before.size(), edit.after);
    auto c = context;
    c.tryWord.reset();
    auto result = buildPlan(revised, c, cancelled);
    if (!result) {
        if (result.error().code == "job.cancelled") return std::move(result).error();
        return refuseEdit("This change would stop the score playing. " + result.error().message);
    }
    const auto& events = result->score.events;
    if (events.size() != score.events.size())
        return refuseEdit("This change would add or remove notes.");
    if (!sameInstrumentsAndMix(plan, *result))
        return refuseEdit("This change would also alter the instruments, effects or performance.");
    for (std::size_t i = 0; i < events.size(); ++i) {
        if (i % 128 == 0 && cancelled && cancelled())
            return Error("job.cancelled", "music compilation cancelled", {}, "retry when ready");
        const auto& played = score.events[i];
        const auto& written = events[i];
        // A longer word moves the spelling of later notes on this line.
        // No musical fields can change except the word and its own turns.
        auto expected = played;
        if (played.line == edit.at.line && played.column > edit.at.column)
            expected.column +=
                static_cast<int>(edit.after.size()) - static_cast<int>(edit.before.size());
        if (expected.column != written.column)
            return refuseEdit(
                written.column == 0
                    ? "This spelling would leave a note without a unique source location."
                    : "This change would move another note's source location.");
        if (i != target && expected == written) continue;
        if (played.instrument != heard.instrument)
            return refuseEdit(played.instrument.empty()
                                  ? "Another voice uses this note."
                                  : "This change would also affect " + played.instrument + ".");
        if (played.line != edit.at.line || played.column != edit.at.column ||
            written.column != edit.at.column)
            return refuseEdit("The code carries this word to a different note.");
        if (i != target && (played.word == heard.word || !replaceWord(score, expected, heard.word)))
            return refuseEdit("This word would also change another note's performance.");
        if (expected != written)
            return refuseEdit(i == target
                                  ? "The code would play this note differently from the audition."
                                  : "This word would also change another note's performance.");
        edit.events.push_back(i);
    }
    return {};
}
}  // namespace supple::music::detail
