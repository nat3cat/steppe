// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// The inspector's page for one item, or for what several items share: each
// field one item.set, and for one the heard take's own.
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <utility>

#include "arrange/take_follow.h"
#include "arrange/typed_values.h"
#include "panels/inspector_page.h"
#include "rack/mod_source.h"
#include "supple/model/active_take.h"
#include "supple/model/context.h"
#include "supple/model/follow.h"
#include "supple/model/note_gain.h"
#include "supple/ui/list.h"
#include "supple/ui/scroll_view.h"
#include "supple/views/comp_view.h"
#include "supple/views/lanes.h"
#include "supple/views/object_name.h"

namespace supple::gui {
namespace {

constexpr float kTakeHeight = 22;

const char* timebaseName(model::ItemTimebase timebase) {
    switch (timebase) {
        case model::ItemTimebase::Track:
            return "track";
        case model::ItemTimebase::Time:
            return "time";
        case model::ItemTimebase::Beats:
            return "beats";
        case model::ItemTimebase::BeatsPosition:
            return "beats_position";
    }
    return "track";
}

// What an audio item plays, for the File line.
std::string fileText(const model::MediaSource& media) {
    std::string text = media.path;
    std::string facts;
    if (media.sampleRate > 0) facts = plainText(media.sampleRate / 1000.0, 1) + " kHz";
    if (media.channels > 0)
        facts += (facts.empty() ? "" : ", ") + (media.channels == 1 ? std::string("mono")
                                                : media.channels == 2
                                                    ? std::string("stereo")
                                                    : std::to_string(media.channels) + " channels");
    if (media.sampleRate > 0 && media.frames > 0) {
        const auto seconds = std::llround(static_cast<double>(media.frames) / media.sampleRate);
        char buf[32];
        std::snprintf(buf, sizeof buf, "%lld:%02lld", static_cast<long long>(seconds / 60),
                      static_cast<long long>(seconds % 60));
        facts += (facts.empty() ? "" : ", ") + std::string(buf);
    }
    return facts.empty() ? text : text + "\n" + facts;
}

// The key a take's notes were written in, where the item's content starts
// (model::contextKeyPointAt; "no key" when that point is unreadable), and how
// many changes of key the item plays, as a bake across them leaves them: the
// roll's take row names them all. Its notes read context beats from phase +
// start_offset for its length × playrate (model::contextOver unrolls repeats
// and carries the first key in at 0), so points outside that span, which a
// split part or a left trim keeps, are not counted.
std::string writtenInText(const model::Session& s, const model::Item& item,
                          const model::Take& take) {
    const model::ContextPoint* own =
        model::contextKeyPointAt(take.context, model::contextBeatOf(take, take.startOffset));
    std::string words = own ? model::keyWords(*own) : std::string("no key");
    const model::ItemSpan span = model::itemSpan(s, item);
    const double length = std::max(0.0, s.timeMap->beatAt(span.endSec) - span.startBeat);
    const double rate = take.playrate > 0 ? take.playrate : 1.0;
    const double from = take.contextPhase + take.startOffset;
    int changes = 0;
    std::optional<model::ContextPoint> last;
    for (model::ContextPoint p : model::contextOver(take, from, from + length * rate)) {
        if (p.type != model::ContextType::Key) continue;
        p.beat = 0;  // the same key again is no change
        if (last && !(p == *last)) ++changes;
        last = std::move(p);
    }
    if (changes > 0)
        words += ", " + std::to_string(changes) + (changes == 1 ? " change" : " changes");
    return words;
}

class ItemPage final : public InspectorPage {
  public:
    using Place = std::function<Status(model::Id item, double beat)>;
    ItemPage(ui::Root& root, AppActions& actions, Place place)
        : InspectorPage(root, actions, "item"), place_(std::move(place)) {}

  private:
    void addFields(ui::Node& box) override;
    void addTakes(ui::Node& box);
    void read(bool force) override;
    void readPlace(const model::Session& s, bool force);
    void readFades(const model::Session& s, bool force);
    void readStates();
    void readFollow(const model::Session& s);
    void readTakes(const model::Session& s, bool force);
    bool takes(const model::Id& id, const std::string& member, const json::Value& value) override;

    void setTake(const std::string& member, json::Value value);  // the heard take
    void setFollow(const std::string& value);
    // A comp's crossfade, at every seam (take.comp with the comp's spans):
    // a new length, or a new shape (linear, else equal power).
    void setCrossfade(std::optional<double> seconds, std::optional<bool> linear);
    // take.comp, its warnings to the status line; `pick` for one of the take
    // list, whose refusal names Alt (views::compRefusal).
    void comp(json::Value args, bool pick = false);
    void hear(std::size_t take);  // a pick in the list
    void bake();

    const Place place_;
    // What is shown, read again on every pass that reads.
    std::vector<const model::Item*> items_;
    const model::Item* one_ = nullptr;    // the only one
    const model::Take* heard_ = nullptr;  // its heard take
    bool locked_ = false;                 // one of them is

    ui::TextBlock *lockedNote_ = nullptr, *file_ = nullptr;
    ui::Dropdown *timebase_ = nullptr, *crossfadeShape_ = nullptr, *follow_ = nullptr;
    ui::TextBlock* group_ = nullptr;  // the edit group's track a comp piece differs from
    ui::Toggle *mute_ = nullptr, *loop_ = nullptr, *lock_ = nullptr, *keepPitch_ = nullptr;
    ui::Button* bake_ = nullptr;
    ui::Label* writtenIn_ = nullptr;
    ui::Node *audioBox_ = nullptr, *takesBox_ = nullptr;
    ui::List* takes_ = nullptr;
    std::vector<model::Id> takeIds_;
    std::vector<std::string> takeNames_;
    std::size_t heardRow_ = 0;
};

void ItemPage::addFields(ui::Node& box) {
    auto setter = [this](const char* member, const char* what) {
        return [this, member, what](double value) { set(member, value, what); };
    };
    lockedNote_ = &box.emplace<ui::TextBlock>("inspector.locked.note", "", ui::Font::Ui, "small",
                                              "ink-quiet");
    lockedNote_->layout.height = ui::SizeRule::content();
    box.emplace<InspectorSection>("inspector.position.title", "Position");
    text(box, "name", "Name", [this](const std::string& t) { set("name", t); });
    text(box, "start", "Start", [this](const std::string& t) {
        typed(parseBars(t, *app_.head().timeMap), [this](double beat) {
            if (ids_.size() == 1) done(place_(ids_.front(), beat));
        });
    });
    number(box, "length", "Length", "beats", setter("length", "length"));
    timebase_ = &dropdown(row(box, "timebase", "Timebase"), "timebase",
                          {{"track", "Its track's setting"},
                           {"beats", "Beats"},
                           {"time", "Time"},
                           {"beats_position", "Beats, start only"}},
                          [this](const std::string& value) { set("timebase", value); });

    box.emplace<InspectorSection>("inspector.playback.title", "Playback");
    number(box, "gain_db", "Gain", "dB", setter("gain_db", "gain"));
    number(box, "fade_in", "Fade in", "s", setter("fade_in", "fade in"));
    number(box, "fade_out", "Fade out", "s", setter("fade_out", "fade out"));
    // One piece of a comp: the comp's crossfade, one
    // length and shape for every seam, in place of the fades at its seams.
    ui::Node& crossfade = *number(box, "crossfade", "Crossfade", "s", [this](double seconds) {
                               setCrossfade(seconds, std::nullopt);
                           }).parent();
    crossfadeShape_ = &dropdown(
        crossfade, "crossfade_shape", {{"cos", "Equal power"}, {"linear", "Linear"}},
        [this](const std::string& value) { setCrossfade(std::nullopt, value == "linear"); });
    // A comp piece on an edit-grouped track whose comp the engine reads as
    // differing from its group's (take.comp.get, differing_members): the
    // track it differs from. A swipe or a Crossfade edit comps the group again.
    group_ = &row(box, "group", "Group")
                  .emplace<ui::TextBlock>("inspector.group", "", ui::Font::Ui, "small", "ink");
    group_->layout.width = ui::SizeRule::fraction();
    group_->layout.height = ui::SizeRule::content();
    auto& states = row(box, "state", "State");
    mute_ = &cell(states, "mute", "Mute", "mute", [this](bool on) { set("mute", on); });
    loop_ = &cell(states, "loop", "Loop", "accent", [this](bool on) { set("loop", on); });
    lock_ =
        &cell(states, "locked", "Lock", "accent", [this](bool on) { set("locked", on, "lock"); });
    // How the heard MIDI take sounds (ADR-0098): as written, or following the
    // song's key or chords; Bake writes what it sounds as into its notes.
    auto& follows = row(box, "follow", "Follow");
    follow_ = &dropdown(follows, "follow", {}, [this](const std::string& v) { setFollow(v); });
    bake_ = &follows.emplace<ui::Button>("inspector.bake", "Bake", [this] { bake(); });
    bake_->layout.width = ui::SizeRule::content();
    bake_->layout.height = ui::SizeRule::fixed(27);
    // What its notes were written in, while it has a context; read-only.
    writtenIn_ = &row(box, "written_in", "Written in")
                      .emplace<ui::Label>("inspector.written_in", "", ui::Font::Ui, "small");
    writtenIn_->layout.width = ui::SizeRule::fraction();

    // The heard take, when it plays audio: each one take.set.
    audioBox_ = &column(box, "inspector.take", 4);
    number(*audioBox_, "playrate", "Speed", "x", [this](double v) { setTake("playrate", v); });
    number(*audioBox_, "pitch", "Pitch", "st", [this](double v) { setTake("pitch", v); });
    keepPitch_ = &cell(row(*audioBox_, "stretch", "Stretch"), "preserve_pitch", "Keep pitch",
                       "accent", [this](bool on) { setTake("preserve_pitch", on); });
    keepPitch_->layout.width = ui::SizeRule::content();
    keepPitch_->layout.height = ui::SizeRule::fraction();

    addTakes(box);
    file_ =
        &box.emplace<ui::TextBlock>("inspector.file", "", ui::Font::Mono, "caption", "ink-quiet");
    file_->layout.height = ui::SizeRule::content();
    addModulation(box);  // the heard take's effects (ADR-0096)
}

// Its takes, when it has several: a click chooses the one heard.
void ItemPage::addTakes(ui::Node& box) {
    takesBox_ = &column(box, "inspector.takes.box", 2);
    takesBox_
        ->emplace<ui::Label>("inspector.takes.title", "Takes", ui::Font::Ui, "small", "ink-quiet")
        .layout.height = ui::SizeRule::fixed(20);
    takes_ = &takesBox_->emplace<ui::List>("inspector.takes");
    takes_->rowHeight = kTakeHeight;
    takes_->paintRow = [this](ui::Canvas& c, std::size_t i, const ui::Rect& r, bool) {
        const ui::Theme& t = c.theme();
        const bool heard = i == heardRow_;
        if (heard) {
            c.fillRound(r.inset(1), t.radius("s"), t.color("selection"));
            c.fillRound({r.x + 8, r.y + r.h / 2 - 3, 6, 6}, 3, t.color("accent"));
        }
        c.text({r.x + 22, r.y, r.w - 30, r.h}, takeNames_[i],
               heard ? ui::Font::UiBold : ui::Font::Ui, t.type("small"),
               t.color(heard ? "ink" : "ink-quiet"));
    };
    takes_->onSelect = [this](std::size_t i) {
        if (ids_.size() == 1 && i < takeIds_.size() && i != heardRow_) hear(i);
    };
}

void ItemPage::read(bool force) {
    const model::Session& s = app_.head();
    items_.clear();
    for (const model::Id& id : ids_)
        if (const model::Item* item = s.items.find(id)) items_.push_back(item);
    if (items_.empty()) return;
    one_ = items_.size() == 1 ? items_.front() : nullptr;
    const auto take = one_ ? one_->activeTake : std::nullopt;
    heard_ = take ? s.takes.find(*take) : nullptr;
    // A locked item refuses every edit but its unlocking (item.set), and an
    // edit of several is all or none.
    locked_ = std::ranges::any_of(items_, &model::Item::locked);
    readModulation(take ? modRoutesOfTake(s, *take) : std::vector<model::Id>{});
    readPlace(s, force);
    readFades(s, force);
    readStates();
    readFollow(s);
    readTakes(s, force);
    for (auto& [key, f] : fields_) f.node->enabled = !locked_ && (key != "name" || heard_);
}

// One item: its name and place. Several: only what they can share.
void ItemPage::readPlace(const model::Session& s, bool force) {
    for (const char* key : {"name", "start", "length"}) showRow(key, one_ != nullptr);
    const auto timebase = common(items_, [](const model::Item& i) { return i.timebase; });
    timebase_->setValue(timebase ? timebaseName(*timebase) : "");
    timebase_->enabled = !locked_;
    if (!one_) return;
    showText("name", heard_ ? heard_->name : std::string(), force);
    // Unnamed, an item goes by its file's name (the arrange view's label).
    fields_.at("name").node->setPlaceholder(!heard_ ? "no take to name"
                                            : heard_->name.empty()
                                                ? views::Lanes::itemLabel(s, *one_)
                                                : std::string());
    showText("start", barsText(model::itemSpan(s, *one_).startBeat, *s.timeMap), force);
    showText("length", plainText(model::itemLengthBeats(s, *one_), 3) + " beats", force);
}

void ItemPage::readFades(const model::Session& s, bool force) {
    auto shared = [&](const std::vector<const model::Item*>& items, auto get, int decimals,
                      const char* unit) -> std::optional<std::string> {
        const auto value = common(items, get);
        if (!value) return std::nullopt;
        return amountText(*value, decimals, unit);
    };
    std::vector<const model::Item*> fading;  // MIDI has no fades
    std::ranges::copy_if(items_, std::back_inserter(fading), [&](const model::Item* i) {
        return model::playsFades(model::activeTake(s, i));
    });
    showText("gain_db",
             shared(items_, [](const model::Item& i) { return i.gainDb; }, 1, "dB"), force);
    showText("fade_in",
             shared(fading, [](const model::Item& i) { return i.fadeIn.length; }, 3, "s"), force);
    showText("fade_out",
             shared(fading, [](const model::Item& i) { return i.fadeOut.length; }, 3, "s"), force);
    // A comp piece: the comp's crossfade, and its own fades only at the
    // comp's outer ends (the seams' fades are the crossfade's).
    const model::Id item = ids_.front();
    const auto comp = one_ ? views::compOf(s, item) : std::nullopt;
    const bool piece = comp && !comp->seams.empty();
    showRow("crossfade", piece);
    const bool fades = !fading.empty();
    showRow("fade_in", fades && (!piece || comp->pieces.front().item == item));
    showRow("fade_out", fades && (!piece || comp->pieces.back().item == item));
    if (piece) {
        const auto crossfade = views::compCrossfade(s, *comp);
        showText("crossfade", amountText(crossfade->seconds, 3, "s"), force);
        crossfadeShape_->setValue(crossfade->shape == model::FadeShape::Linear ? "linear" : "cos");
    }
    crossfadeShape_->enabled = !locked_;
    const auto from = comp ? views::compDiffersFrom(
                                 s, item,
                                 [this](const json::Value& args) -> std::optional<json::Value> {
                                     auto r = commands_.tryRun("take.comp.get", args);
                                     if (!r) return std::nullopt;
                                     return std::move(*r);
                                 })
                           : std::nullopt;
    showRow("group", from.has_value());
    if (from) group_->setText("Differs from " + model::trackLabel(s, *from));
}

// A cell is lit when every item has the state on.
void ItemPage::readStates() {
    mute_->setOn(std::ranges::all_of(items_, &model::Item::mute));
    loop_->setOn(std::ranges::all_of(items_, &model::Item::loop));
    lock_->setOn(std::ranges::all_of(items_, &model::Item::locked));
    mute_->enabled = loop_->enabled = !locked_;
    lockedNote_->visible = locked_;
    lockedNote_->setText(one_ ? "Locked. Turn Lock off to edit."
                              : "Some of these are locked. Turn Lock off to edit.");
}

void ItemPage::readFollow(const model::Session& s) {
    const bool written = heard_ && !heard_->context.empty();
    showRow("written_in", written);
    if (written) writtenIn_->setText(writtenInText(s, *one_, *heard_));
    // Bake while it follows. Key and Chords say why when the take cannot follow.
    const bool midi = heard_ && model::takeIsMidi(*heard_);
    showRow("follow", midi);
    if (!midi) return;
    const auto why = followRefusal(s, ids_.front());
    const std::string tail = why ? " (" + *why + ")" : std::string();
    follow_->setChoices(
        {{"none", "None"}, {"key", "Key" + tail, !why}, {"chords", "Chords" + tail, !why}});
    follow_->setValue(heard_->follow == model::ClipFollow::Key      ? "key"
                      : heard_->follow == model::ClipFollow::Chords ? "chords"
                                                                    : "none");
    follow_->enabled = !locked_;
    bake_->enabled = !locked_ && heard_->follow != model::ClipFollow::None;
}

void ItemPage::readTakes(const model::Session& s, bool force) {
    const model::MediaSource* media =
        heard_ && heard_->source ? s.media.find(*heard_->source) : nullptr;
    audioBox_->visible = file_->visible = media != nullptr;
    if (media) {
        showText("playrate", amountText(heard_->playrate, 3, "x"), force);
        showText("pitch", amountText(heard_->pitch, 2, "st"), force);
        keepPitch_->setOn(heard_->preservePitch);
        keepPitch_->enabled = !locked_;
        file_->setText(fileText(*media));
    }
    // In the item's order, named as the take FX title names them.
    takeIds_ = one_ ? one_->takes : std::vector<model::Id>{};
    takeNames_.clear();
    heardRow_ = takeIds_.size();
    for (std::size_t i = 0; i < takeIds_.size(); ++i) {
        takeNames_.push_back(views::takeLabel(s, takeIds_[i]));
        if (one_->activeTake == takeIds_[i]) heardRow_ = i;
    }
    takesBox_->visible = takeIds_.size() > 1;
    takes_->setCount(takeIds_.size());
    takes_->select(heardRow_ < takeIds_.size() ? std::optional(heardRow_) : std::nullopt);
    takes_->layout.height = ui::SizeRule::fixed(
        kTakeHeight * static_cast<float>(std::min<std::size_t>(takeIds_.size(), 6)));
    takes_->enabled = !locked_;
    takes_->invalidate();
}

bool ItemPage::takes(const model::Id& id, const std::string& member, const json::Value& value) {
    // A locked item refuses every edit but its unlocking, locking it again
    // included: Lock on a selection locks the ones that are not.
    const model::Session& s = app_.head();
    const model::Item* item = s.items.find(id);
    if (!item) return false;
    if (member == "fade_in" || member == "fade_out")
        return model::playsFades(model::activeTake(s, item));
    return !(member == "locked" && value.isBool() && value.asBool() && item->locked);
}

void ItemPage::setTake(const std::string& member, json::Value value) {
    const model::Item* item = ids_.size() == 1 ? app_.head().items.find(ids_.front()) : nullptr;
    if (!item || !item->activeTake) return;
    run("take.set", json::Value::object({{"take", item->activeTake->str()}, {member, value}}));
}

void ItemPage::setFollow(const std::string& value) {
    if (ids_.size() != 1) return;
    auto args = takeFollowArgs(app_.head(), ids_.front(),
                               value == "key"      ? model::ClipFollow::Key
                               : value == "chords" ? model::ClipFollow::Chords
                                                   : model::ClipFollow::None);
    if (!args) return done(args.error());
    run("take.set", std::move(*args));
}

void ItemPage::setCrossfade(std::optional<double> seconds, std::optional<bool> linear) {
    if (ids_.size() != 1) return;
    const model::Session& s = app_.head();
    const auto comp = views::compOf(s, ids_.front());
    if (!comp || comp->seams.empty()) return;
    model::CompCrossfade crossfade =
        views::compCrossfade(s, *comp).value_or(model::CompCrossfade{});
    if (seconds) crossfade.seconds = *seconds;
    if (linear) crossfade.shape = *linear ? model::FadeShape::Linear : model::FadeShape::Cos;
    this->comp(views::compArgs(ids_.front(), views::compSpans(s, *comp), crossfade));
}

void ItemPage::comp(json::Value args, bool pick) {
    auto r = commands_.tryRun("take.comp", std::move(args));
    // A pick a group track cannot follow says to hold Alt; a typed Crossfade
    // has no Alt to hold.
    if (!r) return done(pick ? views::compRefusal(r.error()) : r.error());
    done({});
    // A crossfade clamped or skipped.
    if (const std::string w = views::resultWarnings(*r); !w.empty()) commands_.notices().say(w);
}

void ItemPage::hear(std::size_t take) {
    // A piece of a comp switches as a lane click does: take.comp with its
    // span and no crossfade, so the seams it does not touch keep theirs
    // (take.activate would keep the seam fades over what may now be one
    // source).
    const model::Session& s = app_.head();
    if (const auto piece = views::compPieceOf(s, ids_.front())) {
        auto args = views::compPieceArgs(s, *piece, ids_.front(), take);
        // Alt on the pick comps this track alone, as on the lanes.
        if (takes_->selectModifiers() & ui::kAlt) args["bypass_groups"] = true;
        return comp(std::move(args), true);
    }
    run("take.activate",
        json::Value::object({{"item", ids_.front().str()}, {"take", takeIds_[take].str()}}));
}

void ItemPage::bake() {
    if (ids_.size() != 1) return;
    const auto baked = bakeItems(commands_, {ids_.front()});
    if (!baked) return done(baked.error());
    done({});
    commands_.notices().say(*baked);
}

}  // namespace

std::unique_ptr<InspectorPage> makeItemPage(
    ui::Root& root, AppActions& actions, std::function<Status(model::Id item, double beat)> place) {
    return std::make_unique<ItemPage>(root, actions, std::move(place));
}

}  // namespace supple::gui
