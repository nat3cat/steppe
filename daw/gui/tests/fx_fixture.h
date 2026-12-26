// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// The FX window and the render dialog in a window with an engine and the stock
// plug-ins, and the keys and clicks that drive them; and an engine alone for
// the tests of wording.
#pragma once
#include <doctest/doctest.h>
#include <supple/test/result.h>
#include <cstdlib>
#include <filesystem>
#include <vector>

#include "gui_fixture.h"
#include "image_checks.h"
#include "plugins/fx_window.h"
#include "plugins/plugin_browser.h"
#include "product_fixture.h"
#include "rack/mod_source.h"
#include "render/render_dialog.h"
#include "shell/app_actions.h"
#include "shell/generate.h"
#include "supple/engine/app.h"
#include "supple/host/instance.h"
#include "supple/ui/popup.h"
#include "supple/ui/root.h"
#include "supple/ui/scroll_view.h"
#include "supple/ui/widgets.h"
#include "test_support.h"

namespace supple::gui::test {

inline const cmd::Origin kTestOrigin{cmd::Origin::Type::Test, "fx-render-test", {}};

struct FxFixture : OffscreenWindow, TestEngine {
    std::filesystem::path dir, configDir;
    views::Selection selection;
    std::unique_ptr<ui::Root> root;
    std::unique_ptr<AppActions> actions;
    std::unique_ptr<FloatingPanel> panel;
    std::unique_ptr<FxWindow> fx;
    std::unique_ptr<PreferencesStore> preferences;
    std::unique_ptr<RenderDialog> render;
    bool ok = false;
    std::optional<model::Id> editVoice;

    enum class Bundle { Archived, Current };
    // `fixtures`: the host test plug-ins too (com.suppleaudio.test.*). `more`: other plug-in files.
    // `scratch`: the unsaved project's folder in `dir`; empty: it has none of its own.
    explicit FxFixture(bool fixtures = false, Bundle bundle = Bundle::Archived,
                       const std::vector<std::filesystem::path>& more = {},
                       const std::filesystem::path& scratch = {}) {
        dir = std::filesystem::path(__FILE__)
                  .parent_path()
                  .parent_path()
                  .parent_path()
                  .parent_path() /
              "build" / ("supple-fx-render-" + std::to_string(testProcessId()));
        std::filesystem::remove_all(dir);
        configDir = dir / "config";
        std::filesystem::create_directories(configDir);
        testConfigHome(configDir);
        if (!openWindow("fx-render-test", 1100, 740)) return;
        engine::AppOptions options;
        options.workdir = dir;
        options.chainDir = dir / "chains";
        options.presetDir = dir / "presets";
        if (!scratch.empty()) options.scratchDir = dir / scratch;
        if (bundle == Bundle::Current)
            options.pluginPath = {std::filesystem::path(SUPPLE_CLAP_DIR)};
        else
            options.pluginPath = {std::filesystem::path(SUPPLE_SESSION_CLAP_DIR),
                                  std::filesystem::path(SUPPLE_CLAP_DIR) / "Script Player.clap"};
        if (fixtures) options.pluginPath.push_back(FIXTURE_CLAP_PATH);
        options.pluginPath.insert(options.pluginPath.end(), more.begin(), more.end());
        options.identity = host::HostIdentity{name(), "Supple Audio", "", "0"};
        startEngine(std::move(options), Attach::Yes,
                    [this](cmd::Registry& r) { registerGuiCommands(r, selection); });
        root = std::make_unique<ui::Root>(*window, fonts, ui::Theme::dark());
        actions = std::make_unique<AppActions>(registry, *commands, selection,
                                               actions::Keymap::defaultFile(slug()));
        panel = std::make_unique<FloatingPanel>(*platform, *window, *root, SUPPLE_GUI_FONTS_DIR,
                                                "FX", 840, 560, 800, 360);
        panel->onUnhandledKey = [this](const ui::KeyEvent& e, ui::Root& source) {
            const bool typing = source.focused() && source.focused()->role() == ui::Role::TextField;
            return actions->key(e.key, e.mods, typing, keySections(source));
        };
        FxWindow::Hooks hooks;
        hooks.editVoice = [this](model::Id id) -> Status {
            editVoice = id;
            return {};
        };
        // The parameter menu's source and remove rows, as the app gives them.
        hooks.sourceItems = [this](const model::EnvTarget& target) {
            return modRouteItems(*actions, app->head(), nullptr, target);
        };
        fx = std::make_unique<FxWindow>(*commands, *root, *panel, std::move(hooks),
                                        Favourites::defaultFile(slug()));
        preferences = std::make_unique<PreferencesStore>(*app);
        render = std::make_unique<RenderDialog>(*root, *commands, dialogs, *preferences);
        actions->addUi(
            "ui.fx.chain", "FX: chain…", "track",
            [this](const json::Value& v) -> Status { return fx->openFor(selection, v); });
        actions->addUi("ui.render", "File: render…", [this] { render->open(); });
        actions->addUi("ui.fx.move_up", "FX: move up", [this] { fx->moveSelected(-1); });
        actions->addUi("ui.fx.move_down", "FX: move down", [this] { fx->moveSelected(1); });
        root->onUnhandledKey = [this](const ui::KeyEvent& e) {
            const bool typing = root->focused() && root->focused()->role() == ui::Role::TextField;
            return actions->key(e.key, e.mods, typing);
        };
        auto frame = std::make_unique<ui::Node>("window");
        frame->layout.dir = ui::Layout::Dir::Row;
        frame->emplace<ui::Node>("body");
        root->setContent(std::move(frame));
        root->frame(false);
        ok = true;
    }
    ~FxFixture() {
        // Destroy the panels before the root they point into.
        render.reset();
        fx.reset();
        panel.reset();
        actions.reset();
        root.reset();
        dispatcher.reset();
        app.reset();
        std::filesystem::remove_all(dir);
    }

    Result<json::Value> run(const char* command, json::Value args) {
        return dispatcher->execute({command, std::move(args), kTestOrigin});
    }
    // run, which must succeed: its result. `exec` takes the arguments as JSON text.
    json::Value call(const char* command, json::Value args) {
        return requireValue(run(command, std::move(args)));
    }
    json::Value exec(const char* command, std::string_view args) {
        return call(command, json::parse(args).value());
    }
    json::Value args(std::initializer_list<std::pair<const char*, json::Value>> fields) {
        json::Value o = json::Value::object();
        for (const auto& [k, v] : fields) o[k] = v;
        return o;
    }
    model::Id addTrack(const char* name) {
        auto r = requireValue(run("track.add", args({{"type", "channel"}, {"name", name}})));
        auto id = model::Id::parse(r["track"].asString());
        REQUIRE(id);
        return *id;
    }
    // The first channel strip (generateSession makes tr_1, tr_2, …).
    model::Id firstChannel() {
        for (const auto& e : app->head().tracks)
            if (e.value->type == model::StripType::Channel) return e.id;
        FAIL("no channel track");
        return {};
    }
    std::size_t trackCount() { return app->head().tracks.size(); }
    // The media path of the first item on the track named `name`.
    std::string sourcePathOf(const std::string& name) {
        const model::Session& s = app->head();
        for (const auto& t : s.tracks)
            if (t.value->name == name)
                for (const auto& i : s.items)
                    if (i.value->track == t.id && i.value->activeTake) {
                        const model::Take* take = s.takes.find(*i.value->activeTake);
                        if (!take || !take->source) continue;
                        if (const model::MediaSource* media = s.media.find(*take->source))
                            return media->path;
                    }
        return {};
    }
    ui::Root& uiRoot() { return root->popupOpen() || !fx->isOpen() ? *root : panel->root(); }
    void finishRender() {
        REQUIRE_FALSE(render->job().empty());
        call("job.wait", args({{"job", render->job()}}));
        render->tick();
        REQUIRE(render->job().empty());
    }
    void frame() {
        root->damageAll();
        root->frame(false);
        if (panel->isOpen()) {
            panel->root().damageAll();
            panel->frame(false);
        }
    }
    // Clicks need a layout pass: a popup has no bounds until the next frame.
    bool click(const std::string& id) {
        frame();
        const bool hit = uiRoot().click(id);
        frame();
        return hit;
    }
    void type(std::string_view text) {
        uiRoot().text(text);
        frame();
    }
    // A press and release of `button` on the first row of a list.
    void pressFirstRow(const std::string& id, int button) {
        frame();
        auto* node = uiRoot().find(id);
        REQUIRE(node);
        const ui::Point at{node->bounds().x + 10, node->bounds().y + 8};
        uiRoot().pointer({ui::PointerEvent::Type::Down, at, button});
        uiRoot().pointer({ui::PointerEvent::Type::Up, at, button});
        frame();
    }
    void key(const char* chord) {
        const auto c = actions::parseChord(chord);
        REQUIRE(c);
        uiRoot().key(c->key, c->mods);
        frame();
    }
    std::size_t historyCount() {
        // The full linear undo depth (history.list caps at 20 entries).
        return app->versions().history(1000).size();
    }
    std::string fxStatus() {
        auto* label = dynamic_cast<ui::Label*>(uiRoot().find("fx.status"));
        return label ? label->text() : std::string();
    }
    void snapshot(const char* name) {
        if (!std::getenv("SUPPLE_TEST_SNAPSHOTS")) return;
        frame();
        test::snapshot(uiRoot().readBack(), name);
    }
    void golden(const char* name) { checkGolden(uiRoot().readBack(), name); }
    // The stock plugins build with ALL: a partial build has none, and the FX
    // tests skip rather than fail (false, said as a skip).
    bool stockPlugins() {
        auto r = run("plugin.list", json::Value::object());
        if (r && !(*r)["plugins"].asArray().empty()) return true;
        MESSAGE("skipped: no stock plugins (a partial build)");
        return false;
    }
    // The first parameter of `effect` that fx.describe marks modulatable (a
    // semantic plug-in's, by key), or empty.
    std::string modulatableParam(model::Id effect) {
        auto described =
            requireValue(run("fx.describe", args({{"fx", effect.str()}, {"full", true}})));
        if (described["params"].isObject())
            for (const auto& m : described["params"].asObject())
                if (const json::Value* mod = m.value.find("modulatable"); mod && mod->asBool())
                    return m.key;
        return {};
    }
    // Finds a stock plugin id by display name (the scan ordering varies).
    std::string pluginId(const char* name) {
        auto r = requireValue(run("plugin.list", json::Value::object()));
        for (const json::Value& p : r["plugins"].asArray()) {
            const json::Value* n = p.find("name");
            if (n && n->isString() && n->asString() == name) return p.find("id")->asString();
        }
        FAIL("no plugin named " << name);
        return {};
    }
    model::Id addFx(model::Id track, const char* name) {
        auto made =
            requireValue(run("fx.add", args({{"track", track.str()}, {"plugin", pluginId(name)}})));
        return *model::Id::parse(made["fx"].asString());
    }
    // Gives `effect` another plug-in, at its defaults, in one edit of the model.
    void replacePlugin(model::Id effect, const char* name) {
        const std::string id = pluginId(name);
        const auto edit = requireValue(app->beginTransaction(kTestOrigin, "Replace plug-in"));
        app->txn().modify<model::FxInstance>(effect, [&](model::FxInstance& x) {
            x.plugin = model::PluginRef{};
            x.plugin.id = id;
            x.plugin.name = name;
            x.patch.reset();
            x.state.reset();
            x.params.clear();
        });
        REQUIRE(app->commitTransaction(edit));
    }
    // The Parameters tab's slider for `key`, scrolled into view.
    ui::Slider* paramSlider(const std::string& key) {
        frame();
        auto* slider = dynamic_cast<ui::Slider*>(uiRoot().find("fx.param." + key));
        REQUIRE(slider);
        for (ui::Node* n = slider->parent(); n; n = n->parent())
            if (auto* view = dynamic_cast<ui::ScrollView*>(n)) {
                view->scrollTo(view->scroll() + slider->bounds().y - view->bounds().y - 20);
                break;
            }
        frame();
        return slider;
    }
};

// The engine and the app's commands without a window, for the tests of
// words alone (they need the session and the registry, nothing drawn).
struct WordsFixture : ScratchDir, TestEngine {
    views::Selection selection;
    WordsFixture() : ScratchDir("fx-words") {
        engine::AppOptions options;
        options.workdir = path;
        startEngine(std::move(options), Attach::Yes,
                    [this](cmd::Registry& r) { registerGuiCommands(r, selection); });
    }
};

}  // namespace supple::gui::test
