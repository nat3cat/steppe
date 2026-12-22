// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#pragma once
#include <supple/notation/notation.h>
#include <array>
#include <compare>
#include <cstdint>
#include <initializer_list>
#include <map>
#include <optional>
#include "budget.h"
#include "plan.h"

#include <lauxlib.h>
#include <lua.h>
#include <lualib.h>

namespace supple::music::detail {
inline constexpr const char* kSignal = "music.signal";

struct Builder {
    const Context& context;
    const Budget& budget;
    // What the Lua heap and live buffers may take now. In a job each starts
    // at the call budget; the first use past it reserves the job budget's
    // whole share (heapShare, bufferShare) from the pool. Garbage is
    // collected first, as in a call, which has no more to go to.
    std::size_t heapAllowance = kCallBudget.heapBytes, bufferAllowance = kCallBudget.bufferBytes;
    Reservation heapShare, bufferShare;
    std::optional<Error> heapRefusal;  // why heapShare could not be taken
    bool heapCollected = false;        // Lua is asking again, after a collection
    int heapCollections = 0;
    lua_State* lua = nullptr;
    std::string_view source;
    std::vector<std::size_t> lineStarts{0};
    struct Attack {
        std::size_t bytes;
        std::string word;
    };
    // Only a suggestion. The Lua note table carrying this address is mutable.
    std::map<std::pair<int, int>, Attack> attacks;
    notation::PhraseBudget phraseBudget;
    std::size_t tableBudget = 4 * 1024 * 1024;
    std::size_t phrases = 0, emptyLists = 0, noteVisits = 0;
    std::size_t partReads = 0, partEntries = 0;
    std::map<std::string, SourceLoc, std::less<>> literals;
    std::optional<Error> sourceError;
    Plan plan;
    std::vector<Node> nodes;
    // Graph reuse (docs/specs/music-code.md#loops-that-build-their-voice). Every construction
    // gets a fresh node id until kNodes; beyond that, only an exact repeat
    // of an earlier construction at the same bytecode site can stand in.
    struct Site {
        std::uintptr_t code = 0;  // Lua prototype, 0 when not called from Lua
        int pc = -1;
        bool paired = false;  // one side of a stereo operation
    };
    struct NodeKey {
        std::uintptr_t code;
        int pc;
        bool paired, implicitQ;
        Op op;
        std::array<int, Node::kInputs> inputs;  // canonical ids
        std::array<std::uint64_t, 4> numbers;   // bit patterns, keeping signed zeros
        int line;
        auto operator<=>(const NodeKey&) const = default;
    };
    std::vector<Site> sites;     // per node
    std::vector<int> canon;      // per node: first identical construction at its site
    std::vector<bool> repeated;  // per node: stood in for a later construction
    std::map<NodeKey, int> interned;
    std::map<int, int> compiled;
    std::map<int, std::string> labels;
    // Voices by the canonical ids of their constructions, in id order.
    // Holds only shapes charged to `expanded`, so it is bounded by it.
    std::map<std::vector<int>, int> shapes;  // to a shareable voice index, or -1
    std::vector<int*> voiceShapes;           // per plan voice, its entry in shapes
    std::size_t lowered = 0, stored = 0;     // nodes lowered and kept in plan.voices
    std::uint64_t random;
    std::map<std::pair<std::int64_t, int>, std::uint32_t> unisons;
    const std::function<bool()>& cancelled;
    std::size_t expanded = 0;
    std::size_t memory = 0;
    std::size_t measuredFrames = 0;
    std::size_t spectrumFrames = 0, cycleWork = 0;
    int windows = 0, keyMaps = 0;
    std::size_t reportEntries = 0, reportBytes = 0;
    std::uint64_t instructions = 0;  // charged against budget.instructions
    int midiVoice = -1;
    struct Pedal {
        std::int64_t end;
        int depth;
    };
    std::array<std::map<std::int64_t, Pedal>, 16> pedals;
    std::array<bool, 16> rawDamper{};
    std::vector<midi::Control> controllers;
    // A channel reset or parameter choice can be reversed by the
    // piano roll's canonical ordering by controller number.
    struct ControllerOrder {
        bool selected = false, rpn = false, reset = false;
    };
    std::map<std::pair<std::int64_t, int>, ControllerOrder> ccOrder;
    std::size_t controlCount = 0, rampSteps = 0;
    std::string errorCode, errorPath = "/source", errorHint;
    bool stringLimit = false;
    // Native buffers (ADR-0150). The ledger counts every live buffer,
    // including garbage that Lua has not collected yet.
    std::shared_ptr<BufferLedger> bufferLedger = std::make_shared<BufferLedger>();
    std::map<const BufferData*, int> playedBuffers;
    std::uint64_t bufferWork = 0;
    std::size_t buffersCreated = 0, bufferCollections = 0;
    // Component text already checked, so a declaration inside a loop is
    // parsed once. Every distinct text read is charged in componentBytes.
    std::map<std::string, int, std::less<>> componentTexts;
    std::size_t componentBytes = 0;
    // The options table most recently unpacked by options(). Its stack
    // marker ties argument errors to the field names of that call only.
    struct Options {
        std::uint64_t serial = 0;
        int marker = 0, slot = 0;
        std::vector<const char*> fields;
        const char* example = nullptr;
    } options;
    bool printReport = false;  // report "print" was created by print()
    Builder(const Context& c, std::string_view text, const std::function<bool()>& stop)
        : context(c), budget(budgetFor(c.job)), source(text), random(c.seed), cancelled(stop) {
        for (std::size_t i = 0; i < text.size(); ++i) {
            const auto ch = text[i];
            if (ch != '\n' && ch != '\r') continue;
            if (i + 1 < text.size() && text[i + 1] != ch &&
                (text[i + 1] == '\n' || text[i + 1] == '\r'))
                ++i;
            lineStarts.push_back(i + 1);
        }
        phraseBudget.cancelled = stop;
        plan.seed = c.seed;
        plan.input = c.input;
        plan.job = c.job;
    }
    // The hint of a budget error: a call can be repeated as a job.
    std::string budgetHint(std::string hint) const {
        return context.job ? hint : "set job to true for larger limits, or " + hint;
    }

    double seconds(double beat) const {
        return context.tempo.secondsAt(context.position + beat) -
               context.tempo.secondsAt(context.position);
    }
    // The timing matches absolute sample rounding at a timeline cut.
    std::int64_t frame(double beat) const {
        const auto& c = context;
        return time::samplesAt(c.tempo.secondsAt(c.position + beat), c.sampleRate) -
               time::samplesAt(c.tempo.secondsAt(c.position), c.sampleRate);
    }
    // The voice index played by `root`. A voice for an instrument is never
    // shared with another root.
    int voice(lua_State* L, int root, bool shareable = true);
    struct Lowered {
        Voice voice;
        int* shape;  // entry in shapes
    };
    // Lower without storing: charges distinct shapes to `expanded`, and
    // repeated shapes beyond it to the instruction budget.
    Lowered lower(lua_State* L, int root);
    std::optional<NodeKey> key(const Node& n, Site at) const;
    void forget(int id);  // a labelled root never stands in for a later construction
};

void bindControllers(lua_State* L);
Status finishControllers(Builder& b);
Status finishMidi(Builder& builder);
Status resolveLanes(Builder& b);
std::vector<std::int64_t> rings(const midi::Sequence& seq);

inline Builder& builder(lua_State* L) { return **static_cast<Builder**>(lua_getextraspace(L)); }
int line(lua_State* L);
// Charge native work (elements moved, compared or visited, text produced)
// against the instruction budget, raising the same limit error as Lua code.
void chargeWork(lua_State* L, std::size_t units);
// luaL_argerror that names an unpacked option, e.g. "bad option 'pan'".
int argumentError(lua_State* L, int index, const char* message);
std::size_t tableSlots(lua_State* state, int index);
// Bytes Lua's allocator is asked for when it creates a string of `length`
// bytes: the vendored TString header, the payload and its NUL.
std::size_t luaStringAllocation(std::size_t length);
// Whether Lua answers a refused allocation with a full collection and asks
// again. It does not while it collects or moves its stack.
bool luaRetries(lua_State* L);
constexpr std::size_t kLuaStringBytes = 4096;  // longest Lua string a program can make
void chargeTable(lua_State* L, int index);
int fail(lua_State* L, const char* code, const char* message);
int fail(lua_State* L, Error error);
// job.cancelled for a compilation stopped outside a running score.
Error compileCancelled();
void arity(lua_State* L, int least, int most, const char* example);
double number(lua_State* L, int index);
double range(lua_State* L, int index, double lo, double hi, const char* message);
std::string name(lua_State* L, int index);
int node(lua_State* L, Node n);
Builder::Site callSite(lua_State* L, bool paired = false);
inline constexpr std::size_t kExpanded = 131072;
int signal(lua_State* L, int index);
int pushSignal(lua_State* L, int id);
int pushOperation(lua_State* L, Node n);
int integer(lua_State* L, int index, int lo, int hi, const char* hint);
double tunedPitch(lua_State* L, int index);
bool options(lua_State* L, int slot, std::initializer_list<const char*> fields,
             const char* example);
Result<std::vector<Turn>> parseTurns(lua_State* L, int slot, int root);
std::vector<Turn> readTurns(lua_State* L, int slot, int root);
void readWords(lua_State* L, int slot, int root, const std::string& instrument);
std::string readWord(lua_State* L, int slot, SourceLoc at);
Result<const std::vector<Turn>*> wordTurns(const Score& score, const std::string& instrument,
                                           const std::string& word, std::string_view path);
Status tryWord(Score& score, const WordTrial& trial);
Status replaceWord(const Score& score, Event& event, const std::string& word);
Result<Plan> buildPlan(std::string_view, const Context&, const std::function<bool()>&);
void proposeWordEdit(Builder& b, const WordTrial& trial);
Status checkWordEdit(Plan& plan, std::string_view source, const Context& context,
                     const std::function<bool()>& cancelled);
int phrase(lua_State* L);
Status validatePart(const midi::Sequence& part);
void bindPart(lua_State* L);
void pushPhraseNote(lua_State* L, const midi::Note& n, int first, double beat, double duration,
                    double ring, std::string_view voice, int origin);
int schedulePhrase(lua_State* L, bool midi);
int addEvent(lua_State* L, Event event, int root, int channel, bool pitched = true,
             int wordColumn = 1);
void bindScore(lua_State* L);
void bindInput(lua_State* L);
void bindHarmonics(lua_State* L);
const audio::AudioData& material(lua_State* L);
void bindCurve(lua_State* L);
void bindReport(lua_State* L);
void bindBuffers(lua_State* L);
void bindComponents(lua_State* L);
void bindStandard(lua_State* L);  // pairs, print, tostring, table, string, math.random
inline constexpr const char* kBufferType = "music.buffer";
}  // namespace supple::music::detail
