// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// The render dialog's page: its header, the settings in two columns, and its
// footer with the files and the commands.
#include <algorithm>
#include <cstdio>
#include <limits>
#include <set>
#include <tuple>
#include <utility>

#include "arrange/typed_values.h"
#include "render/render_dialog.h"
#include "render/render_nodes.h"
#include "render/render_replies.h"
#include "supple/json/get.h"
#include "supple/ui/controls.h"
#include "supple/ui/dialog.h"
#include "supple/ui/forms.h"
#include "supple/ui/popup.h"
#include "supple/ui/root.h"
#include "supple/ui/scroll_view.h"
#include "supple/ui/text_field.h"
#include "supple/ui/widgets.h"
#include "supple/views/object_name.h"
#include "transport/transport_bar.h"

namespace supple::gui {
namespace {

using ui::Choice;
using Ticks = RenderVersion::Ticks;

std::string compact(double v) {
    char text[32];
    std::snprintf(text, sizeof text, "%g", v);
    return text;
}

// "−14" with a real minus sign, as the dialog shows numbers.
std::string signedText(double v) { return v < 0 ? "−" + compact(-v) : compact(v); }

const json::Value& member(const json::Value& settings, const char* name) {
    static const json::Value none = json::Value::object();
    const json::Value* v = settings.find(name);
    return v ? *v : none;
}

std::vector<std::string> strings(const json::Array& list) {
    std::vector<std::string> out;
    for (const auto& v : list)
        if (v.isString()) out.push_back(v.asString());
    return out;
}

json::Value listOf(const std::vector<std::string>& texts) {
    json::Value out = json::Value::array();
    for (const auto& text : texts) out.push_back(text);
    return out;
}

// What is ticked, or what is by default.
std::vector<std::string> listed(const json::Value& ticked, const std::vector<std::string>& usual) {
    return ticked.isArray() ? strings(ticked.asArray()) : usual;
}

// "v12  Add track", as the history lists it.
std::string versionName(const model::Version& v) {
    return "v" + std::to_string(v.id) + "  " + (v.txn.label.empty() ? "(edit)" : v.txn.label);
}

void quietNote(ui::Node& parent, const std::string& id, const std::string& text) {
    parent.emplace<ui::Label>(id, text, ui::Font::Ui, "caption", "ink-quiet");
}

ui::Toggle& sourceToggle(ui::Node& row, const char* id, const char* label, bool on,
                         std::function<void(bool)> pick) {
    auto& t = row.emplace<ui::Toggle>(id, label, "accent", std::move(pick));
    t.layout.width = ui::SizeRule::fixed(96);
    t.layout.height = ui::SizeRule::fixed(28);
    t.textSize = "small";
    t.setOn(on);
    return t;
}

void disable(ui::Node& control, const std::string& why) {
    control.enabled = false;
    control.hint = {why, {}};
}

}  // namespace

std::unique_ptr<ui::Node> RenderDialog::buildPage() {
    auto page = std::make_unique<ui::Node>("render");
    page_ = page.get();
    page->layout.dir = ui::Layout::Dir::Column;
    page->layout.width = ui::SizeRule::fixed(1210);
    page->layout.height = ui::SizeRule::fixed(706);
    page->layout.gap = 3;
    buildHeader(*page);
    scroll_ = &page->emplace<ui::ScrollView>("render.scroll");
    scroll_->layout.height = ui::SizeRule::fraction();
    body_ = &scroll_->content();
    body_->layout.dir = ui::Layout::Dir::Column;
    body_->layout.gap = 0;
    buildFooter(*page);
    rebuild();
    return page;
}

void RenderDialog::rebuild() {
    version_.play(performs() ? performance_.playedOn() : std::nullopt);
    if (const auto& bars = shown().timeMap; bars != bars_) {
        bars_ = bars;
        settings_.retime(shown());
        performance_.retime();
    }
    if (!body_) return;
    const float scrolled = scroll_->scroll();
    // The keyboard and what was folded open stay.
    std::string keyboard;
    std::pair<std::size_t, std::size_t> selection;
    for (const ui::Node* at = root_.focused(); at; at = at->parent())
        if (at == body_) keyboard = root_.focused()->id();
    if (const auto* field = dynamic_cast<const ui::TextField*>(root_.focused()))
        selection = field->selection();
    std::vector<std::string> open;
    for (const char* id : {"render.loudness", "render.processing", "render.metadata"})
        if (const auto* fold = dynamic_cast<const ui::FoldSection*>(body_->find(id));
            fold && fold->isOpen())
            open.push_back(id);
    root_.releaseWithin(body_);
    body_->clear();
    patternField_ = nullptr;
    folder_ = asHeard_ = captureRange_ = clipsNote_ = nullptr;
    auto& columns = body_->emplace<RenderColumns>();
    buildSource(columns.selection());
    buildRange(columns.selection());
    buildOutput(columns.selection());
    buildFormat(columns.encoding());
    buildLoudness(columns.encoding());
    buildProcessing(columns.encoding());
    buildMetadata(columns.encoding());
    buildAfter(columns.encoding());
    for (const std::string& id : open)
        if (auto* fold = dynamic_cast<ui::FoldSection*>(body_->find(id))) fold->setOpen(true);
    if (ui::Node* control = keyboard.empty() ? nullptr : body_->find(keyboard);
        control && control->enabled) {
        root_.focus(control);
        if (auto* field = dynamic_cast<ui::TextField*>(control))
            field->select(selection.first, selection.second);
    }
    showFolder();
    refreshQueueButton();
    root_.relayout();
    scroll_->scrollTo(scrolled);
    root_.damageAll();
}

void RenderDialog::buildHeader(ui::Node& page) {
    auto& header = page.emplace<ui::PanelBar>("render.header", 48);
    header.layout.padding = ui::Insets::xy(16, 7);
    header.emplace<ui::Heading>("render.title", ui::Icon::Export, "Render");
    auto& gap = header.emplace<ui::Node>("render.header.gap");
    header.showFrom(renderCaption(header, "render.preset.label", "Preset", 44), 700);
    // A refused list offers "—" only; the preview says why.
    std::optional<Error> refused;
    auto& preset =
        header.emplace<ui::Dropdown>("render.preset", presetChoices(refused), presetName_);
    preset.layout.width = ui::SizeRule::fraction(2);
    preset.layout.maxWidth = 440;
    gap.layout.width = ui::SizeRule::fraction(2);
    preset.onChange = [this](const std::string& name) { choosePreset(name); };
    header.emplace<ui::Button>("render.preset.save", "Save preset…", [this] { openPresetName(); })
        .icon = ui::Icon::Save;
    header
        .emplace<ui::Button>(
            "render.preset.delete", "Delete preset",
            [this] {
                if (presetName_.empty()) return;
                if (auto deleted = deletePreset(presetName_); !deleted) {
                    showRefusal(words(deleted.error(), "The preset could not be deleted.",
                                      RenderAction::Preset));
                    refreshPresets();
                }
            })
        .symbol(ui::Icon::Trash);
    header.emplace<ui::Button>("render.close", "Close", [this] { close(); })
        .symbol(ui::Icon::Close);
}

// ------------------------------------------------------------------ what is rendered

void RenderDialog::buildSource(ui::Node& body) {
    body.emplace<ui::Section>("render.h.source", "Source", ui::Icon::Track);
    auto& line = body.emplace<SettingPair>("render.sources", 306);
    for (const auto& [s, id, label] :
         {std::tuple{Source::Master, "render.src.master", "Master mix"},
          std::tuple{Source::Stems, "render.src.stems", "Stems"},
          std::tuple{Source::Regions, "render.src.regions", "Regions"}}) {
        auto& toggle = sourceToggle(line.first, id, label, source() == s,
                                    [this, src = s](bool) { setSource(src); });
        if (s == Source::Regions && plays() != Plays::Arrangement)
            disable(toggle, "A performance renders its own range");
    }
    buildVersion(line.second);
    buildPlays(body);
    if (source() == Source::Master) buildMasters(body);
    if (source() == Source::Stems) buildStems(body);
    if (source() == Source::Regions) buildRegions(body);
}

void RenderDialog::buildVersion(ui::Node& row) {
    renderCaption(row, "render.version.label", "Version", 50);
    if (performs() && performance_.captured()) {
        row.emplace<ui::Label>("render.version.played", performance_.version(), ui::Font::Ui,
                               "caption", "ink");
        return;
    }
    const auto& versions = app_.versions();
    const auto branches = versions.branches();
    const std::string& chosen = version_.choice();
    std::vector<Choice> choices{
        {"current", branches.size() > 1 ? "Current (" + versions.branch() + ")" : "Current"}};
    for (const auto& name : branches)
        if (const std::string choice = "branch:" + name;
            name != versions.branch() || choice == chosen)
            choices.push_back({choice, "Branch " + name});
    if (chosen.starts_with("version:")) {
        const std::string name = versionName(*versions.version(shown().version));
        choices.push_back({chosen, version_.wasBranch().empty()
                                       ? name
                                       : "Branch " + version_.wasBranch() + ", deleted: " + name});
    }
    choices.push_back({"earlier", "Earlier version…"});
    auto& version = row.emplace<ui::Dropdown>("render.version", std::move(choices), chosen);
    version.layout.width = ui::SizeRule::fraction();
    version.onChange = [this](const std::string& v) {
        if (v == "earlier") return chooseVersion();
        setVersion(v);
    };
}

void RenderDialog::chooseVersion() {
    std::vector<ui::MenuItem> items;
    for (const model::Version* v :
         app_.versions().history(std::numeric_limits<std::size_t>::max())) {
        if (v->id == app_.head().version) continue;
        const std::string choice = "version:" + std::to_string(v->id);
        items.push_back({.label = versionName(*v),
                         .run = [this, choice] { setVersion(choice); },
                         .checked = choice == version_.choice()});
    }
    if (items.empty()) items.push_back({.label = "No earlier versions", .enabled = false});
    // The dropdown shows the choice again until one is made. The one that takes
    // its place has no bounds before the next layout; the menu opens under this.
    const auto* anchor = root_.find("render.version");
    const ui::Rect at = anchor ? anchor->bounds() : ui::Rect{};
    rebuild();
    root_.openMenu("render.version.menu", std::move(items), at);
}

// What the mix or stems play (render.md). Regions render the arrangement,
// which is what is lit then; the choice is kept for the other sources.
void RenderDialog::buildPlays(ui::Node& body) {
    const bool regions = source() == Source::Regions;
    auto& row = renderRow(body, "render.plays");
    renderCaption(row, "render.plays.label", "Plays", 50);
    const std::string noCapture = performance_.unavailable();
    for (const auto& [p, id, label] :
         {std::tuple{Plays::Arrangement, "render.plays.arrangement", "Arrangement"},
          std::tuple{Plays::Capture, "render.plays.capture", "Last capture"},
          std::tuple{Plays::Launcher, "render.plays.launcher", "Launcher"}}) {
        auto& toggle = sourceToggle(row, id, label, p == (regions ? Plays::Arrangement : plays()),
                                    [this, play = p](bool) { setPlays(play); });
        if (regions && p != Plays::Arrangement)
            disable(toggle, "Regions render the arrangement");
        else if (p == Plays::Capture && !noCapture.empty())
            disable(toggle, noCapture);
    }
    // Clips the launcher plays now are not in an arrangement render (ADR-0097);
    // tick() shows and hides the note.
    clipsNote_ = &body.emplace<ui::Label>("render.clips.note",
                                          "The clips playing now are not in this render.",
                                          ui::Font::Ui, "caption", "ink-quiet");
    clipsNote_->visible = performance_.clipsHeld() && !performs();
}

// Several masters (ADR-0056): which of them the mix renders, a file each.
void RenderDialog::buildMasters(ui::Node& body) {
    const model::Session& s = shown();
    if (s.project->masters.size() <= 1) return;
    std::vector<Choice> masters;
    for (model::Id id : s.project->masters) masters.push_back({id.str(), views::objectName(s, id)});
    const std::vector<std::string> usual{model::kMaster.str()};
    auto& list = body.emplace<ui::Checklist>("render.masters");
    list.setItems(masters, listed(version_.ticked(Ticks::Masters), usual));
    list.onChange = [this, usual](const std::vector<std::string>& checked) {
        // None checked is the main master too.
        version_.tick(Ticks::Masters,
                      checked.empty() || checked == usual ? json::Value() : listOf(checked));
        edited(checked.empty());
    };
}

void RenderDialog::buildStems(ui::Node& body) {
    const model::Session& s = shown();
    const json::Value& stems = member(settings(), "stems");
    std::vector<Choice> tracks;
    std::vector<std::string> usual;
    const auto add = [&](model::Id id) { tracks.push_back({id.str(), views::objectName(s, id)}); };
    for (const auto& e : s.tracks)
        if (e.value->parent == model::kMaster) {
            add(e.id);
            usual.push_back(e.id.str());
        }
    // The settings may name one inside a folder or on another master too.
    const std::vector<std::string> on = listed(version_.ticked(Ticks::Stems), usual);
    for (const std::string& id : on)
        if (std::ranges::find(usual, id) == usual.end()) add(*model::Id::parse(id));
    auto& list = body.emplace<ui::Checklist>("render.stems.tracks");
    list.setItems(tracks, on);
    list.onChange = [this, usual](const std::vector<std::string>& checked) {
        version_.tick(Ticks::Stems, checked == usual ? json::Value() : listOf(checked));
        edited();
    };
    auto& line = body.emplace<SettingPair>("render.stems.row", 362);
    const bool quiet = settings_.fromDefault("stems");
    auto choice = [&](const char* id, const char* label, float width, std::vector<Choice> choices,
                      const std::string& value) {
        renderCaption(line.first, std::string(id) + ".label", label, width);
        auto& d = line.first.emplace<ui::Dropdown>(id, std::move(choices), value);
        d.quiet = quiet;
        d.onChange = [this, id = std::string(id)](const std::string& v) { setField(id, v); };
    };
    choice("render.mode", "Mode", 50,
           {{"isolated", "Isolated"}, {"through_master", "Through master"}},
           json::text(stems, "mode", "isolated"));
    choice("render.tap", "Tap", 30,
           {{"post_fader", "Post-fader"}, {"pre_fader", "Pre-fader"}, {"pre_fx", "Pre-FX"}},
           json::text(stems, "tap", "post_fader"));
    line.second
        .emplace<ui::Checkbox>("render.skip_silent", "Skip silent stems",
                               json::flag(stems, "skip_silent"))
        .onToggle = [this](bool skip) {
        settings_.set("stems", "skip_silent", skip);
        edited();
    };
}

void RenderDialog::buildRegions(ui::Node& body) {
    const model::Session& s = shown();
    std::vector<Choice> regions;
    std::vector<std::string> all;
    for (const auto& e : s.regions) {
        regions.push_back({e.id.str(), views::objectName(s, e.id)});
        all.push_back(e.id.str());
    }
    auto& list = body.emplace<ui::Checklist>("render.regions.list");
    list.setItems(regions, listed(version_.ticked(Ticks::Regions), all));
    list.onChange = [this, all](const std::vector<std::string>& checked) {
        version_.tick(Ticks::Regions, checked == all ? json::Value() : listOf(checked));
        edited();
    };
    auto& row = renderRow(body, "render.regions.row");
    renderCaption(row, "render.handles.label", "Handles (s)", 76);
    auto& handles = row.emplace<ui::EditableDropdown>(
        "render.handles", std::vector<Choice>{{"0", "0"}, {"0.5", "0.5"}, {"1", "1"}, {"2", "2"}},
        settings_.shown("render.handles", compact(json::number(settings(), "handles_s"))));
    handles.layout.width = ui::SizeRule::fixed(90);
    handles.onChange = [this](const std::string& t) { setField("render.handles", t); };
    row.emplace<ui::Button>("render.matrix", "Matrix…", [this] { openMatrix(); }).icon =
        ui::Icon::Grid;
    std::size_t cells = 0;
    if (const json::Value matrix = version_.ticked(Ticks::Matrix); matrix.isObject())
        for (const auto& [region, tracks] : matrix.asObject()) cells += tracks.size();
    quietNote(row, "render.matrix.note",
              cells ? std::to_string(cells) + (cells == 1 ? " track chosen" : " tracks chosen") +
                          " in the matrix"
                    : "Each region renders the master mix");
    row.children().back()->layout.width = ui::SizeRule::fraction();
}

// ------------------------------------------------------------------ its range

void RenderDialog::buildRange(ui::Node& body) {
    body.emplace<ui::Section>("render.h.range", "Range", ui::Icon::Clock);
    if (performs())
        buildPerformanceRange(body);
    else
        buildBounds(body);
    auto& row = renderRow(body, "render.tail.row");
    const double tail = json::number(settings(), "tail_s");
    row.emplace<ui::Checkbox>("render.tail.on", "Tail (s)", tail > 0).onToggle = [this](bool on) {
        settings_.forget("render.tail");
        settings_.set("tail_s", on ? 2.0 : 0.0);
        edited(true);
    };
    auto& seconds = row.emplace<ui::EditableDropdown>(
        "render.tail",
        std::vector<Choice>{{"0.5", "0.5"}, {"1", "1"}, {"2", "2"}, {"5", "5"}, {"10", "10"}},
        settings_.shown("render.tail", compact(tail)));
    seconds.layout.width = ui::SizeRule::fixed(90);
    seconds.enabled = tail > 0 || settings_.typed("render.tail");
    seconds.onChange = [this](const std::string& t) { setField("render.tail", t); };
    row.emplace<ui::Checkbox>("render.trim.end", "Cut silence at the end",
                              json::flag(member(settings(), "trim"), "end"))
        .onToggle = [this](bool on) {
        settings_.set("trim", "end", on);
        edited();
    };
    if (performs()) return;
    auto& length =
        row.emplace<ui::Label>("render.length", renderSpan(app_, shown(), settings()).duration(),
                               ui::Font::Ui, "caption", "ink-quiet");
    length.align = ui::kRight | ui::kMiddle;
    length.layout.width = ui::SizeRule::fraction();
}

void RenderDialog::buildBounds(ui::Node& body) {
    auto& line = body.emplace<SettingPair>("render.range.row", 132);
    const std::string bounds = json::text(settings(), "bounds", "project");
    // The time selection is the loop range drawn on the ruler, whether or not
    // looping is on.
    const auto& loop = app_.transport().loop();
    auto& range = line.first.emplace<ui::Dropdown>(
        "render.range",
        std::vector<Choice>{{"project", "Entire project"},
                            {"loop", "Time selection", loop.end > loop.start},
                            {"custom", "Custom"}},
        bounds);
    range.layout.width = ui::SizeRule::fixed(132);
    range.quiet = settings_.fromDefault("bounds");
    range.onChange = [this](const std::string& v) {
        settings_.set("bounds", v);
        edited(true);
    };
    const model::Session& s = shown();
    const RenderSpan span = renderSpan(app_, s, settings());
    if (source() != Source::Regions)
        body.emplace<RangeStrip>(s).setRange(span.startSec, span.endSec);
    // Bars and beats in the field, as the transport writes them and as they
    // are typed back; the time beside it.
    const bool custom = bounds == "custom";
    for (const auto& [name, label, beat, sec] :
         {std::tuple{"render.start", "Start", span.first, span.startSec},
          std::tuple{"render.end", "End", span.last, span.endSec}}) {
        const std::string id = name;
        renderCaption(line.second, id + ".label", label, 34);
        const std::string bars = barsText(beat, *s.timeMap);
        auto& field = line.second.emplace<ui::TextField>(
            id, settings_.shown(id, custom ? bars : std::string()), bars);
        field.layout.width = ui::SizeRule::fixed(88);
        field.enabled = custom;
        field.onChange = [this, id](const std::string& t) { setField(id, t); };
        renderCaption(line.second, id + ".time", timeText(sec), 64);
    }
}

void RenderDialog::buildPerformanceRange(ui::Node& body) {
    auto& row = renderRow(body, "render.range.row");
    if (performance_.captured()) {  // its own span, not to be edited
        captureRange_ = &row.emplace<ui::Label>("render.perf.range", performance_.rangeLine(),
                                                ui::Font::Ui, "caption", "ink");
        const std::string& heard = performance_.asHeard();
        asHeard_ = &body.emplace<ui::Label>("render.asheard", heard, ui::Font::Ui, "caption",
                                            heard == "As heard" ? "ink" : "ink-quiet");
        return;
    }
    const time::TimeMap& tm = *shown().timeMap;
    for (const auto& [name, label, beat] :
         {std::tuple{"render.perf.start", "Start", performance_.start()},
          std::tuple{"render.perf.end", "End", performance_.end()}}) {
        const std::string id = name;
        renderCaption(row, id + ".label", label, 34);
        const std::string bars = barsText(beat, tm);
        auto& field = row.emplace<ui::TextField>(id, performance_.shown(id, bars), bars);
        field.layout.width = ui::SizeRule::fixed(88);
        field.onChange = [this, id](const std::string& t) { setField(id, t); };
        renderCaption(row, id + ".time", timeText(tm.secondsAt(beat)), 64);
    }
}

// ------------------------------------------------------------------ where it goes

void RenderDialog::buildOutput(ui::Node& body) {
    body.emplace<ui::Section>("render.h.output", "Output", ui::Icon::Folder);
    auto& folder = renderRow(body, "render.folder.row");
    renderCaption(folder, "render.folder.label", "Folder (all projects)", 130);
    folder_ = &folder.emplace<ui::Label>("render.folder", "", ui::Font::Mono, "caption", "ink");
    folder_->layout.width = ui::SizeRule::fraction();
    folder.emplace<ui::Button>("render.folder.choose", "Choose folder…", [this] {
        if (auto choose = onChooseFolder) choose();
    });
    folder.emplace<ui::Button>("render.folder.open", "Open",
                               [this] { dialogs_.reveal(app_.rendersDir()); });
    auto& name = renderRow(body, "render.name.row");
    renderCaption(name, "render.pattern.label", "File name", 130);
    patternField_ = &name.emplace<ui::TextField>("render.pattern",
                                                 performs() ? performancePattern() : pattern());
    patternField_->layout.width = ui::SizeRule::fraction();
    patternField_->onChange = [this](const std::string& t) { setField("render.pattern", t); };
    patternField_->onSubmit = [this](const std::string&) { refreshPreview(); };
    name.emplace<ui::Button>("render.tokens", "Tokens…", [this] { openTokens(); });
    auto& exists = renderRow(body, "render.exists.row");
    renderCaption(exists, "render.if_exists.label", "If the file exists", 130);
    auto& ifExists = exists.emplace<ui::Dropdown>(
        "render.if_exists",
        std::vector<Choice>{{"overwrite", "Overwrite"},
                            {"number", "Add a number"},
                            {"skip", "Skip"},
                            {"ask", "Ask"}},
        ask_ ? "ask" : json::text(settings(), "if_exists", "overwrite"));
    ifExists.quiet = settings_.fromDefault("if_exists");
    ifExists.onChange = [this](const std::string& v) {
        ask_ = v == "ask";
        if (!ask_) settings_.set("if_exists", v);
        edited();
    };
}

void RenderDialog::openTokens() {
    const auto* button = root_.find("render.tokens");
    if (!button) return;
    std::vector<ui::MenuItem> items;
    for (const char* token :
         {"{project}", "{version}", "{branch}", "{track}", "{track_number:02}", "{region}",
          "{region_number:02}", "{marker}", "{folder_path}", "{format}", "{sample_rate}",
          "{bit_depth}", "{counter:03}", "{date:YYYY-MM-DD}", "{time:HH-mm-ss}", "/"})
        items.push_back({.label = token, .run = [this, token = std::string(token)] {
                             if (!patternField_) return;
                             std::string text = patternField_->text();
                             text.insert(std::min(patternField_->caret(), text.size()), token);
                             setField("render.pattern", text);
                         }});
    root_.openMenu("render.tokens.menu", std::move(items), button->bounds());
}

// ------------------------------------------------------------------ its format

void RenderDialog::buildFormat(ui::Node& body) {
    body.emplace<ui::Section>("render.h.format", "Format", ui::Icon::Audio);
    buildOutputTabs(body);
    const json::Value& output = settings_.output();
    const std::string format = json::text(output, "format", "wav");
    const bool quiet = settings_.fromDefault("outputs");
    auto& row = renderRow(body, "render.format.row");
    renderCaption(row, "render.format.label", "Format", 50);
    std::vector<Choice> formats;
    for (const char* name : {"wav", "aiff", "flac", "mp3", "vorbis"})
        formats.push_back({name, formatLabel(name)});
    auto& f = row.emplace<ui::Dropdown>("render.format", formats, format);
    f.quiet = quiet;
    f.onChange = [this](const std::string& v) { setField("render.format", v); };
    if (format == "wav" || format == "aiff" || format == "flac") {
        std::vector<Choice> depths{{"16", "16-bit"}, {"24", "24-bit"}};
        if (format == "wav") depths.push_back({"32", "32-bit float"});
        const std::int64_t bits = json::integer(output, "bit_depth");
        renderCaption(row, "render.bit_depth.label", "Bit depth", 60);
        auto& depth = row.emplace<ui::Dropdown>("render.bit_depth", depths, std::to_string(bits));
        depth.quiet = quiet;
        depth.onChange = [this](const std::string& v) { setField("render.bit_depth", v); };
        if (bits == 16 || bits == 24) {
            renderCaption(row, "render.dither.label", "Dither", 44);
            auto& dither = row.emplace<ui::Dropdown>(
                "render.dither",
                std::vector<Choice>{{"none", "Off"}, {"tpdf", "TPDF"}, {"shaped", "Noise-shaped"}},
                json::text(output, "dither", "tpdf"));
            dither.quiet = quiet;
            dither.onChange = [this](const std::string& v) {
                settings_.setOutput("dither", v);
                edited();
            };
        }
    }
    buildRates(body);
    if (format == "mp3") buildMp3(body);
    if (format == "vorbis") {
        auto& vorbis = renderRow(body, "render.vorbis.row");
        renderCaption(vorbis, "render.vorbis.label", "Quality (−1 to 10)", 110);
        std::vector<Choice> qualities;
        for (int q = -1; q <= 10; ++q) qualities.push_back({std::to_string(q), std::to_string(q)});
        auto& quality = vorbis.emplace<ui::EditableDropdown>(
            "render.vorbis_quality", qualities,
            settings_.shown("render.vorbis_quality",
                            compact(json::number(output, "vorbis_quality", 6))));
        quality.layout.width = ui::SizeRule::fixed(90);
        quality.onChange = [this](const std::string& t) { setField("render.vorbis_quality", t); };
    }
}

void RenderDialog::buildOutputTabs(ui::Node& body) {
    auto& tabs = renderRow(body, "render.tabs");
    const std::size_t count = settings_.outputs();
    for (std::size_t i = 0; i < count; ++i) {
        const std::string label = (i == 0 ? "Primary" : "Output " + std::to_string(i + 1)) + ": " +
                                  formatLabel(json::text(settings_.output(i), "format", "wav"));
        auto& tab = tabs.emplace<ui::Toggle>("render.tab." + std::to_string(i), label, "accent",
                                             [this, i](bool) {
                                                 settings_.show(i);
                                                 rebuild();
                                             });
        tab.layout.width = count <= 2 ? ui::SizeRule::fixed(132) : ui::SizeRule::fraction();
        tab.layout.height = ui::SizeRule::fixed(29);
        tab.tab = true;
        tab.setOn(i == settings_.tab());
        if (i > 0)
            tabs.emplace<ui::Button>("render.tab.remove." + std::to_string(i), "Remove",
                                     [this, i] {
                                         settings_.removeOutput(i);
                                         edited(true);
                                     })
                .symbol(ui::Icon::Close);
    }
    if (count < 4)
        tabs.emplace<ui::Button>("render.tab.add", "+ Output", [this] {
            settings_.addOutput();
            edited(true);
        });
}

void RenderDialog::buildRates(ui::Node& body) {
    auto& line = body.emplace<SettingPair>("render.rate.row", 246);
    renderCaption(line.first, "render.sample_rate.label", "Sample rate", 70);
    std::vector<Choice> rates;
    for (int r : {44100, 48000, 88200, 96000, 176400, 192000})
        rates.push_back({std::to_string(r), std::to_string(r)});
    auto rateField = [&](const std::string& id, std::int64_t own, const std::string& unset,
                         float width) {
        auto& rate = line.first.emplace<ui::EditableDropdown>(
            id, rates, settings_.shown(id, own > 0 ? std::to_string(own) : std::string()), unset);
        rate.layout.width = ui::SizeRule::fixed(width);
        rate.onChange = [this, id](const std::string& t) { setField(id, t); };
    };
    if (settings_.tab() > 0) {
        const json::Value& output = settings_.output();
        rateField("render.output_rate", json::integer(output, "sample_rate"), "Same as primary",
                  140);
        renderCaption(line.second, "render.suffix.label", "Suffix", 40);
        auto& suffix = line.second.emplace<ui::TextField>(
            "render.suffix", json::text(output, "suffix"), "e.g. -16bit");
        suffix.layout.width = ui::SizeRule::fixed(110);
        suffix.onChange = [this](const std::string& t) { setField("render.suffix", t); };
        return;
    }
    const auto project = static_cast<std::int64_t>(shown().project->sampleRate);
    const std::int64_t rate = settings_.sampleRate().value_or(project);
    rateField("render.sample_rate", rate != project ? rate : 0,
              "Project (" + std::to_string(project) + ")", 170);
    renderCaption(line.second, "render.channels.label", "Channels", 56);
    std::vector<Choice> widths{{"2", "Stereo"}, {"1", "Mono"}};
    if (source() == Source::Stems) widths.push_back({"track", "Mono tracks as mono"});
    auto& channels =
        line.second.emplace<ui::Dropdown>("render.channels", widths,
                                          json::text(settings(), "channels") == "track"   ? "track"
                                          : json::integer(settings(), "channels", 2) == 1 ? "1"
                                                                                          : "2");
    channels.quiet = settings_.fromDefault("channels");
    channels.onChange = [this](const std::string& v) { setField("render.channels", v); };
}

void RenderDialog::buildMp3(ui::Node& body) {
    const json::Value& mp3 = member(settings_.output(), "mp3");
    const bool vbr = json::text(mp3, "mode") == "vbr";
    const char* key = vbr ? "vbr_quality" : "bitrate_kbps";
    const std::int64_t usual = vbr ? 2 : 320;
    auto& row = renderRow(body, "render.mp3.row");
    renderCaption(row, "render.mp3.mode.label", "Mode", 40);
    row.emplace<ui::Dropdown>("render.mp3.mode",
                              std::vector<Choice>{{"cbr", "Constant"}, {"vbr", "Variable"}},
                              vbr ? "vbr" : "cbr")
        .onChange = [this](const std::string& mode) {
        auto chosen = json::Value::object({{"mode", mode}});
        if (mode == "vbr")
            chosen["vbr_quality"] = std::int64_t{2};
        else
            chosen["bitrate_kbps"] = std::int64_t{320};
        settings_.setOutput("mp3", std::move(chosen));
        edited(true);
    };
    std::vector<Choice> values;
    if (vbr)
        for (int q = 0; q <= 9; ++q) values.push_back({std::to_string(q), "V" + std::to_string(q)});
    else
        for (int b : {32, 40, 48, 56, 64, 80, 96, 112, 128, 160, 192, 224, 256, 320})
            values.push_back({std::to_string(b), std::to_string(b) + " kbps"});
    renderCaption(row, "render.mp3.value.label", vbr ? "Quality" : "Bitrate", 50);
    row.emplace<ui::Dropdown>("render.mp3.value", values,
                              std::to_string(json::integer(mp3, key, usual)))
        .onChange = [this, key](const std::string& value) {
        json::Value chosen = member(settings_.output(), "mp3");
        chosen[key] = static_cast<std::int64_t>(std::stoi(value));
        settings_.setOutput("mp3", std::move(chosen));
        edited();
    };
}

// ------------------------------------------------------------------ what is done to it

void RenderDialog::buildLoudness(ui::Node& body) {
    const json::Value& normalize = member(settings(), "normalize");
    const std::string mode = json::text(normalize, "mode", "none");
    const bool on = mode != "none", lufs = mode.starts_with("lufs");
    const double target = json::number(normalize, "target", -14);
    const json::Value* limit = settings().find("limit_true_peak_db");
    const bool limited = limit && limit->isNumber();
    const bool report = json::flag(settings(), "report");
    auto& fold =
        body.emplace<ui::FoldSection>("render.loudness", "Loudness", on || limited || report);
    std::string summary;
    if (on) summary = signedText(target) + (lufs ? " LUFS" : " dB");
    if (limited) summary += (on ? ", " : "") + signedText(limit->asDouble()) + " dBTP";
    fold.setSummary(summary.empty() ? "off" : summary);
    fold.onToggle = [this](bool) { root_.relayout(); };

    auto& first = renderRow(fold.body(), "render.normalize.row");
    renderCaption(first, "render.normalize.label", "Normalize", 70);
    auto& kind =
        first.emplace<ui::Dropdown>("render.normalize",
                                    std::vector<Choice>{{"none", "Off"},
                                                        {"lufs_i", "Integrated loudness (LUFS-I)"},
                                                        {"lufs_s", "Loudest 3 s (LUFS-S)"},
                                                        {"lufs_m", "Loudest 400 ms (LUFS-M)"},
                                                        {"peak", "Sample peak"},
                                                        {"true_peak", "True peak"},
                                                        {"rms", "RMS"}},
                                    mode);
    kind.quiet = settings_.fromDefault("normalize");
    kind.onChange = [this](const std::string& v) {
        // The page is not built again when a target is typed.
        const double typed = json::number(member(settings(), "normalize"), "target", -14);
        // A target that makes no sense for the new kind becomes its usual one.
        std::optional<double> usual;
        if (v.starts_with("lufs") && typed > -5) usual = -14;
        if ((v == "peak" || v == "true_peak") && typed < -12) usual = -1;
        if (v == "rms" && (typed < -40 || typed > -6)) usual = -20;
        settings_.forget("render.target");
        if (usual) settings_.set("normalize", "target", *usual);
        setField("render.normalize", v);
    };
    if (on) {
        renderCaption(first, "render.target.label", "Target", 44);
        std::vector<Choice> targets{{"-1", "−1"}, {"-0.1", "−0.1"}};
        if (lufs)
            targets = {{"-14", "−14 (Spotify, YouTube)"},
                       {"-16", "−16 (Apple Music, podcasts)"},
                       {"-23", "−23 (EBU R128)"},
                       {"-24", "−24 (ATSC A/85)"}};
        if (mode == "rms") targets = {{"-20", "−20"}, {"-16", "−16"}};
        auto& field = first.emplace<ui::EditableDropdown>(
            "render.target", targets, settings_.shown("render.target", compact(target)));
        field.layout.width = ui::SizeRule::fixed(90);
        field.onChange = [this](const std::string& v) { setField("render.target", v); };
        quietNote(first, "render.target.unit", lufs ? "LUFS" : "dB");
    }

    auto& second = renderRow(fold.body(), "render.normalize.opts");
    auto& reduce = second.emplace<ui::Checkbox>("render.only_reduce", "Only turn down",
                                                json::flag(normalize, "only_reduce"));
    reduce.enabled = on;
    reduce.onToggle = [this](bool v) {
        settings_.set("normalize", "only_reduce", v);
        edited();
    };
    if (source() == Source::Stems) {
        auto& shared = second.emplace<ui::Checkbox>(
            "render.scope", "Same gain for every stem (from the master mix)",
            json::text(normalize, "scope") == "master");
        shared.enabled = on;
        shared.onToggle = [this](bool v) {
            settings_.set("normalize", "scope", v ? "master" : "file");
            edited();
        };
    }

    auto& third = renderRow(fold.body(), "render.limit.row");
    third.emplace<ui::Checkbox>("render.limit.on", "Limit true peak to", limited).onToggle =
        [this](bool v) {
            settings_.forget("render.limit");
            settings_.set("limit_true_peak_db", v ? json::Value(-1.0) : json::Value());
            edited(true);
        };
    auto& ceiling = third.emplace<ui::EditableDropdown>(
        "render.limit",
        std::vector<Choice>{{"-1", "−1"}, {"-0.5", "−0.5"}, {"-0.1", "−0.1"}, {"-2", "−2"}},
        settings_.shown("render.limit", limited ? compact(limit->asDouble()) : std::string()));
    ceiling.layout.width = ui::SizeRule::fixed(90);
    ceiling.onChange = [this](const std::string& v) { setField("render.limit", v); };
    quietNote(third, "render.limit.unit", "dBTP");
    third.emplace<ui::Checkbox>("render.report", "Write a loudness report", report).onToggle =
        [this](bool v) {
            settings_.set("report", v);
            edited();
        };
}

void RenderDialog::buildProcessing(ui::Node& body) {
    const json::Value& trim = member(settings(), "trim");
    const bool trims = json::flag(trim, "start") || json::flag(trim, "end");
    const bool seamless = json::flag(settings(), "seamless_loop") && !performs();
    const bool quality = json::text(settings(), "plugin_quality") == "export";
    auto& fold = body.emplace<ui::FoldSection>("render.processing", "Processing",
                                               trims || seamless || quality);
    std::string summary;
    for (const auto& [on, name] : {std::pair{trims, "trim"},
                                   {seamless, "seamless loop"},
                                   {quality, "plug-ins at file quality"}})
        if (on) summary += (summary.empty() ? "" : ", ") + std::string(name);
    fold.setSummary(summary.empty() ? "off" : summary);
    fold.onToggle = [this](bool) { root_.relayout(); };
    auto& row = renderRow(fold.body(), "render.trim.row");
    for (const auto& [id, edge, label] : {std::tuple{"render.trim.start", "start", "Trim start"},
                                          std::tuple{"render.trim.end2", "end", "Trim end"}})
        row.emplace<ui::Checkbox>(id, label, json::flag(trim, edge)).onToggle =
            [this, side = std::string(edge)](bool v) {
                settings_.set("trim", side, v);
                edited(true);
            };
    renderCaption(row, "render.threshold.label", "below (dBFS)", 70);
    auto& threshold = row.emplace<ui::EditableDropdown>(
        "render.threshold", std::vector<Choice>{{"-60", "−60"}, {"-70", "−70"}, {"-50", "−50"}},
        settings_.shown("render.threshold", compact(json::number(trim, "threshold_db", -60))));
    threshold.layout.width = ui::SizeRule::fixed(90);
    threshold.onChange = [this](const std::string& v) { setField("render.threshold", v); };
    auto& loop = fold.body().emplace<ui::Checkbox>(
        "render.seamless", "Seamless loop (fold the tail into the start)", seamless);
    loop.onToggle = [this](bool v) {
        settings_.set("seamless_loop", v);
        edited(true);
    };
    if (performs()) disable(loop, "A performance plays once: no seamless loop");
    fold.body()
        .emplace<ui::Checkbox>("render.quality",
                               "Plug-ins at the quality they have for files (may sound different)",
                               quality)
        .onToggle = [this](bool v) {
        settings_.set("plugin_quality", v ? "export" : "as_played");
        edited(true);
    };
}

void RenderDialog::buildMetadata(ui::Node& body) {
    const json::Value& metadata = member(settings(), "metadata");
    const bool any = metadata.size() > 0;
    auto& fold = body.emplace<ui::FoldSection>("render.metadata", "Metadata", any);
    fold.setSummary(any ? json::text(metadata, "title", "set") : "none");
    fold.onToggle = [this](bool) { root_.relayout(); };
    std::set<std::string> formats;
    for (std::size_t i = 0; i < settings_.outputs(); ++i)
        formats.insert(json::text(settings_.output(i), "format"));
    // Which of the chosen formats cannot hold a member (render.md).
    auto missing = [&](const std::string& key) {
        std::string out;
        for (const auto& format : formats)
            if ((format == "aiff" && key != "title" && key != "artist" && key != "comment") ||
                (format == "wav" && (key == "isrc" || key == "cover")))
                out += (out.empty() ? "not in " : ", ") + formatLabel(format);
        return out;
    };
    auto note = [&](ui::Node& row, const std::string& id, const std::string& key) {
        row.emplace<ui::Label>(id + ".note", missing(key), ui::Font::Ui, "caption", "ink-faint");
    };
    constexpr const char* kTokens = "tokens allowed, e.g. {project}";
    for (const auto& [key, label, hint] : {std::tuple{"title", "Title", kTokens},
                                           {"artist", "Artist", kTokens},
                                           {"album", "Album", kTokens},
                                           {"track_number", "Track number", kTokens},
                                           {"date", "Date", "YYYY or YYYY-MM-DD"},
                                           {"genre", "Genre", kTokens},
                                           {"isrc", "ISRC", "e.g. USRC17607839"},
                                           {"comment", "Comment", kTokens}}) {
        const std::string id = "render.meta." + std::string(key);
        auto& row = renderRow(fold.body(), id + ".row");
        renderCaption(row, id + ".label", label, 90);
        const json::Value* value = metadata.find(key);
        auto& field = row.emplace<ui::TextField>(
            id,
            settings_.shown(id, !value              ? std::string()
                                : value->isString() ? value->asString()
                                                    : compact(value->asDouble())),
            hint);
        field.layout.width = ui::SizeRule::fixed(320);
        field.onChange = [this, id](const std::string& t) { setField(id, t); };
        note(row, id, key);
    }
    auto& cover = renderRow(fold.body(), "render.cover.row");
    renderCaption(cover, "render.cover.label", "Cover", 90);
    cover.emplace<ui::Label>("render.cover", json::text(metadata, "cover", "none"), ui::Font::Mono,
                             "caption", "ink");
    cover.emplace<ui::Button>("render.cover.choose", "Choose…", [this] {
        if (auto choose = onChooseCover) choose();
    });
    cover.emplace<ui::Button>("render.cover.clear", "Clear", [this] { setCover(""); });
    note(cover, "render.cover", "cover");
    auto& flags = renderRow(fold.body(), "render.meta.flags");
    for (const auto& [key, label] : {std::pair{"bwf", "Write BWF timecode and loudness (WAV)"},
                                     {"markers", "Embed markers and regions (WAV, AIFF)"}})
        flags
            .emplace<ui::Checkbox>("render.meta." + std::string(key), label,
                                   json::flag(metadata, key))
            .onToggle = [this, tag = std::string(key)](bool on) {
            settings_.set("metadata", tag, on ? json::Value(true) : json::Value());
            edited();
        };
}

void RenderDialog::buildAfter(ui::Node& body) {
    body.emplace<ui::Section>("render.h.after", "After render", ui::Icon::Check);
    auto& row = renderRow(body, "render.after.row");
    row.emplace<ui::Checkbox>("render.add", "Add to project", addToProject()).onToggle =
        [this](bool on) {
            settings_.set("add_to_project", on);
            edited();
        };
    row.emplace<ui::Checkbox>("render.open_folder", "Open folder when done",
                              preferences_.values().renderOpenFolder)
        .onToggle = [this](bool on) {
        if (auto saved = preferences_.change([on](Preferences& p) { p.renderOpenFolder = on; });
            !saved)
            commands_.notices().error(saved.error(), "Preferences");
    };
}

// ------------------------------------------------------------------ the footer

void RenderDialog::buildFooter(ui::Node& page) {
    diagnostic_ = &page.emplace<ui::Label>("render.diagnostic", refusalText_, ui::Font::Ui,
                                           "caption", "meter-clip");
    diagnostic_->layout.width = ui::SizeRule::fraction();
    diagnostic_->layout.padding = ui::Insets::xy(16, 0);
    // Both lists can run to many files: they scroll, and the commands stay.
    auto& review = page.emplace<FileReview>();
    auto& next = review.emplace<ui::Node>("render.next");
    next.layout.dir = ui::Layout::Dir::Column;
    next.emplace<ui::Section>("render.next.title", "Output preview", ui::Icon::File);
    previewBlock_ =
        &next.emplace<ui::ScrollView>("render.preview.scroll")
             .content()
             .emplace<ui::TextBlock>("render.preview", "", ui::Font::Mono, "small", "ink");
    auto& previous = review.emplace<ui::Node>("render.previous");
    previous.layout.dir = ui::Layout::Dir::Column;
    previous.emplace<ui::Section>("render.previous.title", "Last render", ui::Icon::History);
    resultsBlock_ =
        &previous.emplace<ui::ScrollView>("render.results.scroll")
             .content()
             .emplace<ui::TextBlock>("render.results", "", ui::Font::Mono, "caption", "ink-quiet");
    resultsRow_ = &renderRow(previous, "render.results.files", 28);
    auto& actions = page.emplace<ui::CommandRow>("render.actions", 50);
    actions.layout.padding = ui::Insets::xy(14, 8);
    queueButton_ = &actions.emplace<ui::Button>("render.queue", "Queue", [this] { openQueue(); });
    queueButton_->icon = ui::Icon::Track;
    actions.emplace<ui::Button>("render.queue.add", "Add to queue", [this] { addToQueue(); }).icon =
        ui::Icon::Plus;
    auto& saveDefault = actions.emplace<ui::Button>("render.default", "Save as default", [this] {
        if (auto saved = saveAsDefault(); !saved)
            showRefusal(
                words(saved.error(), "The preset could not be saved.", RenderAction::Preset));
    });
    saveDefault.quiet = true;
    saveDefault.icon = ui::Icon::Save;
    actions.compact(saveDefault);
    actions.compact(*queueButton_);
    status_ = &actions.emplace<ui::Label>("render.status", statusText_, ui::Font::Ui, "caption",
                                          "ink-quiet");
    status_->layout.width = ui::SizeRule::fraction();
    renderButton_ = &actions.emplace<ui::Button>("render.run", "Render", [this] { run(); });
    renderButton_->primary = true;
    renderButton_->icon = ui::Icon::Export;
    renderButton_->layout.height = ui::SizeRule::fixed(34);
    renderButton_->layout.minWidth = 136;
}

}  // namespace supple::gui
