// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
//
// Routes: the property that keeps them, the patch's "routes" member, and how
// far one may move a parameter.
#include <algorithm>
#include <cmath>
#include <optional>

#include "quantity.h"
#include "supple/base/chars.h"
#include "supple/suite/semantics.h"

namespace supple::suite {

bool readRouteLine(std::string_view line, RouteLine& r) {
    const size_t space = line.find(' ');
    const size_t arrow = line.find('>');
    if (space == std::string_view::npos || arrow == std::string_view::npos || arrow > space)
        return false;
    r.source = line.substr(0, arrow);
    r.destination = line.substr(arrow + 1, space - arrow - 1);
    std::string_view rest = line.substr(space + 1);
    r.via = {};
    if (const size_t gap = rest.find(' '); gap != std::string_view::npos) {
        r.via = rest.substr(gap + 1);
        rest = rest.substr(0, gap);
    }
    const auto parsed = ::supple::fromChars(rest.data(), rest.data() + rest.size(), r.amount);
    return parsed.ec == std::errc() && parsed.ptr == rest.data() + rest.size() &&
           !r.source.empty() && !r.destination.empty() && std::isfinite(r.amount);
}

bool routeInOctaves(const ParamDef& p) { return p.unit == Unit::Hertz; }

const char* routeAmountUnit(const ParamDef& p) {
    return routeInOctaves(p) ? "oct" : physicalUnit(p).name;
}

double routeReach(const ParamDef& p, const ParamMeaning& pm) {
    const double scale = physicalUnit(p).scale;
    double lo = p.min * scale, hi = p.max * scale;
    if (pm.routeMin < pm.routeMax) lo = pm.routeMin, hi = pm.routeMax;
    if (routeInOctaves(p)) return lo > 0.0 && hi > lo ? std::log2(hi / lo) : 0.0;
    return hi - lo;
}

double routeScale(const ParamDef& p) { return 1.0 / physicalUnit(p).scale; }

namespace {

struct Route {
    std::string source, destination, via;
    double amount = 0.0;
};

// Reads the members of a patch's "routes", saying what is wrong with one.
class RouteReader {
  public:
    RouteReader(const ParamTable& table, const Meaning& meaning, const std::string& example,
                std::vector<Error>& errors)
        : table_(table), meaning_(meaning), example_(example), errors_(errors) {
        for (const SourceMeaning& s : meaning.sources) sources_.push_back(s.key);
        for (const ParamMeaning& p : meaning.params)
            if (p.routable != Routable::No) destinations_.push_back(p.key);
    }

    std::optional<Route> read(const json::Member& m, const std::string& at) {
        const size_t arrow = m.key.find('>');
        if (arrow == std::string::npos || m.key.find('>', arrow + 1) != std::string::npos)
            return refuse("routes.key", "'" + m.key + "' is not a route", at,
                          "name a route \"source>parameter\", e.g. \"" + example_ + "\"");
        Route route{m.key.substr(0, arrow), m.key.substr(arrow + 1), {}, 0.0};
        const SourceMeaning* source = find(route.source);
        if (!source)
            return refuse("routes.source", "this plugin has no source '" + route.source + "'", at,
                          sourceHint(route.source));
        const auto index = destination(route.destination, at);
        if (!index) return {};
        const json::Value* amount = &m.value;
        if (m.value.isObject()) {
            amount = m.value.find("amount");
            for (const json::Member& field : m.value.asObject())
                if (field.key != "amount" && field.key != "via")
                    refuse("routes.unknown_member", "a route has no \"" + field.key + "\"",
                           json::pointerJoin(at, field.key),
                           "a route has an amount and, optionally, a via source");
            if (const json::Value* via = m.value.find("via")) {
                const SourceMeaning* through = readVia(*via, json::pointerJoin(at, "via"));
                if (!through) return {};
                route.via = through->key;
                if (through->perVoice) source = through;  // per voice if either is
            }
        }
        if (!readAmount(amount, *index, at, m.value.isObject(), route)) return {};
        if (source->perVoice && meaning_.params[*index].routable != Routable::Voice)
            return refuse("routes.voice",
                          "'" + source->key + "' has a value for each voice, and '" +
                              route.destination + "' one for them all",
                          at,
                          "route a source shared by every voice to it, or choose a parameter each "
                          "voice has");
        return route;
    }

  private:
    std::nullopt_t refuse(const char* code, std::string message, std::string path,
                          std::string hint) {
        errors_.push_back({code, std::move(message), std::move(path), std::move(hint)});
        return std::nullopt;
    }
    const SourceMeaning* find(std::string_view key) const {
        for (const SourceMeaning& s : meaning_.sources)
            if (s.key == key) return &s;
        return nullptr;
    }
    std::string sourceHint(std::string_view word) const {
        return "did you mean '" + closest(word, sources_) + "'? Sources: " + listed(sources_);
    }
    std::optional<size_t> destination(const std::string& key, const std::string& at) {
        size_t index = 0;
        while (index < table_.count() && meaning_.params[index].key != key) ++index;
        if (index == table_.count())
            return refuse("routes.destination", "this plugin has no parameter '" + key + "'", at,
                          "did you mean '" + closest(key, destinations_) +
                              "'? Routes move: " + listed(destinations_));
        if (meaning_.params[index].routable == Routable::No)
            return refuse("routes.destination", "routes do not move '" + key + "'", at,
                          "routes move: " + listed(destinations_));
        return index;
    }
    const SourceMeaning* readVia(const json::Value& via, const std::string& at) {
        if (!via.isString()) {
            refuse("routes.via", "\"via\" names a source", at,
                   "write \"via\": \"modwheel\", or leave it out");
            return nullptr;
        }
        const SourceMeaning* source = find(via.asString());
        if (!source)
            refuse("routes.via", "this plugin has no source '" + via.asString() + "'", at,
                   sourceHint(via.asString()));
        return source;
    }
    // The amount in the parameter's unit, within its reach. `at` is the
    // route's place, and `within` whether its amount is a member there.
    bool readAmount(const json::Value* amount, size_t index, const std::string& at, bool within,
                    Route& route) {
        const ParamDef& p = table_.at(index);
        const char* unit = routeAmountUnit(p);
        const double reach = routeReach(p, meaning_.params[index]);
        const std::string example =
            "e.g. {\"amount\": \"" + amountText(std::min(1.0, reach), unit) + "\"}";
        if (!amount) {
            refuse("routes.amount", "the route has no amount", at, example);
            return false;
        }
        const std::string path = within ? json::pointerJoin(at, "amount") : at;
        Written written;
        bool valid = false;
        if (amount->isNumber()) {
            route.amount = amount->asDouble();
            valid = std::isfinite(route.amount);
        } else if (amount->isString()) {
            valid = readWritten(amount->asString(), written) &&
                    inUnit(written, unit, true, route.amount);
        }
        if (!valid) {
            refuse("routes.unit",
                   amount->isString() ? "'" + amount->asString() + "' is not an amount '" +
                                            route.destination + "' takes"
                                      : "the amount must be a number or text with a unit",
                   path,
                   "the amount for " + route.destination + " is in " +
                       (unit ? std::string(unit) : std::string("plain numbers")) +
                       (routeInOctaves(p) ? " (octaves)" : "") + ", " + example);
            return false;
        }
        if (std::fabs(route.amount) > reach * (1.0 + 1e-9)) {
            refuse("routes.amount",
                   "an amount of " + amountText(route.amount, unit) + " is more than '" +
                       route.destination + "' can move",
                   path, "use at most " + amountText(reach, unit) + " either way");
            return false;
        }
        return true;
    }

    const ParamTable& table_;
    const Meaning& meaning_;
    const std::string& example_;
    std::vector<Error>& errors_;
    std::vector<std::string> sources_, destinations_;
};

}  // namespace

bool PatchCodec::routeText(const json::Value& routes, const std::string& path, std::string& text,
                           std::vector<Error>& errors) const {
    const size_t before = errors.size();
    if (meaning_.routes < 0) {
        errors.push_back({"routes.none", "this plugin has no modulation routes", path,
                          "remove the routes member"});
        return false;
    }
    const std::string example = exampleRoute();
    if (!routes.isObject()) {
        errors.push_back({"routes.type",
                          "\"routes\" must be an object of routes by \"source>parameter\"", path,
                          "write \"routes\": {\"" + example + "\": {\"amount\": 1}}"});
        return false;
    }
    RouteReader reader(definition_.params(), meaning_, example, errors);
    std::vector<Route> read;
    for (const json::Member& m : routes.asObject())
        if (auto route = reader.read(m, json::pointerJoin(path, m.key)))
            read.push_back(std::move(*route));
    if (read.size() > kMaxRoutes)
        errors.push_back({"routes.count",
                          "a patch has at most " + std::to_string(kMaxRoutes) + " routes", path,
                          "remove some, or route one source to several in turn"});
    if (errors.size() != before) return false;
    std::sort(read.begin(), read.end(), [](const Route& a, const Route& b) {
        return a.source != b.source ? a.source < b.source : a.destination < b.destination;
    });
    text.clear();
    for (const Route& r : read) {
        text += r.source + ">" + r.destination + " " + json::formatDouble(r.amount);
        if (!r.via.empty()) text += " " + r.via;
        text += "\n";
    }
    return true;
}

std::string PatchCodec::exampleRoute() const {
    const std::string from = meaning_.sources.empty() ? "lfo1" : meaning_.sources.front().key;
    for (const ParamMeaning& p : meaning_.params)
        if (p.routable != Routable::No) return from + ">" + p.key;
    return from + ">cutoff";
}

json::Value PatchCodec::routesJson(const std::string& text) const {
    json::Value out = json::Value::object();
    forEachRoute(text, [&](const RouteLine& r) {
        auto route = json::Value::object({{"amount", r.amount}});
        if (!r.via.empty()) route["via"] = std::string(r.via);
        out[std::string(r.source) + ">" + std::string(r.destination)] = std::move(route);
    });
    return out;
}

const std::string& PatchCodec::routesOf(const state::Snapshot& s) const {
    static const std::string none;
    if (meaning_.routes < 0) return none;
    const size_t i = static_cast<size_t>(meaning_.routes);
    return s.hasProperty[i] ? s.property[i] : none;
}

}  // namespace supple::suite
