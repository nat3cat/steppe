// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
//
// The runtime's surface, declared once for the compiler. Each entry gives the
// declaration as script.h spells it and, for a thunk, the C++ function that
// calls the runtime; the declaration's types are checked against the thunk's
// own when the table is built, so a disagreement stops every test.
#include "builtins.h"

#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <new>
#include <set>
#include <type_traits>

#include "supple/script.h"
#include "supple/script_runtime.h"

namespace supple::scriptc {

namespace S = supple::script;

namespace {

template <class T>
constexpr Abi abiOf() {
    if constexpr (std::is_void_v<T>)
        return Abi::Void;
    else if constexpr (std::is_same_v<T, int>)
        return Abi::I32;
    else if constexpr (std::is_same_v<T, float>)
        return Abi::F32;
    else if constexpr (std::is_same_v<T, double>)
        return Abi::F64;
    else if constexpr (std::is_pointer_v<T>)
        return Abi::Ptr;
    else
        static_assert(!sizeof(T),
                      "a thunk takes and returns int, float, double or pointers (bool as int)");
}

template <class R, class... A>
std::vector<Abi> abiList(R (*)(A...)) {
    return {abiOf<R>(), abiOf<A>()...};
}

// The JIT passes enums and booleans as int and references as pointers. Direct
// member bindings keep that calling convention without a second hand-written
// signature per method.
template <class T>
using Wire =
    std::conditional_t<std::is_reference_v<T>, std::add_pointer_t<T>,
                       std::conditional_t<std::is_enum_v<T> || std::is_same_v<T, bool>, int, T>>;

template <class T>
T fromWire(Wire<T> x) {
    if constexpr (std::is_reference_v<T>)
        return *x;
    else
        return static_cast<T>(x);
}

template <auto Member, class R, class C, class... A>
Wire<R> callMember(C* self, Wire<A>... args) {
    return static_cast<Wire<R>>((self->*Member)(fromWire<A>(args)...));
}

template <auto Member, class R, class C, class... A>
auto thunkFor(R (C::*)(A...)) {
    return &callMember<Member, R, C, A...>;
}
template <auto Member, class R, class C, class... A>
auto thunkFor(R (C::*)(A...) const) {
    return &callMember<Member, R, const C, A...>;
}

[[noreturn]] void fail(const std::string& what) {
    std::fprintf(stderr, "script compiler: bad built-in declaration: %s\n", what.c_str());
    std::abort();
}

}  // namespace

// Parses the declarations below ("double lerp(double a, double b, double t)")
// against the types it knows, and checks them against a thunk's ABI.
struct Registrar {
    Builtins& b;

    struct Decl {
        QualType result;
        std::string name;
        std::vector<QualType> params;
        bool isConst = false;
    };

    static bool ident(char c) {
        return std::isalnum(static_cast<unsigned char>(c)) || c == '_' || c == ':';
    }

    const Type* typeNamed(const std::string& n, const BuiltinClass* scope) const {
        if (n == "void") return b.void_;
        if (n == "bool") return b.bool_;
        if (n == "int") return b.int_;
        if (n == "float") return b.float_;
        if (n == "double") return b.double_;
        if (scope) {
            auto it = scope->nestedTypes.find(n);
            if (it != scope->nestedTypes.end()) return it->second;
        }
        if (auto* c = b.cls(n)) return c->type;
        if (auto* e = b.enumNamed(n)) return e;
        fail("unknown type " + n);
    }

    Decl parse(const std::string& text, const BuiltinClass* scope) const {
        Decl d;
        size_t i = 0;
        auto skip = [&] {
            while (i < text.size() && text[i] == ' ') ++i;
        };
        auto word = [&] {
            skip();
            size_t s = i;
            while (i < text.size() && ident(text[i])) ++i;
            return text.substr(s, i - s);
        };
        auto qual = [&](QualType& q) {
            std::string w = word();
            if (w == "const") {
                q.isConst = true;
                w = word();
            }
            skip();
            if (w == "char" && i < text.size() && text[i] == '*') {  // const char*: text
                ++i;
                q.type = b.string_;
                q.isConst = false;
                return;
            }
            q.type = typeNamed(w, scope);
            skip();
            if (i < text.size() && text[i] == '&') {
                q.isRef = true;
                ++i;
            }
        };
        qual(d.result);
        d.name = word();
        skip();
        if (i >= text.size() || text[i] != '(') fail(text);
        ++i;
        skip();
        while (i < text.size() && text[i] != ')') {
            QualType p;
            qual(p);
            word();  // the parameter's name, for documentation
            d.params.push_back(p);
            skip();
            if (i < text.size() && text[i] == ',') ++i;
            skip();
        }
        ++i;
        if (word() == "const") d.isConst = true;
        return d;
    }

    static Abi abiFor(const QualType& q) {
        if (q.isRef) return Abi::Ptr;
        switch (q.type->kind) {
            case TypeKind::Void:
                return Abi::Void;
            case TypeKind::Bool:
            case TypeKind::Int:
            case TypeKind::Enum:
                return Abi::I32;
            case TypeKind::Float:
                return Abi::F32;
            case TypeKind::Double:
                return Abi::F64;
            default:
                return Abi::Ptr;
        }
    }

    void check(const std::string& text, const std::vector<QualType>& params, const QualType& result,
               bool self, const std::vector<Abi>& abi) const {
        std::vector<Abi> want{abiFor(result)};
        if (self) want.push_back(Abi::Ptr);
        for (const auto& p : params) want.push_back(abiFor(p));
        if (want != abi) fail("the thunk's types do not match '" + text + "'");
    }

    template <class F>
    void fn(const std::string& text, F* thunk, std::uint8_t contexts = kInit | kAudio | kUi) {
        Decl d = parse(text, nullptr);
        auto f = std::make_unique<BuiltinFunction>();
        f->name = d.name;
        f->params = d.params;
        f->result = d.result;
        f->thunk = reinterpret_cast<void*>(thunk);
        f->abi = abiList(thunk);
        f->contexts = contexts;
        check(text, f->params, f->result, false, f->abi);
        b.byName_[f->name].push_back(f.get());
        b.functions_.push_back(std::move(f));
    }

    void intrinsic(const std::string& text, Intrinsic which) {
        Decl d = parse(text, nullptr);
        auto f = std::make_unique<BuiltinFunction>();
        f->name = d.name;
        f->params = d.params;
        f->result = d.result;
        f->intrinsic = which;
        b.byName_[f->name].push_back(f.get());
        b.functions_.push_back(std::move(f));
    }

    template <class F>
    void method(BuiltinClass* c, const std::string& text, F* thunk, Writes writes = Writes::Self,
                std::uint8_t contexts = kInit | kAudio | kUi) {
        Decl d = parse(text, c);
        BuiltinMethod m;
        m.owner = c;
        m.name = d.name;
        m.params = d.params;
        m.result = d.result;
        m.isConst = d.isConst;
        m.writes = d.isConst ? Writes::Nothing : writes;
        m.thunk = reinterpret_cast<void*>(thunk);
        m.abi = abiList(thunk);
        m.contexts = contexts;
        m.doc = text;
        check(text, m.params, m.result, true, m.abi);
        c->methods.push_back(std::move(m));
    }

    template <auto Member>
    void method(BuiltinClass* c, const std::string& text,
                std::uint8_t contexts = kInit | kAudio | kUi) {
        method(c, text, thunkFor<Member>(Member), Writes::Self, contexts);
    }

    void inlineMethod(BuiltinClass* c, const std::string& text, Intrinsic which,
                      Writes writes = Writes::Nothing) {
        Decl d = parse(text, c);
        BuiltinMethod m;
        m.owner = c;
        m.name = d.name;
        m.params = d.params;
        m.result = d.result;
        m.isConst = d.isConst;
        m.writes = writes;
        m.intrinsic = which;
        m.doc = text;
        c->methods.push_back(std::move(m));
    }

    template <class T>
    void lifetime(BuiltinClass* c) {
        c->triviallyCopyable = std::is_trivially_copyable_v<T>;
        c->construct = +[](void* p) { new (p) T(); };
        c->destroy = +[](void* p) { static_cast<T*>(p)->~T(); };
        c->copy = +[](void* d, const void* s) { *static_cast<T*>(d) = *static_cast<const T*>(s); };
    }
};

Type* Builtins::scalar(TypeKind kind, const char* name, int size) {
    auto t = std::make_unique<Type>();
    t->kind = kind;
    t->name = name;
    t->size = size;
    t->align = size > 0 ? size : 1;
    types_.push_back(std::move(t));
    return types_.back().get();
}

BuiltinClass* Builtins::addClass(const std::string& name, int size, int align) {
    auto c = std::make_unique<BuiltinClass>();
    c->name = name;
    auto t = std::make_unique<Type>();
    t->kind = TypeKind::Object;
    t->name = name;
    t->size = size;
    t->align = align;
    t->builtin = c.get();
    c->type = t.get();
    types_.push_back(std::move(t));
    classByName_[name] = c.get();
    classes_.push_back(std::move(c));
    return classes_.back().get();
}

const Type* Builtins::addEnum(const std::string& name,
                              std::vector<std::pair<std::string, int>> values) {
    auto e = std::make_unique<BuiltinEnum>();
    auto t = std::make_unique<Type>();
    t->kind = TypeKind::Enum;
    t->name = name;
    t->size = 4;
    t->align = 4;
    e->type = t.get();
    types_.push_back(std::move(t));
    e->values = std::move(values);
    enumByName_[name] = e->type;
    enums_.push_back(std::move(e));
    return enums_.back()->type;
}

Builtins::Builtins() {
    void_ = scalar(TypeKind::Void, "void", 0);
    bool_ = scalar(TypeKind::Bool, "bool", 1);
    int_ = scalar(TypeKind::Int, "int", 4);
    float_ = scalar(TypeKind::Float, "float", 4);
    double_ = scalar(TypeKind::Double, "double", 8);
    string_ = scalar(TypeKind::String, "const char*", 8);
    initList_ = scalar(TypeKind::InitList, "{...}", 0);
    null_ = scalar(TypeKind::Null, "nullptr", 8);
    addClasses();
    addEditor();
    addFunctions();
    // The names without a class of their own: the bases, the templates and the
    // enums only declarations use.
    typeNames_ = {"Array",         "Buffer",     "Curve",       "Effect",  "Group",
                  "Inputs",        "Instrument", "NoteEffect",  "Outputs", "Params",
                  "ScratchBuffer", "Shared",     "SharedArray", "Unit"};
    for (const auto& [name, c] : classByName_)
        if (name.find('<') == std::string::npos) typeNames_.insert(name);
    for (const auto& [name, type] : enumByName_) typeNames_.insert(name);
    for (const auto& [name, values] : constants_) typeNames_.insert(name);
}

const Builtins& Builtins::get() {
    static const Builtins instance;
    return instance;
}

const BuiltinClass* Builtins::cls(const std::string& name) const {
    auto it = classByName_.find(name);
    return it == classByName_.end() ? nullptr : it->second;
}

const BuiltinEnum* Builtins::enumOf(const Type* type) const {
    for (const auto& e : enums_)
        if (e->type == type) return e.get();
    return nullptr;
}

const Type* Builtins::enumNamed(const std::string& name) const {
    auto it = enumByName_.find(name);
    return it == enumByName_.end() ? nullptr : it->second;
}

std::vector<const BuiltinFunction*> Builtins::functions(const std::string& name) const {
    auto it = byName_.find(name);
    return it == byName_.end() ? std::vector<const BuiltinFunction*>{} : it->second;
}

bool Builtins::reserved(const std::string& name) const {
    // The parameter factories, which Sema::evaluate knows by name.
    static const std::set<std::string> factories = {
        "continuous", "decibels",  "frequency",       "milliseconds", "percent",     "ratio",
        "semitones",  "cents",     "octaves",         "degrees",      "integer",     "choice",
        "toggle",     "audioFile", "impulseResponse", "source",       "voiceSource", "portSpec",
        "audioIn",    "audioOut",  "pitchIn",         "pitchOut",     "gateIn",      "gateOut",
        "cvIn",       "cvOut",     "unipolarIn",      "unipolarOut",  "phaseIn",     "phaseOut"};
    // Younger than many a saved script, whose own function hides it.
    if (name == "restoreShared") return false;
    return byName_.count(name) || factories.count(name) || name == "pi" || name == "twoPi" ||
           base(name);
}

bool Builtins::base(const std::string& name) { return name == "Plugin" || name == "Module"; }

const BuiltinClass* Builtins::shared(const Type* value) const {
    auto it = sharedByValue_.find(value);
    return it == sharedByValue_.end() ? nullptr : it->second;
}

bool Builtins::isShared(const Type* t) {
    return t && ((t->kind == TypeKind::Object && t->builtin->sharedValue) ||
                 (t->kind == TypeKind::Array && t->shared));
}

const std::map<std::string, int>* Builtins::constants(const std::string& group) const {
    auto it = constants_.find(group);
    return it == constants_.end() ? nullptr : &it->second;
}

bool Builtins::isFile(const Type* t) const {
    return t && t->kind == TypeKind::Object &&
           (t->builtin == audioFile_ || t->builtin == convolver_);
}

int Builtins::pluginBaseSize() const { return static_cast<int>(sizeof(S::Plugin)); }

void Builtins::addClasses() {
    // A metadata-hook argument, never an object created by script code.
    auto* patches = addClass("Patches", sizeof(S::Patches), alignof(S::Patches));
    patches->declarable = false;
    Registrar r{*this};
    auto* names = addClass("NoteNames", sizeof(S::NoteNames), alignof(S::NoteNames));
    names->declarable = false;
    r.method<&S::NoteNames::add>(names, "void add(int key, const char* name)", kUi);
    using L = S::detail::Layout;

    // Buffers have container intrinsics, but own storage just like the DSP
    // objects below. Keep their typed lifetime thunks in the same table.
    const auto buffer = [&]<class T>(const Type* element) {
        auto* c =
            addClass("Buffer<" + element->name + ">", sizeof(S::Buffer<T>), alignof(S::Buffer<T>));
        c->type->kind = TypeKind::Buffer;
        c->type->element = element;
        c->resource = true;
        r.lifetime<S::Buffer<T>>(c);
    };
    buffer.operator()<double>(double_);
    buffer.operator()<float>(float_);
    buffer.operator()<int>(int_);
    // Internal, for generated code: a Buffer<double> that a reset leaves as
    // it is (script.h). The same layout and intrinsics as a Buffer.
    {
        using Scratch = S::ScratchBuffer<double>;
        static_assert(sizeof(Scratch) == sizeof(S::Buffer<double>));
        auto* c = addClass("ScratchBuffer<double>", sizeof(Scratch), alignof(Scratch));
        c->type->kind = TypeKind::Buffer;
        c->type->element = double_;
        c->resource = true;
        r.lifetime<Scratch>(c);
    }

    // Plain value views and records the runtime hands a script.
    auto* transport = addClass("Transport", sizeof(S::Transport), alignof(S::Transport));
    transport->fields = {
        {"playing", bool_, static_cast<int>(offsetof(S::Transport, playing))},
        {"tempo", double_, static_cast<int>(offsetof(S::Transport, tempo))},
        {"beats", double_, static_cast<int>(offsetof(S::Transport, beats))},
        {"barStart", double_, static_cast<int>(offsetof(S::Transport, barStart))},
        {"timeSigNumerator", int_, static_cast<int>(offsetof(S::Transport, timeSigNumerator))},
        {"timeSigDenominator", int_, static_cast<int>(offsetof(S::Transport, timeSigDenominator))},
        {"offset", int_, static_cast<int>(offsetof(S::Transport, offset))}};
    transport->declarable = false;
    r.method<&S::Transport::at>(transport, "double at(int i) const");
    transport_ = transport;

    auto* channel = addClass("Channel", sizeof(S::Channel), alignof(S::Channel));
    channel->declarable = false;
    channel_ = channel;
    auto* input = addClass("InputChannel", sizeof(S::InputChannel), alignof(S::InputChannel));
    input->declarable = false;
    inputChannel_ = input;
    r.inlineMethod(channel, "int size() const", Intrinsic::None);
    r.inlineMethod(input, "int size() const", Intrinsic::None);

    auto* block = addClass("Block", sizeof(S::Block), alignof(S::Block));
    block->declarable = false;
    block->fields = {
        {"channels", int_, static_cast<int>(offsetof(S::Block, channels))},
        {"frames", int_, static_cast<int>(offsetof(S::Block, frames))},
        {"transport", transport->type, static_cast<int>(offsetof(S::Block, transport))},
        {"sidechainConnected", bool_, static_cast<int>(offsetof(S::Block, sidechainConnected))},
        {"slept", double_, static_cast<int>(offsetof(S::Block, slept))}};
    r.inlineMethod(block, "InputChannel sidechain(int c) const", Intrinsic::BlockSidechain);
    r.inlineMethod(block, "Channel output(int bus, int c) const", Intrinsic::BlockOutput);
    block_ = block;

    auto* param = addClass("Param", sizeof(S::Param), alignof(S::Param));
    param->declarable = true;  // as a member of the plugin struct only (sema checks)
    r.inlineMethod(param, "double value() const", Intrinsic::ParamValue);
    r.inlineMethod(param, "double at(int i) const", Intrinsic::ParamAt);
    r.inlineMethod(param, "double at(int i, int c) const", Intrinsic::ParamAt);
    r.inlineMethod(param, "int index() const", Intrinsic::ParamIndex);
    r.inlineMethod(param, "bool on() const", Intrinsic::ParamOn);
    r.inlineMethod(param, "bool changed() const", Intrinsic::ParamChanged);
    r.method<&S::Param::forVoice>(param, "double forVoice(int v) const");
    r.method<&S::Param::routed>(param, "double routed(int i) const");
    r.inlineMethod(param, "void set(double value)", Intrinsic::ParamSet, Writes::Self);
    r.method<&S::Param::gain>(param, "double gain() const");
    // The editor's.
    r.method<&S::Param::text>(param, "const char* text() const", kUi);
    r.method<&S::Param::name>(param, "const char* name() const", kUi);
    r.method<&S::Param::normalized>(param, "double normalized() const", kUi);
    // pointer()'s (memberRules() keeps them there): the host's value, not
    // the member's, is what they change.
    r.method<&S::Param::edit>(param, "void edit(double value) const", kUi);
    r.method<&S::Param::editNormalized>(param, "void editNormalized(double position) const", kUi);
    r.method<&S::Param::reset>(param, "void reset() const", kUi);
    param_ = param;
    (void)L::paramValue;

    // The compile-time records: never values at run time.
    auto* spec = addClass("ParamSpec", sizeof(S::ParamSpec), alignof(S::ParamSpec));
    spec->declarable = false;
    paramSpec_ = spec;
    auto* info = addClass("Info", sizeof(S::Info), alignof(S::Info));
    info->declarable = false;
    info_ = info;

    // VoiceMode, at the top level.
    {
        auto mode = std::make_unique<BuiltinEnum>();
        auto t = std::make_unique<Type>();
        t->kind = TypeKind::Enum;
        t->name = "VoiceMode";
        t->size = 4;
        t->align = 4;
        mode->type = t.get();
        types_.push_back(std::move(t));
        mode->values = {{"Poly", 0}, {"Mono", 1}, {"Legato", 2}};
        static_assert(static_cast<int>(S::VoiceMode::Legato) == 2);
        enumByName_["VoiceMode"] = mode->type;
        enums_.push_back(std::move(mode));
    }

    auto* plugin = addClass("Plugin", sizeof(S::Plugin), alignof(S::Plugin));
    plugin->declarable = false;
    r.inlineMethod(plugin, "double sampleRate() const", Intrinsic::SampleRate);
    r.inlineMethod(plugin, "int maxBlockSize() const", Intrinsic::MaxBlockSize);
    r.inlineMethod(plugin, "int channels() const", Intrinsic::Channels);
    r.inlineMethod(plugin, "bool offline() const", Intrinsic::Offline);
    // An instrument's (sema allows them in instruments only): the plugin
    // struct is an Instrument, whose base is at its start.
    r.method<&S::Instrument::voiceCount>(plugin, "int voiceCount() const");
    r.method<&S::Instrument::voicePlaying>(plugin, "bool voicePlaying(int v) const");
    r.method<&S::Instrument::voiceKey>(plugin, "int voiceKey(int v) const");
    r.method<&S::Instrument::voiceChannel>(plugin, "int voiceChannel(int v) const");
    r.method<&S::Instrument::voiceVelocity>(plugin, "double voiceVelocity(int v) const");
    r.method<&S::Instrument::voicePitch>(plugin, "double voicePitch(int v, int i) const");
    r.method<&S::Instrument::voiceHz>(plugin, "double voiceHz(int v, int i) const");
    r.method<&S::Instrument::voiceVolume>(plugin, "double voiceVolume(int v) const");
    r.method<&S::Instrument::voicePan>(plugin, "double voicePan(int v) const");
    r.method<&S::Instrument::voiceVibrato>(plugin, "double voiceVibrato(int v) const");
    r.method<&S::Instrument::voiceExpression>(plugin, "double voiceExpression(int v) const");
    r.method<&S::Instrument::voiceBrightness>(plugin, "double voiceBrightness(int v) const");
    r.method<&S::Instrument::voicePressure>(plugin, "double voicePressure(int v) const");
    r.method<&S::Instrument::voiceFinished>(plugin, "void voiceFinished(int v)");
    r.method<&S::Instrument::setVoiceMode>(plugin, "void setVoiceMode(VoiceMode mode)");
    r.method<&S::Instrument::setGlide>(plugin, "void setGlide(double ms)");
    r.method<&S::Instrument::setBendRange>(plugin, "void setBendRange(double semitones)");
    r.method<&S::Instrument::setVoiceLimit>(plugin, "void setVoiceLimit(int voices)");
    // The voices are the audio code's: the editor's copy of the plugin has none.
    for (BuiltinMethod& m : plugin->methods) {
        m.instrument = m.intrinsic == Intrinsic::None;
        if (m.instrument) m.contexts = kInit | kAudio;
    }
    // pointer()'s (memberRules() keeps it there), an instrument's only.
    r.method<&S::Instrument::playNote>(
        plugin, "void playNote(int key, double velocity, bool on) const", kUi);
    plugin->methods.back().instrument = true;
    // Every plugin's, in prepare().
    r.method<&S::Plugin::setLatency>(plugin, "void setLatency(int samples)", kInit);
    // And in the audio hooks too: a tail may follow the tempo.
    r.method<&S::Plugin::setTail>(plugin, "void setTail(int samples)", kInit | kAudio);
    r.method<&S::Plugin::setSettling>(plugin, "void setSettling(int samples)", kInit | kAudio);
    // Debugging, for a host that traces the plugin; the audio code's.
    r.method(
        plugin, "void trace(const char* name, double value) const",
        +[](const S::Plugin* p, const char* name, double v) { p->trace(name, v); }, Writes::Nothing,
        kInit | kAudio);
    r.method(
        plugin, "void trace(const char* name, double value, int i) const",
        +[](const S::Plugin* p, const char* name, double v, int i) { p->trace(name, v, i); },
        Writes::Nothing, kInit | kAudio);
    plugin_ = plugin;
    addClass("Module", sizeof(S::Module), alignof(S::Module))->declarable = false;
    addClass("ModuleInfo", sizeof(S::ModuleInfo), alignof(S::ModuleInfo))->declarable = false;
    addClass("PortSpec", sizeof(S::PortSpec), alignof(S::PortSpec))->declarable = false;
    addEnum("SignalKind",
            {{"Audio", 0}, {"Pitch", 1}, {"Gate", 2}, {"Cv", 3}, {"Unipolar", 4}, {"Phase", 5}});
    r.inlineMethod(plugin, "Transport transport() const", Intrinsic::ModuleTransport);
    plugin->methods.back().module = true;
    r.inlineMethod(plugin, "Transport gridTransport() const", Intrinsic::ModuleGridTransport);
    plugin->methods.back().module = true;
    r.method<&S::Module::seed>(plugin, "int seed() const");
    plugin->methods.back().module = true;
    auto* in = addClass("Input", sizeof(S::Input), alignof(S::Input));
    r.method<&S::Input::channels>(in, "int channels() const", kInit | kAudio);
    r.method<&S::Input::connected>(in, "bool connected() const", kInit | kAudio);
    r.method<&S::Input::mono>(in, "double mono(int i) const", kAudio);
    auto* out = addClass("Output", sizeof(S::Output), alignof(S::Output));
    r.method<&S::Output::channels>(out, "int channels() const", kInit | kAudio);
    r.method<&S::Output::setChannels>(out, "void setChannels(int n)", kAudio);
    r.method<&S::Output::setLatency>(out, "void setLatency(int samples)", kInit);

    // DSP objects.
    auto* biquad = addClass("Biquad", sizeof(S::Biquad), alignof(S::Biquad));
    r.lifetime<S::Biquad>(biquad);
    r.method<&S::Biquad::lowpass>(biquad, "void lowpass(double hz, double q)");
    r.method<&S::Biquad::highpass>(biquad, "void highpass(double hz, double q)");
    r.method<&S::Biquad::bandpass>(biquad, "void bandpass(double hz, double q)");
    r.method<&S::Biquad::notch>(biquad, "void notch(double hz, double q)");
    r.method<&S::Biquad::allpass>(biquad, "void allpass(double hz, double q)");
    r.method<&S::Biquad::peak>(biquad, "void peak(double hz, double q, double gainDb)");
    r.method<&S::Biquad::lowShelf>(biquad, "void lowShelf(double hz, double q, double gainDb)");
    r.method<&S::Biquad::highShelf>(biquad, "void highShelf(double hz, double q, double gainDb)");
    r.method<&S::Biquad::process>(biquad, "double process(double x)");
    r.method<&S::Biquad::clear>(biquad, "void clear()");
    r.method<&S::Biquad::tail>(biquad, "int tail() const");
    r.method<&S::Biquad::responseDb>(biquad, "double responseDb(double hz) const");

    auto* onePole = addClass("OnePole", sizeof(S::OnePole), alignof(S::OnePole));
    r.lifetime<S::OnePole>(onePole);
    r.method<&S::OnePole::setCutoff>(onePole, "void setCutoff(double hz)");
    r.method<&S::OnePole::lowpass>(onePole, "double lowpass(double x)");
    r.method<&S::OnePole::highpass>(onePole, "double highpass(double x)");
    r.method<&S::OnePole::clear>(onePole, "void clear()");

    auto* follower =
        addClass("EnvelopeFollower", sizeof(S::EnvelopeFollower), alignof(S::EnvelopeFollower));
    r.lifetime<S::EnvelopeFollower>(follower);
    r.method<&S::EnvelopeFollower::set>(follower, "void set(double attackMs, double releaseMs)");
    r.method<&S::EnvelopeFollower::process>(follower, "double process(double x)");
    r.method<&S::EnvelopeFollower::level>(follower, "double level() const");
    r.method<&S::EnvelopeFollower::clear>(follower, "void clear()");

    // File members: a pointer the glue sets (no construction; copied as bytes).
    auto* file = addClass("AudioFile", sizeof(S::AudioFile), alignof(S::AudioFile));
    audioFile_ = file;
    r.method<&S::AudioFile::loaded>(file, "bool loaded() const");
    r.method<&S::AudioFile::channels>(file, "int channels() const");
    r.method<&S::AudioFile::frames>(file, "int frames() const");
    r.method<&S::AudioFile::revision>(file, "int revision() const");
    r.method<&S::AudioFile::sample>(file, "double sample(int channel, int frame) const");
    r.method<&S::AudioFile::read>(file, "double read(int channel, double frame) const");
    r.method<&S::AudioFile::readPitched>(
        file, "double readPitched(int channel, double frame, double speed) const");
    r.method<&S::AudioFile::onsets>(file, "int onsets() const");
    r.method<&S::AudioFile::onsetFrame>(file, "int onsetFrame(int index) const");
    r.method<&S::AudioFile::onsetStrength>(file, "double onsetStrength(int index) const");
    r.method<&S::AudioFile::nearestOnset>(file, "int nearestOnset(int frame) const");
    r.method<&S::AudioFile::peak>(file, "double peak(int channel, int from, int to) const");
    r.method<&S::AudioFile::rms>(file, "double rms(int channel, int from, int to) const");
    auto* convolver = addClass("Convolver", sizeof(S::Convolver), alignof(S::Convolver));
    convolver_ = convolver;
    r.method<&S::Convolver::loaded>(convolver, "bool loaded() const");
    r.method<&S::Convolver::length>(convolver, "int length() const");
    r.method<&S::Convolver::process>(convolver, "double process(int channel, double x)");

    // Source members: values the audio code sets for the patch's routes to
    // read (the glue reads them where they are; constructed by Program).
    auto* source = addClass("Source", sizeof(S::Source), alignof(S::Source));
    source_ = source;
    r.method(
        source, "void set(double value)", +[](S::Source* s, double x) { s->set(x); }, Writes::Self,
        kInit | kAudio);
    r.method(
        source, "void set(int v, double value)",
        +[](S::Source* s, int v, double x) { s->set(v, x); }, Writes::Self, kInit | kAudio);
    r.method<&S::Source::get>(source, "double get(int v) const", kInit | kAudio);
    auto* sourceSpec = addClass("SourceSpec", sizeof(S::SourceSpec), alignof(S::SourceSpec));
    sourceSpec->declarable = false;

    auto* delay = addClass("DelayLine", sizeof(S::DelayLine), alignof(S::DelayLine));
    delay->resource = true;
    r.lifetime<S::DelayLine>(delay);
    r.method<&S::DelayLine::prepare>(delay, "void prepare(int maxDelaySamples)", kInit);
    r.method<&S::DelayLine::push>(delay, "void push(double x)");
    r.method<&S::DelayLine::read>(delay, "double read(double delaySamples) const");
    r.method<&S::DelayLine::clear>(delay, "void clear()");

    // Oversampler::Phase.
    auto phase = std::make_unique<BuiltinEnum>();
    {
        auto t = std::make_unique<Type>();
        t->kind = TypeKind::Enum;
        t->name = "Oversampler::Phase";
        t->size = 4;
        t->align = 4;
        phase->type = t.get();
        types_.push_back(std::move(t));
        phase->values = {{"Minimum", 0}, {"Linear", 1}};
        static_assert(static_cast<int>(S::Oversampler::Phase::Linear) == 1);
    }
    auto* over = addClass("Oversampler", sizeof(S::Oversampler), alignof(S::Oversampler));
    over->resource = true;
    over->nestedTypes["Phase"] = phase->type;
    r.lifetime<S::Oversampler>(over);
    r.method(
        over, "void prepare(int factor)", +[](S::Oversampler* o, int f) { o->prepare(f); },
        Writes::Self, kInit);
    r.method(
        over, "void prepare(int factor, Phase phase)",
        +[](S::Oversampler* o, int f, int p) {
            o->prepare(f, static_cast<S::Oversampler::Phase>(p));
        },
        Writes::Self, kInit);
    enums_.push_back(std::move(phase));
    r.method<&S::Oversampler::factor>(over, "int factor() const");
    r.method<&S::Oversampler::latency>(over, "int latency() const");
    r.method<&S::Oversampler::tail>(over, "int tail() const");
    r.method<&S::Oversampler::up>(over, "void up(double x)");
    r.method<&S::Oversampler::sample>(over, "double sample(int k) const");
    r.method<&S::Oversampler::set>(over, "void set(int k, double value)");
    r.method<&S::Oversampler::down>(over, "double down()");
    r.method<&S::Oversampler::clear>(over, "void clear()");

    auto* stft = addClass("Stft", sizeof(S::Stft), alignof(S::Stft));
    stft->resource = true;
    r.lifetime<S::Stft>(stft);
    r.method<&S::Stft::prepare>(stft, "void prepare(int size, int overlap)", kInit);
    r.method<&S::Stft::prepareAnalysis>(stft, "void prepareAnalysis(int size, int overlap)", kInit);
    r.method<&S::Stft::size>(stft, "int size() const");
    r.method<&S::Stft::bins>(stft, "int bins() const");
    r.method<&S::Stft::hop>(stft, "int hop() const");
    r.method<&S::Stft::latency>(stft, "int latency() const");
    r.method<&S::Stft::binHz>(stft, "double binHz(int k) const");
    r.method<&S::Stft::push>(stft, "bool push(double x)");
    r.method<&S::Stft::pull>(stft, "double pull()");
    r.method<&S::Stft::real>(stft, "double real(int k) const");
    r.method<&S::Stft::imag>(stft, "double imag(int k) const");
    r.method<&S::Stft::magnitude>(stft, "double magnitude(int k) const");
    r.method<&S::Stft::phase>(stft, "double phase(int k) const");
    r.method<&S::Stft::set>(stft, "void set(int k, double real, double imag)");
    r.method<&S::Stft::setPolar>(stft, "void setPolar(int k, double magnitude, double phase)");
    r.method<&S::Stft::scale>(stft, "void scale(int k, double gain)");
    r.method<&S::Stft::clear>(stft, "void clear()");

    // Fft::Window.
    auto window = std::make_unique<BuiltinEnum>();
    {
        auto t = std::make_unique<Type>();
        t->kind = TypeKind::Enum;
        t->name = "Fft::Window";
        t->size = 4;
        t->align = 4;
        window->type = t.get();
        types_.push_back(std::move(t));
        window->values = {{"Hann", 0}, {"Hamming", 1}, {"Blackman", 2}};
        static_assert(static_cast<int>(S::Fft::Window::Blackman) == 2);
    }
    auto* fft = addClass("Fft", sizeof(S::Fft), alignof(S::Fft));
    fft->resource = true;
    fft->nestedTypes["Window"] = window->type;
    r.lifetime<S::Fft>(fft);
    r.method<&S::Fft::prepare>(fft, "void prepare(int size)", kInit);
    r.method<&S::Fft::size>(fft, "int size() const");
    r.method<&S::Fft::bins>(fft, "int bins() const");
    r.method<&S::Fft::binHz>(fft, "double binHz(int k) const");
    r.method<&S::Fft::sample>(fft, "double sample(int n) const");
    r.method<&S::Fft::setSample>(fft, "void setSample(int n, double x)");
    r.method<&S::Fft::real>(fft, "double real(int k) const");
    r.method<&S::Fft::imag>(fft, "double imag(int k) const");
    r.method<&S::Fft::magnitude>(fft, "double magnitude(int k) const");
    r.method<&S::Fft::phase>(fft, "double phase(int k) const");
    r.method<&S::Fft::set>(fft, "void set(int k, double real, double imag)");
    r.method<&S::Fft::setPolar>(fft, "void setPolar(int k, double magnitude, double phase)");
    r.method<&S::Fft::scale>(fft, "void scale(int k, double gain)");
    r.method<&S::Fft::forward>(fft, "void forward()");
    r.method<&S::Fft::inverse>(fft, "void inverse()");
    r.method(
        fft, "void applyWindow(Window window)",
        +[](S::Fft* f, int w) { f->applyWindow(static_cast<S::Fft::Window>(w)); }, Writes::Self);
    enums_.push_back(std::move(window));
    r.method<&S::Fft::scaleAll>(fft, "void scaleAll(double gain)");
    r.method(
        fft, "void multiply(const Fft& other)",
        +[](S::Fft* f, const S::Fft* o) { f->multiply(*o); }, Writes::Self);
    r.method(
        fft, "void multiplyConjugate(const Fft& other)",
        +[](S::Fft* f, const S::Fft* o) { f->multiplyConjugate(*o); }, Writes::Self);
    r.method(
        fft, "void copyFrom(const Fft& other)",
        +[](S::Fft* f, const S::Fft* o) { f->copyFrom(*o); }, Writes::Self);
    r.method<&S::Fft::peakBin>(fft, "int peakBin() const");
    r.method<&S::Fft::energy>(fft, "double energy() const");
    r.method<&S::Fft::clear>(fft, "void clear()");

    auto* trigger = addClass("Trigger", sizeof(S::Trigger), alignof(S::Trigger));
    r.lifetime<S::Trigger>(trigger);
    r.method<&S::Trigger::rose>(trigger, "bool rose(double x)");
    r.method<&S::Trigger::high>(trigger, "bool high() const");
    r.method<&S::Trigger::clear>(trigger, "void clear()");
    auto* stepClock = addClass("StepClock", sizeof(S::StepClock), alignof(S::StepClock));
    r.lifetime<S::StepClock>(stepClock);
    r.method<&S::StepClock::starts>(stepClock,
                                    "bool starts(const Transport& song, int i, double beats)");
    r.method<&S::StepClock::step>(stepClock, "double step() const");
    r.method<&S::StepClock::phase>(stepClock, "double phase() const");
    r.method<&S::StepClock::clear>(stepClock, "void clear()");
    auto* pulse = addClass("Pulse", sizeof(S::Pulse), alignof(S::Pulse));
    r.lifetime<S::Pulse>(pulse);
    r.method(pulse, "void fire()", +[](S::Pulse* p) { p->fire(); });
    r.method(pulse, "void fire(int frames)", +[](S::Pulse* p, int n) { p->fire(n); });
    r.method<&S::Pulse::next>(pulse, "double next()");
    r.method<&S::Pulse::clear>(pulse, "void clear()");

    auto* random = addClass("Random", sizeof(S::Random), alignof(S::Random));
    r.lifetime<S::Random>(random);
    r.method<&S::Random::seed>(random, "void seed(int seed)");
    r.method<&S::Random::next>(random, "double next()");
    r.method<&S::Random::bipolar>(random, "double bipolar()");
    r.method<&S::Random::gaussian>(random, "double gaussian()");
    r.method<&S::Random::below>(random, "int below(int n)");

    auto* noise = addClass("Noise", sizeof(S::Noise), alignof(S::Noise));
    r.lifetime<S::Noise>(noise);
    r.method<&S::Noise::seed>(noise, "void seed(int seed)");
    r.method<&S::Noise::white>(noise, "double white()");
    r.method<&S::Noise::pink>(noise, "double pink()");
    r.method<&S::Noise::brown>(noise, "double brown()");

    // Oscillator::Shape.
    auto shape = std::make_unique<BuiltinEnum>();
    {
        auto t = std::make_unique<Type>();
        t->kind = TypeKind::Enum;
        t->name = "Oscillator::Shape";
        t->size = 4;
        t->align = 4;
        shape->type = t.get();
        types_.push_back(std::move(t));
        shape->values = {{"Sine", 0}, {"Saw", 1}, {"Square", 2}, {"Triangle", 3}};
        static_assert(static_cast<int>(S::Oscillator::Shape::Triangle) == 3);
    }
    auto* osc = addClass("Oscillator", sizeof(S::Oscillator), alignof(S::Oscillator));
    osc->nestedTypes["Shape"] = shape->type;
    r.lifetime<S::Oscillator>(osc);
    r.method<&S::Oscillator::setShape>(osc, "void setShape(Shape shape)");
    r.method<&S::Oscillator::setFrequency>(osc, "void setFrequency(double hz)");
    r.method<&S::Oscillator::setPulseWidth>(osc, "void setPulseWidth(double width)");
    r.method<&S::Oscillator::setPhase>(osc, "void setPhase(double phase)");
    r.method<&S::Oscillator::phase>(osc, "double phase() const");
    r.method<&S::Oscillator::next>(osc, "double next()");
    enums_.push_back(std::move(shape));

    auto* adsr = addClass("Adsr", sizeof(S::Adsr), alignof(S::Adsr));
    r.lifetime<S::Adsr>(adsr);
    r.method<&S::Adsr::set>(
        adsr, "void set(double attackMs, double decayMs, double sustain, double releaseMs)");
    r.method<&S::Adsr::setCurves>(adsr, "void setCurves(double attack, double decayRelease)");
    r.method<&S::Adsr::gate>(adsr, "void gate(bool on)");
    r.method<&S::Adsr::retrigger>(adsr, "void retrigger()");
    r.method<&S::Adsr::kill>(adsr, "void kill()");
    r.method<&S::Adsr::next>(adsr, "double next()");
    r.method<&S::Adsr::level>(adsr, "double level() const");
    r.method<&S::Adsr::active>(adsr, "bool active() const");
}

void Builtins::addEditor() {
    {
        Registrar r{*this};
        auto* panel = addClass("Panel", sizeof(S::Panel), alignof(S::Panel));
        panel->declarable = false;
        r.method<&S::Panel::size>(panel, "void size(double w, double h)", kUi);
        r.method(
            panel, "void knob(const Param& v, double x, double y)",
            +[](S::Panel* p, const S::Param* v, double x, double y) { p->knob(*v, x, y); },
            Writes::Self, kUi);
        r.method(
            panel, "void knob(const Param& v, double x, double y, double size)",
            +[](S::Panel* p, const S::Param* v, double x, double y, double s) {
                p->knob(*v, x, y, s);
            },
            Writes::Self, kUi);
        r.method(
            panel, "void slider(const Param& v, double x, double y, double w, double h)",
            +[](S::Panel* p, const S::Param* v, double x, double y, double w, double h) {
                p->slider(*v, x, y, w, h);
            },
            Writes::Self, kUi);
        r.method(
            panel, "void toggle(const Param& v, double x, double y, double w, double h)",
            +[](S::Panel* p, const S::Param* v, double x, double y, double w, double h) {
                p->toggle(*v, x, y, w, h);
            },
            Writes::Self, kUi);
        r.method(
            panel, "void choice(const Param& v, double x, double y, double w, double h)",
            +[](S::Panel* p, const S::Param* v, double x, double y, double w, double h) {
                p->choice(*v, x, y, w, h);
            },
            Writes::Self, kUi);
        r.method(
            panel, "void readout(const Param& v, double x, double y, double w, double h)",
            +[](S::Panel* p, const S::Param* v, double x, double y, double w, double h) {
                p->readout(*v, x, y, w, h);
            },
            Writes::Self, kUi);

        r.method(
            panel, "void input(const Input& v, double x, double y)",
            +[](S::Panel* p, const S::Input* v, double x, double y) { p->input(*v, x, y); },
            Writes::Self, kUi);
        r.method(
            panel, "void output(const Output& v, double x, double y)",
            +[](S::Panel* p, const S::Output* v, double x, double y) { p->output(*v, x, y); },
            Writes::Self, kUi);
        r.method<&S::Panel::display>(panel, "void display(double x, double y, double w, double h)",
                                     kUi);
    }

    Registrar r{*this};

    // Shared<T>: a T at the member's start, read and written inline.
    auto shared = [&](const Type* value, int size) {
        auto* c = addClass("Shared<" + value->name + ">", size, size);
        c->sharedValue = value;
        r.inlineMethod(c, value->name + " get() const", Intrinsic::SharedGet);
        r.inlineMethod(c, "void set(" + value->name + " value)", Intrinsic::SharedSet,
                       Writes::Self);
        sharedByValue_[value] = c;
    };
    shared(double_, sizeof(S::Shared<double>));
    shared(float_, sizeof(S::Shared<float>));
    shared(int_, sizeof(S::Shared<int>));
    shared(bool_, sizeof(S::Shared<bool>));
    static_assert(sizeof(S::Shared<double>) == 8 && sizeof(S::Shared<bool>) == 1);
    static_assert(sizeof(S::SharedArray<float, 4>) == sizeof(S::Array<float, 4>));

    // The palette's names: Theme::accent.
    constants_["Theme"] = {{"ground", S::Theme::ground},       {"surface", S::Theme::surface},
                           {"raised", S::Theme::raised},       {"recess", S::Theme::recess},
                           {"line", S::Theme::line},           {"lineLit", S::Theme::lineLit},
                           {"textFaint", S::Theme::textFaint}, {"textMuted", S::Theme::textMuted},
                           {"text", S::Theme::text},           {"accent", S::Theme::accent},
                           {"accent2", S::Theme::accent2},     {"modulation", S::Theme::modulation},
                           {"alert", S::Theme::alert}};

    addEnum("TextAlign", {{"Left", 0}, {"Center", 1}, {"Right", 2}});
    addEnum("TextBaseline", {{"Top", 0}, {"Middle", 1}, {"Alphabetic", 2}, {"Bottom", 3}});
    addEnum("LineCap", {{"Butt", 0}, {"Round", 1}, {"Square", 2}});
    addEnum("LineJoin", {{"Miter", 0}, {"Round", 1}, {"Bevel", 2}});
    static_assert(static_cast<int>(S::TextBaseline::Bottom) == 3 &&
                  static_cast<int>(S::LineJoin::Bevel) == 2 &&
                  static_cast<int>(S::LineCap::Square) == 2 &&
                  static_cast<int>(S::TextAlign::Right) == 2);

    // Canvas: draw()'s, every method the editor's alone.
    auto* g = addClass("Canvas", sizeof(S::Canvas), alignof(S::Canvas));
    g->declarable = false;
    canvas_ = g;
    const std::uint8_t ui = kUi;
    using C = S::Canvas;
    r.method<&C::width>(g, "double width() const", ui);
    r.method<&C::height>(g, "double height() const", ui);
    r.method<&C::save>(g, "void save()", ui);
    r.method<&C::restore>(g, "void restore()", ui);
    r.method<&C::translate>(g, "void translate(double x, double y)", ui);
    r.method<&C::rotate>(g, "void rotate(double radians)", ui);
    r.method<&C::scale>(g, "void scale(double x, double y)", ui);
    r.method<&C::fillStyle>(g, "void fillStyle(int colour)", ui);
    r.method<&C::strokeStyle>(g, "void strokeStyle(int colour)", ui);
    r.method<&C::globalAlpha>(g, "void globalAlpha(double alpha)", ui);
    r.method<&C::lineWidth>(g, "void lineWidth(double width)", ui);
    r.method<&C::lineCap>(g, "void lineCap(LineCap cap)", ui);
    r.method<&C::lineJoin>(g, "void lineJoin(LineJoin join)", ui);
    r.method<&C::linearGradient>(
        g, "void linearGradient(double x0, double y0, double x1, double y1, int from, int to)", ui);
    r.method<&C::radialGradient>(g,
                                 "void radialGradient(double x, double y, double innerRadius, "
                                 "double outerRadius, int from, int to)",
                                 ui);
    r.method<&C::fillRect>(g, "void fillRect(double x, double y, double w, double h)", ui);
    r.method<&C::strokeRect>(g, "void strokeRect(double x, double y, double w, double h)", ui);
    r.method<&C::clearRect>(g, "void clearRect(double x, double y, double w, double h)", ui);
    r.method<&C::beginPath>(g, "void beginPath()", ui);
    r.method<&C::closePath>(g, "void closePath()", ui);
    r.method<&C::moveTo>(g, "void moveTo(double x, double y)", ui);
    r.method<&C::lineTo>(g, "void lineTo(double x, double y)", ui);
    r.method<&C::bezierCurveTo>(
        g, "void bezierCurveTo(double c1x, double c1y, double c2x, double c2y, double x, double y)",
        ui);
    r.method<&C::quadraticCurveTo>(
        g, "void quadraticCurveTo(double cx, double cy, double x, double y)", ui);
    r.method<&C::arc>(
        g, "void arc(double x, double y, double radius, double startAngle, double endAngle)", ui);
    r.method<&C::arcTo>(g, "void arcTo(double x1, double y1, double x2, double y2, double radius)",
                        ui);
    r.method<&C::rect>(g, "void rect(double x, double y, double w, double h)", ui);
    r.method<&C::roundRect>(
        g, "void roundRect(double x, double y, double w, double h, double radius)", ui);
    r.method<&C::ellipse>(g, "void ellipse(double x, double y, double radiusX, double radiusY)",
                          ui);
    r.method<&C::circle>(g, "void circle(double x, double y, double radius)", ui);
    r.method<&C::fill>(g, "void fill()", ui);
    r.method<&C::stroke>(g, "void stroke()", ui);
    r.method<&C::clip>(g, "void clip(double x, double y, double w, double h)", ui);
    r.method<&C::font>(g, "void font(double size)", ui);
    r.method<&C::boldFont>(g, "void boldFont(double size)", ui);
    r.method<&C::monoFont>(g, "void monoFont(double size)", ui);
    r.method<&C::serifFont>(g, "void serifFont(double size)", ui);
    r.method<&C::serifItalicFont>(g, "void serifItalicFont(double size)", ui);
    r.method<&C::textAlign>(g, "void textAlign(TextAlign align)", ui);
    r.method<&C::textBaseline>(g, "void textBaseline(TextBaseline baseline)", ui);
    r.method<&C::fillText>(g, "void fillText(const char* text, double x, double y)", ui);
    r.method<&C::measureText>(g, "double measureText(const char* text) const", ui);
    r.method<&C::panel>(g, "void panel(double x, double y, double w, double h, const char* title)",
                        ui);
    r.method<&C::well>(g, "void well(double x, double y, double w, double h)", ui);
    r.method<&C::meter>(g, "void meter(double levelDb, double x, double y, double w, double h)",
                        ui);
    r.method<&C::frequencyGrid>(
        g,
        "void frequencyGrid(double x, double y, double w, double h, double lowHz, double highHz)",
        ui);
    r.method<&C::levelGrid>(g,
                            "void levelGrid(double x, double y, double w, double h, double lowDb, "
                            "double highDb, double stepDb)",
                            ui);

    r.method<&C::setStroke>(g, "void setStroke(int colour, double width)", ui);
    r.method<&C::align>(g, "void align(TextAlign horizontal, TextBaseline vertical)", ui);
    r.method<&C::strokeLine>(g, "void strokeLine(double x1, double y1, double x2, double y2)", ui);
    r.method<&C::fillRoundRect>(
        g, "void fillRoundRect(double x, double y, double w, double h, double radius)", ui);
    r.method<&C::strokeRoundRect>(
        g, "void strokeRoundRect(double x, double y, double w, double h, double radius)", ui);
    r.method<&C::fillCircle>(g, "void fillCircle(double x, double y, double radius)", ui);
    r.method<&C::strokeCircle>(g, "void strokeCircle(double x, double y, double radius)", ui);
    r.method<&C::fillEllipse>(
        g, "void fillEllipse(double x, double y, double radiusX, double radiusY)", ui);
    r.method<&C::strokeArc>(
        g, "void strokeArc(double x, double y, double radius, double startAngle, double endAngle)",
        ui);
    r.method<&C::dialArc>(
        g, "double dialArc(double x, double y, double radius, double norm, double from)", ui);
    r.method<&C::shadedPanel>(
        g, "void shadedPanel(double x, double y, double w, double h, int bottom)", ui);
    r.method<&C::shadedWell>(
        g, "void shadedWell(double x, double y, double w, double h, int top, int bottom)", ui);
    r.method<&C::heading>(g, "void heading(const char* text, double x, double y, double size)", ui);
    r.method<&C::aside>(
        g, "void aside(const char* text, double x, double y, TextAlign edge, double size)", ui);
    r.method<&C::label>(g, "void label(const char* text, double x, double y, TextAlign edge)", ui);
    r.method<&C::buttonFace>(g,
                             "void buttonFace(double x, double y, double w, double h, double "
                             "radius, int background, bool outline, int ink, double size)",
                             ui);
    r.method<&C::stereoMeter>(g,
                              "void stereoMeter(double x, double y, double w, double leftDb, "
                              "double rightDb, int background, int low, int high)",
                              ui);

    // Pointer: pointer()'s.
    addEnum("PointerAction", {{"Press", 0},
                              {"Drag", 1},
                              {"Release", 2},
                              {"Move", 3},
                              {"Wheel", 4},
                              {"Leave", 5},
                              {"Key", 6},
                              {"Blur", 7}});
    static_assert(static_cast<int>(S::PointerAction::Blur) == 7);
    auto* pt = addClass("Pointer", sizeof(S::Pointer), alignof(S::Pointer));
    pt->declarable = false;
    pointer_ = pt;
    using Pt = S::Pointer;
    r.method<&Pt::action>(pt, "PointerAction action() const", ui);
    r.method<&Pt::key>(pt, "bool key(const char* name) const", ui);
    r.method<&Pt::digit>(pt, "int digit() const", ui);
    r.method<&Pt::x>(pt, "double x() const", ui);
    r.method<&Pt::y>(pt, "double y() const", ui);
    r.method<&Pt::dx>(pt, "double dx() const", ui);
    r.method<&Pt::dy>(pt, "double dy() const", ui);
    r.method<&Pt::wheel>(pt, "double wheel() const", ui);
    r.method<&Pt::doubleClick>(pt, "bool doubleClick() const", ui);
    r.method<&Pt::shift>(pt, "bool shift() const", ui);
    r.method<&Pt::ctrl>(pt, "bool ctrl() const", ui);
    r.method<&Pt::alt>(pt, "bool alt() const", ui);
    r.method<&Pt::over>(pt, "bool over(double x, double y, double w, double h) const", ui);
    r.method<&Pt::within>(pt, "bool within(double x, double y, double radius) const", ui);

    // Editor: editor()'s.
    auto* e = addClass("Editor", sizeof(S::Editor), alignof(S::Editor));
    e->declarable = false;
    editor_ = e;
    using E = S::Editor;
    using P = S::Param;
    r.method<&E::keyInput>(e, "void keyInput()", ui);
    r.method<&E::size>(e, "void size(double width, double height)", ui);
    r.method(
        e, "void knob(const Param& p, double x, double y, double w, double h)",
        +[](E* d, const P* p, double x, double y, double w, double h) { d->knob(*p, x, y, w, h); },
        Writes::Self, ui);
    r.method(
        e, "void slider(const Param& p, double x, double y, double w, double h)",
        +[](E* d, const P* p, double x, double y, double w, double h) {
            d->slider(*p, x, y, w, h);
        },
        Writes::Self, ui);
    r.method(
        e, "void toggle(const Param& p, double x, double y, double w, double h)",
        +[](E* d, const P* p, double x, double y, double w, double h) {
            d->toggle(*p, x, y, w, h);
        },
        Writes::Self, ui);
    r.method(
        e, "void choice(const Param& p, double x, double y, double w, double h)",
        +[](E* d, const P* p, double x, double y, double w, double h) {
            d->choice(*p, x, y, w, h);
        },
        Writes::Self, ui);
    r.method(
        e, "void readout(const Param& p, double x, double y, double w, double h)",
        +[](E* d, const P* p, double x, double y, double w, double h) {
            d->readout(*p, x, y, w, h);
        },
        Writes::Self, ui);
    r.method(
        e,
        "void xyPad(const Param& across, const Param& up, double x, double y, double w, double h)",
        +[](E* d, const P* a, const P* u, double x, double y, double w, double h) {
            d->xyPad(*a, *u, x, y, w, h);
        },
        Writes::Self, ui);
    r.method(
        e,
        "void envelope(const Param& attack, const Param& decay, const Param& sustain, const Param& "
        "release, "
        "double x, double y, double w, double h)",
        +[](E* d, const P* a, const P* dc, const P* s, const P* rl, double x, double y, double w,
            double h) { d->envelope(*a, *dc, *s, *rl, x, y, w, h); },
        Writes::Self, ui);
    r.method(
        e, "void file(const AudioFile& f, double x, double y, double w, double h)",
        +[](E* d, const S::AudioFile* f, double x, double y, double w, double h) {
            d->file(*f, x, y, w, h);
        },
        Writes::Self, ui);
    r.method(
        e, "void file(const Convolver& c, double x, double y, double w, double h)",
        +[](E* d, const S::Convolver* f, double x, double y, double w, double h) {
            d->file(*f, x, y, w, h);
        },
        Writes::Self, ui);
    r.method<&E::keyboard>(
        e, "void keyboard(int lowKey, int highKey, double x, double y, double w, double h)", ui);
    r.method<&E::meters>(e, "void meters(double x, double y, double w, double h)", ui);
    r.method<&E::routes>(e, "void routes(double x, double y, double w, double h)", ui);
}

void Builtins::addFunctions() {
    Registrar r{*this};
    r.fn("void restoreShared()", +[] { S::restoreShared(); }, kInit);
    // Math: the runtime's own functions, one compiled copy for every path.
    r.fn("double sin(double x)", +[](double x) { return S::sin(x); });
    r.fn("double cos(double x)", +[](double x) { return S::cos(x); });
    r.fn("double tan(double x)", +[](double x) { return S::tan(x); });
    r.fn("double asin(double x)", +[](double x) { return S::asin(x); });
    r.fn("double acos(double x)", +[](double x) { return S::acos(x); });
    r.fn("double atan(double x)", +[](double x) { return S::atan(x); });
    r.fn("double atan2(double y, double x)", +[](double y, double x) { return S::atan2(y, x); });
    r.fn("double sinh(double x)", +[](double x) { return S::sinh(x); });
    r.fn("double cosh(double x)", +[](double x) { return S::cosh(x); });
    r.fn("double tanh(double x)", +[](double x) { return S::tanh(x); });
    r.fn("double exp(double x)", +[](double x) { return S::exp(x); });
    r.fn("double exp2(double x)", +[](double x) { return S::exp2(x); });
    r.fn("double log(double x)", +[](double x) { return S::log(x); });
    r.fn("double log2(double x)", +[](double x) { return S::log2(x); });
    r.fn("double log10(double x)", +[](double x) { return S::log10(x); });
    r.fn("double pow(double x, double y)", +[](double x, double y) { return S::pow(x, y); });
    r.fn("double sqrt(double x)", +[](double x) { return S::sqrt(x); });
    r.fn("double cbrt(double x)", +[](double x) { return S::cbrt(x); });
    r.fn("double floor(double x)", +[](double x) { return S::floor(x); });
    r.fn("double ceil(double x)", +[](double x) { return S::ceil(x); });
    r.fn("double trunc(double x)", +[](double x) { return S::trunc(x); });
    r.fn("double round(double x)", +[](double x) { return S::round(x); });
    r.fn("double fmod(double x, double y)", +[](double x, double y) { return S::fmod(x, y); });
    r.fn("double hypot(double x, double y)", +[](double x, double y) { return S::hypot(x, y); });

    r.intrinsic("double abs(double x)", Intrinsic::Abs);
    r.intrinsic("int abs(int x)", Intrinsic::Abs);
    r.intrinsic("double min(double a, double b)", Intrinsic::Min);
    r.intrinsic("int min(int a, int b)", Intrinsic::Min);
    r.intrinsic("double max(double a, double b)", Intrinsic::Max);
    r.intrinsic("int max(int a, int b)", Intrinsic::Max);
    r.intrinsic("double clamp(double x, double lo, double hi)", Intrinsic::Clamp);
    r.intrinsic("int clamp(int x, int lo, int hi)", Intrinsic::Clamp);
    r.intrinsic("double lerp(double a, double b, double t)", Intrinsic::Lerp);
    r.intrinsic("double sign(double x)", Intrinsic::Sign);
    r.intrinsic("bool isFinite(double x)", Intrinsic::IsFinite);

    r.fn("double dbToGain(double db)", +[](double x) { return S::dbToGain(x); });
    r.fn("double gainToDb(double gain)", +[](double x) { return S::gainToDb(x); });
    r.fn("double mtof(double note)", +[](double x) { return S::mtof(x); });
    r.fn("double ftom(double hz)", +[](double x) { return S::ftom(x); });
    r.fn(
        "double compressorGainDb(double levelDb, double thresholdDb, double ratio, double kneeDb)",
        +[](double l, double t, double ratio, double k) {
            return S::compressorGainDb(l, t, ratio, k);
        });
    r.fn("int toInt(double x)", +[](double x) { return S::toInt(x); });
    r.fn("int floorToInt(double x)", +[](double x) { return S::floorToInt(x); });
    r.fn("int ceilToInt(double x)", +[](double x) { return S::ceilToInt(x); });
    r.fn("int roundToInt(double x)", +[](double x) { return S::roundToInt(x); });
    r.fn("int shl(int x, int n)", +[](int x, int n) { return S::shl(x, n); });
    r.fn("int shr(int x, int n)", +[](int x, int n) { return S::shr(x, n); });
    r.fn("int bit(int x, int n)", +[](int x, int n) { return S::bit(x, n); });
    r.fn("int popcount(int x)", +[](int x) { return S::popcount(x); });
    r.fn("int idiv(int a, int b)", +[](int a, int b) { return S::idiv(a, b); });
    r.fn("int imod(int a, int b)", +[](int a, int b) { return S::imod(a, b); });
    r.fn("int wrap(int i, int n)", +[](int i, int n) { return S::wrap(i, n); });

    // The editor's.
    r.fn(
        "double hzToX(double hz, double lowHz, double highHz, double x, double w)",
        +[](double hz, double lo, double hi, double x, double w) {
            return S::hzToX(hz, lo, hi, x, w);
        });
    r.fn(
        "double dbToY(double db, double lowDb, double highDb, double y, double h)",
        +[](double db, double lo, double hi, double y, double h) {
            return S::dbToY(db, lo, hi, y, h);
        });
    r.fn(
        "double xToHz(double at, double lowHz, double highHz, double x, double w)",
        +[](double at, double lo, double hi, double x, double w) {
            return S::xToHz(at, lo, hi, x, w);
        });
    r.fn(
        "double yToDb(double at, double lowDb, double highDb, double y, double h)",
        +[](double at, double lo, double hi, double y, double h) {
            return S::yToDb(at, lo, hi, y, h);
        });
    r.fn(
        "const char* format(const char* pattern, double a)",
        +[](const char* p, double a) { return S::format(p, a); }, kUi);
    r.fn(
        "const char* format(const char* pattern, double a, double b)",
        +[](const char* p, double a, double b) { return S::format(p, a, b); }, kUi);
    r.fn(
        "const char* format(const char* pattern, double a, double b, double c)",
        +[](const char* p, double a, double b, double c) { return S::format(p, a, b, c); }, kUi);
    r.fn(
        "const char* format(const char* pattern, double a, double b, double c, double d)",
        +[](const char* p, double a, double b, double c, double d) {
            return S::format(p, a, b, c, d);
        },
        kUi);
}

}  // namespace supple::scriptc
