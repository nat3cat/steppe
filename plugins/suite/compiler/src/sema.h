// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
//
// Semantic analysis, internal. sema.cpp has declarations, types, layout,
// statements, the plugin and the whole-program checks; sema_expr.cpp has
// expressions, C++'s conversion and overload rules, and constant evaluation.
#pragma once

#include <map>
#include <optional>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include "builtins.h"
#include "model.h"

namespace supple::scriptc {

// A value known at compile time.
struct Constant {
    enum class Kind {
        None,
        Bool,
        Int,
        Double,
        String,
        List,
        Spec,
        Group,
        File,
        Source,
        Port,
        Enum
    };
    Kind kind = Kind::None;
    bool boolValue = false;
    std::int64_t intValue = 0;
    double doubleValue = 0.0;
    std::string stringValue;
    std::vector<Constant> list;  // a braced list: elements, or designated fields
    std::vector<std::string> designators;
    ParamModel spec;  // a ParamSpec under construction
    bool repeated = false;
    std::vector<double> elementDefaults;  // .defaults(): one for each of a Group's elements
    std::string groupKey;                 // group("Pad", "pad"): its name is stringValue
    // Its .activeWhen()/.activeUnless()/.activeAbove()/.activeBelow()
    // conditions, by member name: resolved once every parameter is known
    // (Sema::resolveActivity).
    struct Condition {
        std::string member;
        std::vector<std::string> options;
        bool listed = false, unless = false;  // listed: options were given
        bool numeric = false, below = false;  // activeAbove (or Below) bound
        double bound = 0.0;
        Loc loc;
    };
    std::vector<Condition> conditions;
    FileModel file;  // a FileSpec under construction
    PortModel port;
    SourceModel source;  // a SourceSpec under construction
    const Type* enumType = nullptr;
    std::string builtinEnum;  // "Curve" or "Unit" for the runtime's enums (no enumType)

    bool numeric() const { return kind == Kind::Bool || kind == Kind::Int || kind == Kind::Double; }
    double asDouble() const {
        return kind == Kind::Double ? doubleValue
               : kind == Kind::Int  ? static_cast<double>(intValue)
               : boolValue          ? 1.0
                                    : 0.0;
    }
};

// One conversion's cost, for overload resolution ([over.ics.rank]).
struct ConversionRank {
    enum Rank { Exact = 0, Promotion = 1, Conversion = 2, NotViable = 9 };
    Rank rank = NotViable;
    bool user = false;  // through Param's operator double
    bool operator==(const ConversionRank&) const = default;
};

// A storage location for the evaluation-order rule. Effects records the
// reads and writes separately.
struct Access {
    enum { Self = -1, Unknown = -2, Audio = -3 };
    int root = Unknown;                  // non-negative roots are local ids
    std::vector<const FieldDecl*> path;  // nullptr matches any element
};

inline constexpr const char* kToIntHint =
    "C++ leaves a double that does not fit in an int undefined; convert explicitly with toInt(x) "
    "(toward zero), "
    "floorToInt(x), ceilToInt(x) or roundToInt(x)";
std::string article(const std::string& type);  // "an int", "a double"
bool reservedIdentifier(const std::string& name);
FieldDecl* findField(StructDecl* s, const std::string& name);
FunctionDecl* findMethod(StructDecl* s, const std::string& name);
// A function the runtime calls in a plugin of this kind (hooks.cpp).
bool isHook(PluginKind kind, const std::string& name);

class Sema {
  public:
    Sema(Unit& unit, Analysis& out, Diagnostics& diags);
    void run();

    // --- shared with sema_expr.cpp ---
    Unit& unit_;
    Analysis& out_;
    Diagnostics& diags_;
    const Builtins& b_;

    // Declarations.
    std::map<std::string, StructDecl*> structs_;  // top-level and nested, by simple name
    std::map<std::string, EnumDecl*> enums_;
    std::map<std::string, FunctionDecl*> functions_;
    std::map<std::string, VarDecl*> globals_;
    std::vector<StructDecl*> allStructs_;
    std::vector<EnumDecl*> allEnums_;
    std::map<std::string, Type*> arrays_;  // interned Array<T, N>, Buffer<T>

    // The function being checked.
    FunctionDecl* fn_ = nullptr;
    StructDecl* self_ = nullptr;  // the struct whose names are in scope
    bool whole_ = false;          // see InStruct
    std::vector<std::map<std::string, VarDecl*>> scopes_;
    // The local whose initializer is being checked: in C++ its name already
    // means the new variable there.
    const VarDecl* declaring_ = nullptr;
    int loopDepth_ = 0, switchDepth_ = 0;
    bool inCallee_ = false;  // checking a call's callee: a function name is expected there

    // Looks names up in `self` (null: outside every struct) for as long as it
    // lives. `whole`: C++ reads function bodies, default arguments and
    // default member initializers after the whole struct, so they may name
    // members declared below them. Everything else is read in order.
    class InStruct {
      public:
        InStruct(Sema& s, StructDecl* self, bool whole)
            : s_(s), self_(std::exchange(s.self_, self)), whole_(std::exchange(s.whole_, whole)) {}
        ~InStruct() {
            s_.self_ = self_;
            s_.whole_ = whole_;
        }
        InStruct(const InStruct&) = delete;
        InStruct& operator=(const InStruct&) = delete;

      private:
        Sema& s_;
        StructDecl* self_;
        bool whole_;
    };

    // Names declared from here on are gone when it ends.
    class Scope {
      public:
        explicit Scope(Sema& s) : s_(s) { s_.scopes_.emplace_back(); }
        ~Scope() { s_.scopes_.pop_back(); }
        Scope(const Scope&) = delete;
        Scope& operator=(const Scope&) = delete;

      private:
        Sema& s_;
    };

    void error(Loc loc, const std::string& code, const std::string& message,
               const std::string& hint = {}) {
        diags_.error(loc, code, message, hint);
    }

    // Types.
    const Type* resolve(TypeSpec* spec, bool allowVoid = false);
    const Type* arrayType(const Type* element, int count, const std::string& form = "Array");
    const Type* groupType(TypeSpec* spec);
    static bool holdsParams(const Type* t);
    const Type* bufferType(const Type* element);
    StructDecl* findStruct(const std::string& name) const;
    EnumDecl* findEnum(const std::string& name) const;
    void layout(StructDecl* s);
    bool copyable(const Type* t) const;    // no resource inside
    bool declarable(const Type* t) const;  // may be a local
    std::string typeName(const QualType& q) const;
    static bool isPlain(const Type* t) { return t && t->isScalar(); }

    // Expressions (sema_expr.cpp).
    Expr* check(Expr* e);
    Expr* convert(Expr* e, QualType to, Loc loc, const std::string& what, bool braced = false);
    Expr* convertBraces(InitListExpr* list, QualType to, Loc loc, const std::string& what);
    void fillMembers(InitListExpr* list, StructDecl* s);
    Expr* bindReference(Expr* e, QualType to, Loc loc, const std::string& what, bool braced);
    Expr* convertParam(Expr* e, const Type* t, Loc loc, const std::string& what, bool braced);
    Expr* convertScalar(Expr* e, const Type* t, Loc loc, const std::string& what, bool braced);
    Expr* condition(Expr* e);
    Expr* implicitCast(Expr* e, const Type* to, bool user = false);
    ConversionRank rank(const Expr* from, QualType to) const;
    ConversionRank standardRank(const Type* from, const Type* to) const;
    bool better(const std::vector<ConversionRank>& a, const std::vector<ConversionRank>& b) const;
    const Type* promoted(const Type* t) const;
    const Type* arithmeticResult(const Type* a, const Type* b) const;
    Expr* checkName(NameExpr* n);
    Expr* checkQualifiedName(NameExpr* n);
    struct Qualifier;
    bool enter(Qualifier& q, NameExpr* n);
    void nameEnumerator(NameExpr* n, EnumDecl* e);
    bool outerMember(NameExpr* n, const std::string& name);
    bool ownMember(NameExpr* n, const std::string& name);
    Expr* checkMember(MemberExpr* m);
    Expr* checkIndex(IndexExpr* x);
    Expr* checkCall(CallExpr* c);
    void callMember(CallExpr* c, MemberExpr* m);
    void callName(CallExpr* c, NameExpr* n);
    void callFunction(CallExpr* c, FunctionDecl* f, const std::string& what);
    void callArrayMethod(CallExpr* c, MemberExpr* m);
    void callObjectMethod(CallExpr* c, MemberExpr* m);
    void callPluginMethod(CallExpr* c, const std::string& name);
    void callRuntimeFunction(CallExpr* c, NameExpr* n);
    // How well a call's arguments fit parameters, one for one.
    std::vector<ConversionRank> ranks(const CallExpr* c, const std::vector<QualType>& params,
                                      bool& viable) const;
    void checkFormat(CallExpr* c);
    void checkTrace(CallExpr* c);
    std::set<std::string> traceNames_;  // the names given to trace() so far
    Expr* checkUnary(UnaryExpr* u);
    Expr* checkBinary(BinaryExpr* bin);
    Expr* checkAssign(AssignExpr* a);
    Expr* checkConditional(ConditionalExpr* c);
    Expr* checkCast(CastExpr* c);
    bool requireModifiable(Expr* e, Loc loc, const std::string& what);
    VarDecl* lookupLocal(const std::string& name) const;
    void markAddressTaken(Expr* e);
    void declaredBefore(const Decl* d, Loc use);
    std::vector<Expr*> callArguments(CallExpr* c, const std::vector<QualType>& params,
                                     const std::vector<Expr*>& defaults, const std::string& what);

    // Constants.
    const Expr* constantOf(ValueDecl* d);
    void settle(EnumDecl* e);
    void setConstant(Expr* e, ValueDecl* d);
    std::optional<Constant> evaluate(Expr* e);
    bool constantInt(Expr* e, std::int64_t& out);

    // Statements and functions (sema.cpp).
    void checkStmt(Stmt* s);
    void checkScoped(Stmt* s);
    void checkRangeFor(RangeForStmt* r);
    bool loopVariable(RangeForStmt* r, const Type* element);
    void checkSwitch(SwitchStmt* sw);
    void checkCase(CaseStmt* c, const Type* switched);
    void checkReturn(ReturnStmt* r);
    void checkBlock(CompoundStmt* c, bool newScope = true);
    void declareLocal(VarDecl* v);
    void checkLocal(VarDecl* v);
    void checkLocalDecl(VarDecl* v);
    void checkBody(Stmt* s);
    void checkFunction(FunctionDecl* f);
    void signature(FunctionDecl* f);

    // Whole program.
    void collect();
    void enumTypes();
    void checkGlobals();
    void checkStructs();
    void extractPlugin();
    bool findPlugin();
    void extractInfo();
    void extractParams(std::set<std::string>& keys);
    void extractPorts(std::set<std::string>& keys);
    void extractFiles();
    void extractSources();
    void extractHooks();
    void extractHook(FunctionDecl* f);
    void evaluateInfo(FieldDecl* f);
    void evaluatePort(FieldDecl* f);
    void evaluateParam(FieldDecl* f);
    std::optional<Constant> describeParam(FieldDecl* f);
    void addParam(FieldDecl* f, ParamModel p, std::vector<Constant::Condition> conditions);
    double elementDefault(const FieldDecl* f, const Constant& value, int element, int count);
    void evaluateGroup(FieldDecl* f);
    std::string paramMember(Expr* e);
    void resolveActivity();
    std::vector<std::vector<Constant::Condition>> conditions_;  // by parameter index
    void evaluateFile(FieldDecl* f);
    void evaluateSource(FieldDecl* f);
    void evaluateRoute(CallExpr* call, FactoryPatchModel& patch, std::set<std::string>& routed);
    void evaluatePatchFile(CallExpr* call, FactoryPatchModel& patch);
    void evaluatePatches(FunctionDecl* f);
    void buildConstruction();
    void initialValues(const Type* type, int base, Expr* init);
    void contexts();
    void effects();
    void sequencing();
    void checkRules();
    void memberRules();

    // Effects (sema.cpp).
    struct Effects {
        std::vector<Access> reads, writes;
    };
    Effects effectsOf(Expr* e);
    bool storage(Expr* e, Access& out);
    void sequencingIn(Expr* e);
    bool conflict(const Effects& a, const Effects& b) const;
    static bool overlaps(const Access& a, const Access& b);
    struct Summary {
        std::set<const FieldDecl*> writesFields;  // members of this the function may change
        bool writesAllOfThis = false;
        std::set<int> writesParams;
        bool readsAudio = false, writesAudio = false;
    };
    std::map<const FunctionDecl*, Summary> summaries_;
    std::map<const VarDecl*, Access> aliases_;
};

}  // namespace supple::scriptc
