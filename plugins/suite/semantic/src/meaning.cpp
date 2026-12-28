// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
//
// What a plug-in means: its own word for it, or one derived from its names;
// what is wrong with it; and which parameters apply.
#include <algorithm>
#include <cmath>
#include <set>

#include "supple/base/ascii.h"
#include "supple/suite/semantics.h"

namespace supple::suite {

using ascii::labelKey;

namespace {

bool keyValid(std::string_view key) {
    bool start = true;
    for (char c : key) {
        if (start) {
            if (c < 'a' || c > 'z') return false;
            start = false;
        } else if (c == '.') {
            start = true;
        } else if (!((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_')) {
            return false;
        }
    }
    return !key.empty() && !start;
}

// "name", "name_2", ... whichever is not taken yet.
std::string unique(std::string key, std::set<std::string>& taken) {
    if (key.empty()) key = "value";
    std::string candidate = key;
    for (int n = 2; !taken.insert(candidate).second; ++n) candidate = key + "_" + std::to_string(n);
    return candidate;
}

Meaning derive(const Definition& d) {
    Meaning m;
    std::string slug = labelKey(d.info().name);
    std::replace(slug.begin(), slug.end(), '_', '-');
    m.patchType = "supple." + (slug.empty() ? std::string("plugin") : slug) + "-patch/1.0";
    m.docs = d.info().description;
    std::set<std::string> keys;
    for (size_t i = 0; i < d.params().count(); ++i) {
        const ParamDef& p = d.params().at(i);
        ParamMeaning pm;
        std::string key = labelKey(p.name);
        if (p.group && *p.group) {
            std::string group;
            for (const char* g = p.group; *g; ++g) group += *g == '/' ? '.' : *g;
            std::string path;
            size_t start = 0;
            while (start <= group.size()) {
                const size_t dot = std::min(group.find('.', start), group.size());
                const std::string part = labelKey(group.substr(start, dot - start));
                if (!part.empty()) path += part + ".";
                start = dot + 1;
            }
            key = path + key;
        }
        pm.key = unique(key, keys);
        if (p.kind == ParamKind::Choice || p.kind == ParamKind::Toggle) {
            std::set<std::string> choices;
            for (int k = 0; k < p.labelCount && p.kind == ParamKind::Choice; ++k)
                pm.choiceKeys.push_back(unique(labelKey(p.labels[k]), choices));
        }
        if (p.is(pflag::kBypass)) pm.tags.push_back("role:enable");
        m.params.push_back(std::move(pm));
    }
    std::set<std::string> propertyKeys;
    for (size_t i = 0; i < d.properties().count(); ++i)
        m.properties.push_back({unique(labelKey(d.properties().at(i).name), propertyKeys)});
    return m;
}

}  // namespace

Meaning meaningOf(const Definition& definition) {
    if (const auto* own = dynamic_cast<const SemanticDefinition*>(&definition))
        return own->meaning();
    return derive(definition);
}

std::string meaningProblems(const Definition& d, const Meaning& m) {
    std::string out;
    auto add = [&](const std::string& what) {
        if (!out.empty()) out += "; ";
        out += what;
    };
    if (m.params.size() != d.params().count()) add("the meaning does not cover every parameter");
    if (m.properties.size() != d.properties().count())
        add("the meaning does not cover every property");
    if (!out.empty()) return out;
    std::set<std::string> keys;
    for (size_t i = 0; i < m.params.size(); ++i) {
        const ParamDef& p = d.params().at(i);
        const ParamMeaning& pm = m.params[i];
        if (!keyValid(pm.key) || !keys.insert(pm.key).second)
            add("parameter '" + std::string(p.name) + "' has a malformed or repeated key '" +
                pm.key + "'");
        if (p.kind == ParamKind::Choice &&
            pm.choiceKeys.size() != static_cast<size_t>(p.labelCount))
            add("parameter '" + std::string(p.name) + "' needs a key for each choice");
        std::set<std::string> choices;
        for (const std::string& c : pm.choiceKeys)
            if (!keyValid(c) || c.find('.') != std::string::npos || !choices.insert(c).second)
                add("parameter '" + std::string(p.name) +
                    "' has a malformed or repeated choice key '" + c + "'");
        // A semantic host keeps a continuous value as its 0..1 position.
        if (p.kind == ParamKind::Continuous && !p.hostTapered())
            add("parameter '" + std::string(p.name) +
                "' reaches hosts as a plain value: mark it normalizedHostValue()");
        // Each condition names a parameter above it, so whether anything
        // applies is one pass down the table: a toggle's or a choice's
        // values, or a range of a number's.
        for (const ActiveCondition& c : pm.activeWhen) {
            const ParamDef* on = c.param < i ? &d.params().at(c.param) : nullptr;
            const bool numeric =
                on && (on->kind == ParamKind::Continuous || on->kind == ParamKind::Integer);
            const int count = !on || on->isOutput()           ? 0
                              : on->kind == ParamKind::Toggle ? 2
                              : on->kind == ParamKind::Choice ? on->labelCount
                                                              : 0;
            const bool bounded = std::isfinite(c.above) || std::isfinite(c.below);
            bool valid = c.values.empty()
                             ? numeric && !on->isOutput() && bounded && !std::isnan(c.above) &&
                                   !std::isnan(c.below) && c.above < c.below
                             : count > 0 && !bounded;
            for (int v : c.values) valid = valid && v >= 0 && v < count;
            if (!valid)
                add("parameter '" + std::string(p.name) +
                    "' applies on a condition that names neither values of a toggle or a "
                    "choice nor a range of a number above it");
        }
    }
    for (const auto& key : m.retiredKeys)
        if (!keyValid(key) || key.find('.') != std::string::npos || !keys.insert(key).second)
            add("retired parameter key '" + key + "' is malformed, repeated or still in use");
    std::set<std::string> propertyKeys;
    for (const PropertyMeaning& pm : m.properties)
        if (!keyValid(pm.key) || pm.key.find('.') != std::string::npos ||
            !propertyKeys.insert(pm.key).second)
            add("property key '" + pm.key + "' is malformed or repeated");
    // Routes: a text property of their own, sources with keys of their own,
    // and only numbers to move.
    if (m.routes >= 0 && (static_cast<size_t>(m.routes) >= d.properties().count() ||
                          d.properties().at(static_cast<size_t>(m.routes)).isFile()))
        add("the routes are kept in a property that is not a text property of the plugin");
    std::set<std::string> sourceKeys;
    for (const SourceMeaning& s : m.sources)
        if (!keyValid(s.key) || s.key.find('.') != std::string::npos ||
            !sourceKeys.insert(s.key).second)
            add("source key '" + s.key + "' is malformed or repeated");
    for (size_t i = 0; i < m.params.size(); ++i) {
        const ParamDef& p = d.params().at(i);
        if (m.params[i].routable != Routable::No &&
            (p.kind != ParamKind::Continuous || p.isOutput()))
            add("parameter '" + std::string(p.name) +
                "' is moved by routes, which move only numbers the plugin reads");
    }
    const auto slash = m.patchType.rfind('/');
    if (m.patchType.rfind("supple.", 0) != 0 || slash == std::string::npos ||
        m.patchType.compare(slash - 6, 6, "-patch") != 0)
        add("the patch type must read supple.<plugin>-patch/<major>.<minor>");
    return out;
}

bool SemanticDefinition::applies(size_t index, const std::function<double(size_t)>& host) const {
    return index >= meaning_.params.size() || meaning_.params[index].activeWhen.empty() ||
           activity(*this, meaning_, host)[index];
}

std::vector<bool> activity(const Definition& d, const Meaning& m,
                           const std::function<double(size_t)>& host) {
    std::vector<bool> applies(m.params.size(), true);
    for (size_t i = 0; i < m.params.size(); ++i)
        for (const ActiveCondition& c : m.params[i].activeWhen) {
            if (c.param >= i) continue;  // meaningProblems() refuses it
            const ParamDef& on = d.params().at(c.param);
            const double value = toPlain(on, sanitizeHost(on, host(c.param)));
            const bool holds = c.values.empty() ? value > c.above && value < c.below
                                                : std::find(c.values.begin(), c.values.end(),
                                                            static_cast<int>(std::lround(value))) !=
                                                      c.values.end();
            if (!applies[c.param] || !holds) applies[i] = false;
        }
    return applies;
}

}  // namespace supple::suite
