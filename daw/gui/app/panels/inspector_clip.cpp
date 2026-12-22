// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// The inspector's page for one launcher clip: each field one clip.set
// (ADR-0097).
#include <string_view>
#include <utility>

#include "arrange/typed_values.h"
#include "panels/inspector_page.h"
#include "rack/mod_source.h"
#include "supple/model/launcher.h"

namespace supple::gui {
namespace {

// A fade's shape as clip.set names it, and as the dropdown says it ("Equal
// power" as the comp's crossfade does).
struct Shape {
    model::FadeShape shape;
    const char *key, *label;
};
constexpr Shape kShapes[] = {{model::FadeShape::Linear, "linear", "Linear"},
                             {model::FadeShape::Slow, "slow", "Slow"},
                             {model::FadeShape::Fast, "fast", "Fast"},
                             {model::FadeShape::SlowFast, "slow_fast", "Slow, then fast"},
                             {model::FadeShape::FastSlow, "fast_slow", "Fast, then slow"},
                             {model::FadeShape::Cos, "cos", "Equal power"},
                             {model::FadeShape::Exp, "exp", "Exponential"}};

struct Quantize {
    std::optional<model::LaunchQuantize> value;
    const char *key, *label;
};
constexpr Quantize kQuantize[] = {{std::nullopt, "", "Project's quantize"},
                                  {model::LaunchQuantize::Bar, "bar", "Bar"},
                                  {model::LaunchQuantize::Beat, "beat", "Beat"},
                                  {model::LaunchQuantize::Half, "1/2", "1/2"},
                                  {model::LaunchQuantize::Quarter, "1/4", "1/4"},
                                  {model::LaunchQuantize::Eighth, "1/8", "1/8"},
                                  {model::LaunchQuantize::Sixteenth, "1/16", "1/16"},
                                  {model::LaunchQuantize::ThirtySecond, "1/32", "1/32"},
                                  {model::LaunchQuantize::None, "none", "At once"}};

template <class Table>
std::vector<ui::Choice> choicesOf(const Table& table) {
    std::vector<ui::Choice> out;
    for (const auto& entry : table) out.push_back({entry.key, entry.label});
    return out;
}

class ClipPage final : public InspectorPage {
  public:
    ClipPage(ui::Root& root, AppActions& actions) : InspectorPage(root, actions, "clip") {}

  private:
    struct Fade {
        const char *key, *label;
        model::Fade model::Clip::* fade;
        ui::Dropdown* shape = nullptr;
    };
    void addFields(ui::Node& box) override;
    void read(bool force) override;
    // A MIDI clip's length is in beats, an audio clip's in seconds of take time.
    const char* lengthUnit() const {
        const model::Clip* clip = ids_.empty() ? nullptr : app_.head().clips.find(ids_.front());
        return clip && clip->kind == model::ClipKind::Audio ? "s" : "beats";
    }

    InspectorColors* colors_ = nullptr;
    Fade fades_[2] = {{"fade_in", "Fade in", &model::Clip::fadeIn},
                      {"fade_out", "Fade out", &model::Clip::fadeOut}};
    ui::Dropdown *mode_ = nullptr, *quantize_ = nullptr, *follow_ = nullptr;
    ui::Toggle* mute_ = nullptr;
};

void ClipPage::addFields(ui::Node& box) {
    auto choose = [this](const char* member) {
        return [this, member](const std::string& value) { set(member, value); };
    };
    box.emplace<InspectorSection>("inspector.clip.section", "Clip");
    text(box, "clip.name", "Name", choose("name"));
    colors_ = &row(box, "clip.color", "Colour").emplace<InspectorColors>("inspector.clip.color");
    colors_->pick = choose("color");
    text(box, "clip.length", "Length", [this](const std::string& t) {
        typed(parseAmount(t, lengthUnit()), [this](double v) { set("length", v); });
    });
    number(box, "clip.gain_db", "Gain", "dB", [this](double v) { set("gain_db", v); });
    // An audio clip's fades shape every pass, as an item's shape the item. A
    // MIDI clip has neither row.
    for (Fade& fade : fades_) {
        const std::string key = std::string("clip.") + fade.key;
        auto& length = number(box, key, fade.label, "s",
                              [this, member = fade.key](double v) { set(member, v); });
        // The length keeps to its digits so the shape's name fits beside it.
        length.layout.width = ui::SizeRule::fixed(72);
        fade.shape = &dropdown(*length.parent(), key + "_shape", choicesOf(kShapes),
                               [this, member = std::string(fade.key) + "_shape"](
                                   const std::string& value) { set(member, value); });
    }
    mode_ = &dropdown(row(box, "clip.mode", "Plays"), "clip.mode",
                      {{"loop", "Loop"}, {"once", "Once"}}, choose("mode"));
    quantize_ = &dropdown(row(box, "clip.quantize", "Launch"), "clip.quantize",
                          choicesOf(kQuantize), [this](const std::string& value) {
                              set("quantize", value.empty() ? json::Value() : json::Value(value));
                          });
    // How the clip's notes are mapped when it is laid (ADR-0098): its key or
    // its chords onto the place's.
    follow_ = &dropdown(row(box, "clip.follow", "Follow"), "clip.follow", {}, choose("follow"));
    mute_ = &cell(row(box, "clip.state", "State"), "clip.mute", "Mute", "mute",
                  [this](bool on) { set("mute", on); });
    addModulation(box);  // the active take's effects, as an item's
}

void ClipPage::read(bool force) {
    const model::Session& s = app_.head();
    const model::Clip* clip = ids_.empty() ? nullptr : s.clips.find(ids_.front());
    if (!clip) return;
    const bool midi = clip->kind == model::ClipKind::Midi;
    showText("clip.name", clip->name, force);
    colors_->show(clip->color);
    showText("clip.length",
             midi ? plainText(clip->length, 3) + " beats" : amountText(clip->length, 3, "s"),
             force);
    showText("clip.gain_db", amountText(clip->gainDb, 1, "dB"), force);
    for (const Fade& fade : fades_) {
        const std::string key = std::string("clip.") + fade.key;
        showRow(key, !midi);
        showText(key, amountText((clip->*fade.fade).length, 3, "s"), force);
        for (const Shape& shape : kShapes)
            if (shape.shape == (clip->*fade.fade).shape) fade.shape->setValue(shape.key);
    }
    mode_->setValue(clip->mode == model::ClipMode::Loop ? "loop" : "once");
    for (const Quantize& q : kQuantize)
        if (q.value == clip->quantize) quantize_->setValue(q.key);
    // Key and Chords need a MIDI clip with a key at its start; the choices say so.
    const bool can = model::clipCanFollow(*clip);
    const std::string why = can     ? ""
                            : !midi ? " (an audio clip is copied)"
                                    : " (needs a key at its start)";
    follow_->setChoices(
        {{"none", "None"}, {"key", "Key" + why, can}, {"chords", "Chords" + why, can}});
    follow_->setValue(clip->follow == model::ClipFollow::Key      ? "key"
                      : clip->follow == model::ClipFollow::Chords ? "chords"
                                                                  : "none");
    mute_->setOn(clip->mute);
    readModulation(clip->activeTake ? modRoutesOfTake(s, *clip->activeTake)
                                    : std::vector<model::Id>{});
}

}  // namespace

std::unique_ptr<InspectorPage> makeClipPage(ui::Root& root, AppActions& actions) {
    return std::make_unique<ClipPage>(root, actions);
}

}  // namespace supple::gui
