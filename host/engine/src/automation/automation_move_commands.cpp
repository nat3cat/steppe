// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// env.move, env.copy and env.paste: a stretch of a track's automation somewhere else.
#include <algorithm>
#include <cmath>
#include <optional>
#include <string>
#include <tuple>
#include <utility>
#include <vector>

#include "automation/automation_points.h"
#include "commands/command_helpers.h"
#include "commands/owner_args.h"
#include "supple/model/automation_move.h"
#include "supple/model/freeze.h"
#include "supple/model/schemas.h"

namespace supple::engine {
namespace {

struct StretchArg {
    std::string track;
    double from = 0, to = 0;
    std::optional<double> at;
    std::optional<std::string> toTrack;
    model::Timebase keeps = model::Timebase::Beats;
};

struct EnvMoveArgs {
    std::vector<StretchArg> stretches;
    bool copy = false;
};

struct EnvMoveResult {
    std::int64_t lanes = 0;
};

struct EnvCopyArgs {
    std::vector<StretchArg> stretches;
};

struct PiecePoint {
    double pos = 0, value = 0;
    std::optional<model::PointShape> shape;
    std::optional<double> tension;
};

struct PieceItem {
    double position = 0, length = 0, sourceLength = 0;
    bool loop = true;
    double baseline = 0, amplitude = 1;
    std::string name;
    std::vector<PiecePoint> points;
};

struct PieceArg {
    std::optional<std::string> track, fx, route, module;
    std::string param;
    std::optional<double> at;  // env.paste needs it, env.copy leaves it to its caller
    model::Timebase keeps = model::Timebase::Beats;
    double length = 0;
    std::vector<PiecePoint> points;
    std::vector<PieceItem> items;
};

struct EnvPieces {
    std::vector<PieceArg> pieces;
};

struct EnvCopyResult {
    std::vector<EnvPieces> stretches;
};

schema::Schema<StretchArg> stretchSchema(bool moves) {
    auto s = schema::object<StretchArg>(moves ? "env_move_stretch" : "env_copy_stretch");
    s.field("track", &StretchArg::track, idArg("tr", "Track"))
        .field("from", &StretchArg::from, schema::number().min(0))
        .field("to", &StretchArg::to, schema::number().min(0));
    if (moves)
        s.field("at", &StretchArg::at, schema::number().min(0))
            .field("to_track", &StretchArg::toTrack, idArg("tr", "Track"));
    s.field("keeps", &StretchArg::keeps, model::timebaseSchema())
        .defaultValue(model::Timebase::Beats)
        .omitIfDefault();
    return s.build();
}

schema::Schema<PiecePoint> piecePointSchema() {
    return schema::object<PiecePoint>("env_piece_point")
        .field("pos", &PiecePoint::pos, schema::number().min(0))
        .field("value", &PiecePoint::value)
        .field("shape", &PiecePoint::shape, model::schemaOf<model::PointShape>())
        .field("tension", &PiecePoint::tension, schema::number().range(-1, 1))
        .build();
}

schema::Schema<EnvPieces> piecesSchema() {
    auto item =
        schema::object<PieceItem>("env_piece_item")
            .field("position", &PieceItem::position, schema::number().min(0))
            .field("length", &PieceItem::length, schema::number().exclusiveMin(0))
            .field("source_length", &PieceItem::sourceLength, schema::number().exclusiveMin(0))
            .field("loop", &PieceItem::loop)
            .defaultValue(true)
            .field("baseline", &PieceItem::baseline)
            .defaultValue(0.0)
            .field("amplitude", &PieceItem::amplitude)
            .defaultValue(1.0)
            .field("name", &PieceItem::name)
            .defaultValue(std::string())
            .field("points", &PieceItem::points, schema::arrayOf(piecePointSchema()))
            .build();
    auto piece = schema::object<PieceArg>("env_piece")
                     .field("track", &PieceArg::track, idArg("tr", "Track"))
                     .field("fx", &PieceArg::fx, idArg("fx", "Plugin instance"))
                     .field("route", &PieceArg::route, idArg("sd", "Route"))
                     .field("module", &PieceArg::module, idArg("mo", "Module"))
                     .field("param", &PieceArg::param)
                     .field("at", &PieceArg::at, schema::number().min(0))
                     .field("keeps", &PieceArg::keeps, model::timebaseSchema())
                     .defaultValue(model::Timebase::Beats)
                     .omitIfDefault()
                     .field("length", &PieceArg::length, schema::number().exclusiveMin(0))
                     .field("points", &PieceArg::points, schema::arrayOf(piecePointSchema()))
                     .field("items", &PieceArg::items, schema::arrayOf(item))
                     .defaultValue(std::vector<PieceItem>{})
                     .omitIfDefault()
                     .build();
    return schema::object<EnvPieces>("env_pieces")
        .field("pieces", &EnvPieces::pieces, schema::arrayOf(piece))
        .build();
}

model::ScaleOf scalesOf(EngineApp& app, const model::Session& s) {
    return [&app, &s](const model::EnvTarget& target) { return app.evenScale(s, target); };
}

model::AutomationMove moveIn(EngineApp& app, const model::Session& s) {
    return {s, scalesOf(app, s),
            [&app, &s](const model::EnvTarget& target) { return app.controlValue(s, target); }};
}

// A lane is to be made for a control whose own value, which belongs around the piece, nobody knows.
Error unknownValue(const model::EnvTarget& target, const std::string& path) {
    return Error("env.unknown_value",
                 target.object.str() + " " + target.param +
                     " has no envelope, and its plug-in, which knows the value to play around the "
                     "automation, is not there",
                 path, "load the plug-in, or give the control an envelope with env.add first");
}

Result<model::AutomationStretch> stretchOf(const model::Session& s, const StretchArg& a,
                                           const std::string& path) {
    auto track = existing<model::Track>(s, a.track, path + "/track");
    if (!track) return std::move(track).error();
    if (!(a.to > a.from))
        return Error("env.stretch", "the stretch ends where it begins, or before", path + "/to",
                     "give beats with to after from");
    SUPPLE_TRY(model::checkedBeat(s, a.to, path + "/to"));
    return model::AutomationStretch{*track, a.from, a.to, a.keeps};
}

// Whether anything is drawn in it: more than the way from one side to the other.
bool drawn(const model::AutomationPiece& piece) {
    return !piece.items.empty() || piece.points.size() > 2 ||
           (piece.points.size() == 2 && piece.points[0].value != piece.points[1].value);
}

// A stretch and where it goes. Those that touch and go the same way are one, so that nothing
// between two items moves twice.
struct Goes {
    model::AutomationStretch stretch;
    std::optional<double> at;
    Id toTrack;
    std::size_t given = 0;  // the first of the stretches it is made of

    // How far, in what its points keep: over a change of tempo beats and seconds part.
    double by(const time::TimeMap& map) const {
        return stretch.keeps == model::Timebase::Time
                   ? map.secondsAt(*at) - map.secondsAt(stretch.from)
                   : *at - stretch.from;
    }
    bool joins(const Goes& next, const time::TimeMap& map) const {
        return stretch.track == next.stretch.track && toTrack == next.toTrack &&
               stretch.keeps == next.stretch.keeps && at.has_value() == next.at.has_value() &&
               (!at || std::abs(by(map) - next.by(map)) < 1e-6) &&
               next.stretch.from <= stretch.to + 1e-6;
    }
};

Result<std::vector<Goes>> placesOf(const model::Session& s, const std::vector<StretchArg>& args) {
    std::vector<Goes> all;
    for (std::size_t i = 0; i < args.size(); ++i) {
        const StretchArg& a = args[i];
        const std::string path = "/stretches/" + std::to_string(i);
        auto stretch = stretchOf(s, a, path);
        if (!stretch) return std::move(stretch).error();
        Goes goes{*stretch, a.at, stretch->track, i};
        if (a.toTrack) {
            auto to = existing<model::Track>(s, *a.toTrack, path + "/to_track");
            if (!to) return std::move(to).error();
            if (!a.at)
                return Error("env.stretch", "to_track needs the beat it goes to", path + "/at",
                             "give at, or leave to_track out to take the automation away");
            goes.toTrack = *to;
        }
        for (const Id track : {goes.stretch.track, goes.toTrack})
            if (s.tracks.find(track)->freeze) return model::frozenError(s, track, path);
        all.push_back(goes);
    }
    std::stable_sort(all.begin(), all.end(), [](const Goes& a, const Goes& b) {
        return std::tuple(a.stretch.track, a.toTrack, a.stretch.from) <
               std::tuple(b.stretch.track, b.toTrack, b.stretch.from);
    });
    std::vector<Goes> out;
    for (const Goes& next : all) {
        const auto same = std::find_if(out.begin(), out.end(), [&](const Goes& known) {
            return known.joins(next, *s.timeMap);
        });
        if (same == out.end())
            out.push_back(next);
        else
            same->stretch.to = std::max(same->stretch.to, next.stretch.to);
    }
    return out;
}

Result<EnvMoveResult> envMove(const EnvMoveArgs& a, Context& ctx) {
    EngineApp& app = engine::app(ctx);
    const model::Session s = app.view();
    const auto places = placesOf(s, a.stretches);
    if (!places) return places.error();
    const auto scales = scalesOf(app, s);
    model::AutomationMove move = moveIn(app, s);
    struct Lays {
        model::AutomationPiece piece;
        double at = 0;
    };
    std::vector<Lays> lays;
    EnvMoveResult out;
    const model::FrozenObjects frozen(s);
    for (const Goes& goes : *places) {
        const bool leaves = goes.toTrack != goes.stretch.track;
        std::int64_t left = 0, held = 0;
        std::optional<Id> holder;
        for (model::AutomationPiece& piece : automationOver(s, goes.stretch, scales)) {
            const model::EnvTarget from = piece.target;
            // A send into a frozen track is in that track's print.
            auto print = frozen.owner(from.object);
            if (!print) print = frozen.rackHome(from.object);
            if (print) {
                held += drawn(piece);
                if (!holder) holder = print;
                continue;
            }
            if (leaves) {
                // What is not the strip's own has no place on another track.
                const bool strip = from.object == goes.stretch.track;
                if (strip) piece.target.object = goes.toTrack;
                if (!strip || !envDomain(app, s, piece.target, "")) {
                    left += drawn(piece);
                    continue;
                }
            }
            ++out.lanes;
            if (a.copy)
                piece.itemIds.clear();
            else
                move.clear(from, goes.stretch.from, goes.stretch.to);
            if (goes.at) lays.push_back({std::move(piece), *goes.at});
        }
        const std::string path = "/stretches/" + std::to_string(goes.given);
        if (held > 0)
            ctx.warn("automation.not_moved",
                     std::to_string(held) + (held == 1 ? " lane" : " lanes") + " of sends from " +
                         model::trackLabel(s, goes.stretch.track) + " (" +
                         goes.stretch.track.str() + ") stayed: " + model::trackLabel(s, *holder) +
                         " (" + holder->str() + "), which they play into, is frozen",
                     path);
        if (left > 0)
            ctx.warn("automation.not_moved",
                     std::to_string(left) + (left == 1 ? " lane" : " lanes") +
                         " of plug-ins, racks and sends stayed on " +
                         model::trackLabel(s, goes.stretch.track) + " (" +
                         goes.stretch.track.str() + "): another track has no such control",
                     path + "/to_track");
    }
    for (const Lays& lay : lays)
        if (!move.lay(lay.piece, lay.at)) return unknownValue(lay.piece.target, "/stretches");
    move.commit(app.txn());
    return out;
}

void addEnvMove(cmd::Registry& registry) {
    Command<EnvMoveArgs, EnvMoveResult> c("env.move", Kind::Edit);
    c.summary = "Move or copy a stretch of a track's automation, as items over it move.";
    c.description =
        "stretches: [{track, from, to, at, to_track?}] in beats. What every lane of the track, "
        "its sends, its racks and its plug-ins plays between from and to is played at the beat "
        "at, in place of what was there; automation items that lie wholly inside go along. The "
        "old place keeps the values at its edges and a straight line between them; with copy "
        "it stays as it is. Without at the automation is taken away. All stretches are read "
        "before the first is laid down. On another track (to_track) only the strip's own lanes "
        "go, and sends into a frozen track stay as they are; automation.not_moved counts what "
        "stayed. keeps: time holds the points to their "
        "seconds instead of their beats where the tempo differs.";
    c.tags = {"automation", "item"};
    c.args = schema::object<EnvMoveArgs>("env_move_args")
                 .field("stretches", &EnvMoveArgs::stretches,
                        schema::arrayOf(stretchSchema(true)).minItems(1))
                 .field("copy", &EnvMoveArgs::copy)
                 .defaultValue(false)
                 .build();
    c.result = schema::object<EnvMoveResult>("env_move_result")
                   .field("lanes", &EnvMoveResult::lanes,
                          schema::integer().doc("Lanes whose stretches went along."))
                   .build();
    c.examples = {{"What bar 1 plays, eight beats later",
                   j(R"({"stretches": [{"track": "tr_1", "from": 0, "to": 4, "at": 8}]})"),
                   j(R"({"lanes": 1})"), "song_with_env"}};
    c.errors = {{"env.stretch", "the stretch is empty, or to_track has no at",
                 "give beats with to after from"}};
    c.run = envMove;
    addChecked(registry, std::move(c), {.frozen = EditPolicy::Frozen::Allow});
}

PiecePoint pointArg(const model::EnvPoint& p) {
    PiecePoint out{p.pos, p.value, {}, {}};
    if (p.shape != model::PointShape::Linear) out.shape = p.shape;
    if (p.tension != 0) out.tension = p.tension;
    return out;
}

std::vector<PiecePoint> pointArgs(const std::vector<model::EnvPoint>& points) {
    std::vector<PiecePoint> out;
    for (const auto& p : points) out.push_back(pointArg(p));
    return out;
}

std::vector<model::EnvPoint> pointsOf(const std::vector<PiecePoint>& args) {
    std::vector<model::EnvPoint> out;
    for (const auto& p : args)
        out.push_back(
            {p.pos, p.value, p.shape.value_or(model::PointShape::Linear), p.tension.value_or(0)});
    sortPoints(out);
    return out;
}

Result<EnvCopyResult> envCopy(const EnvCopyArgs& a, Context& ctx) {
    EngineApp& app = engine::app(ctx);
    const model::Session s = app.view();
    EnvCopyResult out;
    for (std::size_t i = 0; i < a.stretches.size(); ++i) {
        auto stretch = stretchOf(s, a.stretches[i], "/stretches/" + std::to_string(i));
        if (!stretch) return std::move(stretch).error();
        EnvPieces& pieces = out.stretches.emplace_back();
        for (const auto& piece : automationOver(s, *stretch, scalesOf(app, s))) {
            PieceArg& arg = pieces.pieces.emplace_back();
            const Id object = piece.target.object;
            (object.kind == model::Kind::Track    ? arg.track
             : object.kind == model::Kind::Route  ? arg.route
             : object.kind == model::Kind::Module ? arg.module
                                                  : arg.fx) = object.str();
            arg.param = piece.target.param;
            arg.keeps = piece.keeps;
            arg.length = piece.length;
            arg.points = pointArgs(piece.points);
            for (const auto& item : piece.items)
                arg.items.push_back({item.position, item.length, item.sourceLength, item.loop,
                                     item.baseline, item.amplitude, item.name,
                                     pointArgs(item.points)});
        }
    }
    return out;
}

void addEnvCopy(cmd::Registry& registry) {
    Command<EnvCopyArgs, EnvCopyResult> c("env.copy", Kind::Query);
    c.summary = "Read stretches of tracks' automation, for env.paste.";
    c.description =
        "stretches: [{track, from, to}] in beats. For each, a piece for every lane of the "
        "track, its sends, its racks and its plug-ins, its points counted from the stretch's "
        "start. Add to each piece the beat it goes to (at) and pass it to env.paste. env.move "
        "does both in one step.";
    c.tags = {"automation"};
    c.args = schema::object<EnvCopyArgs>("env_copy_args")
                 .field("stretches", &EnvCopyArgs::stretches,
                        schema::arrayOf(stretchSchema(false)).minItems(1))
                 .build();
    c.result = schema::object<EnvCopyResult>("env_copy_result")
                   .field("stretches", &EnvCopyResult::stretches, schema::arrayOf(piecesSchema()))
                   .build();
    c.examples = {{"What bar 1 plays",
                   j(R"({"stretches": [{"track": "tr_1", "from": 0, "to": 4}]})"),
                   j(R"({"stretches": [{"pieces": "<any>"}]})"), "song_with_env"}};
    c.run = envCopy;
    addChecked(registry, std::move(c));
}

// The one of track, fx, route and module that a piece names.
Result<Id> pieceObject(const model::Session& s, const PieceArg& a, const std::string& path) {
    if (a.track.has_value() + a.fx.has_value() + a.route.has_value() + a.module.has_value() != 1)
        return Error("env.target", "give one of track, fx, route or module", path,
                     "e.g. {\"track\": \"tr_1\", \"param\": \"volume\", ...}");
    if (a.track) return existing<model::Track>(s, *a.track, path + "/track");
    if (a.route) return existing<model::Route>(s, *a.route, path + "/route");
    if (a.module) return existing<model::RackModule>(s, *a.module, path + "/module");
    return existing<model::FxInstance>(s, *a.fx, path + "/fx");
}

Result<Empty> envPaste(const EnvPieces& a, Context& ctx) {
    EngineApp& app = engine::app(ctx);
    const model::Session s = app.view();
    model::AutomationMove move = moveIn(app, s);
    for (std::size_t i = 0; i < a.pieces.size(); ++i) {
        const PieceArg& arg = a.pieces[i];
        const std::string path = "/pieces/" + std::to_string(i);
        auto object = pieceObject(s, arg, path);
        if (!object) return std::move(object).error();
        if (const auto owner = model::frozenOwner(s, *object);
            owner && object->kind != model::Kind::Track)
            return model::frozenError(s, *owner, path);
        if (!arg.at)
            return Error("env.position", "give the beat the piece begins at", path + "/at",
                         "add at to the piece");
        SUPPLE_TRY(model::checkedBeat(s, *arg.at, path + "/at"));
        const bool time = arg.keeps == model::Timebase::Time;
        SUPPLE_TRY(
            model::checkedBeat(s,
                               time ? s.timeMap->beatAt(s.timeMap->secondsAt(*arg.at) + arg.length)
                                    : *arg.at + arg.length,
                               path + "/length"));
        model::AutomationPiece piece{{*object, arg.param}, arg.keeps, arg.length, {}, {}, {}};
        const std::string param = path + "/param";
        const auto domain = envDomain(app, s, piece.target, param.c_str());
        if (!domain) return domain.error();
        if (object->kind == model::Kind::Fx) {
            if (clipKindOfFx(s, *object))
                return Error("clip.unsupported", object->str() + " belongs to a clip", path + "/fx",
                             "a clip's plug-ins have no place in the song; use env.points.set");
            // Values are in the unit of the key a parameter is stored by.
            if (domain->storedAs)
                return Error("env.param", arg.param + " is stored as " + domain->canonical, param,
                             "give param: \"" + domain->canonical + "\", with values in its unit");
            SUPPLE_TRY(checkAutomatable(app, s, *object, *domain, param));
            piece.target.param = domain->canonical;
        }
        const auto points = [&](const std::vector<PiecePoint>& in, double length,
                                const std::string& at) -> Result<std::vector<model::EnvPoint>> {
            for (std::size_t k = 0; k < in.size(); ++k) {
                const std::string point = at + "/" + std::to_string(k);
                if (in[k].pos > length)
                    return Error("env.position", "the point lies past the piece's end",
                                 point + "/pos", "give positions from 0 to its length");
                const auto value = envValue(*domain, json::Value(in[k].value), point + "/value");
                if (!value) return value.error();
            }
            return pointsOf(in);
        };
        auto curve = points(arg.points, arg.length, path + "/points");
        if (!curve) return std::move(curve).error();
        piece.points = std::move(*curve);
        for (std::size_t k = 0; k < arg.items.size(); ++k) {
            const PieceItem& in = arg.items[k];
            auto inside = points(in.points, in.sourceLength,
                                 path + "/items/" + std::to_string(k) + "/points");
            if (!inside) return std::move(inside).error();
            model::AutomationItem item;
            item.position = in.position;
            item.length = in.length;
            item.sourceLength = in.sourceLength;
            item.loop = in.loop;
            item.baseline = in.baseline;
            item.amplitude = in.amplitude;
            item.name = in.name;
            item.points = std::move(*inside);
            piece.items.push_back(std::move(item));
        }
        if (!move.lay(piece, *arg.at)) return unknownValue(piece.target, path);
    }
    move.commit(app.txn());
    return Empty{};
}

void addEnvPaste(cmd::Registry& registry) {
    Command<EnvPieces, Empty> c("env.paste", Kind::Edit);
    c.summary = "Lay pieces of automation over tracks, sends, racks and plug-ins.";
    c.description =
        "pieces: what env.copy gives, each with the beat at where it begins; points "
        "[{pos, value, shape?, tension?}] count from there, over length. A piece replaces what "
        "its lane played there; around it the lane plays on. A control without a lane gets one "
        "that is at the control's own value outside the piece.";
    c.tags = {"automation"};
    c.args = piecesSchema();
    c.errors = {{"env.unknown_value", "the plug-in of a control without an envelope is not there",
                 "load the plug-in, or give the control an envelope with env.add first"}};
    c.examples = {
        {"Duck a track over two beats",
         j(R"({"pieces": [{"track": "tr_1", "param": "volume", "at": 4, "length": 2, "points": [{"pos": 0, "value": -12}, {"pos": 2, "value": -12}]}]})"),
         j("{}"), "song"}};
    c.run = envPaste;
    addChecked(registry, std::move(c), {.frozen = EditPolicy::Frozen::Strip});
}

}  // namespace

void registerAutomationMoveCommands(cmd::Registry& registry) {
    addEnvMove(registry);
    addEnvCopy(registry);
    addEnvPaste(registry);
}

}  // namespace supple::engine
