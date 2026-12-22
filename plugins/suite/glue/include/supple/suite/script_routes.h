// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
//
// The patch's routes as the audio thread reads them (script_processor.h): a
// fixed table, filled from the routes property without allocating.
#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <string_view>
#include <utility>
#include <vector>

#include "supple/suite/semantics.h"

namespace supple::suite {

class RouteTable {
  public:
    // The plain value moved by the routes to parameter `slot`, for voice v:
    // source(k, v) is what the meaning's source k has for it.
    template <class SourceValue>
    double routed(int slot, int v, double value, SourceValue&& source) const {
        if (slot < 0 || static_cast<size_t>(slot) >= count_.size()) return value;
        const int n = count_[static_cast<size_t>(slot)];
        if (n == 0) return value;
        double sum = 0.0;
        for (int k = first_[static_cast<size_t>(slot)], end = k + n; k < end; ++k) {
            const Route& r = table_[static_cast<size_t>(k)];
            double x = source(r.source, v);
            if (r.via >= 0) x *= source(r.via, v);
            sum += r.amount * x;
        }
        const Reach& reach = reach_[static_cast<size_t>(slot)];
        const double moved = reach.octaves ? value * std::exp2(sum) : value + sum * reach.scale;
        return std::isfinite(moved) ? std::clamp(moved, reach.low, reach.high) : value;
    }

    // Main thread, once: each parameter's reach, room for its routes.
    void setUp(const ParamTable& table, const Meaning& meaning) {
        count_.assign(table.count(), 0);
        first_.assign(table.count(), 0);
        reach_.assign(table.count(), Reach{});
        for (size_t i = 0; i < table.count(); ++i) {
            const ParamDef& p = table.at(i);
            const ParamMeaning& pm = meaning.params[i];
            Reach& r = reach_[i];
            r.octaves = routeInOctaves(p);
            r.scale = routeScale(p);
            r.low = p.min;
            r.high = p.max;
            if (pm.routeMin < pm.routeMax) {
                r.low = pm.routeMin * r.scale;
                r.high = pm.routeMax * r.scale;
            }
        }
    }

    // Audio thread: the property's routes, in place of the table's.
    // A route naming what the plugin lacks is left out (the codec wrote
    // the text, so there are none).
    void load(std::string_view text, const Meaning& meaning) {
        std::fill(count_.begin(), count_.end(), 0);
        size_t used = 0;
        auto source = [&](std::string_view key) {
            for (size_t s = 0; s < meaning.sources.size(); ++s)
                if (meaning.sources[s].key == key) return static_cast<int>(s);
            return -1;
        };
        forEachRoute(text, [&](const RouteLine& line) {
            if (used == table_.size()) return;
            int dest = -1;
            for (size_t i = 0; i < meaning.params.size(); ++i)
                if (meaning.params[i].routable != Routable::No &&
                    meaning.params[i].key == line.destination)
                    dest = static_cast<int>(i);
            const int from = source(line.source);
            const int via = line.via.empty() ? -1 : source(line.via);
            if (dest < 0 || from < 0 || (!line.via.empty() && via < 0)) return;
            table_[used++] = Route{from, via, dest, line.amount};
        });
        // By destination, in the order they came (a stable insertion
        // sort: at most kMaxRoutes).
        for (size_t i = 1; i < used; ++i)
            for (size_t j = i; j > 0 && table_[j - 1].dest > table_[j].dest; --j)
                std::swap(table_[j - 1], table_[j]);
        for (size_t k = 0; k < used; ++k) {
            const auto d = static_cast<size_t>(table_[k].dest);
            if (count_[d]++ == 0) first_[d] = static_cast<int>(k);
        }
    }

  private:
    struct Route {
        int source = 0, via = -1, dest = 0;
        double amount = 0.0;
    };
    // How the routes move a parameter's plain value, and how far.
    struct Reach {
        bool octaves = false;
        double scale = 1.0, low = 0.0, high = 1.0;
    };
    std::array<Route, kMaxRoutes> table_{};
    std::vector<int> count_, first_;  // by parameter table index
    std::vector<Reach> reach_;
};

}  // namespace supple::suite
