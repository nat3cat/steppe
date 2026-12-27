// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "mixer/routing_matrix.h"

#include <algorithm>
#include <array>
#include <cstdio>
#include <iterator>

#include "mixer/routing_grid.h"
#include "mixer/strip_learn.h"
#include "supple/ui/popup.h"
#include "supple/ui/widgets.h"
#include "supple/views/control_names.h"

namespace supple::gui {
namespace {

// The send controls' row: a right-click there is the row's (`onContext`
// says whether it used it); the controls take only the left button.
class ControlRow : public ui::Node {
  public:
    explicit ControlRow(std::string id) : Node(std::move(id)) {}
    std::function<bool(ui::Point)> onContext;
    bool onPointer(const ui::PointerEvent& e) override {
        return e.type == ui::PointerEvent::Type::Down && e.button == 3 && onContext &&
               onContext(e.pos);
    }
};

// Where in the source's strip a send taps, and what the button says.
struct Tap {
    const char* id;
    const char* value;
    const char* audio;
    const char* midi;
};
constexpr std::array kTaps = {Tap{"routing.tap.post", "post_fader", "Post", "Post-fader"},
                              Tap{"routing.tap.pre", "pre_fader", "Pre", "Post-FX"},
                              Tap{"routing.tap.prefx", "pre_fx", "Pre-FX", "Pre-FX"}};

std::string levelText(double db) {
    if (db <= ui::kFaderSilenceDb) return "-inf dB";
    char buf[32];
    std::snprintf(buf, sizeof buf, "%.1f dB", db);
    return buf;
}

std::string counted(std::size_t n, const char* what) {
    return std::to_string(n) + " " + what + (n == 1 ? "" : "s");
}

void append(std::string& list, const std::string& item) {
    if (!item.empty()) list += (list.empty() ? "" : "; ") + item;
}

json::Value channelMap(const std::vector<int>& from, const std::vector<int>& to) {
    auto list = [](const std::vector<int>& channels) {
        json::Value out = json::Value::array();
        for (int n : channels) out.push_back(static_cast<std::int64_t>(n));
        return out;
    };
    return json::Value::object({{"from", list(from)}, {"to", list(to)}});
}

}  // namespace

// --- the window ----------------------------------------------------------------------

RoutingMatrix::RoutingMatrix(FloatingPanel& panel, AppActions& actions)
    : panel_(panel),
      actions_(actions),
      app_(actions.app()),
      commands_(app_, actions.dispatcher(), notices_) {
    notices_.onError = [this](const std::string& text) { say(text); };
    // What an edit did besides, such as a modulation route it removed: here
    // and in the main window.
    notices_.onSay = [this](const std::string& text) {
        say(text);
        actions_.commands().notices().say(text);
    };
    notices_.onLog = [this](const std::string& text) {
        if (const auto& log = actions_.commands().notices().onLog) log(text);
    };
    actions_.addUi("ui.routing", "View: routing matrix", [this] { open(); });
    const std::tuple<const char*, const char*, RoutingMode> views[] = {
        {"ui.routing.hardware", "View: hardware MIDI routing matrix", RoutingMode::HardwareMidi},
        {"ui.routing.hardware_audio", "View: hardware audio routing matrix",
         RoutingMode::HardwareAudio},
        {"ui.routing.midi", "View: MIDI routing matrix", RoutingMode::Midi}};
    for (const auto& [id, title, mode] : views)
        actions_.addUi(id, title, [this, mode] {
            setMode(mode);
            open();
        });
}

RoutingMatrix::~RoutingMatrix() { close(); }

ui::Node* RoutingMatrix::grid() const { return grid_; }

ui::Point RoutingMatrix::cellCentre(std::size_t row, std::size_t column) const {
    return grid_ ? grid_->centre(row, column) : ui::Point{};
}

void RoutingMatrix::open(std::optional<ui::Rect> anchor) {
    if (isOpen()) {
        panel_.raise();
        return;
    }
    if (auto ready = panel_.ensure(); !ready) {
        actions_.commands().notices().error(ready.error());
        return;
    }
    auto panel = std::make_unique<ui::Node>("routing");
    panel->layout.dir = ui::Layout::Dir::Column;
    panel->layout.width = ui::SizeRule::fraction();
    panel->layout.height = ui::SizeRule::fraction();
    panel->layout.gap = 6;
    addHeader(*panel);
    addGrid(*panel);
    addDetails(*panel);
    status_ = &panel->emplace<ui::Label>("routing.status", "", ui::Font::Ui, "small", "ink-quiet");
    status_->layout.height = ui::SizeRule::fixed(25);
    status_->layout.width = ui::SizeRule::fraction();
    status_->layout.padding = {12, 0, 12, 6};
    panel_.open(
        std::move(panel),
        [this] {
            grid_ = nullptr;
            details_ = controls_ = nullptr;
            status_ = sendTitle_ = volumeText_ = panText_ = nullptr;
            volume_ = nullptr;
            pan_ = nullptr;
            splitAudio_ = add_ = remove_ = nullptr;
            channels_ = midiFrom_ = midiTo_ = phase_ = mute_ = nullptr;
            tabs_.clear();
            taps_.clear();
            clearSelection();
        },
        anchor);
    if (auto loaded = reload(); !loaded) say(loaded.error().message);
    root().focus(grid_);
}

void RoutingMatrix::addHeader(ui::Node& panel) {
    auto& header = panel.emplace<ui::PanelBar>("routing.header", 46);
    header.layout.gap = 4;
    auto& title = header.emplace<ui::Heading>("routing.title", ui::Icon::Routing, "Routing");
    title.layout.width = ui::SizeRule::fraction();
    panel_.setTitle(title.text());
    // A click on the lit tab keeps it lit: the switch always shows one mode.
    auto tab = [&](RoutingMode mode, const char* id, const char* label, ui::Icon icon,
                   float width) {
        auto& button =
            header.emplace<ui::Toggle>(id, label, "accent", [this, mode](bool) { setMode(mode); });
        button.tab = true;
        button.icon = icon;
        button.layout.width = ui::SizeRule::fixed(width);
        button.layout.height = ui::SizeRule::fixed(30);
        button.setOn(mode == mode_);
        tabs_.emplace_back(mode, &button);
    };
    tab(RoutingMode::Audio, "routing.mode.audio", "Audio", ui::Icon::Audio, 86);
    tab(RoutingMode::Midi, "routing.mode.midi", "MIDI", ui::Icon::Midi, 86);
    tab(RoutingMode::HardwareMidi, "routing.mode.hardware", "Hardware MIDI", ui::Icon::Cable, 150);
    tab(RoutingMode::HardwareAudio, "routing.mode.hardware_audio", "Hardware Audio",
        ui::Icon::Listen, 150);
    header.emplace<ui::Button>("routing.close", "Close", [this] { close(); })
        .symbol(ui::Icon::Close);
}

void RoutingMatrix::addGrid(ui::Node& panel) {
    GridHooks hooks;
    hooks.tint = [this](const ui::Theme& t, const std::string& id) -> std::optional<ui::Color> {
        const auto key = model::Id::parse(id);
        const auto* track = key ? app_.head().tracks.find(*key) : nullptr;
        return track ? t.trackColor(track->color) : std::nullopt;
    };
    hooks.cell = [this](std::size_t row, std::size_t col, unsigned mods) {
        (void)clickCell(row, col, mods);
    };
    hooks.doubleCell = [this](std::size_t row, std::size_t col) {
        (void)doubleClickCell(row, col);
    };
    hooks.row = [this](std::size_t row, unsigned mods) { clickRow(row, mods); };
    hooks.column = [this](std::size_t col, unsigned mods) { clickColumn(col, mods); };
    hooks.rowContext = [this](std::size_t row, ui::Point p) {
        if (model_.hardwareAudio())
            root().openMenu("routing.audio.signal", audioSignalMenu(true, row), {p.x, p.y, 1, 1});
        else if (const auto& s = model_.sources[row]; s.type == "midi_input")
            portContext(false, s.name, p);
    };
    hooks.columnContext = [this](std::size_t col, ui::Point p) {
        if (model_.hardwareAudio())
            root().openMenu("routing.audio.signal", audioSignalMenu(false, col), {p.x, p.y, 1, 1});
        else if (const auto& d = model_.destinations[col]; d.kind == "midi_output")
            portContext(true, d.name, p);
    };
    hooks.all = [this] { selectAll(); };
    hooks.remove = [this] { (void)removeSelected(); };
    hooks.selected = [this](std::size_t row, std::size_t col) { return isSelected(row, col); };
    hooks.hover = [this](std::optional<MatrixModel::At> cell) {
        status_->setText(cell ? hoverText(cell->row, cell->col) : status());
    };
    grid_ = &panel.emplace<RoutingGrid>(model_, std::move(hooks));
}

void RoutingMatrix::addDetails(ui::Node& panel) {
    details_ = &panel.emplace<ui::Node>("routing.details");
    details_->layout.dir = ui::Layout::Dir::Column;
    details_->layout.height = ui::SizeRule::fixed(62);
    details_->layout.gap = 6;
    details_->layout.padding = ui::Insets::xy(12, 0);
    // First row: what is selected, and Add / Remove.
    auto& top = details_->emplace<ui::Node>("routing.details.top");
    sendTitle_ = &top.emplace<ui::Label>("routing.send", "", ui::Font::UiBold, "small");
    sendTitle_->layout.width = ui::SizeRule::fraction();
    splitAudio_ = &top.emplace<ui::Button>("routing.audio.split", "Split all into L/R", [this] {
        splitAllAudio(std::ranges::any_of(model_.sources, &MatrixModel::Source::joined) ||
                      std::ranges::any_of(model_.destinations, &MatrixModel::Destination::joined));
    });
    splitAudio_->layout.width = ui::SizeRule::fixed(140);
    add_ = &top.emplace<ui::Button>("routing.add", "Add", [this] { (void)addSelected(); });
    remove_ =
        &top.emplace<ui::Button>("routing.remove", "Remove", [this] { (void)removeSelected(); });
    add_->icon = ui::Icon::Plus;
    remove_->icon = ui::Icon::Trash;
    // Second row: the selected sends' controls. A right-click on one learns a
    // MIDI control for it on every selected send (ADR-0027).
    auto& row = details_->emplace<ControlRow>("routing.details.controls");
    row.onContext = [this](ui::Point p) { return learnAt(p); };
    controls_ = &row;
    addControls(row);
    for (ui::Node* line : {static_cast<ui::Node*>(&top), controls_}) {
        line->layout.dir = ui::Layout::Dir::Row;
        line->layout.height = ui::SizeRule::fixed(28);
        line->layout.gap = 6;
        line->layout.align = ui::Layout::Align::Center;
    }
}

void RoutingMatrix::addControls(ui::Node& row) {
    for (const Tap& tap : kTaps)
        taps_.push_back(&row.emplace<ui::Button>(tap.id, tap.audio, [this, value = tap.value] {
            (void)setSends("Send tap", [&](const MatrixModel::Send&) {
                return json::Value::object({{"tap", value}});
            });
        }));
    // Level and pan: the strip's fader and pan control (a drag is one undo
    // step and records automation like the fader's).
    volume_ = &row.emplace<ui::Fader>("routing.volume", ui::Fader::Orientation::Horizontal);
    volume_->layout.width = ui::SizeRule::fixed(150);
    volume_->layout.height = ui::SizeRule::fixed(20);
    volume_->onChange = [this](double db, ui::Gesture g) { adjust(true, db, g); };
    volumeText_ =
        &row.emplace<ui::Label>("routing.volume.value", "", ui::Font::Mono, "caption", "ink-quiet");
    volumeText_->layout.width = ui::SizeRule::fixed(58);
    pan_ = &row.emplace<ui::PanControl>("routing.pan");
    pan_->layout.width = ui::SizeRule::fixed(90);
    pan_->layout.height = ui::SizeRule::fixed(18);
    pan_->onChange = [this](double pan, ui::Gesture g) { adjust(false, pan, g); };
    panText_ =
        &row.emplace<ui::Label>("routing.pan.value", "", ui::Font::Mono, "caption", "ink-quiet");
    panText_->layout.width = ui::SizeRule::fixed(40);
    channels_ = &row.emplace<ui::Button>("routing.channels", "L/R", [this] { channelsMenu(); });
    channels_->layout.width = ui::SizeRule::fixed(96);
    midiFrom_ = &row.emplace<ui::Button>("routing.midi.from", "From channel: All",
                                         [this] { midiChannelMenu(true); });
    midiTo_ = &row.emplace<ui::Button>("routing.midi.to", "To channel: Original",
                                       [this] { midiChannelMenu(false); });
    phase_ = &row.emplace<ui::Button>("routing.phase", "ø", [this] {
        toggleSends("Send polarity", "phase_invert", &MatrixModel::Send::phaseInvert);
    });
    phase_->layout.width = ui::SizeRule::fixed(44);
    mute_ = &row.emplace<ui::Button>("routing.mute", "Mute", [this] {
        toggleSends("Send mute", "mute", &MatrixModel::Send::mute);
    });
}

void RoutingMatrix::setMode(RoutingMode mode) {
    const bool changed = std::exchange(mode_, mode) != mode;
    for (const auto& [m, tab] : tabs_) tab->setOn(m == mode);
    if (!changed) return;
    clearSelection();
    message_.clear();
    if (!isOpen()) return;
    if (auto loaded = reload(); !loaded) say(loaded.error().message);
}

Status RoutingMatrix::reload() {
    // The hardware audio view is of tracks: route.matrix gives it their order.
    const char* view =
        routingModeName(mode_ == RoutingMode::HardwareAudio ? RoutingMode::Audio : mode_);
    auto matrix = commands_.tryRun("route.matrix", json::Value::object({{"mode", view}}));
    if (!matrix) return std::move(matrix).error();
    const char* other = mode_ == RoutingMode::HardwareAudio ? "engine.inputs" : "route.list";
    auto rest = commands_.tryRun(other);
    if (!rest) return std::move(rest).error();
    audioDevice_ = audioDevice();
    model_ = mode_ == RoutingMode::HardwareAudio
                 ? readHardwareAudio(app_.view(), *matrix, *rest, audioDevice_, audioSplits_)
                 : readSends(mode_, *matrix, *rest);
    projectGeneration_ = app_.projectGeneration();
    version_ = app_.head().version;
    midiPreferencesRevision_ = app_.midiPreferencesRevision();
    // Cells whose strips went go from the selection.
    std::erase_if(selection_, [&](const Cell& c) { return !locate(c); });
    if (anchor_ && !locate(*anchor_)) anchor_.reset();
    if (!isOpen()) return {};
    grid_->modelChanged();
    refresh();
    status_->setText(status());
    return {};
}

void RoutingMatrix::idsMoved() {
    // A strip or a module, with a side ("tr_3:L"), or a device's port. One that isn't here leaves
    // a name that no line has.
    const auto renamed = [&](const std::string& name) {
        const auto end = std::min(name.find(':'), name.size());
        const auto id = model::Id::parse(std::string_view(name).substr(0, end));
        if (!id) return name;
        const auto now = ids_.now(*id);
        return now ? now->str() + name.substr(end) : std::string();
    };
    const auto cell = [&](const Cell& c) {
        return Cell{renamed(c.source), c.pair, renamed(c.destination)};
    };
    std::set<Cell> cells;
    for (const Cell& c : selection_) cells.insert(cell(c));
    selection_ = std::move(cells);
    if (anchor_) anchor_ = cell(*anchor_);
    std::set<std::string> splits;
    for (const std::string& signal : audioSplits_)
        if (auto now = renamed(signal); !now.empty()) splits.insert(std::move(now));
    audioSplits_ = std::move(splits);
    dragStart_.clear();
    if (!isOpen()) return;
    root().closeMenus();
    root().releaseWithin(details_);
}

void RoutingMatrix::sync() {
    if (ids_.moved()) idsMoved();
    if (!isOpen()) return;
    if (app_.projectGeneration() != projectGeneration_ || app_.head().version != version_ ||
        app_.midiPreferencesRevision() != midiPreferencesRevision_ ||
        (mode_ == RoutingMode::HardwareAudio && audioDevice() != audioDevice_))
        (void)reload();
    if (auto now = liveAutomation_.read(); now != automated_) {
        automated_ = std::move(now);
        showTitle();
        showSend();
    }
}

// --- what it says --------------------------------------------------------------------

std::string RoutingMatrix::status() const {
    if (!message_.empty()) return message_;
    if (mode_ == RoutingMode::HardwareAudio)
        return "Hardware inputs → channel input · masters → hardware outputs · right-click headers "
               "to split/join";
    return std::to_string(model_.sends.size()) +
           " sends · click to select (Ctrl, Shift, a row or column name: more), "
           "double-click to send";
}

void RoutingMatrix::say(std::string message) {
    message_ = std::move(message);
    if (status_) status_->setText(status());
}

std::string RoutingMatrix::channelsText(const MatrixModel::Send& x) {
    if (x.mono) return "Mono";
    if (x.mapFrom.empty()) return "L/R";
    using V = std::vector<int>;
    const V &from = x.mapFrom, &to = x.mapTo;
    if (from == V{1, 2} && to == V{2, 1}) return "Swap R/L";
    if (from == V{1, 1} && to == V{1, 2}) return "L to both";
    if (from == V{2, 2} && to == V{1, 2}) return "R to both";
    if (from == V{1} && to == V{1}) return "L only";
    if (from == V{2} && to == V{2}) return "R only";
    // Auxiliary channels (ADR-0020): a pair to a pair, or a last odd one.
    if (from.size() == 2 && to.size() == 2 && to[1] == to[0] + 1 &&
        (from[1] == from[0] + 1 || from[1] == from[0]))
        return MatrixModel::pairText(from[0], from[1] == from[0] ? 1 : 2) + "→" +
               MatrixModel::pairText(to[0], 2);
    return "Custom map";
}

std::string RoutingMatrix::hoverText(std::size_t row, std::size_t col) const {
    const auto& s = model_.sources[row];
    const auto& d = model_.destinations[col];
    const std::string pair = (s.pair != 1 ? s.strip + " " + s.name : s.label()) + " → " + d.label();
    const auto sends = model_.sendsAt(row, col);
    const MatrixModel::Send* send = sends.empty() ? nullptr : sends.front();
    const std::string& why = model_.blocked(row, col);
    if (model_.hardwareAudio()) {
        std::string text = "double-click to assign";
        if (send) {
            text = send->audioDescription.empty() ? "assigned" : send->audioDescription;
            append(text, send->warning);
            if (!send->matchesCell) append(text, "double-click to assign the pair");
        } else if (!why.empty()) {
            text = "not allowed — " + why;
        }
        if (!send || !send->matchesCell) append(text, inputReplacement(s, d));
        if (!send && s.type == "master" && !s.side && d.deviceChannels.size() == 1)
            append(text, "mono output (L+R)/2");
        if (!send && s.type == "audio_input" && !d.side && s.deviceChannels.size() == 1)
            append(text, "mono input feeds both L and R");
        return pair + ": " + text;
    }
    // A rack send follows its home channel's mute and solo (ADR-0062).
    std::string home;
    if (s.type == "rack_out" && !s.track.empty()) {
        home = s.track;
        for (const auto& x : model_.sources)
            if (x.id == s.track && x.pair == 1) home = x.label();
        home = "; follows " + home + "'s mute and solo";
    }
    if (send && send->allInputs) return pair + ": All inputs (*) — one shared assignment";
    if (send) {
        const MatrixModel::Send now = played(*send);
        return pair + ": " + levelText(now.volumeDb) + (home.empty() ? ", " + send->tap : "") +
               (now.mute ? ", muted" : "") + home + " — click to select";
    }
    if (!why.empty()) return pair + ": not allowed — " + why;
    if (model_.parentAt(row, col))
        return pair + (s.parentSend ? ": the parent send, on — double-click to turn it off"
                                    : ": the parent send, off — double-click to turn it on");
    std::string text = "double-click to send" + home;
    append(text, inputReplacement(s, d));
    return pair + ": " + text;
}

void RoutingMatrix::refresh() {
    grid_->invalidate();
    const bool device = model_.hardwareAudio(), midi = model_.midi();
    bool addable = false, removable = !chosen().empty();
    for (const Cell& c : selection_)
        if (const auto at = locate(c)) {
            const bool parent = model_.parentAt(at->row, at->col);
            const bool on = model_.sources[at->row].parentSend;
            addable = addable || (model_.sendsAt(at->row, at->col).empty() &&
                                  (parent ? !on : model_.blocked(at->row, at->col).empty()));
            removable = removable || (parent && on);
        }
    add_->enabled = add_->primary = addable;
    remove_->enabled = removable;
    splitAudio_->visible = device;
    splitAudio_->enabled = model_.hasStereoSignals();
    splitAudio_->setText(
        std::ranges::none_of(model_.sources, &MatrixModel::Source::joined) &&
                std::ranges::none_of(model_.destinations, &MatrixModel::Destination::joined)
            ? "Join all"
            : "Split all into L/R");
    details_->layout.height = ui::SizeRule::fixed(device ? 28 : 62);
    controls_->visible = !device;
    for (ui::Node* widget :
         std::initializer_list<ui::Node*>{volume_, pan_, volumeText_, panText_, channels_, phase_})
        widget->visible = !midi && !device;
    midiFrom_->visible = midiTo_->visible = midi;
    showTitle();
    showSend();
    root().relayout();
}

void RoutingMatrix::showTitle() {
    auto nameOf = [&](const std::string& id) {
        for (const auto& s : model_.sources)
            if (s.id == id) return s.label();
        for (const auto& d : model_.destinations)
            if (d.id == id) return d.label();
        return id;
    };
    const std::string cells = counted(selection_.size(), "cell") + " selected";
    const auto sends = chosen().size();
    const auto* x = shown();
    const bool muted = x && played(*x).mute;
    if (model_.hardwareAudio())
        return sendTitle_->setText(selection_.empty() ? "Select input/output assignments" : cells);
    if (selection_.empty())
        return sendTitle_->setText("Select a route to adjust its level, pan and channels");
    if (selection_.size() == 1 && !x) {
        const Cell& c = *selection_.begin();
        return sendTitle_->setText(nameOf(c.source) + " → " + nameOf(c.destination) +
                                   ": no send (double-click or Add)");
    }
    if (sends != 1) return sendTitle_->setText(cells + ", " + counted(sends, "send"));
    std::string from = nameOf(x->from);
    for (const auto& s : model_.sources)  // an auxiliary pair's send: its row's name
        if (s.id == x->from && s.pair != 1 && s.pair == x->sourcePair())
            from = s.strip + " " + s.name;
    sendTitle_->setText(from + " → " + nameOf(x->to) + (muted ? " (muted)" : ""));
}

// The shown send's values; what several sends share is marked only when they
// all do.
void RoutingMatrix::showSend() {
    const auto sends = chosen();
    const auto* x = shown();
    const MatrixModel::Send now = x ? played(*x) : MatrixModel::Send{};
    auto all = [&](auto is) { return x && std::ranges::all_of(sends, is); };
    for (const auto& n : controls_->children()) n->enabled = x != nullptr;
    // A rack send has level and mute only.
    if (!model_.midi() && std::ranges::any_of(sends, &MatrixModel::Send::ofRack)) {
        for (ui::Node* widget : std::initializer_list<ui::Node*>{pan_, channels_, phase_})
            widget->enabled = false;
        for (ui::Button* tap : taps_) tap->enabled = false;
    }
    for (std::size_t i = 0; i < taps_.size(); ++i) {
        const Tap& tap = kTaps[i];
        const bool marked = all([&](const auto* y) { return y->tap == tap.value; });
        taps_[i]->setText(std::string(marked ? "• " : "") + (model_.midi() ? tap.midi : tap.audio));
    }
    if (!volume_->dragging()) {
        volume_->setValue(now.volumeDb);
        volumeText_->setText(x ? levelText(now.volumeDb) : "");
    }
    if (!pan_->dragging()) {
        pan_->setValue(now.pan);
        panText_->setText(x ? ui::panText(now.pan) : "");
    }
    const auto drawn = [&](const char* param) {
        const auto id = x ? model::Id::parse(x->id) : std::nullopt;
        return id && views::automated(automated_, *id, param);
    };
    namespace names = views::names;
    volume_->hint = drawn("volume") ? names::kVolumeAutomated : ui::Hint{};
    volumeText_->setColor(drawn("volume") ? "accent" : "ink-quiet");
    pan_->hint = drawn("pan") ? names::kPanAutomated : ui::Hint{};
    panText_->setColor(drawn("pan") ? "accent" : "ink-quiet");
    channels_->setText(x ? channelsText(*x) : "L/R");
    midiFrom_->setText("From channel: " + (x && x->midiFrom ? std::to_string(x->midiFrom) : "All"));
    midiTo_->setText("To channel: " + (x && x->midiTo ? std::to_string(x->midiTo) : "Original"));
    phase_->setText(all(&MatrixModel::Send::phaseInvert) ? "ø on" : "ø");
    mute_->setText(all([&](const auto* y) { return played(*y).mute; }) ? "Unmute" : "Mute");
}

// --- the selection -------------------------------------------------------------------

RoutingMatrix::Cell RoutingMatrix::cellAt(std::size_t row, std::size_t col) const {
    return {model_.sources[row].id, model_.sources[row].pair, model_.destinations[col].id};
}

std::optional<MatrixModel::At> RoutingMatrix::locate(const Cell& c) const {
    return model_.find(c.source, c.pair, c.destination);
}

bool RoutingMatrix::isSelected(std::size_t row, std::size_t col) const {
    return row < model_.sources.size() && col < model_.destinations.size() &&
           selection_.contains(cellAt(row, col));
}

std::vector<const MatrixModel::Send*> RoutingMatrix::chosen() const {
    std::vector<const MatrixModel::Send*> out;
    for (const Cell& c : selection_)
        if (const auto at = locate(c))
            for (const auto* x : model_.sendsAt(at->row, at->col))
                if (std::ranges::find(out, x->id, &MatrixModel::Send::id) == out.end())
                    out.push_back(x);
    return out;
}

const MatrixModel::Send* RoutingMatrix::shown() const {
    if (anchor_ && selection_.contains(*anchor_))
        if (const auto at = locate(*anchor_))
            if (const auto sends = model_.sendsAt(at->row, at->col); !sends.empty())
                return sends.front();
    const auto all = chosen();
    return all.empty() ? nullptr : all.front();
}

MatrixModel::Send RoutingMatrix::played(const MatrixModel::Send& send) const {
    MatrixModel::Send now = send;
    const auto id = model::Id::parse(send.id);
    const auto at = id ? automated_.find(*id) : automated_.end();
    if (at == automated_.end()) return now;
    const auto take = [&](const char* param, double own) {
        const auto value = at->second.find(param);
        return value == at->second.end() ? own : value->second;
    };
    now.volumeDb = take("volume", send.volumeDb);
    now.pan = take("pan", send.pan);
    now.mute = take("mute", send.mute ? 1 : 0) >= 0.5;
    return now;
}

std::vector<std::string> RoutingMatrix::selectedSends() const {
    std::vector<std::string> out;
    for (const auto* x : chosen()) out.push_back(x->id);
    return out;
}

std::optional<std::string> RoutingMatrix::selectedSend() const {
    const auto* x = shown();
    return x ? std::optional(x->id) : std::nullopt;
}

void RoutingMatrix::select(std::set<Cell> cells, std::optional<Cell> anchor) {
    message_.clear();
    selection_ = std::move(cells);
    if (anchor) anchor_ = std::move(anchor);
    if (isOpen()) refresh();
}

void RoutingMatrix::clearSelection() {
    selection_.clear();
    anchor_.reset();
    anchorLine_.reset();
}

Status RoutingMatrix::clickCell(std::size_t row, std::size_t col, unsigned mods) {
    if (row >= model_.sources.size() || col >= model_.destinations.size())
        return Error("gui.routing", "no such cell");
    const Cell c = cellAt(row, col);
    anchorLine_.reset();
    std::set<Cell> next = mods & ui::kCtrl ? selection_ : std::set<Cell>{};
    const auto from = (mods & ui::kShift) && anchor_ ? locate(*anchor_) : std::nullopt;
    if (from) {  // the rectangle from the anchor to here
        const auto [top, bottom] = std::minmax(from->row, row);
        const auto [left, right] = std::minmax(from->col, col);
        for (std::size_t r = top; r <= bottom; ++r)
            for (std::size_t k = left; k <= right; ++k) next.insert(cellAt(r, k));
        select(std::move(next), std::nullopt);
        return {};
    }
    if ((mods & ui::kCtrl) && selection_.contains(c))
        next.erase(c);
    else
        next.insert(c);
    select(std::move(next), c);
    return {};
}

void RoutingMatrix::clickRow(std::size_t row, unsigned mods) { clickLine(true, row, mods); }

void RoutingMatrix::clickColumn(std::size_t col, unsigned mods) { clickLine(false, col, mods); }

// A row's or a column's name: Shift takes the lines from the last one clicked,
// Ctrl adds the line, or takes it off when all of it is selected.
void RoutingMatrix::clickLine(bool row, std::size_t line, unsigned mods) {
    const std::size_t lines = row ? model_.sources.size() : model_.destinations.size();
    const std::size_t cells = row ? model_.destinations.size() : model_.sources.size();
    if (line >= lines) return;
    const bool ctrl = mods & ui::kCtrl, shift = mods & ui::kShift;
    std::size_t from = line;
    if (shift && anchorLine_ && anchorLine_->row == row)
        from = std::min(anchorLine_->index, lines - 1);
    else
        anchorLine_ = Line{row, line};
    auto cell = [&](std::size_t l, std::size_t k) { return row ? cellAt(l, k) : cellAt(k, l); };
    bool off = ctrl && !shift;
    for (std::size_t k = 0; k < cells; ++k) off = off && selection_.contains(cell(line, k));
    std::set<Cell> next = ctrl ? selection_ : std::set<Cell>{};
    const auto [first, last] = std::minmax(from, line);
    for (std::size_t l = first; l <= last; ++l)
        for (std::size_t k = 0; k < cells; ++k) {
            if (off)
                next.erase(cell(l, k));
            else
                next.insert(cell(l, k));
        }
    select(std::move(next), cells ? std::optional(cell(line, 0)) : std::nullopt);
}

void RoutingMatrix::selectAll() {
    std::set<Cell> next;
    for (std::size_t r = 0; r < model_.sources.size(); ++r)
        for (std::size_t k = 0; k < model_.destinations.size(); ++k) next.insert(cellAt(r, k));
    anchorLine_.reset();
    select(std::move(next), std::nullopt);
}

// --- edits ---------------------------------------------------------------------------

Result<json::Value> RoutingMatrix::exec(const std::string& command, json::Value args,
                                        const std::string& step) {
    auto r = commands_.tryRun(command, std::move(args), cmd::Origin::gui("gui", step));
    if (!r) notices_.error(r.error());
    return r;
}

Status RoutingMatrix::runAll(std::string_view label, const std::vector<Edit>& edits) {
    return commands_.tryTransact(label, [&]() -> Status {
        for (const auto& [command, args] : edits) SUPPLE_TRY(exec(command, args));
        return {};
    });
}

std::string RoutingMatrix::inputReplacement(const MatrixModel::Source& source,
                                            const MatrixModel::Destination& dest) const {
    const bool audio = source.type == "audio_input";
    if (dest.kind != "track" || (!audio && source.type != "midi_input")) return {};
    const auto id = model::Id::parse(audio ? dest.signal : dest.id);
    const auto session = app_.view();
    const auto* track = id ? session.tracks.find(*id) : nullptr;
    if (!track) return {};
    auto device = [](const std::string& name) { return name.empty() ? "*" : name; };
    const auto* recorded =
        track->record.input ? session.routes.find(*track->record.input) : nullptr;
    const auto* played =
        track->record.midiInput ? session.routes.find(*track->record.midiInput) : nullptr;
    std::string previous;
    if (audio) {
        if (const auto* midi = model::midiInputRoute(session, *id); midi && midi->from.midiDevice)
            previous = "MIDI input " + device(*midi->from.midiDevice);
        else if (recorded && recorded->from.module)
            previous = model::moduleLabel(session, *recorded->from.module);
        else if (recorded && recorded->from.hwChannels && !dest.side &&
                 *recorded->from.hwChannels != source.deviceChannels)
            previous = "the current audio input";
    } else if (const auto* input = track->record.input ? recorded : played) {
        if (input->from.midiDevice && *input->from.midiDevice != source.name)
            previous = device(*input->from.midiDevice);
        else if (!input->from.midiDevice && input->from.module)
            previous = model::moduleLabel(session, *input->from.module);
        else if (!input->from.midiDevice && input->from.hwChannels)
            previous = "audio input";
    }
    return previous.empty() ? "" : dest.name + ": replaces " + previous;
}

RoutingMatrix::Edit RoutingMatrix::parentSend(const MatrixModel::Source& s, bool on) const {
    return {"track.set", json::Value::object({{"track", s.id}, {"parent_send", on}})};
}

RoutingMatrix::Edit RoutingMatrix::connection(const MatrixModel::Source& s,
                                              const MatrixModel::Destination& d) const {
    if (s.type == "midi_input")
        return {"track.set", json::Value::object({{"track", d.id}, {"record_midi", s.name}})};
    auto args = json::Value::object({{"from", s.id}});
    if (model_.midi()) args["midi"] = json::Value::object();
    if (d.kind == "midi_output")
        args["to_midi"] = d.name;
    else
        args[d.kind == "key" ? "fx" : "to"] = d.id;
    if (s.pair != 1)  // an auxiliary pair to the destination's main pair
        args["channels"] = channelMap({s.pair, s.width == 2 ? s.pair + 1 : s.pair}, {1, 2});
    return {"route.add", std::move(args)};
}

Status RoutingMatrix::doubleClickCell(std::size_t row, std::size_t col) {
    if (row >= model_.sources.size() || col >= model_.destinations.size())
        return Error("gui.routing", "no such cell");
    select({cellAt(row, col)}, cellAt(row, col));
    if (model_.hardwareAudio()) return editHardwareAudio(false, true);
    // A cell with a send: selected, as in either mode (Remove or Delete removes).
    if (!model_.sendsAt(row, col).empty()) return {};
    const auto& source = model_.sources[row];
    const auto& dest = model_.destinations[col];
    const bool parent = model_.parentAt(row, col);
    if (const std::string& why = model_.blocked(row, col); !parent && !why.empty()) {
        say("Not allowed: " + why);
        return Error("route.strip_type", why);
    }
    const std::string replaced = parent ? std::string() : inputReplacement(source, dest);
    auto [command, args] =
        parent ? parentSend(source, !source.parentSend) : connection(source, dest);
    if (auto r = exec(command, std::move(args)); !r) return std::move(r).error();
    SUPPLE_TRY(reload());
    say(replaced);
    return {};
}

Status RoutingMatrix::addSelected() {
    if (model_.hardwareAudio()) return editHardwareAudio(false);
    std::string replaced;
    std::vector<Edit> edits;
    for (const Cell& c : selection_) {
        const auto at = locate(c);
        if (!at || !model_.sendsAt(at->row, at->col).empty()) continue;
        const auto& s = model_.sources[at->row];
        const auto& d = model_.destinations[at->col];
        if (model_.parentAt(at->row, at->col)) {
            if (!s.parentSend) edits.push_back(parentSend(s, true));
        } else if (model_.blocked(at->row, at->col).empty()) {
            append(replaced, inputReplacement(s, d));
            edits.push_back(connection(s, d));
        }
    }
    if (edits.empty()) return {};
    SUPPLE_TRY(runAll(edits.size() == 1 ? "Add send" : "Add sends", edits));
    SUPPLE_TRY(reload());
    say(replaced);
    return {};
}

Status RoutingMatrix::removeSelected() {
    if (model_.hardwareAudio()) return editHardwareAudio(true);
    std::vector<Edit> edits;
    for (const auto* send : chosen()) {
        if (send->allInputs)
            for (std::size_t row = 0; row < model_.sources.size(); ++row)
                for (std::size_t col = 0; col < model_.destinations.size(); ++col)
                    for (const auto* x : model_.sendsAt(row, col))
                        if (x->id == send->id && !isSelected(row, col)) {
                            say("All inputs (*) is one assignment; select all its cells for this "
                                "channel, or replace its input");
                            return Error("gui.routing_all_inputs", message_, "/selection",
                                         "select all wildcard cells in the channel column");
                        }
        if (send->from.starts_with("midi_in:"))
            edits.emplace_back(
                "track.set", json::Value::object({{"track", send->to}, {"record_midi", nullptr}}));
        else
            edits.emplace_back("route.remove", json::Value::object({{"route", send->id}}));
    }
    for (const Cell& c : selection_)
        if (const auto at = locate(c); at && model_.parentAt(at->row, at->col))
            if (const auto& s = model_.sources[at->row]; s.parentSend)
                edits.push_back(parentSend(s, false));
    if (edits.empty()) return {};
    message_.clear();
    SUPPLE_TRY(runAll(edits.size() == 1 ? "Remove send" : "Remove sends", edits));
    return reload();
}

Status RoutingMatrix::editSends(const std::string& label, const SendEdit& each,
                                const std::string& step) {
    std::vector<json::Value> edits;
    for (const auto* x : chosen())
        if (auto args = each(*x)) {
            (*args)["route"] = x->id;
            edits.push_back(std::move(*args));
        }
    if (edits.empty()) return {};
    const auto apply = [&]() -> Status {
        for (auto& args : edits) SUPPLE_TRY(exec("route.set", args, step));
        return {};
    };
    SUPPLE_TRY(edits.size() == 1
                   ? apply()
                   : commands_.tryTransact(label, apply, cmd::Origin::gui("gui", step)));
    message_.clear();
    return {};
}

Status RoutingMatrix::setSends(const std::string& label, const SendEdit& each) {
    SUPPLE_TRY(editSends(label, each, {}));
    return reload();
}

// On for all unless all are on, then off for all.
void RoutingMatrix::toggleSends(const char* label, const char* field,
                                bool MatrixModel::Send::* flag) {
    const bool on = !std::ranges::all_of(
        chosen(), [&](const MatrixModel::Send* x) { return played(*x).*flag; });
    (void)setSends(label,
                   [&](const MatrixModel::Send&) { return json::Value::object({{field, on}}); });
}

void RoutingMatrix::adjust(bool level, double to, ui::Gesture g) {
    if (level)
        volumeText_->setText(levelText(to));
    else
        panText_->setText(ui::panText(to));
    if (g == ui::Gesture::Begin) {
        ++steps_;
        dragStart_.clear();
        for (const auto* x : chosen()) {  // from where they are seen
            const MatrixModel::Send now = played(*x);
            dragStart_[x->id] = level ? now.volumeDb : now.pan;
        }
        return;
    }
    if (g == ui::Gesture::End) {
        dragStart_.clear();
        (void)reload();
        return;
    }
    const auto* lead = shown();
    if (!lead) return;
    if (auto id = model::Id::parse(lead->id))
        actions_.controls().touchSend(*id, level ? "volume" : "pan");
    if (g == ui::Gesture::Move && dragStart_.contains(lead->id)) return dragSends(level, to, *lead);
    (void)setSends(level ? "Send level" : "Send pan", [&](const MatrixModel::Send&) {
        return json::Value::object({{level ? "volume_db" : "pan", to}});
    });
}

// A drag moves each send by as much as the shown one from where it began. A
// silent send stays silent, and all follow the shown one into silence.
void RoutingMatrix::dragSends(bool level, double to, const MatrixModel::Send& lead) {
    const double by = to - dragStart_.at(lead.id);
    const double silence = ui::kFaderSilenceDb;
    std::map<std::string, double> values;
    for (const auto* x : chosen()) {
        const auto start = dragStart_.find(x->id);
        double& value = values[x->id] = to;
        if (x->id == lead.id || start == dragStart_.end()) continue;
        if (!level)
            value = std::clamp(start->second + by, -100.0, 100.0);
        else if (to > silence)
            value = dragStart_.at(lead.id) <= silence || start->second <= silence
                        ? start->second
                        : std::clamp(start->second + by, silence, 12.0);
    }
    auto edit = [&](const MatrixModel::Send& x) {
        return json::Value::object({{level ? "volume_db" : "pan", values.at(x.id)}});
    };
    const std::string step = (level ? "routing.volume:" : "routing.pan:") + std::to_string(steps_);
    if (!editSends(level ? "Send level" : "Send pan", edit, step)) return;
    // Only these values changed: the matrix is read again when the drag ends.
    for (auto& x : model_.sends)
        if (const auto value = values.find(x.id); value != values.end())
            (level ? x.volumeDb : x.pan) = value->second;
    version_ = app_.head().version;
    showSend();
}

// How each send's output lands on its destination (route.set {channels,
// mono}).
void RoutingMatrix::channelsMenu() {
    const MatrixModel::Send* send = shown();
    if (!send) return;
    auto channelsOf = [this](const std::string& id) {
        const auto end = model::Id::parse(id);
        const model::Track* t = end ? app_.head().tracks.find(*end) : nullptr;
        const model::FxInstance* key = end ? app_.head().fx.find(*end) : nullptr;
        if (!key) return t ? std::max(2, t->channels) : 2;
        const auto channels = app_.fx().sidechainChannels(*key);
        return channels ? std::max(2, static_cast<int>(*channels)) : 2;
    };
    // The pair a send leaves from stays (its row): the stereo choices for the
    // main pair, then the destination's pairs as far as the shown send's has
    // them (its auxiliary channels). A choice goes to the selected sends from
    // the same pair whose destinations have those channels.
    const int pair = send->sourcePair();
    std::vector<ui::MenuItem> items;
    auto add = [&](const std::string& label, SendEdit edit) {
        items.push_back({.label = label, .run = [this, pair, edit = std::move(edit)] {
                             (void)setSends("Send channels", [&](const MatrixModel::Send& x) {
                                 return x.sourcePair() == pair ? edit(x) : std::nullopt;
                             });
                         }});
    };
    struct Choice {
        const char* label;
        std::vector<int> from, to;
        bool mono = false;
    };
    if (pair == 1)
        for (const Choice& c :
             {Choice{"L/R → L/R", {}, {}}, Choice{"Swap: L/R → R/L", {1, 2}, {2, 1}},
              Choice{"Left to both", {1, 1}, {1, 2}}, Choice{"Right to both", {2, 2}, {1, 2}},
              Choice{"Left only", {1}, {1}}, Choice{"Right only", {2}, {2}},
              Choice{"Mono (sum)", {}, {}, true}})
            add(c.label, [c](const MatrixModel::Send&) {
                return json::Value::object(
                    {{"channels", channelMap(c.from, c.to)}, {"mono", c.mono}});
            });
    const std::string from =
        MatrixModel::pairText(pair, pair + 1 <= channelsOf(send->from) ? 2 : 1);
    for (int b = pair == 1 ? 3 : 1; b + 1 <= channelsOf(send->to); b += 2)
        add(from + " → " + MatrixModel::pairText(b, 2),
            [pair, b, channelsOf](const MatrixModel::Send& x) -> std::optional<json::Value> {
                if (b + 1 > channelsOf(x.to)) return std::nullopt;
                const int last = pair + 1 <= channelsOf(x.from) ? pair + 1 : pair;
                return json::Value::object(
                    {{"channels", channelMap({pair, last}, {b, b + 1})}, {"mono", false}});
            });
    root().openMenu("routing.channels.menu", std::move(items), channels_->bounds());
}

void RoutingMatrix::midiChannelMenu(bool from) {
    const auto* send = shown();
    if (!send) return;
    const int current = from ? send->midiFrom : send->midiTo;
    std::vector<ui::MenuItem> items;
    for (int channel = 0; channel <= 16; ++channel)
        items.push_back(
            {.label = channel ? std::to_string(channel)
                      : from  ? "All"
                              : "Original",
             .run =
                 [this, from, channel] {
                     (void)setSends("MIDI send channel", [&](const MatrixModel::Send& x) {
                         auto midi =
                             json::Value::object({{"from_channel", from ? channel : x.midiFrom},
                                                  {"to_channel", from ? x.midiTo : channel}});
                         return json::Value::object({{"midi", std::move(midi)}});
                     });
                 },
             .checked = channel == current});
    root().openMenu("routing.midi.channels", std::move(items),
                    (from ? midiFrom_ : midiTo_)->bounds());
}

bool RoutingMatrix::learnAt(ui::Point p) {
    std::vector<std::pair<const ui::Node*, std::string>> controls = {{mute_, "mute"}};
    if (!model_.midi()) {
        controls.insert(controls.end(),
                        {{volume_, "volume"}, {pan_, "pan"}, {phase_, "phase_invert"}});
        for (std::size_t i = 0; i < taps_.size(); ++i)
            controls.emplace_back(taps_[i], std::string("tap:") + kTaps[i].value);
    }
    StripControl control;
    for (const auto* x : chosen())
        if (auto id = model::Id::parse(x->id)) control.objects.push_back(*id);
    if (control.objects.empty()) return false;
    for (const auto& [node, param] : controls)
        if (node->bounds().contains(p)) {
            control.param = param;
            openStripLearnMenu(root(), actions_, std::move(control), {p.x, p.y, 1, 1});
            return true;
        }
    return false;
}

}  // namespace supple::gui
