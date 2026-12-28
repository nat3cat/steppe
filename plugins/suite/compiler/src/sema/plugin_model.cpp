// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
//
// The plugin: its identity, parameters, ports, files, sources, factory patches
// and hooks.
#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "sema.h"
#include "supple/script.h"

namespace supple::scriptc {

namespace {

// A member's name as a patch key: lowCut -> low_cut.
std::string snakeCase(const std::string& name) {
    std::string out;
    for (size_t i = 0; i < name.size(); ++i) {
        const char c = name[i];
        if (std::isupper(static_cast<unsigned char>(c))) {
            if (i > 0 && name[i - 1] != '_' &&
                (std::islower(static_cast<unsigned char>(name[i - 1])) ||
                 std::isdigit(static_cast<unsigned char>(name[i - 1])) ||
                 (i + 1 < name.size() && std::islower(static_cast<unsigned char>(name[i + 1])))))
                out += '_';
            out += static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        } else {
            out += c;
        }
    }
    return out;
}

bool validKey(const std::string& k) {
    // core-params: [a-z][a-z0-9_]*(\.[a-z][a-z0-9_]*)*
    bool start = true;
    for (char c : k) {
        if (start) {
            if (!(c >= 'a' && c <= 'z')) return false;
            start = false;
        } else if (c == '.') {
            start = true;
        } else if (!((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_')) {
            return false;
        }
    }
    return !start && !k.empty();
}

const std::set<std::string>& roleVocabulary() {
    static const std::set<std::string> roles = {
        "level",  "gain",    "mix",       "brightness", "resonance", "time",      "rate",
        "depth",  "pitch",   "width",     "pan",        "drive",     "threshold", "ratio",
        "attack", "release", "frequency", "q",          "mode",      "enable",    "seed"};
    return roles;
}

}  // namespace

bool Sema::findPlugin() {
    std::vector<StructDecl*> plugins;
    for (StructDecl* s : allStructs_)
        if (s->base != PluginKind::None) plugins.push_back(s);
    if (plugins.empty()) {
        error(Loc{1, 1}, "script.plugin.missing", "the script declares no plugin",
              "declare one struct that derives from Effect (audio in and out): "
              "struct MyPlugin : Effect { ... };");
        return false;
    }
    StructDecl* s = plugins[0];
    if (plugins.size() > 1) {
        error(plugins[1]->loc, "script.plugin.two",
              "a script declares one plugin; " + s->name + " is already one",
              "make the others plain structs and hold them as members");
        return false;
    }
    if (s->outer) {
        error(s->loc, "script.plugin.nested", "the plugin struct is declared at the top level",
              "move the struct that derives from Effect to the top level of the file");
        return false;
    }
    out_.plugin.decl = s;
    out_.plugin.kind = s->base;
    return true;
}

void Sema::extractPlugin() {
    if (!findPlugin()) return;
    PluginModel& p = out_.plugin;
    const InStruct scope(*this, p.decl, true);  // its members' declarations
    if (p.kind == PluginKind::NoteEffect)
        error(p.decl->baseLoc, "script.plugin.kind",
              "note effects are not available to scripts yet (scripts send no notes)",
              "derive from Effect (audio in, audio out) or Instrument (notes in, audio out)");
    extractInfo();
    std::set<std::string> keys;  // of parameters and ports, which cables and patches name
    extractParams(keys);
    extractPorts(keys);
    extractFiles();
    extractSources();
    // State the editor sees.
    for (FieldDecl* f : p.decl->fields)
        if (!f->isStatic && Builtins::isShared(f->qt.type))
            p.shared.push_back(SharedModel{f->name, f->offset, f->qt.type->size});
    extractHooks();
}

void Sema::extractInfo() {
    const StructDecl* s = out_.plugin.decl;
    const bool module = out_.plugin.kind == PluginKind::Module;
    const BuiltinClass* type = module ? b_.cls("ModuleInfo") : b_.info();
    for (FieldDecl* f : s->fields)
        if (f->isStatic && f->qt.type && f->qt.type->kind == TypeKind::Object &&
            f->qt.type->builtin == type && (!module || (f->name == "info" && f->spec->isConstexpr)))
            return evaluateInfo(f);
    error(s->loc, module ? "script.module.info" : "script.plugin.info",
          s->name + " needs its identity",
          "add  static constexpr " + std::string(module ? "ModuleInfo" : "Info") +
              " info = {.name = \"" + s->name + "\", .id = \"com.example." + snakeCase(s->name) +
              "\"};");
}

void Sema::extractParams(std::set<std::string>& keys) {
    PluginModel& p = out_.plugin;
    for (FieldDecl* f : p.decl->fields) {
        const Type* t = f->qt.type;
        if (!t || !f->init || f->isStatic) continue;
        if (t->group)
            evaluateGroup(f);
        else if (t->builtin == b_.param() || (t->members && t->element->builtin == b_.param()))
            evaluateParam(f);
    }
    std::map<std::uint32_t, std::string> ids;
    for (std::size_t i = 0; i < p.params.size(); ++i) {
        const ParamModel& pm = p.params[i];
        const Loc at = p.paramFields[i]->loc;
        if (pm.polyModulatable && p.kind == PluginKind::Module)
            error(at, "script.module.modulation",
                  "module modulation uses polyphonic parameter cables",
                  "drop .polyModulated() and read the module parameter with at(i, c)");
        else if (pm.polyModulatable && p.kind != PluginKind::Instrument)
            error(at, "script.param.poly",
                  "only an instrument's parameters are modulated per voice",
                  "drop .polyModulated(), or derive from Instrument");
        if (!keys.insert(pm.key).second)
            error(at, p.kind == PluginKind::Module ? "script.module.key" : "script.param.key",
                  "two parameters have the key '" + pm.key + "'",
                  "rename one, or give it a key of its own: .withKey(\"other_key\")");
        const auto [it, fresh] = ids.emplace(pm.id, pm.key);
        if (!fresh)
            error(at, "script.param.id",
                  "'" + pm.key + "' and '" + it->second + "' have the same id " +
                      std::to_string(pm.id),
                  "give one an explicit id: .withId(n)");
    }
    for (const auto& key : p.info.retiredKeys)
        if (!keys.insert(key).second)
            error(p.decl->loc, "script.plugin.info",
                  "retired parameter key '" + key + "' is repeated or still in use",
                  "list each retired key once and give new parameters their own keys");
    resolveActivity();
}

void Sema::extractPorts(std::set<std::string>& keys) {
    PluginModel& p = out_.plugin;
    if (p.kind != PluginKind::Module) return;
    int inputs = 0, outputs = 0;
    for (FieldDecl* f : p.decl->fields) {
        const Type* t = f->qt.type;
        if (!t || f->isStatic || !f->init ||
            !(b_.isPort(t) || (t->members && b_.isPort(t->element))))
            continue;
        const std::size_t before = p.ports.size();
        evaluatePort(f);
        for (std::size_t j = before; j < p.ports.size(); ++j) {
            PortModel& port = p.ports[j];
            port.index = port.output ? outputs++ : inputs++;
            if (!keys.insert(port.key).second)
                error(f->loc, "script.module.key",
                      "a port or parameter already has key '" + port.key + "'",
                      "rename this module member or give it .withKey(\"other_key\")");
            if (port.index >= 32)
                error(f->loc, "script.module.port_limit",
                      "a module has at most 32 inputs and 32 outputs",
                      "reduce the declaration arrays or split the module");
        }
    }
}

void Sema::extractFiles() {
    PluginModel& p = out_.plugin;
    for (FieldDecl* f : p.decl->fields)
        if (!f->isStatic && f->init && b_.isFile(f->qt.type)) evaluateFile(f);
    std::set<std::string> keys;
    for (std::size_t i = 0; i < p.files.size(); ++i)
        if (!keys.insert(p.files[i].key).second)
            error(p.fileFields[i]->loc, "script.file.key",
                  "two files have the key '" + p.files[i].key + "'",
                  "rename one, or give it a key of its own: .withKey(\"other_key\")");
}

// Modulation sources: keys of their own, apart from an instrument's built-in
// ones.
void Sema::extractSources() {
    PluginModel& p = out_.plugin;
    for (FieldDecl* f : p.decl->fields)
        if (!f->isStatic && f->init && b_.isSource(f->qt.type)) evaluateSource(f);
    std::set<std::string> keys;
    for (std::size_t i = 0; i < p.sources.size(); ++i) {
        const SourceModel& sm = p.sources[i];
        const Loc at = p.sourceFields[i]->loc;
        if (!keys.insert(sm.key).second)
            error(at, "script.source.key", "two sources have the key '" + sm.key + "'",
                  "rename one, or give it a key of its own: .withKey(\"other_key\")");
        if (p.kind == PluginKind::Instrument)
            for (const auto& builtin : script::detail::kInstrumentSources)
                if (sm.key == builtin.key)
                    error(at, "script.source.key",
                          "'" + sm.key + "' is one of an instrument's own sources",
                          "an instrument already has it; name yours differently, or use the "
                          "runtime's");
        if (sm.perVoice && p.kind != PluginKind::Instrument)
            error(at, "script.source.voice", "only an instrument's sources have a value per voice",
                  "declare it with source(\"" + sm.name + "\"), or derive from Instrument");
    }
    if (p.sources.size() > 32)
        error(p.sourceFields[32]->loc, "script.source.count", "a plugin has at most 32 sources",
              "share one source between uses");
}

std::string Sema::paramMember(Expr* e) {
    if (e->kind == ExprKind::Name) {
        const auto& path = static_cast<NameExpr*>(e)->path;
        return path.size() == 1 ? path[0] : std::string();
    }
    if (e->kind == ExprKind::Index) {
        const auto* index = static_cast<IndexExpr*>(e);
        const std::string name = paramMember(index->object);
        std::int64_t at = 0;
        if (!name.empty() && constantInt(index->index, at))
            return name + "[" + std::to_string(at) + "]";
    }
    if (e->kind == ExprKind::Member) {
        const auto* member = static_cast<MemberExpr*>(e);
        const std::string of = paramMember(member->object);
        if (!of.empty()) return of + "." + member->member;
    }
    return {};
}

void Sema::evaluatePatches(FunctionDecl* f) {
    const auto syntax = [&](Loc loc) {
        error(
            loc, "script.patch.declaration", "factoryPatches() contains only patch declarations",
            "write p.add(\"Name\").set(parameter, physicalValue); with constant names and values");
    };
    if (!f->body || f->body->kind != StmtKind::Compound) {
        syntax(f->loc);
        return;
    }
    // Constant expressions obey the hook's C++ scope too: its builder
    // argument may hide a member/constant of the same name.
    auto savedScopes = std::move(scopes_);
    auto* savedFn = fn_;
    fn_ = f;
    scopes_.emplace_back();
    declareLocal(f->params[0]);
    std::set<std::string> names;
    std::set<uint32_t> assigned;
    std::set<std::string> routed;
    auto& patches = out_.plugin.factoryPatches;
    for (Stmt* stmt : static_cast<CompoundStmt*>(f->body)->body) {
        if (stmt->kind != StmtKind::Expr) {
            syntax(stmt->loc);
            continue;
        }
        Expr* e = static_cast<ExprStmt*>(stmt)->expr;
        std::vector<CallExpr*> chain;
        while (e && e->kind == ExprKind::Call) {
            auto* call = static_cast<CallExpr*>(e);
            if (call->callee->kind != ExprKind::Member) break;
            chain.push_back(call);
            e = static_cast<MemberExpr*>(call->callee)->object;
        }
        if (!e || e->kind != ExprKind::Name ||
            static_cast<NameExpr*>(e)->path != std::vector<std::string>{f->params[0]->name} ||
            chain.empty()) {
            syntax(stmt->loc);
            continue;
        }
        std::reverse(chain.begin(), chain.end());
        // Like the native builder, continue the patch up to the next
        // add(). A large key map need not be one deeply nested call.
        auto* add = chain.front();
        size_t begin = 0;
        if (static_cast<MemberExpr*>(add->callee)->member == "add") {
            if (add->args.size() != 1) {
                syntax(add->loc);
                continue;
            }
            auto name = evaluate(add->args[0]);
            if (!name || name->kind != Constant::Kind::String) {
                syntax(add->loc);
                continue;
            }
            auto& entry = patches.emplace_back();
            entry.name = name->stringValue;
            if (entry.name.empty() || entry.name.size() > 64 ||
                entry.name.find('\0') != std::string::npos || !names.insert(entry.name).second)
                error(add->loc, "script.patch.name",
                      "factory patch names must be unique, nonempty and at most 64 bytes",
                      "give each patch a distinct short name");
            assigned.clear();
            routed.clear();
            begin = 1;
        } else if (patches.empty()) {
            syntax(add->loc);
            continue;
        }
        FactoryPatchModel& patch = patches.back();
        for (size_t i = begin; i < chain.size(); ++i) {
            auto* set = chain[i];
            if (static_cast<MemberExpr*>(set->callee)->member == "route") {
                if (out_.plugin.kind == PluginKind::Module)
                    error(
                        set->loc, "script.module.route", "modules are joined by rack cables",
                        "connect module ports or parameters with a rack cable; patches set knobs");
                else
                    evaluateRoute(set, patch, routed);
                continue;
            }
            if (static_cast<MemberExpr*>(set->callee)->member == "file") {
                evaluatePatchFile(set, patch);
                continue;
            }
            if (static_cast<MemberExpr*>(set->callee)->member != "set" || set->args.size() != 2 ||
                paramMember(set->args[0]).empty()) {
                syntax(set->loc);
                continue;
            }
            const std::string member = paramMember(set->args[0]);
            auto p = std::find_if(out_.plugin.params.begin(), out_.plugin.params.end(),
                                  [&](const ParamModel& m) { return member == m.member; });
            if (p == out_.plugin.params.end() || p->output || member == f->params[0]->name ||
                member.starts_with(f->params[0]->name + "[")) {
                error(set->args[0]->loc, "script.patch.param",
                      "a factory patch sets a writable Param member",
                      "use a Param member of this plugin, not a meter or a text key");
                continue;
            }
            if (!assigned.insert(p->id).second)
                error(set->loc, "script.patch.duplicate",
                      "a factory patch sets '" + p->key + "' twice",
                      "keep one .set() for each parameter in this patch");
            auto value = evaluate(set->args[1]);
            if (!value) continue;
            double physical = 0;
            if (value->kind == Constant::Kind::String && p->kind == ParamModel::Kind::Choice) {
                size_t choice = 0;
                std::string all;
                while (choice < p->choices.size() &&
                       script::detail::choiceKey(*p, choice) != value->stringValue)
                    ++choice;
                for (size_t k = 0; k < p->choices.size(); ++k)
                    all += (all.empty() ? "\"" : ", \"") + script::detail::choiceKey(*p, k) + "\"";
                if (choice == p->choices.size()) {
                    error(set->loc, "script.patch.choice",
                          "unknown choice key '" + value->stringValue + "'",
                          "use one of " + p->key + "'s keys: " + all);
                    continue;
                }
                physical = static_cast<double>(choice);
            } else if (value->numeric()) {
                physical = value->asDouble();
            } else {
                error(set->loc, "script.patch.value",
                      "a factory patch value is a constant physical number, boolean or choice key",
                      "write a number in the parameter's unit, a bool, or a choice key in quotes");
                continue;
            }
            if (!std::isfinite(physical) || physical < p->min || physical > p->max ||
                (p->kind != ParamModel::Kind::Continuous && physical != std::floor(physical)))
                error(
                    set->loc, "script.patch.range",
                    "factory patch value for '" + p->key +
                        "' is outside its range or not a whole step",
                    "use a value in the Param's declared physical range (percent as 30, not 0.3)");
            patch.values.emplace_back(p->id, physical);
        }
    }
    scopes_ = std::move(savedScopes);
    fn_ = savedFn;
}

// p.file(sample, "factory:pad.flac"): a file member and one of the
// plugin's factory files.
void Sema::evaluatePatchFile(CallExpr* call, FactoryPatchModel& patch) {
    const std::string example = "p.add(\"Name\").file(sample, \"factory:pad.flac\")";
    const FileModel* file = nullptr;
    if (call->args.size() == 2 && call->args[0]->kind == ExprKind::Name)
        for (const FileModel& m : out_.plugin.files)
            if (static_cast<NameExpr*>(call->args[0])->path == std::vector<std::string>{m.member})
                file = &m;
    if (!file) {
        error(call->loc, "script.patch.file", "a factory patch's file is a file member's", example);
        return;
    }
    auto value = evaluate(call->args[1]);
    if (!value) return;
    if (value->kind != Constant::Kind::String ||
        !script::detail::factoryFileName(value->stringValue)) {
        error(call->args[1]->loc, "script.patch.file",
              "a factory patch's file is one of the plugin's factory files, \"factory:<name>\"",
              example);
        return;
    }
    for (const auto& [id, given] : patch.files)
        if (id == file->id) {
            error(call->loc, "script.patch.duplicate",
                  "a factory patch sets '" + file->key + "' twice",
                  "keep one .file() for each file in this patch");
            return;
        }
    patch.files.emplace_back(file->id, value->stringValue);
}

// p.route("lfo1>cutoff", 1.5) or p.route("lfo1>cutoff", 1.5, "modwheel"):
// names a source (the script's, or an instrument's own) and a parameter
// routes may move. The plugin's definition checks the rest as a patch's
// routes are checked.
void Sema::evaluateRoute(CallExpr* call, FactoryPatchModel& patch, std::set<std::string>& routed) {
    const PluginModel& p = out_.plugin;
    const std::string example = "p.add(\"Name\").route(\"lfo1>cutoff\", 1.5, \"modwheel\")";
    if (call->args.size() != 2 && call->args.size() != 3) {
        error(call->loc, "script.patch.route",
              ".route() takes the route, its amount and, optionally, a source it goes through",
              example);
        return;
    }
    auto route = evaluate(call->args[0]);
    auto amount = evaluate(call->args[1]);
    std::optional<Constant> via;
    if (call->args.size() == 3) via = evaluate(call->args[2]);
    if (!route || route->kind != Constant::Kind::String || !amount || !amount->numeric() ||
        (call->args.size() == 3 && (!via || via->kind != Constant::Kind::String))) {
        error(call->loc, "script.patch.route",
              ".route() takes text in quotes, a constant number and optionally text", example);
        return;
    }
    const auto isSource = [&](const std::string& key) {
        for (const SourceModel& s : p.sources)
            if (s.key == key) return true;
        if (p.kind == PluginKind::Instrument)
            for (const auto& b : script::detail::kInstrumentSources)
                if (key == b.key) return true;
        return false;
    };
    const std::string& text = route->stringValue;
    const size_t arrow = text.find('>');
    const std::string from = arrow == std::string::npos ? text : text.substr(0, arrow);
    const std::string to = arrow == std::string::npos ? std::string() : text.substr(arrow + 1);
    bool ok = true;
    if (!isSource(from)) {
        error(call->args[0]->loc, "script.patch.route",
              "'" + from + "' is not one of this plugin's sources",
              "a route is \"source>parameter\", the source a Source member's key" +
                  std::string(p.kind == PluginKind::Instrument
                                  ? " or one of an instrument's own (velocity, modwheel ...)"
                                  : ""));
        ok = false;
    }
    const auto dest = std::find_if(p.params.begin(), p.params.end(),
                                   [&](const ParamModel& m) { return m.key == to; });
    if (dest == p.params.end() || !dest->modulatable || dest->output ||
        dest->kind != ParamModel::Kind::Continuous) {
        error(call->args[0]->loc, "script.patch.route",
              "'" + to + "' is not a parameter routes may move",
              "name a continuous parameter marked .modulated() or .polyModulated(), by its key");
        ok = false;
    }
    if (via && !isSource(via->stringValue)) {
        error(call->args[2]->loc, "script.patch.route",
              "'" + via->stringValue + "' is not one of this plugin's sources",
              "the third argument names a source the route goes through, or leave it out");
        ok = false;
    }
    if (ok && !routed.insert(text).second) {
        error(call->loc, "script.patch.route", "a factory patch has the route '" + text + "' twice",
              "keep one .route() for each source and parameter");
        ok = false;
    }
    if (ok)
        patch.routes.push_back({text, via ? via->stringValue : std::string(), amount->asDouble()});
}

namespace {

// Reads the braces of Info or ModuleInfo into the model, member by member.
class InfoReader {
  public:
    explicit InfoReader(Sema& sema)
        : sema_(sema),
          info_(sema.out_.plugin.info),
          module_(sema.out_.plugin.kind == PluginKind::Module),
          code_(module_ ? "script.module.info" : "script.plugin.info"),
          type_(module_ ? "ModuleInfo" : "Info") {}

    void read(InitListExpr* list) {
        const auto& members = module_ ? moduleMembers() : pluginMembers();
        std::string order;
        for (const Member& m : members) order += (order.empty() ? "" : ", ") + m.name;
        std::set<std::size_t> given;
        for (auto& item : list->items) {
            if (item.designator.empty()) {
                sema_.error(item.loc, code_,
                            "name each of " + type_ + "'s members: .name = \"...\"",
                            "{.name = \"Tilt\", .id = \"com.example.tilt\"}");
                continue;
            }
            const auto at = std::find_if(members.begin(), members.end(), [&](const Member& m) {
                return m.name == item.designator;
            });
            if (at == members.end()) {
                sema_.error(item.loc, code_, type_ + " has no member '" + item.designator + "'",
                            "its members: " + order);
                continue;
            }
            const auto index = static_cast<std::size_t>(at - members.begin());
            if (!given.insert(index).second)
                sema_.error(item.loc, code_, "." + at->name + " is given twice",
                            "give each member of " + type_ + " once");
            else if (index != *given.rbegin())
                sema_.error(item.loc, "script.type.designator_order",
                            "designated initializers must follow " + type_ + "'s order: " + order,
                            "move ." + at->name + " earlier");
            auto v = sema_.evaluate(item.value);
            if (!v) continue;
            name_ = at->name;
            loc_ = item.loc;
            (this->*at->read)(*v, *at);
        }
    }

  private:
    struct Member {
        std::string name;
        void (InfoReader::*read)(const Constant&, const Member&);
        std::string InfoModel::* text = nullptr;
        int InfoModel::* number = nullptr;
    };

    static std::vector<Member> common() {
        using R = InfoReader;
        using I = InfoModel;
        return {{"name", &R::text, &I::name},
                {"id", &R::text, &I::id},
                {"vendor", &R::text, &I::vendor},
                {"version", &R::text, &I::version},
                {"description", &R::text, &I::description},
                {"url", &R::text, &I::url}};
    }
    // In the order the runtime declares them.
    static const std::vector<Member>& pluginMembers() {
        using R = InfoReader;
        static const auto members = [] {
            auto m = common();
            m.insert(m.end(), {{"features", &R::tags},
                               {"channels", &R::channels},
                               {"sidechain", &R::sidechain},
                               {"outputs", &R::outputs},
                               {"voices", &R::number, nullptr, &InfoModel::voices},
                               {"latency", &R::number, nullptr, &InfoModel::latency},
                               {"tail", &R::number, nullptr, &InfoModel::tail},
                               {"retiredKeys", &R::retiredKeys}});
            return m;
        }();
        return members;
    }
    static const std::vector<Member>& moduleMembers() {
        using R = InfoReader;
        static const auto members = [] {
            auto m = common();
            m.insert(m.end(),
                     {{"tags", &R::tags}, {"width", &R::dimension}, {"height", &R::dimension}});
            return m;
        }();
        return members;
    }

    void refuse(const std::string& message, const std::string& hint) {
        sema_.error(loc_, code_, "." + name_ + message, "." + name_ + hint);
    }

    void text(const Constant& v, const Member& m) {
        if (v.kind != Constant::Kind::String) return refuse(" is text in quotes", " = \"...\"");
        info_.*m.text = v.stringValue;
    }
    void number(const Constant& v, const Member& m) {
        if (v.kind != Constant::Kind::Int) return refuse(" is a whole number", " = 0");
        info_.*m.number = static_cast<int>(v.intValue);
    }
    void dimension(const Constant& v, const Member& m) {
        if (v.kind != Constant::Kind::Int || v.intValue < 0 || v.intValue > 2147483647)
            return refuse(" is a whole number, 0 or more", " = 0 for automatic layout");
        (m.name == "width" ? info_.width : info_.height) = static_cast<int>(v.intValue);
    }
    void sidechain(const Constant& v, const Member&) {
        if (v.kind != Constant::Kind::Bool) return refuse(" is true or false", " = true");
        info_.sidechain = v.boolValue;
    }
    void channels(const Constant& v, const Member&) {
        if (v.kind != Constant::Kind::List)
            return refuse(" is a list: {2, 1}", " = {2, 1}: stereo, else mono");
        for (const Constant& c : v.list) {
            if (c.kind != Constant::Kind::Int || c.intValue < 1 || c.intValue > 16)
                return refuse(" lists bus widths from 1 to 16", " = {2, 1}");
            info_.channels.push_back(static_cast<int>(c.intValue));
        }
        if (info_.channels.size() > 4)
            sema_.error(loc_, code_, "at most four channel layouts",
                        "keep the four layouts the plugin needs most");
    }
    // CLAP also allows a vendor namespace on a custom feature.
    // Module tags stay a flat vocabulary.
    static bool word(std::string_view text) {
        return !text.empty() && std::all_of(text.begin(), text.end(), [](char ch) {
            return (ch >= 'a' && ch <= 'z') || (ch >= '0' && ch <= '9') || ch == '-';
        });
    }
    bool tagName(std::string_view text) const {
        if (text.size() > 32) return false;
        const auto split = text.find(':');
        if (split == std::string_view::npos) return word(text);
        if (module_ || !word(text.substr(split + 1))) return false;
        auto owner = text.substr(0, split);
        for (;;) {
            const auto dot = owner.find('.');
            if (!word(owner.substr(0, dot))) return false;
            if (dot == std::string_view::npos) return true;
            owner.remove_prefix(dot + 1);
        }
    }
    void tags(const Constant& v, const Member&) {
        if (v.kind != Constant::Kind::List)
            return refuse(" is a list of tags: {\"utility\"}", " = {\"utility\"}");
        auto& tags = module_ ? info_.tags : info_.features;
        for (const Constant& c : v.list) {
            const std::string& tag = c.stringValue;
            if (c.kind != Constant::Kind::String || !tagName(tag))
                return refuse(module_ ? " lists tags: lower case, digits and '-'"
                                      : " lists features in lower case, digits and '-' with an "
                                        "optional namespace",
                              module_ ? " = {\"utility\", \"poly\"}"
                                      : " = {\"example:harp\", \"synthesizer\"}");
            if (!module_ && (tag == "instrument" || tag == "audio-effect" || tag == "note-effect"))
                return sema_.error(
                    loc_, code_, "'" + tag + "' is the main category, which the kind gives",
                    "leave it out; list what the plugin is: .features = {\"reverb\"}");
            tags.push_back(tag);
        }
        if (tags.size() > 4)
            sema_.error(loc_, code_, "at most four " + name_,
                        "keep the four that say most about it");
    }
    void outputs(const Constant& v, const Member&) {
        if (v.kind != Constant::Kind::List)
            return refuse(" is a list of names: {\"Kick\", \"Snare\"}", " = {\"Kick\", \"Snare\"}");
        for (const Constant& c : v.list) {
            if (c.kind != Constant::Kind::String || c.stringValue.empty())
                return refuse(" lists names in quotes", " = {\"Kick\", \"Snare\"}");
            info_.outputs.push_back(c.stringValue);
        }
        if (info_.outputs.size() > 8)
            sema_.error(loc_, code_, "at most eight extra outputs",
                        "keep eight; mix the rest into the main output");
    }
    void retiredKeys(const Constant& v, const Member&) {
        if (v.kind != Constant::Kind::List)
            return refuse(" is a list of parameter keys", " = {\"old_gain\"}");
        for (const Constant& c : v.list) {
            if (c.kind != Constant::Kind::String || !validKey(c.stringValue) ||
                c.stringValue.find('.') != std::string::npos)
                return refuse(" lists parameter keys in lower snake case", " = {\"old_gain\"}");
            info_.retiredKeys.push_back(c.stringValue);
        }
    }

    Sema& sema_;
    InfoModel& info_;
    const bool module_;
    const std::string code_, type_;
    std::string name_;  // the member being read
    Loc loc_;
};

// Reverse-DNS, as plugin formats and the framework take it: labels of
// letters, digits and '-', two or more, joined by '.'.
bool validId(const std::string& id) {
    return id.size() <= 255 && id.find('.') != std::string::npos && id.front() != '.' &&
           id.back() != '.' && id.find("..") == std::string::npos &&
           std::all_of(id.begin(), id.end(), [](char c) {
               return std::isalnum(static_cast<unsigned char>(c)) || c == '.' || c == '-';
           });
}

// MAJOR.MINOR.PATCH, which every plugin format can show.
bool validVersion(const std::string& version) {
    int dots = 0;
    char before = '.';
    for (char c : version) {
        if (c == '.' ? before == '.' : !std::isdigit(static_cast<unsigned char>(c))) return false;
        dots += c == '.';
        before = c;
    }
    return dots == 2 && before != '.';
}

}  // namespace

void Sema::evaluateInfo(FieldDecl* f) {
    InfoModel& info = out_.plugin.info;
    const bool module = out_.plugin.kind == PluginKind::Module;
    const std::string family = module ? "script.module." : "script.plugin.";
    const std::string code = family + "info", type = module ? "ModuleInfo" : "Info";
    if (!f->init || f->init->kind != ExprKind::InitList) {
        error(
            f->loc, code, type + " is written with designated members",
            "static constexpr " + type + " info = {.name = \"Tilt\", .id = \"com.example.tilt\"};");
        return;
    }
    InfoReader(*this).read(static_cast<InitListExpr*>(f->init));

    if (info.name.empty())
        error(f->loc, family + "name", type + " needs a .name", ".name = \"My Effect\"");
    if (info.name.size() > 63)
        error(f->loc, family + "name", "the plugin's name is longer than 63 bytes",
              "shorten it; .description holds the rest");
    std::string suggested = snakeCase(info.name.empty() ? "plugin" : info.name);
    std::replace(suggested.begin(), suggested.end(), '_', '-');
    if (info.id.empty())
        error(f->loc, family + "id",
              type + " needs an .id: a reverse-DNS name that identifies the plugin forever",
              ".id = \"com.yourname." + suggested + "\"");
    else if (!validId(info.id))
        error(
            f->loc, family + "id",
            type + "'s .id is a reverse-DNS name: words of letters, digits and '-', joined by '.'",
            ".id = \"com.yourname." + suggested + "\"");
    if (!validVersion(info.version))
        error(f->loc, code, "'" + info.version + "' is not a version",
              ".version = \"1.2.0\" (major, minor, patch)");
    if (info.voices < 0 || info.voices > 64)
        error(f->loc, code, ".voices is from 1 to 64 (0: the default, 8)", ".voices = 8");
    if (info.latency < 0)
        error(f->loc, code, ".latency cannot be negative",
              ".latency = 0, or the delay the plugin adds, in samples");
    if (info.tail < -1)
        error(f->loc, code, ".tail is samples, or -1 for forever",
              ".tail = 0 (it stops with its input), the tail in samples, or -1 (it rings forever)");
}

void Sema::evaluatePort(FieldDecl* f) {
    auto v = evaluate(f->init);
    if (!v) return;
    if (v->kind != Constant::Kind::Port) {
        error(f->loc, "script.module.port_declaration", "a module port needs a port factory",
              "declare Input in = audioIn(\"In\"); or Output out = audioOut(\"Out\");");
        return;
    }
    PortModel port = v->port;
    if (port.output !=
        ((f->qt.type->members ? f->qt.type->element : f->qt.type)->builtin == b_.cls("Output"))) {
        error(f->loc, "script.module.port_direction", "the factory must match Input or Output",
              "use a ...In factory for Input and a ...Out factory for Output");
        return;
    }
    port.member = f->name;
    port.offset = f->offset;
    if (port.key.empty()) port.key = snakeCase(f->name);
    if (!validKey(port.key))
        error(f->loc, "script.module.key", "invalid module port key '" + port.key + "'",
              "use lower case letters, digits and underscores: .withKey(\"signal_in\")");
    if (port.name.empty() || port.name.size() > 63)
        error(f->loc, "script.module.port_name", "a port needs a name of 1 to 63 bytes",
              "use a short name in the module's port factory");
    if (!std::isfinite(port.normal))
        error(f->loc, "script.module.port_normal", "a port's normal must be finite",
              "give .normal() a finite constant value");
    const Type* t = f->qt.type;
    const int count = t->members ? t->count : 1;
    for (int j = 0; j < count; ++j) {
        PortModel element = port;
        if (t->members) {
            element.member += "[" + std::to_string(j) + "]";
            element.name += " " + std::to_string(j + 1);
            element.key += "_" + std::to_string(j + 1);
            element.offset += j * t->element->size;
            if (element.name.size() > 63)
                error(f->loc, "script.module.port_name", "an indexed port name exceeds 63 bytes",
                      "shorten the bank's display name");
        }
        out_.plugin.ports.push_back(std::move(element));
    }
}

void Sema::evaluateSource(FieldDecl* f) {
    const std::string want = "Source " + f->name + " = voiceSource(\"LFO 1\");";
    auto value = evaluate(f->init);
    if (!value) return;
    if (value->kind != Constant::Kind::Source) {
        error(f->init->loc, "script.source.declaration", "a source is declared with its name",
              want);
        return;
    }
    SourceModel m = value->source;
    m.member = f->name;
    if (m.key.empty()) m.key = snakeCase(f->name);
    if (!validKey(m.key) || m.key.find('.') != std::string::npos)
        error(f->loc, "script.source.key", "'" + m.key + "' is not a usable route name",
              "keys are lowercase letters, digits and _: rename the member, or give "
              ".withKey(\"lfo1\")");
    m.offset = f->offset;
    if (m.name.empty() || m.name.size() > 63)
        error(f->init->loc, "script.source.declaration",
              "a source's name is from 1 to 63 characters", want);
    f->sourceIndex = static_cast<int>(out_.plugin.sources.size());
    out_.plugin.sources.push_back(std::move(m));
    out_.plugin.sourceFields.push_back(f);
}

void Sema::evaluateFile(FieldDecl* f) {
    const bool convolver = f->qt.type->builtin == b_.convolver();
    const std::string want = convolver ? "Convolver " + f->name + " = impulseResponse(\"Room\");"
                                       : "AudioFile " + f->name + " = audioFile(\"Sample\");";
    auto value = evaluate(f->init);
    if (!value) return;
    if (value->kind != Constant::Kind::File) {
        error(f->init->loc, "script.file.declaration", "a file is declared with its name", want);
        return;
    }
    FileModel m = value->file;
    if ((m.kind == FileModel::Kind::Impulse) != convolver) {
        error(f->init->loc, "script.file.kind",
              convolver ? "a Convolver's file is an impulse response"
                        : "an AudioFile is declared with audioFile(); impulse responses are a "
                          "Convolver's",
              want);
        return;
    }
    m.member = f->name;
    if (m.key.empty()) m.key = snakeCase(f->name);
    if (!validKey(m.key) || m.key.find('.') != std::string::npos)
        error(f->loc, "script.file.key", "'" + m.key + "' is not a usable patch key",
              "keys are lowercase letters, digits and _: rename the member, or give "
              ".withKey(\"sample\")");
    else if (m.key == "routes")
        error(f->loc, "script.file.key", "'routes' is the patch's own member, not a file's key",
              "rename the member, or give .withKey(\"sample\")");
    m.id = script::detail::keyId(m.key);
    m.offset = f->offset;
    if (m.name.empty() || m.name.size() > 63)
        error(f->init->loc, "script.file.declaration", "a file's name is between 1 and 63 bytes",
              want);
    out_.plugin.files.push_back(std::move(m));
    out_.plugin.fileFields.push_back(f);
}

// A member's description, whole and checked; for one of several, what they
// have in common.
std::optional<Constant> Sema::describeParam(FieldDecl* f) {
    auto value = evaluate(f->init);
    if (!value) return {};
    if (value->kind != Constant::Kind::Spec) {
        error(
            f->init->loc, "script.param.declaration", "a parameter is declared with a factory",
            "Param " + f->name +
                " = decibels(\"Gain\", -24, 24, 0);  (or frequency, milliseconds, percent, ratio, "
                "semitones, cents, integer, choice, toggle)");
        return {};
    }
    ParamModel& p = value->spec;
    p.member = f->name;
    if (p.key.empty()) p.key = snakeCase(f->name);
    if (!validKey(p.key))
        error(f->loc, "script.param.key", "'" + p.key + "' is not a usable patch key",
              "keys are lowercase letters, digits and _: rename the member, or give "
              ".withKey(\"low_cut\")");
    if (p.id == 0) p.id = script::detail::keyId(p.key);
    p.offset = f->offset;
    auto bad = [&](const std::string& what, const std::string& hint) {
        error(f->init->loc, "script.param.range", p.name + ": " + what, hint);
    };
    if (p.name.empty())
        bad("a parameter needs a name", "give the factory a nonempty name in quotes");
    if (p.name.size() > 63)
        bad("the name is longer than 63 bytes", "shorten the name to at most 63 UTF-8 bytes");
    if (!std::isfinite(p.min) || !std::isfinite(p.max) || !std::isfinite(p.def))
        bad("its range must be finite", "use finite minimum, maximum and default values");
    if (!(p.max > p.min))
        bad("the maximum must be above the minimum",
            "increase the maximum or decrease the minimum");
    if (p.def < p.min || p.def > p.max)
        bad("the default " + std::to_string(p.def) + " is outside " + std::to_string(p.min) + ".." +
                std::to_string(p.max),
            "choose a default between the minimum and maximum");
    if (p.curve == ParamModel::Curve::Log && p.min <= 0)
        bad("a logarithmic range must start above 0",
            "use a positive minimum or .curved(Curve::Linear)");
    if (p.curve == ParamModel::Curve::Pow && (!std::isfinite(p.curveK) || !(p.curveK > 0)))
        bad("a power curve's exponent must be finite and above 0",
            "use .curved(Curve::Pow, 3), or another finite positive exponent");
    if (p.curve == ParamModel::Curve::Log && p.max / p.min > 1e15)
        bad("a logarithmic range spans at most 15 decades",
            "reduce maximum/minimum to at most 1e15");
    if (p.kind == ParamModel::Kind::Choice) {
        if (p.choices.size() < 2)
            bad("a choice needs at least two options", "list two or more distinct option names");
        std::set<std::string> seen;
        for (const auto& c : p.choices) {
            if (c.empty() || c.size() > 31)
                bad("each option is 1 to 31 bytes",
                    "use nonempty option names of at most 31 UTF-8 bytes");
            if (!seen.insert(c).second)
                bad("the option '" + c + "' appears twice", "give every option a distinct name");
        }
    }
    if (p.kind != ParamModel::Kind::Continuous && p.def != std::floor(p.def))
        bad("its default must be a whole number", "use an integer literal for the default");
    if (p.kind == ParamModel::Kind::Integer &&
        (p.min != std::floor(p.min) || p.max != std::floor(p.max)))
        bad("an integer parameter's range is whole numbers",
            "use integer literals for its minimum and maximum");
    if (p.kind == ParamModel::Kind::Integer && (p.min < -2147483648.0 || p.max > 2147483647.0))
        bad("an integer parameter's range must fit in int",
            "keep the range between -2147483648 and 2147483647");
    if (!std::isfinite(p.smoothingMs) || p.smoothingMs < 0)
        bad("a smoothing time must be finite and nonnegative",
            "use .smoothed(20), or another finite nonnegative time in ms");
    if (p.smoothingMs > 0 && p.kind != ParamModel::Kind::Continuous)
        bad("only continuous parameters glide", "remove .smoothed()");
    if (p.smoothingMs > 0 && p.output)
        bad("a meter does not glide", "remove .smoothed() from the meter");
    if (p.offAtMinimum &&
        !(p.kind == ParamModel::Kind::Continuous || p.kind == ParamModel::Kind::Integer))
        bad(".offAtMin() is for continuous and integer parameters",
            "remove .offAtMin() from a choice or toggle");
    if (p.output && p.modulatable)
        bad("a meter cannot be modulated",
            "remove .modulated() or .polyModulated() from the meter");
    if (!p.choiceKeys.empty()) {
        if (p.kind != ParamModel::Kind::Choice)
            bad(".keys() names a choice's options", "remove .keys(), or make it a choice()");
        else if (p.choiceKeys.size() != p.choices.size())
            bad(".keys() gives " + std::to_string(p.choiceKeys.size()) + " keys for " +
                    std::to_string(p.choices.size()) + " choices",
                "give one key for each choice, in the same order");
        std::set<std::string> seen;
        for (const auto& k : p.choiceKeys) {
            bool ok = !k.empty() && k[0] >= 'a' && k[0] <= 'z';
            for (char c : k)
                ok = ok && ((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_');
            if (!ok)
                bad("'" + k + "' is not a usable choice key",
                    "keys are lowercase letters, digits and _, starting with a letter: \"db12\"");
            else if (!seen.insert(k).second)
                bad("the choice key '" + k + "' is given twice",
                    "give each choice a key of its own");
        }
    }
    for (const auto& r : p.roles)
        if (!roleVocabulary().count(r)) {
            std::string all;
            for (const auto& x : roleVocabulary()) all += (all.empty() ? "" : ", ") + x;
            bad("unknown role '" + r + "'", "roles: " + all);
        }
    p.choices.shrink_to_fit();
    return value;
}

void Sema::addParam(FieldDecl* f, ParamModel p, std::vector<Constant::Condition> conditions) {
    if (p.name.size() > 63)
        error(f->init->loc, "script.param.range",
              "'" + p.name + "': a numbered name is at most 63 bytes",
              "shorten the name it is made from");
    out_.plugin.params.push_back(std::move(p));
    out_.plugin.paramFields.push_back(f);
    conditions_.push_back(std::move(conditions));
}

// Element `element`'s default: .defaults() has one for each of them.
double Sema::elementDefault(const FieldDecl* f, const Constant& value, int element, int count) {
    const ParamModel& p = value.spec;
    const auto& all = value.elementDefaults;
    if (all.empty()) return p.def;
    const auto bad = [&](const std::string& what, const std::string& hint) {
        if (element == 0) error(f->init->loc, "script.param.defaults", p.name + ": " + what, hint);
        return p.def;
    };
    if (all.size() != static_cast<std::size_t>(count))
        return bad(count == 1 ? ".defaults() is for one of several parameters"
                              : ".defaults() has " + std::to_string(all.size()) + " numbers for " +
                                    std::to_string(count) + " elements",
                   count == 1 ? "give the factory its default instead"
                              : "give one default for each element, in order");
    for (const double d : all)
        if (!(d >= p.min && d <= p.max) ||
            (p.kind != ParamModel::Kind::Continuous && d != std::floor(d)))
            return bad("the default " + std::to_string(d) + " is outside the range, or not whole",
                       "use values the parameter can have, from " + std::to_string(p.min) + " to " +
                           std::to_string(p.max));
    return all[static_cast<std::size_t>(element)];
}

void Sema::evaluateParam(FieldDecl* f) {
    const auto value = describeParam(f);
    if (!value) return;
    f->paramIndex = static_cast<int>(out_.plugin.params.size());
    const Type* t = f->qt.type;
    const int count = t->members ? t->count : 1;
    if (t->members && value->spec.id != script::detail::keyId(value->spec.key))
        error(f->loc, "script.module.array_id",
              "a parameter array derives an ID for each element's key",
              "omit .withId() on Params<N>; use .withKey() to set its key stem");
    for (int j = 0; j < count; ++j) {
        ParamModel element = value->spec;
        element.def = elementDefault(f, *value, j, count);
        if (t->members) {
            element.member += "[" + std::to_string(j) + "]";
            element.name += " " + std::to_string(j + 1);
            element.key += "_" + std::to_string(j + 1);
            element.id = script::detail::keyId(element.key);
            element.offset += j * t->element->size;
        }
        addParam(f, std::move(element), value->conditions);
    }
    if (out_.plugin.kind == PluginKind::Module && out_.plugin.params.size() > 256)
        error(f->loc, "script.module.param_limit", "a module has at most 256 parameters",
              "reduce the parameter arrays or split the module");
}

// Group<Pad, 16> pads = group("Pad"): Pad's parameters, sixteen times.
void Sema::evaluateGroup(FieldDecl* f) {
    const Type* t = f->qt.type;
    const auto group = evaluate(f->init);
    if (!group) return;
    if (group->kind != Constant::Kind::Group || !validKey(group->groupKey + "1")) {
        error(f->init->loc, "script.group.declaration",
              group->kind == Constant::Kind::Group
                  ? "'" + group->groupKey + "' cannot start a patch key"
                  : "a Group is declared with its name",
              t->name + " " + f->name + " = group(\"" + t->element->name +
                  "\");  (or group(\"Oscillator\", \"osc\"), whose keys start osc1)");
        return;
    }
    std::vector<std::pair<const FieldDecl*, Constant>> members;
    {
        const InStruct scope(*this, t->element->structDecl, true);
        for (FieldDecl* m : t->element->structDecl->fields) {
            if (m->isStatic || !m->init) continue;
            auto value = describeParam(m);
            if (!value) continue;
            if (value->spec.id != script::detail::keyId(value->spec.key))
                error(m->loc, "script.param.id", "a Group makes an id for each element's key",
                      "omit .withId()");
            members.emplace_back(m, std::move(*value));
        }
    }
    for (int j = 0; j < t->count; ++j) {
        const std::string number = std::to_string(j + 1);
        const std::string element = f->name + "[" + std::to_string(j) + "].";
        const std::string name = group->stringValue + " " + number;
        for (const auto& [m, value] : members) {
            ParamModel p = value.spec;
            p.member = element + p.member;
            p.name = name + " " + p.name;
            p.key = group->groupKey + number + "." + p.key;
            p.id = script::detail::keyId(p.key);
            p.group = p.group.empty() ? name : name + "/" + p.group;
            p.offset = f->offset + j * t->element->size + m->offset;
            p.def = elementDefault(m, value, j, t->count);
            auto conditions = value.conditions;
            for (auto& c : conditions) c.member = element + c.member;
            addParam(f, std::move(p), std::move(conditions));
        }
    }
}

void Sema::resolveActivity() {
    PluginModel& plugin = out_.plugin;
    for (size_t i = 0; i < plugin.params.size(); ++i) {
        ParamModel& p = plugin.params[i];
        if (conditions_[i].size() > static_cast<size_t>(4))
            error(plugin.paramFields[i]->init->loc, "script.param.active",
                  p.name + ": a parameter has at most 4 conditions",
                  "make one condition depend on another: the parameter a condition names "
                  "must apply too");
        for (const Constant::Condition& c : conditions_[i]) {
            const std::string what = c.numeric  ? (c.below ? ".activeBelow()" : ".activeAbove()")
                                     : c.unless ? ".activeUnless()"
                                                : ".activeWhen()";
            size_t j = 0;
            while (j < plugin.params.size() && plugin.params[j].member != c.member) ++j;
            if (j == plugin.params.size()) {
                error(c.loc, "script.param.active", "'" + c.member + "' is not a parameter",
                      what + " names a toggle or a choice Param member declared above");
                continue;
            }
            const ParamModel& on = plugin.params[j];
            if (j >= i) {
                error(c.loc, "script.param.active",
                      j == i ? "'" + c.member + "' cannot depend on itself"
                             : "'" + c.member + "' is declared below '" + p.member + "'",
                      j == i ? "name the toggle or choice that decides whether it applies"
                             : "declare '" + c.member + "' above '" + p.member + "'");
                continue;
            }
            if (on.output) {
                error(c.loc, "script.param.active", "a meter cannot decide what applies",
                      "name a toggle or a choice the user sets");
                continue;
            }
            ParamModel::Condition resolved;
            resolved.param = static_cast<int>(j);
            const bool number =
                on.kind == ParamModel::Kind::Continuous || on.kind == ParamModel::Kind::Integer;
            if (c.numeric != number) {
                error(c.loc, "script.param.active",
                      c.numeric ? "'" + c.member + "' is not a number: " + what +
                                      " names a continuous or integer parameter"
                                : "'" + c.member + "' is a number: " + what +
                                      " names a toggle or a choice",
                      c.numeric ? ".activeWhen(" + c.member + ") for a toggle, or .activeWhen(" +
                                      c.member + ", {\"...\"}) for a choice"
                                : ".activeAbove(" + c.member + ", value) or .activeBelow(" +
                                      c.member + ", value)");
                continue;
            }
            if (c.numeric) {
                // Strictly above (below) the bound: a bound at or past the
                // far end of the range leaves nothing.
                if (c.below ? c.bound <= on.min : c.bound >= on.max) {
                    error(c.loc, "script.param.active",
                          "'" + c.member + "' is never " + (c.below ? "below " : "above ") +
                              std::to_string(c.bound) + ", so '" + p.member + "' would never apply",
                          "give a value inside " + c.member + "'s range, " +
                              std::to_string(on.min) + " to " + std::to_string(on.max));
                    continue;
                }
                (c.below ? resolved.below : resolved.above) = c.bound;
                p.activeWhen.push_back(std::move(resolved));
                continue;
            }
            if (on.kind == ParamModel::Kind::Toggle) {
                if (c.listed) {
                    error(c.loc, "script.param.active",
                          "'" + c.member + "' is a toggle: its condition takes no options",
                          what + ": ." + (c.unless ? "activeUnless" : "activeWhen") + "(" +
                              c.member + ")");
                    continue;
                }
                resolved.values = {c.unless ? 0 : 1};
            } else if (on.kind == ParamModel::Kind::Choice) {
                std::string all;
                for (const auto& label : on.choices)
                    all += (all.empty() ? "\"" : ", \"") + label + "\"";
                if (!c.listed) {
                    error(c.loc, "script.param.active",
                          "'" + c.member + "' is a choice: name the options it applies with",
                          what + " with a list of " + c.member + "'s options: " + all);
                    continue;
                }
                std::vector<bool> named(on.choices.size(), false);
                bool known = true;
                for (const std::string& o : c.options) {
                    const auto k = script::detail::findChoice(on, o);
                    if (!k) {
                        error(c.loc, "script.param.active",
                              "'" + c.member + "' has no option '" + o + "'",
                              "use its labels (or keys): " + all);
                        known = false;
                        break;
                    }
                    named[*k] = true;
                }
                if (!known) continue;
                for (size_t k = 0; k < named.size(); ++k)
                    if (named[k] != c.unless) resolved.values.push_back(static_cast<int>(k));
                if (resolved.values.empty()) {
                    error(c.loc, "script.param.active",
                          "with every option excluded, '" + p.member + "' would never apply",
                          "leave out at least one of " + c.member + "'s options");
                    continue;
                }
            }
            p.activeWhen.push_back(std::move(resolved));
        }
    }
}

}  // namespace supple::scriptc
