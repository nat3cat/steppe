// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "chrome.h"
#include <supple/base/paths.h>
#include "transport_deck.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <set>
#include <utility>
#include "supple/product.h"

#include "supple/base/files.h"
#include "supple/json/parse.h"
#include "supple/json/write.h"
#include "supple/ui/popup.h"
#include "supple/ui/widgets.h"

namespace supple::gui {
namespace {

// A flat menu-bar title: opens its menu on press.
class MenuTitle : public ui::Node {
  public:
    MenuTitle(std::string title, std::function<void(const ui::Rect&)> open)
        : Node("menu." + title, ui::Role::Menu), title_(std::move(title)), open_(std::move(open)) {
        interactive = true;
        layout.width = ui::SizeRule::content();
    }
    ui::Size measure(const ui::Canvas& c, ui::Size) override {
        return {c.textWidth(title_, ui::Font::Ui, c.theme().type("small")) + 17, 28};
    }
    void paint(ui::Canvas& c) override {
        const ui::Theme& t = c.theme();
        if (hovered()) c.fillRound(bounds(), t.radius("s"), t.color("hover"));
        c.text(bounds(), title_, ui::Font::Ui, t.type("small"), t.color("ink"),
               ui::kCenter | ui::kMiddle);
    }
    bool onPointer(const ui::PointerEvent& e) override {
        if (e.type == ui::PointerEvent::Type::Down && e.button == 1) {
            open_(bounds());
            return true;
        }
        return e.type == ui::PointerEvent::Type::Up;
    }
    std::string valueText() const override { return title_; }
    ui::MenuItem overflowItem(const ui::Rect& anchor) const {
        ui::MenuItem item{title_, "", [open = open_, anchor] { open(anchor); }};
        item.icon = ui::Icon::Next;
        return item;
    }

  private:
    std::string title_;
    std::function<void(const ui::Rect&)> open_;
};

// A toolbar button that also answers a right-click (move, remove).
class ToolButton : public ui::Button {
  public:
    ToolButton(std::string id, std::string text, std::function<void()> run,
               std::function<void(const ui::Rect&)> context)
        : Button(std::move(id), std::move(text), std::move(run)), context_(std::move(context)) {}
    bool onPointer(const ui::PointerEvent& e) override {
        if (e.button == 3 && context_) {
            if (e.type == ui::PointerEvent::Type::Down) context_(bounds());
            return true;
        }
        return Button::onPointer(e);
    }

  private:
    std::function<void(const ui::Rect&)> context_;
};

// A click on the mark opens the gallery. Keep the name from the product
// definition so a branded build can have a different wordmark.
class Brand : public ui::Button {
  public:
    explicit Brand(std::function<void()> run)
        : Button("chrome.brand", std::string(product::kName), std::move(run)) {
        interactive = focusable = !!onClick;
        if (onClick) hint = {{}, "ui.theme"};
    }
    ui::Size measure(const ui::Canvas& c, ui::Size) override {
        return {std::ceil(c.textWidth(product::kName, ui::titleFace(c.theme().design()),
                                      c.theme().type("title"))) +
                    45,
                30};
    }
    void paint(ui::Canvas& c) override {
        const auto b = bounds();
        const auto& t = c.theme();
        if (t.design() == ui::Design::Linen && b.w > 155) {
            const auto tone = t.color("accent");
            const auto ink = t.on(tone);
            c.fillRect(b, pressed()   ? t.color("focus")
                          : hovered() ? tone.toward(ink, 0.12f)
                                      : tone);
            if (focused()) c.strokeRect(b.inset(3), ink);
            ui::drawIcon(c, ui::Icon::Mark, {b.x + 13, b.y, 30, b.h}, ink, 25);
            c.text({b.x + 49, b.y, b.w - 64, b.h}, product::kName, ui::Font::Serif, 22, ink);
            const float end = b.right() - 12;
            ui::drawIcon(c, ui::Icon::Theme, {end - 17, b.y, 17, b.h}, ink.withAlpha(0.9f), 16);
            return;
        }
        ui::drawKey(c, b, {enabled, hovered(), pressed(), focused(), true});
        ui::drawIcon(c, ui::Icon::Mark, {b.x + 3, b.y, 24, b.h}, t.color("accent"), 24);
        const auto font =
            t.design() == ui::Design::Ochre ? ui::Font::Serif : ui::titleFace(t.design());
        if (b.w > 36)
            c.text({b.x + 32, b.y, b.w - 33, b.h}, product::kName, font, t.type("title"),
                   t.color("ink"));
    }
};

class SidebarButton : public ui::Button {
  public:
    SidebarButton(std::string id, std::function<void()> run, std::function<bool()> open)
        : Button(std::move(id), "Sidebar", std::move(run)), open_(std::move(open)) {}
    void paint(ui::Canvas& c) override {
        ui::drawTab(c, bounds(), ui::Icon::Sidebar, {}, open_ && open_(), pressed() || hovered(),
                    focused());
    }

  private:
    std::function<bool()> open_;
};

class AudioReadout : public ui::Label {
  public:
    AudioReadout(std::string id, AppActions& actions, bool warning)
        : Label(std::move(id), "", warning ? ui::Font::UiBold : ui::Font::Ui, "small",
                warning ? "meter-hot" : "ink-quiet"),
          actions_(actions),
          warning_(warning) {
        interactive = actions.registry().find("ui.audio.device") != nullptr;
        if (interactive) hint = {{}, "ui.audio.device"};
        layout.padding.left = 24;
        layout.padding.right = 5;
    }
    void paint(ui::Canvas& c) override {
        const auto& t = c.theme();
        const auto b = bounds();
        if (hovered()) c.fillRound(b, t.radius("s"), t.color("hover"));
        ui::drawIcon(c, warning_ ? ui::Icon::Warning : ui::Icon::Audio, {b.x + 4, b.y, 16, b.h},
                     t.color(warning_ ? "meter-hot" : "meter"), 16);
        Label::paint(c);
    }
    bool onPointer(const ui::PointerEvent& e) override {
        if (e.button != 1) return false;
        if (e.type == ui::PointerEvent::Type::Down) actions_.invoke("ui.audio.device");
        return true;
    }

  private:
    AppActions& actions_;
    bool warning_;
};

// The thin upright rule between the menus and the toolbar.
class ToolbarRule : public ui::Node {
  public:
    using Node::Node;
    void paint(ui::Canvas& c) override {
        const ui::Rect r = bounds();
        c.fillRect({r.x + (r.w - 1) / 2, r.y, 1, r.h}, c.theme().color("rule"));
    }
};

class ChromeBar : public ui::Node {
  public:
    using Node::Node;

    void arrange(const ui::Canvas& c, const ui::Rect& b) override {
        setBounds(b);
        const auto centre = b.y + std::min(b.h, 40.f) / 2;
        auto place = [&](ui::Node* n, float x, float w, float h = 28) {
            if (!n) return;
            n->visible = w > 0;
            n->arrange(c, n->visible ? ui::Rect{x, centre - h / 2, w, h} : ui::Rect{});
        };
        auto width = [&](ui::Node* n) { return n ? std::ceil(n->measure(c, {b.w, b.h}).w) : 0.f; };
        // Warnings and the sidebar control have reserved space. The device
        // format gives way to the warning on very small windows.
        float right = b.right() - 8;
        if (auto* side = find("chrome.sidebar")) {
            right -= 32;
            place(side, right, 32);
            right -= 12;
        }
        auto* warning = dynamic_cast<ui::Label*>(find("chrome.engine.problems"));
        auto* audio = dynamic_cast<ui::Label*>(find("chrome.engine"));
        const float warningWidth = warning && !warning->text().empty()
                                       ? std::min(width(warning), std::max(0.f, b.w * 0.42f))
                                       : 0.f;
        const float deviceWidth =
            audio && !audio->text().empty() && right - b.x > warningWidth + width(audio) + 295
                ? width(audio)
                : 0.f;
        right -= deviceWidth;
        place(audio, right, deviceWidth);
        const float gap = deviceWidth && warningWidth ? 8.f : 0.f;
        right -= gap;
        place(find("chrome.engine.gap"), right, gap);
        right -= warningWidth;
        place(warning, right, warningWidth);
        right -= 6;

        float x = b.x + 8;
        auto* brand = find("chrome.brand");
        auto* more = find("chrome.more");
        float required = 0;
        for (const auto& n : children()) {
            if (auto* tool = dynamic_cast<ToolButton*>(n.get())) {
                tool->iconOnly =
                    tool->icon != ui::Icon::None && (tool->id() != "tool.ui.actions" || b.w < 975);
            } else if (n->id() == "chrome.gap") {
                required += 17;
                continue;
            } else if (!dynamic_cast<MenuTitle*>(n.get()))
                continue;
            required += width(n.get()) + 1;
        }
        const bool masthead = c.theme().design() == ui::Design::Linen && b.w >= kMastheadThreshold;
        const float brandWidth = masthead                                  ? kProjectColumn
                                 : right - x > required + width(brand) + 6 ? width(brand)
                                                                           : 32;
        if (masthead) x = b.x;
        place(brand, x, brandWidth, masthead ? 40 : 30);
        x += brandWidth + (masthead ? 12 : 6);
        const bool overflow = required > right - x;
        bool hidden = false;
        for (const auto& n : children()) {
            const bool rule = n->id() == "chrome.gap";
            if (!rule && !dynamic_cast<MenuTitle*>(n.get()) && !dynamic_cast<ToolButton*>(n.get()))
                continue;
            const float w = rule ? 16 : width(n.get());
            hidden = hidden || x + w > right - (overflow ? 33 : 0);
            place(n.get(), x, hidden ? 0 : w, rule ? 18 : 28);
            if (!hidden) x += w + 1;
        }
        place(more, x, hidden ? 32 : 0);
    }

    void showOverflow(ui::Root& owner) {
        const auto anchor = find("chrome.more")->bounds();
        std::vector<ui::MenuItem> entries;
        bool inTools = false;
        for (const auto& n : children()) {
            if (n->visible) continue;
            if (auto* title = dynamic_cast<MenuTitle*>(n.get()))
                entries.push_back(title->overflowItem(anchor));
            if (auto* tool = dynamic_cast<ToolButton*>(n.get())) {
                if (!inTools && !entries.empty()) entries.push_back({"", "", {}, true, true});
                inTools = true;
                entries.push_back({tool->valueText(), "", tool->onClick, tool->enabled});
                entries.back().icon = tool->icon;
            }
        }
        auto menu =
            ui::makeMenu("chrome.more.items", std::move(entries), [&owner] { owner.closePopup(); });
        owner.openPopup(std::move(menu), anchor);
    }

    void paint(ui::Canvas& c) override {
        const auto b = bounds();
        c.fillRect(b, c.theme().color("chrome"));
        c.fillRect({b.x, b.bottom() - 1, b.w, 1}, c.theme().color("rule"));
    }
};

std::string shortName(const actions::Action& a) {
    const auto colon = a.name.find(": ");
    std::string s = colon == std::string::npos ? a.name : a.name.substr(colon + 2);
    if (!s.empty()) s[0] = static_cast<char>(std::toupper(static_cast<unsigned char>(s[0])));
    return s;
}

}  // namespace

ChromeLayout ChromeLayout::defaults() {
    ChromeLayout l;
    l.menus = {
        {"File",
         {"ui.file.new", "ui.file.open", "ui.file.recover", "ui.file.save", "ui.file.save_as",
          "ui.file.save_history", "ui.music.instruments", "ui.music.open_instrument", "-",
          "ui.file.template.load", "ui.file.template.save", "-", "ui.file.import", "-",
          "ui.render.mix", "ui.render", "-", "ui.quit"}},
        {"Edit",
         {"history.undo", "history.redo", "-", "ui.actions", "ui.mouse", "-", "ui.preferences",
          "ui.audio.device"}},
        {"View",
         {"ui.actions", "ui.mixer", "ui.routing", "ui.rack", "ui.music.scores", "ui.inspector",
          "ui.browser", "ui.history", "ui.sidebar", "-", "ui.view.chords", "ui.clips", "-",
          "ui.theme", "-", "ui.screenset.save", "ui.screenset.load", "ui.screenset.delete"}},
        // Adding strips and templates only: a track's own edits are in its
        // right-click menu (track_menu.cpp), and no entry is in both.
        {"Track",
         {"track.add:channel", "track.add:buss", "track.add:master", "ui.track.template.load", "-",
          "ui.track.template.save"}},
        // Its entries come from setMenuSource (ItemGestures::itemBarMenu);
        // ids added here follow them.
        {"Item", {}},
        {"Transport",
         {"transport.toggle", "transport.record", "transport.loop.toggle", "-",
          "transport.seek:start", "transport.seek:end", "-", "ui.sync.settings"}},
        {"Project",
         {"project.timebase:beats", "project.timebase:time", "project.timebase:beats_position", "-",
          "project.pan_law:0", "project.pan_law:-2.5", "project.pan_law:-3", "project.pan_law:-4.5",
          "project.pan_law:-6", "project.pan_law.boost", "-", "ui.project.timecode"}},
        {"Help",
         {"ui.help.crash_reports", "ui.help.skill", "ui.help.skill_link", "ui.help.mcp",
          "ui.help.agent"}},
    };
    // Transport actions live in the transport bar's own row; adding a track
    // and the mixer, racks, chord row and clip launcher toggles in the track
    // panel's header (gui.md §4.3): none is duplicated here.
    l.toolbar = {"history.undo", "history.redo", "ui.actions"};
    for (const Menu& m : l.menus)
        for (const std::string& id : m.items)
            if (id != "-") l.known.insert(id);
    l.known.insert(l.toolbar.begin(), l.toolbar.end());
    return l;
}

std::set<std::string, std::less<>> ChromeLayout::defaultIds() { return defaults().known; }

namespace {

// Defaults that came after layouts began saving what they knew: a file
// without "known" is taken to know every default but these. ui.rack came
// into View and the toolbar together; the toolbar no longer has it, so such
// a file gains it in View only.
const std::set<std::string, std::less<>>& addedSinceKnown() {
    static const std::set<std::string, std::less<>> ids = {"ui.rack",
                                                           "ui.theme",
                                                           "ui.music.scores",
                                                           "ui.music.instruments",
                                                           "ui.music.open_instrument",
                                                           "project.pan_law:0",
                                                           "project.pan_law:-2.5",
                                                           "project.pan_law:-3",
                                                           "project.pan_law:-4.5",
                                                           "project.pan_law:-6",
                                                           "project.pan_law.boost",
                                                           "ui.project.timecode",
                                                           "ui.sync.settings"};
    return ids;
}

// `id` into `items` where the defaults have it: after the nearest default
// before it that the list holds, else first.
void placeLikeDefault(std::vector<std::string>& items, const std::vector<std::string>& defaults,
                      const std::string& id) {
    if (std::find(items.begin(), items.end(), id) != items.end()) return;
    const auto at = std::find(defaults.begin(), defaults.end(), id);
    for (auto before = at; before != defaults.begin();) {
        --before;
        if (*before == "-") continue;
        if (auto found = std::find(items.begin(), items.end(), *before); found != items.end()) {
            items.insert(found + 1, id);
            return;
        }
    }
    items.insert(items.begin(), id);
}

}  // namespace

std::filesystem::path ChromeLayout::defaultFile(std::string_view slug) {
    if (const auto root = paths::config(); !root.empty()) return root / slug / "menus.json";
    return {};
}

Result<ChromeLayout> ChromeLayout::load(const std::filesystem::path& file) {
    ChromeLayout l = defaults();
    if (file.empty()) return l;
    std::error_code ec;
    if (!std::filesystem::exists(file, ec) && !ec) return l;
    auto bytes = readFile(file);
    if (!bytes) return std::move(bytes).error();
    auto doc =
        json::parse(std::string_view(reinterpret_cast<const char*>(bytes->data()), bytes->size()));
    if (!doc) return std::move(doc).error();
    const json::Value* schema = doc->isObject() ? doc->find("schema") : nullptr;
    if (!schema || !schema->isString() || schema->asString() != "supple.menus/1.0")
        return Error("menus.schema", file.string() + " is not a supple.menus/1.0 document",
                     "/schema");
    auto strings = [](const json::Value& v,
                      const std::string& path) -> Result<std::vector<std::string>> {
        if (!v.isArray()) return Error("menus.list", "expected an array of action ids", path);
        std::vector<std::string> out;
        for (const json::Value& s : v.asArray()) {
            if (!s.isString()) return Error("menus.item", "expected an action id", path);
            out.push_back(s.asString());
        }
        return out;
    };
    if (const json::Value* menus = doc->find("menus")) {
        if (!menus->isArray()) return Error("menus.list", "menus must be an array", "/menus");
        l.menus.clear();
        for (std::size_t i = 0; i < menus->asArray().size(); ++i) {
            const json::Value& m = menus->asArray()[i];
            const std::string path = "/menus/" + std::to_string(i);
            const json::Value* title = m.isObject() ? m.find("title") : nullptr;
            const json::Value* items = m.isObject() ? m.find("items") : nullptr;
            if (!title || !title->isString() || !items)
                return Error("menus.menu", "a menu is {title, items}", path);
            auto ids = strings(*items, path + "/items");
            if (!ids) return std::move(ids).error();
            l.menus.push_back({title->asString(), std::move(*ids)});
        }
    }
    if (const json::Value* toolbar = doc->find("toolbar")) {
        auto ids = strings(*toolbar, "/toolbar");
        if (!ids) return std::move(ids).error();
        l.toolbar = std::move(*ids);
    }
    // A customized bar keeps one route to Appearance in the first position
    // previously occupied by a theme command.
    auto upgrade = [](std::vector<std::string>& ids) {
        bool seen = false;
        for (auto& id : ids) {
            if (id == "ui.theme.palette" || id == "ui.theme.accent" || id == "ui.theme.mode")
                id = "ui.theme";
        }
        std::erase_if(ids, [&](const std::string& id) {
            return id == "ui.theme" && std::exchange(seen, true);
        });
    };
    for (Menu& m : l.menus) upgrade(m.items);
    upgrade(l.toolbar);
    // Defaults added since the file was saved take their default places.
    std::set<std::string, std::less<>> known;
    if (const json::Value* k = doc->find("known"); k && k->isArray()) {
        for (const json::Value& id : k->asArray())
            if (id.isString()) known.insert(id.asString());
    } else {
        known = defaultIds();
        for (const auto& id : addedSinceKnown()) known.erase(id);
    }
    const ChromeLayout fresh = defaults();
    for (const std::string& id : fresh.known) {
        if (known.contains(id)) continue;
        for (const Menu& d : fresh.menus)
            if (std::find(d.items.begin(), d.items.end(), id) != d.items.end())
                for (Menu& m : l.menus)
                    if (m.title == d.title) placeLikeDefault(m.items, d.items, id);
        if (std::find(fresh.toolbar.begin(), fresh.toolbar.end(), id) != fresh.toolbar.end())
            placeLikeDefault(l.toolbar, fresh.toolbar, id);
    }
    l.known = std::move(known);
    l.known.insert(fresh.known.begin(), fresh.known.end());
    // Older saved layouts must retain a route to onboarding. Preserve an
    // explicitly customized Help menu, but append it when the file predates Help.
    if (std::none_of(l.menus.begin(), l.menus.end(),
                     [](const Menu& m) { return m.title == "Help"; }))
        l.menus.push_back(defaults().menus.back());
    // The Item menu's entries are built now (gui.md §6): an older file's
    // item ids (and New MIDI item, gone) would repeat or reappear there. The
    // Track menu left a track's own edits to its right-click menu.
    static const std::set<std::string, std::less<>> builtIn = {
        "ui.midi.new",         "ui.item.cut",          "ui.item.copy",         "ui.item.paste",
        "ui.item.duplicate",   "ui.item.merge",        "ui.item.consolidate",  "ui.item.heal",
        "item.split:playhead", "ui.item.split-zero",   "item.remove:selected", "edit.delete",
        "ui.item.export",      "ui.item.mix-to-track", "ui.midi.edit",         "ui.midi.toggle"};
    static const std::set<std::string, std::less<>> trackEdits = {
        "ui.track.color", "ui.track.channels", "ui.fx.add", "track.duplicate:selected",
        "track.remove:selected"};
    for (Menu& m : l.menus) {
        if (m.title != "Item" && m.title != "Track") continue;
        const auto& dropped = m.title == "Item" ? builtIn : trackEdits;
        std::vector<std::string> kept;
        for (std::string& id : m.items)
            if (!dropped.contains(id) && !(id == "-" && (kept.empty() || kept.back() == "-")))
                kept.push_back(std::move(id));
        if (!kept.empty() && kept.back() == "-") kept.pop_back();
        m.items = std::move(kept);
    }
    // A saved toolbar that still matches a previous default moves to the
    // current one (Add channel and Racks moved to the track panel's header);
    // any other saved toolbar is the user's own and stays as it is.
    static const std::vector<std::string> kPrevDefaultToolbar = {
        "history.undo", "history.redo", "track.add:channel", "ui.rack", "ui.actions"};
    static const std::vector<std::string> kPreRackDefaultToolbar = {
        "history.undo", "history.redo", "track.add:channel", "ui.actions"};
    if (l.toolbar == kPrevDefaultToolbar || l.toolbar == kPreRackDefaultToolbar)
        l.toolbar = fresh.toolbar;
    return l;
}

json::Value ChromeLayout::toJson() const {
    json::Value doc = json::Value::object(), menuList = json::Value::array(),
                tools = json::Value::array();
    doc["schema"] = "supple.menus/1.0";
    for (const Menu& m : menus) {
        json::Value menu = json::Value::object(), items = json::Value::array();
        menu["title"] = m.title;
        for (const std::string& id : m.items) items.push_back(id);
        menu["items"] = std::move(items);
        menuList.push_back(std::move(menu));
    }
    for (const std::string& id : toolbar) tools.push_back(id);
    doc["menus"] = std::move(menuList);
    doc["toolbar"] = std::move(tools);
    json::Value seen = json::Value::array();
    auto all = known;
    const auto ids = defaultIds();
    all.insert(ids.begin(), ids.end());
    for (const std::string& id : all) seen.push_back(id);
    doc["known"] = std::move(seen);
    return doc;
}

Status ChromeLayout::save(const std::filesystem::path& file) const {
    if (file.empty()) return {};
    std::error_code ec;
    std::filesystem::create_directories(file.parent_path(), ec);
    auto text = json::write(toJson());
    if (!text) return std::move(text).error();
    return writeFileAtomic(file, *text + "\n");
}

namespace {

// The engine readout's labels in the bar, which the Chrome keeps pointers to.
struct ReadoutNodes {
    ui::Label* problems = nullptr;
    ui::Node* gap = nullptr;
    ui::Label* format = nullptr;
};

void fillChrome(ui::Node& bar, ui::Root& root, AppActions& actions, const ChromeLayout& layout,
                const MenuSources& sources,
                std::function<void(const std::string&, const ui::Rect&)> toolMenu,
                ReadoutNodes* readout = nullptr) {
    std::function<void()> choose;
    if (actions.registry().find("ui.theme")) choose = [&actions] { actions.invoke("ui.theme"); };
    bar.emplace<Brand>(std::move(choose));
    for (const ChromeLayout::Menu& menu : layout.menus) {
        auto items = menu.items;
        const auto found = sources.find(menu.title);
        MenuSource source = found == sources.end() ? MenuSource{} : found->second;
        bar.emplace<MenuTitle>(menu.title, [&root, &actions, items, source,
                                            title = menu.title](const ui::Rect& anchor) {
            std::vector<ui::MenuItem> entries;
            if (source) entries = source();
            if (!entries.empty() && !items.empty() && items.front() != "-")
                entries.push_back({"", "", {}, true, true});
            for (const std::string& id : items) {
                if (id == "-") {
                    entries.push_back({"", "", {}, true, true});
                    continue;
                }
                const actions::Action* a = actions.registry().find(id);
                if (!a) continue;  // unknown ids in a user file are skipped
                const std::string name = shortName(*a) + (a->prompts.empty() ? "" : "…");
                entries.push_back(
                    {name, actions.keysFor(id), [&actions, id] { actions.invoke(id); }});
                entries.back().icon = ui::actionIcon(id);
                if (a->enabled) entries.back().enabled = a->enabled(actions.context());
                if (a->checked) entries.back().checked = a->checked(actions.context());
            }
            root.openPopup(ui::makeMenu("menu." + title + ".items", std::move(entries),
                                        [&root] { root.closePopup(); }),
                           anchor);
        });
    }
    // A rule sets the toolbar off from the menus; its buttons are quiet at
    // rest (§7), so the row reads as menus first, shortcuts second.
    auto& gap = bar.emplace<ToolbarRule>("chrome.gap");
    gap.layout.width = ui::SizeRule::fixed(17);
    gap.layout.height = ui::SizeRule::fixed(16);
    for (const std::string& id : layout.toolbar) {
        const actions::Action* a = actions.registry().find(id);
        if (!a) continue;
        std::function<void(const ui::Rect&)> context;
        if (toolMenu) context = [toolMenu, id](const ui::Rect& r) { toolMenu(id, r); };
        auto& b = bar.emplace<ToolButton>(
            "tool." + id, shortName(*a), [&actions, id] { actions.invoke(id); }, context);
        b.icon = ui::actionIcon(id);
        b.quiet = true;
        b.hint = {{}, id};  // the status line says the action's whole name and its keys
    }
    auto& overflow = bar.emplace<ui::Button>(
        "chrome.more", "More", [&bar, &root] { static_cast<ChromeBar&>(bar).showOverflow(root); });
    overflow.quiet = overflow.iconOnly = true;
    overflow.icon = ui::Icon::More;
    overflow.hint.name = "More menus and actions";
    const bool sidebar = actions.registry().find("ui.sidebar") != nullptr;
    // The engine readout, right-aligned before the Sidebar button: warnings
    // first, in the warning colour and only while there are any; then what
    // the device runs at, quiet.
    if (readout) {
        readout->problems = &bar.emplace<AudioReadout>("chrome.engine.problems", actions, true);
        readout->gap = &bar.emplace<ui::Node>("chrome.engine.gap");
        readout->gap->layout.width = ui::SizeRule::fixed(8);
        readout->format = &bar.emplace<AudioReadout>("chrome.engine", actions, false);
    }
    // The side panel's toggle, at the bar's far right whatever the toolbar holds.
    if (sidebar) {
        auto& b = bar.emplace<SidebarButton>(
            "chrome.sidebar", [&actions] { actions.invoke("ui.sidebar"); },
            [&actions] {
                const actions::Action* a = actions.registry().find("ui.sidebar");
                return a && a->checked && a->checked(actions.context());
            });
        b.hint = {{}, "ui.sidebar"};
    }
}

std::unique_ptr<ui::Node> makeBar() {
    auto bar = std::make_unique<ChromeBar>("chrome");
    bar->layout.height = ui::SizeRule::fixed(40);
    bar->clipsChildren = true;
    return bar;
}

}  // namespace

std::unique_ptr<ui::Node> makeChrome(ui::Root& root, AppActions& actions, ChromeLayout layout,
                                     MenuSources sources) {
    auto bar = makeBar();
    fillChrome(*bar, root, actions, layout, sources, {});
    return bar;
}

Chrome::Chrome(ui::Root& root, AppActions& actions, ChromeLayout layout, std::filesystem::path file)
    : root_(root), actions_(actions), layout_(std::move(layout)), file_(std::move(file)) {}

std::unique_ptr<ui::Node> Chrome::build() {
    auto bar = makeBar();
    bar_ = bar.get();
    fill();
    return bar;
}

void Chrome::fill() {
    if (!bar_) return;
    bar_->clear();
    ReadoutNodes readout;
    fillChrome(
        *bar_, root_, actions_, layout_, sources_,
        [this](const std::string& id, const ui::Rect& r) { openToolMenu(id, r); }, &readout);
    problemsLabel_ = readout.problems;
    readoutGap_ = readout.gap;
    formatLabel_ = readout.format;
    showReadout();
    bar_->relayout();
}

void Chrome::setEngineReadout(std::string format, std::string problems) {
    if (format == format_ && problems == problems_) return;
    format_ = std::move(format);
    problems_ = std::move(problems);
    showReadout();
}

void Chrome::showReadout() {
    if (!formatLabel_ || !problemsLabel_ || !readoutGap_) return;
    problemsLabel_->setText(problems_);
    formatLabel_->setText(format_);
    const bool both = !problems_.empty() && !format_.empty();
    if (readoutGap_->visible != both) {
        readoutGap_->visible = both;
        readoutGap_->relayout();
    }
}

void Chrome::changed() {
    fill();
    if (auto saved = layout_.save(file_); !saved && onError)
        onError("menus: " + saved.error().toString());
}

bool Chrome::inToolbar(const std::string& id) const {
    return std::find(layout_.toolbar.begin(), layout_.toolbar.end(), id) != layout_.toolbar.end();
}

bool Chrome::inMenu(const std::string& title, const std::string& id) const {
    for (const ChromeLayout::Menu& m : layout_.menus)
        if (m.title == title) return std::find(m.items.begin(), m.items.end(), id) != m.items.end();
    return false;
}

void Chrome::toggleToolbar(const std::string& id) {
    if (inToolbar(id))
        std::erase(layout_.toolbar, id);
    else
        layout_.toolbar.push_back(id);
    changed();
}

void Chrome::moveTool(const std::string& id, int delta) {
    auto& t = layout_.toolbar;
    const auto at = std::find(t.begin(), t.end(), id);
    if (at == t.end()) return;
    const auto from = static_cast<int>(at - t.begin());
    const int to = std::clamp(from + delta, 0, static_cast<int>(t.size()) - 1);
    if (to == from) return;
    std::string moved = std::move(t[static_cast<std::size_t>(from)]);
    t.erase(t.begin() + from);
    t.insert(t.begin() + to, std::move(moved));
    changed();
}

void Chrome::toggleMenu(const std::string& title, const std::string& id) {
    for (ChromeLayout::Menu& m : layout_.menus) {
        if (m.title != title) continue;
        if (std::find(m.items.begin(), m.items.end(), id) != m.items.end())
            std::erase(m.items, id);
        else
            m.items.push_back(id);
        changed();
        return;
    }
}

void Chrome::setMenuSource(std::string title, MenuSource source) {
    sources_[std::move(title)] = std::move(source);
    fill();
}

void Chrome::reset() {
    layout_ = ChromeLayout::defaults();
    changed();
}

void Chrome::openToolMenu(const std::string& id, const ui::Rect& anchor) {
    std::vector<ui::MenuItem> items;
    ui::MenuItem left, right, remove, rule, reset;
    left.label = "Move left";
    left.run = [this, id] { moveTool(id, -1); };
    right.label = "Move right";
    right.run = [this, id] { moveTool(id, 1); };
    remove.label = "Remove from toolbar";
    remove.run = [this, id] { toggleToolbar(id); };
    rule.separator = true;
    reset.label = "Reset menus and toolbar";
    reset.run = [this] { this->reset(); };
    items = {left, right, remove, rule, reset};
    root_.openPopup(ui::makeMenu("tool.menu", std::move(items), [this] { root_.closePopup(); }),
                    {anchor.x, anchor.bottom(), 1, 1});
}

}  // namespace supple::gui
