// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "plugins/plugin_browser.h"
#include <supple/base/paths.h>

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <tuple>

#include "supple/product.h"
#include "supple/ui/list.h"
#include "supple/ui/root.h"
#include "supple/ui/text_field.h"
#include "supple/ui/widgets.h"

namespace supple::gui {
namespace {

std::string lower(std::string_view s) {
    std::string out(s);
    for (char& c : out) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return out;
}

bool contains(std::string_view haystack, std::string_view query) {
    return lower(haystack).find(query) != std::string::npos;
}

std::string_view unqualified(std::string_view feature) {
    const auto colon = feature.find(':');
    return colon == std::string_view::npos ? feature : feature.substr(colon + 1);
}

// Search the start of a word in the longer, invisible text. Looking for
// "eq" should not bring up every mention of frequency.
bool mentions(std::string_view words, std::string_view query) {
    auto at = words.find(query);
    while (at != std::string_view::npos) {
        if (!at || !std::isalnum(static_cast<unsigned char>(words[at - 1]))) return true;
        at = words.find(query, at + 1);
    }
    return false;
}

constexpr std::string_view kFavouritesSchema = "supple.favourites/1.0";

const char* kFavMark = "*";  // ASCII: Inter has no visible U+2605

// What a stock plugin is, shown after its name, since its name does not say:
// the first CLAP feature after the main category ("reverb"), in the words a
// mixer uses.
std::string stockKind(const std::string& vendor, const std::vector<std::string>& features) {
    if (lower(vendor) != lower(product::kVendor) || features.size() < 2) return {};
    if (features[1] == "equalizer") return "eq";
    if (features[1] == "synthesizer") return "synth";
    std::string kind(unqualified(features[1]));
    std::replace(kind.begin(), kind.end(), '-', ' ');
    return kind;
}

}  // namespace

// --- Favourites -----------------------------------------------------------------

std::filesystem::path Favourites::defaultFile(std::string_view slug) {
    if (const auto root = paths::config(); !root.empty()) return root / slug / "favourites.json";
    return {};
}

json::Loaded<Favourites> Favourites::load(const std::filesystem::path& file) {
    return json::loadConfig(
        file, kFavouritesSchema, Favourites{},
        [](const json::Value& doc, Favourites& out, std::vector<Error>& problems) {
            const json::Value* list = doc.find("favourites");
            if (!list) return;
            if (!list->isArray()) {
                problems.push_back(Error(
                    "favourites.list", "favourites must be an array of plugin ids", "/favourites"));
                return;
            }
            for (std::size_t i = 0; i < list->asArray().size(); ++i) {
                const json::Value& id = list->asArray()[i];
                if (id.isString())
                    out.ids.push_back(id.asString());
                else
                    problems.push_back(Error("favourites.id", "every favourite is a plugin id",
                                             "/favourites/" + std::to_string(i)));
            }
        });
}

Status Favourites::save(const std::filesystem::path& file) const {
    auto doc = json::Value::object({{"schema", std::string(kFavouritesSchema)}});
    json::Value list = json::Value::array();
    for (const std::string& id : ids) list.push_back(id);
    doc["favourites"] = std::move(list);
    return json::saveConfig(file, doc);
}

bool Favourites::has(std::string_view id) const {
    return std::find(ids.begin(), ids.end(), id) != ids.end();
}

bool Favourites::toggle(std::string_view id) {
    auto it = std::find(ids.begin(), ids.end(), id);
    if (it != ids.end()) {
        ids.erase(it);
        return false;
    }
    ids.emplace_back(id);
    return true;
}

// --- PluginBrowser --------------------------------------------------------------

PluginBrowser::PluginBrowser(UiCommands& commands, ui::Root& root,
                             std::filesystem::path favouritesFile)
    : commands_(commands),
      root_(root),
      favouritesFile_(std::move(favouritesFile)),
      favourites_(Favourites::load(favouritesFile_).value) {}

std::unique_ptr<ui::Node> PluginBrowser::buildPage() {
    auto id = [this](const char* name) { return prefix_ + "." + name; };
    auto page = std::make_unique<ui::Node>(prefix_);
    page_ = page.get();
    page->layout.dir = ui::Layout::Dir::Column;
    page->layout.padding = ui::Insets::all(embedded_ ? 12 : 16);
    page->layout.gap = 8;
    if (!embedded_) {  // a popup has its own size, title and Close
        page->layout.width = ui::SizeRule::fixed(622);
        page->layout.height = ui::SizeRule::fixed(570);
        auto& header = page->emplace<ui::Node>(id("header"));
        header.layout.dir = ui::Layout::Dir::Row;
        header.layout.height = ui::SizeRule::fixed(28);
        header.layout.align = ui::Layout::Align::Center;
        title_ = &header.emplace<ui::Heading>(id("title"), ui::Icon::Effects, titleText_);
        title_->layout.width = ui::SizeRule::fraction();
        auto& dismiss = header.emplace<ui::Button>(id("close"), "Close", [this] { close(); });
        dismiss.symbol(ui::Icon::Close);
    }
    search_ = &page->emplace<ui::TextField>(id("search"), "", "Search plugins…");
    search_->search = true;
    search_->layout.height = ui::SizeRule::fixed(32);
    addFilters(*page);
    list_ = &page->emplace<ui::List>(id("results"));
    list_->rowHeight = embedded_ ? 38 : 43;
    list_->paintRow = [this](ui::Canvas& c, std::size_t i, const ui::Rect& r, bool) {
        if (i < rows_.size()) paintRow(c, i, r);
    };
    search_->onChange = [this](const std::string&) { sortAndFilter(); };
    search_->onSubmit = [this](const std::string&) { activateChosen(); };
    search_->onOtherKey = [this](const ui::KeyEvent& e) { return list_->onKey(e); };
    list_->onActivate = [this](std::size_t row) { activate(row); };
    list_->onSelect = [this](std::size_t) { updateDetail(); };
    if (onDrag)
        list_->onDrag = [this](std::size_t row, ui::DragPhase phase, ui::Point at) {
            dragRow(row, phase, at);
        };
    addFooter(*page);
    detailLabel_ =
        &page->emplace<ui::Label>(id("detail"), "", ui::Font::Mono, "caption", "ink-quiet");
    detailLabel_->layout.width = ui::SizeRule::fraction();
    if (embedded_) detailLabel_->layout.height = ui::SizeRule::fixed(16);
    refresh();
    return page;
}

void PluginBrowser::addFilters(ui::Node& page) {
    auto id = [this](const char* name) { return prefix_ + "." + name; };
    auto& filters = page.emplace<ui::CommandRow>(id("filters"));
    filters.layout.gap = 3;
    auto filter = [&](const char* key, Filter group, ui::Icon icon, const char* name) {
        auto& button = filters.emplace<ui::TabButton>(
            id(key), icon, name,
            [this, group] {
                filter_ = group;
                if (scanJob_.empty()) setStatus({});
                sortAndFilter();
                root_.focus(search_);
                root_.damageAll();
            },
            [this, group] { return filter_ == group; });
        button.hint.name = name;
        return &button;
    };
    filter("filter.all", Filter::All, ui::Icon::None, "All");
    auto* instruments =
        filter("filter.instruments", Filter::Instruments, ui::Icon::Piano, "Instruments");
    auto* effects = filter("filter.effects", Filter::Effects, ui::Icon::Effects, "Effects");
    auto* favs = filter("filter.favourites", Filter::Favourites, ui::Icon::Favorite, "Favourites");
    for (auto* tab : {favs, instruments, effects}) filters.compact(*tab);
    filters.emplace<ui::Node>(id("filters.space")).layout.width = ui::SizeRule::fraction();
    count_ = &filters.emplace<ui::Label>(id("count"), "", ui::Font::Mono, "caption", "ink-quiet");
    count_->layout.minWidth = 24;
    count_->align = ui::kRight | ui::kMiddle;
}

void PluginBrowser::addFooter(ui::Node& page) {
    auto id = [this](const char* name) { return prefix_ + "." + name; };
    auto& footer = page.emplace<ui::Node>(id("footer"));
    footer.layout.dir = ui::Layout::Dir::Row;
    footer.layout.height = ui::SizeRule::fixed(28);
    footer.layout.gap = 6;
    footer.layout.align = ui::Layout::Align::Center;
    auto& rescan = footer.emplace<ui::Button>(id("rescan"), "Rescan", [this] {
        runScan();
        root_.damageAll();
    });
    auto& favourite =
        footer.emplace<ui::Button>(id("fav"), "Favourite", [this] { toggleFavourite(); });
    // The secondary buttons are quiet; in a panel they are symbols and Add is at the right.
    rescan.icon = ui::Icon::Refresh;
    favourite.icon = ui::Icon::Favorite;
    rescan.quiet = favourite.quiet = true;
    if (embedded_) {
        rescan.iconOnly = favourite.iconOnly = true;
        rescan.hint = {"Rescan plug-ins", {}};
        favourite.hint = {"Toggle favourite", {}};
    }
    favourite_ = &favourite;
    if (embedded_) {
        footer.emplace<ui::Node>(id("footer.rest")).layout.width = ui::SizeRule::fraction();
        // The status has a line of its own: the footer is three buttons wide.
        status_ = &page.emplace<ui::Label>(id("status"), "", ui::Font::Ui, "caption", "ink-quiet");
        status_->layout.height = ui::SizeRule::fixed(16);
    } else {
        status_ =
            &footer.emplace<ui::Label>(id("status"), "", ui::Font::Ui, "caption", "ink-quiet");
        status_->layout.width = ui::SizeRule::fraction();
        status_->align = ui::kRight | ui::kMiddle;
    }
    add_ = &footer.emplace<ui::Button>(id("add"), "Add", [this] { activateChosen(); });
    add_->icon = ui::Icon::Plus;
    add_->primary = true;
    if (!embedded_) add_->layout.width = ui::SizeRule::fixed(92);
}

void PluginBrowser::toggleFavourite() {
    const auto row = list_->selected();
    if (!row || *row >= rows_.size()) return;
    const std::string plugin = rows_[*row].entry->id;
    // Another open browser may have saved since this one was opened.
    const auto stored = Favourites::load(favouritesFile_);
    if (!stored && stored.copy.empty())  // saving would lose what it holds
        return setStatus("favourites: " + stored.error().message);
    favourites_ = stored.value;
    const bool now = favourites_.toggle(plugin);
    if (auto saved = favourites_.save(favouritesFile_); !saved)
        setStatus("favourites: " + saved.error().message);
    else
        setStatus((now ? "Added to favourites" : "Removed from favourites") +
                  (stored ? std::string()
                          : ". The old list could not be read: it is kept as " +
                                stored.copy.filename().string()));
    sortAndFilter();
    root_.damageAll();
}

void PluginBrowser::dragRow(std::size_t row, ui::DragPhase phase, ui::Point at) {
    // The plugin is the one the drag began on, whatever the rows
    // have become since (a search, a rescan).
    if (phase == ui::DragPhase::Begin) {
        if (row >= rows_.size()) return;
        dragged_ = {rows_[row].entry->id, rows_[row].entry->name};
    }
    if (dragged_.first.empty()) return;
    const auto [plugin, name] = dragged_;
    if (phase == ui::DragPhase::End || phase == ui::DragPhase::Cancel) dragged_ = {};
    if (auto drag = onDrag) drag(plugin, name, phase, at);
}

void PluginBrowser::paintRow(ui::Canvas& c, std::size_t i, const ui::Rect& r) const {
    const ui::Theme& t = c.theme();
    const RowText text = rowText(i);
    const auto& entry = *rows_[i].entry;
    const auto& kind = entry.kind;
    const bool time = kind == "reverb" || kind == "delay" || kind == "chorus" || kind == "phaser";
    const bool level = kind == "compressor" || kind == "limiter" || kind == "gate";
    const bool synth = entry.instrument || kind == "sampler" || kind == "drum machine";
    const auto symbol = entry.shadowed           ? ui::Icon::Warning
                        : rows_[i].favourite     ? ui::Icon::Favorite
                        : kind == "drum machine" ? ui::Icon::Launcher
                        : kind == "sampler"      ? ui::Icon::Audio
                        : synth                  ? ui::Icon::Piano
                        : time                   ? ui::Icon::Clock
                        : level                  ? ui::Icon::Mixer
                        : kind == "eq"           ? ui::Icon::Automation
                        : kind == "analyzer"     ? ui::Icon::Audio
                                                 : ui::Icon::Effects;
    const auto tint = t.color(entry.shadowed       ? "meter-clip"
                              : rows_[i].favourite ? "solo"
                              : synth              ? "track-violet"
                              : time               ? "track-blue"
                              : level              ? "track-orange"
                                                   : "track-teal");
    const ui::Rect tile{r.x + 8, r.y + (r.h - 26) / 2, 26, 26};
    c.fillRound(tile, t.radius("s"), tint.withAlpha(.12f));
    ui::drawIcon(c, symbol, tile, tint, 17);
    // Keep the vendor and identifier out of the name's text box, even
    // for a long third-party name or a narrow embedded browser.
    const auto suffix = text.format.empty() ? text.vendor : text.vendor + " · " + text.format;
    const float available = std::max(0.f, r.w - 52);
    const float tag =
        std::min(available * 0.4f, c.textWidth(suffix, ui::Font::Ui, t.type("caption")) + 14);
    const bool secondary = !kind.empty() || !embedded_;
    c.text({r.x + 42, r.y + (secondary ? 2 : 0), std::max(0.f, available - tag - 7),
            secondary ? r.h * 0.49f : r.h},
           entry.name, ui::Font::UiBold, t.type("small"),
           t.color(entry.shadowed ? "ink-quiet" : "ink"));
    if (secondary) {
        const std::string description =
            embedded_ ? kind : (kind.empty() ? text.id : kind + "  ·  " + text.id);
        c.text({r.x + 42, r.y + r.h * 0.48f, available - (embedded_ ? tag + 4 : 0), r.h * 0.45f},
               description, ui::Font::Ui, t.type("caption"), t.color("ink-quiet"));
    }
    if (!suffix.empty()) {
        const ui::Rect badge{r.right() - tag - 8, r.y + (embedded_ ? (r.h - 18) / 2 : 4), tag, 18};
        c.fillRound(badge, t.radius("s"), t.color("ground").withAlpha(.66f));
        c.text({badge.x + 5, badge.y, badge.w - 10, badge.h}, suffix, ui::Font::Ui,
               t.type("caption"), t.color(entry.shadowed ? "meter-clip" : "ink-quiet"),
               ui::kCenter | ui::kMiddle);
    }
}

std::unique_ptr<ui::Node> PluginBrowser::buildEmbedded(
    std::string prefix, std::function<void(const std::string&)> onAdd) {
    prefix_ = std::move(prefix);
    embedded_ = true;
    onAdd_ = std::move(onAdd);
    return buildPage();
}

void PluginBrowser::reload() {
    favourites_ = Favourites::load(favouritesFile_).value;
    refresh();
}

void PluginBrowser::focusSearch() {
    if (search_) root_.focus(search_);
}

PluginBrowser::RowText PluginBrowser::rowText(std::size_t row) const {
    RowText text;
    if (row >= rows_.size()) return text;
    const Entry& entry = *rows_[row].entry;
    text.name = (rows_[row].favourite ? std::string(kFavMark) + " " : "") + entry.name;
    if (!entry.kind.empty()) text.name += " (" + entry.kind + ")";
    text.vendor = entry.shadowed                                   ? "shadowed"
                  : lower(entry.vendor) == lower(product::kVendor) ? "stock"
                                                                   : entry.vendor;
    text.id = entry.id;
    if (entry.format == "vst3") text.format = "VST3";
    return text;
}

void PluginBrowser::activateChosen() {
    if (const auto row = list_->selected())
        activate(*row);
    else if (!embedded_)
        activate(0);
}

// The selected plugin's own file: a shadowed copy is the one a `fx.add` would
// not use, which is why it is called out.
void PluginBrowser::updateDetail() {
    // In the panel Add waits for a chosen row.
    const auto chosen = list_ ? list_->selected() : std::nullopt;
    const Row* row = chosen && *chosen < rows_.size() ? &rows_[*chosen] : nullptr;
    if (add_) add_->enabled = !rows_.empty() && (!embedded_ || chosen.has_value());
    if (favourite_) {
        favourite_->enabled = chosen.has_value();
        const bool active = row && row->favourite;
        favourite_->setEmphasis(active);
        favourite_->hint.name = active ? "Remove from favourites" : "Add to favourites";
        favourite_->invalidate();
    }
    detail_.clear();
    if (row) {
        detail_ = row->entry->path;
        if (row->entry->shadowed) detail_ += "  — shadowed: the first copy on the plugin path wins";
    }
    if (!detailLabel_) return;
    // A panel's line is too short for a path: it names the plugin as a
    // command would (`fx.add {plugin}`).
    detailLabel_->setText(embedded_ ? (row ? row->entry->id : std::string()) : detail_);
}

void PluginBrowser::open(std::function<void(const std::string&)> onAdd, std::string title) {
    favourites_ = Favourites::load(favouritesFile_).value;
    onAdd_ = std::move(onAdd);
    titleText_ = title.empty() ? std::string("Add plugin") : std::move(title);
    if (page_) {  // already open: raise it
        if (title_) title_->setText(titleText_);
        refresh();
        return;
    }
    filter_ = Filter::All;
    auto page = buildPage();
    root_.openPopup(std::move(page), {}, ui::Placement::Center, [this] {
        onAdd_ = {};
        page_ = nullptr;
        search_ = nullptr;
        list_ = nullptr;
        count_ = nullptr;
        favourite_ = nullptr;
        add_ = nullptr;
        status_ = nullptr;
        detailLabel_ = nullptr;
        title_ = nullptr;
    });
    if (search_) root_.focus(search_);  // typing searches (not the header's Close)
}

void PluginBrowser::close() {
    if (page_ && !embedded_) root_.closePopup();
}

void PluginBrowser::setStatus(std::string message) {
    if (status_) status_->setText(std::move(message));
}

// The scan runs in the background (every module in its own process);
// tick() follows its job and shows the new catalogue when it is done.
void PluginBrowser::tick() {
    if (scanJob_.empty() || !page_) return;
    auto args = json::Value::object({{"job", scanJob_}});
    auto state = commands_.tryRun("job.status", std::move(args));
    const json::Value* status = state && state->isObject() ? state->find("status") : nullptr;
    if (status && status->isString() && status->asString() == "running") return;
    scanJob_.clear();
    if (status && status->isString() && status->asString() == "done") {
        refresh();
        setStatus("Rescan complete");
        return;
    }
    const json::Value* error = state && state->isObject() ? state->find("error") : nullptr;
    const json::Value* message = error && error->isObject() ? error->find("message") : nullptr;
    setStatus(message && message->isString() ? "Rescan failed: " + message->asString()
              : state                        ? std::string("Rescan stopped")
                                             : state.error().message);
}

void PluginBrowser::runScan() {
    auto args = json::Value::object({{"wait", false}});
    auto result = commands_.tryRun("plugin.scan", std::move(args));
    const json::Value* job = result && result->isObject() ? result->find("job") : nullptr;
    if (!job || !job->isString()) {
        setStatus(result ? std::string("Rescan did not start") : result.error().message);
        return;
    }
    scanJob_ = job->asString();
    setStatus("Scanning…");
}

void PluginBrowser::refresh() {
    auto result = commands_.tryRun("plugin.list");
    if (!result) {
        setStatus(result.error().message);
        return;
    }
    all_.clear();
    const json::Value* plugins = result->isObject() ? result->find("plugins") : nullptr;
    if (plugins && plugins->isArray())
        for (const json::Value& p : plugins->asArray()) {
            Entry e;
            const auto str = [&](const char* key) {
                const json::Value* v = p.find(key);
                return v && v->isString() ? v->asString() : std::string();
            };
            e.id = str("id");
            e.name = str("name");
            e.vendor = str("vendor");
            e.format = str("format");
            e.instrument = p.find("instrument") && p.find("instrument")->asBool();
            e.semantic = p.find("semantic") && p.find("semantic")->asBool();
            e.path = str("path");
            e.shadowed = p.find("shadowed") && p.find("shadowed")->asBool();
            std::vector<std::string> features;
            if (const json::Value* f = p.find("features"); f && f->isArray())
                for (const json::Value& x : f->asArray())
                    if (x.isString()) features.push_back(x.asString());
            e.kind = stockKind(e.vendor, features);
            e.words = lower(str("description"));
            for (const std::string& feature : features) {
                auto term = lower(unqualified(feature));
                e.words += " " + term;
                if (term.find('-') == std::string::npos) continue;
                // Three spellings are common at the keyboard, for instance
                // "de-esser", "de esser" and "deesser".
                std::replace(term.begin(), term.end(), '-', ' ');
                e.words += " " + term;
                std::erase(term, ' ');
                e.words += " " + term;
            }
            all_.push_back(std::move(e));
        }
    sortAndFilter();
    root_.damageAll();
}

void PluginBrowser::sortAndFilter() {
    const std::string query = search_ ? lower(search_->text()) : std::string();
    rows_.clear();
    for (const Entry& e : all_) {
        if ((filter_ == Filter::Instruments && !e.instrument) ||
            (filter_ == Filter::Effects && e.instrument) ||
            (filter_ == Filter::Favourites && !favourites_.has(e.id)))
            continue;
        const bool indirect = !query.empty() && !contains(e.id, query) &&
                              !contains(e.name, query) && !contains(e.vendor, query) &&
                              !contains(e.kind, query);
        if (indirect && !mentions(e.words, query)) continue;
        // A complete name or family ("piano") is a better hit than
        // part of a longer one ("electric piano").
        const bool exact = !query.empty() && (lower(e.kind) == query || lower(e.name) == query ||
                                              lower(e.id) == query);
        rows_.push_back(Row{&e, favourites_.has(e.id), indirect, exact});
    }
    auto rank = [&](const Row& r) {
        const bool stock = lower(r.entry->vendor) == lower(product::kVendor);
        return std::tuple{r.indirect, !r.favourite, !r.exact, !stock};
    };
    std::stable_sort(rows_.begin(), rows_.end(), [&](const Row& a, const Row& b) {
        if (rank(a) != rank(b)) return rank(a) < rank(b);
        const int byName = lower(a.entry->name).compare(lower(b.entry->name));
        return byName != 0 ? byName < 0 : a.entry->id < b.entry->id;
    });
    shown_.clear();
    for (const Row& r : rows_) shown_.push_back(r.entry->id);
    if (count_) count_->setText(std::to_string(rows_.size()));
    if (list_) {
        if (rows_.empty()) {
            if (all_.empty())
                list_->setEmptyState(ui::Icon::Effects, "No plug-ins yet",
                                     "Rescan to check the plug-in folders.");
            else if (filter_ == Filter::Favourites && query.empty())
                list_->setEmptyState(ui::Icon::Favorite, "No favourites yet",
                                     "Select a plug-in and use the star to keep it here.");
            else
                list_->setEmptyState(ui::Icon::Search, "No matches",
                                     "Try a different name or category.");
        }
        list_->setCount(rows_.size());
        // The popup opens for one track and starts on its first row. In the
        // panel Add goes to every selected track, so a row is chosen first:
        // by a click, the arrow keys, or a search (its first hit).
        const bool first = !rows_.empty() && (!embedded_ || (search_ && !search_->text().empty()));
        list_->select(first ? std::optional<std::size_t>(0) : std::nullopt);
        list_->invalidate();
    }
    updateDetail();
}

void PluginBrowser::activate(std::size_t row) {
    if (row >= rows_.size()) return;
    const std::string id = rows_[row].entry->id;
    auto add = onAdd_;
    if (!embedded_) close();  // the popup is destroyed here; a panel's browser stays
    if (add) add(id);
}

}  // namespace supple::gui
