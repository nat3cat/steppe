// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
//
// drumlin-fit: fits Drumlin's kit to recordings of a drum kit.
//
// It renders with Drumlin's own engine (the script, compiled here as C++, as
// the stock plugin compiles it), so what it fits is exactly what the plugin
// plays. A spec file names the kit's fields to set, the free ones with their
// ranges, and the targets: an articulation's dynamic layer with the set of
// recordings of it (its round-robin hits, 48 kHz stereo). A render is scored
// against the whole set, part by part: the hit's and the body's level over
// time and frequency, the level's envelope, the waveform at the hit, the fine
// spectrum, the crest factor, the stereo image, and the narrow tones it rings
// with that none of the recordings does. See plugins/legacy/drumlin/fit/README.md.
//
//   drumlin-fit seed <spec> [--rounds N] [--moderounds N] [--parts 012] [--taus 0|1]
//                           [--modes 0|1] [--blooms 0|1] [--threads T]
//   drumlin-fit fit <spec> [--evals N] [--seed S] [--sigma X] [--threads T]
//   drumlin-fit score <spec> [--sympathetic X]
//                                      the kit as the spec leaves it, scored
//   drumlin-fit render <spec> <dir>    its renders, as WAVs
//   drumlin-fit listen <spec> <dir>    a recording, then the render, twice over, as WAVs
//   drumlin-fit floor <spec>           each recording scored against the next
//   drumlin-fit judge <spec> <dir>     other renders (r<recipe>_l<layer>.wav) scored as its own
//   drumlin-fit sheet-check [<spec>]   the cymbals' sheets checked: one partial's null
//                                      against its sine, every cymbal's passivity and rest
//   drumlin-fit cuts [<spec>] [--seconds S]
//                                      a tick cut in two plays the same, checked
//   drumlin-fit emit [<spec>]          the kit as the script's code, kit_data.h
//   drumlin-fit bench <spec> [--rate Hz] [--block frames] [--seconds S]
//                                      what the engine costs, a block at a time
//   drumlin-fit fit-cymbals <oh dir> [--renders DIR] [--verbose 1]
//                                      every cymbal's sheet, noise and modes fitted to
//                                      the overhead recordings; prints kit_data.h
//
// The recordings never leave the machine they are on: nothing here copies
// them anywhere but into memory, and the kit's numbers are all that is kept.

#define DR_WAV_IMPLEMENTATION
#include "cymbal_fit.h"

int main(int argc, char** argv) {
    // The verbs that need no spec: the compiled-in kit, every articulation.
    const std::string first = argc > 1 ? argv[1] : "";
    const bool bare = argc < 3 || std::strncmp(argv[2], "--", 2) == 0;
    if (first == "fit-cymbals") {
        if (argc < 3) {
            std::fprintf(stderr,
                         "usage: drumlin-fit fit-cymbals <oh dir> [--renders DIR] [--verbose 1]\n");
            return 2;
        }
        std::string renders;
        bool verbose = false;
        for (int i = 3; i + 1 < argc; ++i) {
            if (std::strcmp(argv[i], "--renders") == 0) renders = argv[i + 1];
            if (std::strcmp(argv[i], "--verbose") == 0) verbose = std::atoi(argv[i + 1]) != 0;
        }
        return fitCymbals(argv[2], renders, verbose);
    }
    if ((first == "sheet-check" || first == "cuts" || first == "emit") && bare) {
        Spec spec;
        E::fittedKit(spec.kit);
        if (first == "emit") {
            emit(spec.kit);
            return 0;
        }
        E::deriveToms(spec.kit);
        for (int o = 0; o < E::kObjects; ++o) spec.objects.push_back(o);
        for (int i = 0; i < E::kRecipes; ++i)
            if (spec.kit.recipe[i].layers > 0) spec.recipes.push_back(i);
        double seconds = 6.0;
        for (int i = 2; i + 1 < argc; ++i)
            if (std::strcmp(argv[i], "--seconds") == 0) seconds = std::atof(argv[i + 1]);
        return first == "cuts" ? cuts(spec, seconds) : sheetCheck(spec.kit);
    }
    if (argc < 3) {
        std::fprintf(
            stderr,
            "usage: drumlin-fit "
            "seed|fit|score|render|listen|floor|judge|sheet-check|cuts|emit|bench|fit-cymbals "
            "<spec> [...]\n"
            "  seed <spec> [--rounds N] [--parts 012] [--taus 0|1] [--modes 0|1] "
            "[--blooms 0|1] [--threads T]\n"
            "  fit <spec> [--evals N] [--seed S] [--sigma X] [--threads T]\n"
            "  score <spec>\n  render <spec> <dir>\n  listen <spec> <dir>\n  floor <spec>\n"
            "  judge <spec> <dir>\n  sheet-check [<spec>]\n  cuts [<spec>] [--seconds S]\n"
            "  emit [<spec>]\n  bench <spec> [--rate Hz] [--block frames] [--seconds S]\n"
            "  fit-cymbals <oh dir> [--renders DIR] [--verbose 1]\n");
        return 2;
    }
    const std::string verb = argv[1];
    Spec spec = readSpec(
        argv[2], verb != "emit" && verb != "bench" && verb != "sheet-check" && verb != "cuts");
    if (verb == "emit") {
        emit(spec.kit);
        return 0;
    }
    std::map<std::string, std::string> options;
    for (int i = 3; i + 1 < argc; ++i)
        if (std::strncmp(argv[i], "--", 2) == 0) options[argv[i] + 2] = argv[i + 1];
    const auto option = [&](const char* name, double fallback) {
        const auto it = options.find(name);
        return it == options.end() ? fallback : std::atof(it->second.c_str());
    };
    gSympathetic = option("sympathetic", 0.0);
    if (verb == "bench") {
        bench(spec.kit, option("rate", 96000.0), static_cast<int>(option("block", 128.0)),
              option("seconds", 6.0));
        return 0;
    }
    Problem p;
    p.spec = &spec;
    for (const auto& t : spec.targets) p.sets.push_back(measure(spec, t));
    const int threads =
        static_cast<int>(option("threads", std::max(1u, std::thread::hardware_concurrency())));
    Context c;
    std::vector<double> init(spec.free.size());
    for (size_t i = 0; i < spec.free.size(); ++i)
        init[i] = spec.free[i].unit(getField(spec.kit, spec.free[i].name));
    if (verb == "score") {
        report(p, spec.kit, c);
        return 0;
    }
    if (verb == "render" || verb == "listen") {
        const std::string dir = argc > 3 ? argv[3] : ".";
        for (size_t i = 0; i < spec.targets.size(); ++i) {
            const Target& t = spec.targets[i];
            Sound y = render(c, spec.kit, t.recipe, t.layer, t.open, p.sets[i].length);
            const std::string name =
                dir + "/r" + std::to_string(t.recipe) + "_l" + std::to_string(t.layer);
            if (verb == "render") {
                writeWav(name + ".wav", y);
                continue;
            }
            // A recording, the render, another recording, the render: each
            // from 20 ms before its hit, 3 s at most, a gap between.
            Sound out;
            const auto append = [&](const Sound& x, int hit) {
                const int from = std::max(0, hit - 960);
                const int n = std::min(x.size() - from, 144000);
                for (int k = 0; k < n; ++k) {
                    out.l.push_back(x.l[from + k]);
                    out.r.push_back(x.r[from + k]);
                }
                out.l.insert(out.l.end(), 14400, 0.0);
                out.r.insert(out.r.end(), 14400, 0.0);
            };
            const int hit = hitAt(monoOf(y));
            append(t.hits[0], p.sets[i].refs[0].at);
            append(y, hit);
            append(t.hits.back(), p.sets[i].refs.back().at);
            append(y, hit);
            writeWav(name + "_listen.wav", out);
        }
        if (verb == "render") report(p, spec.kit, c);
        return 0;
    }
    if (verb == "sheet-check") return sheetCheck(spec.kit);
    if (verb == "cuts") return cuts(spec, option("seconds", 6.0));
    if (verb == "floor") {
        // Each recording scored as if it were a render of the next one: how
        // far two real takes lie apart, the least a fit can expect.
        for (size_t i = 0; i < spec.targets.size(); ++i) {
            const Target& t = spec.targets[i];
            Score mean;
            const size_t n = t.hits.size();
            for (size_t h = 0; h < n && n > 1; ++h) {
                const Rendered m = measureRender(p.sets[i], t.hits[h]);
                mean.add(scoreAgainst(p.sets[i], p.sets[i].refs[(h + 1) % n], m), 1.0 / n);
            }
            std::printf(
                "FLOOR r%d l%d hits %zu total %.3f hit %.2f body %.2f level %.2f wave %.2f "
                "fine %.2f crest %.2f stereo %.2f texture %.2f tail %.2f attack %.2f wash %.2f "
                "flutter %.2f\n",
                t.recipe, t.layer, n, mean.total - mean.ring, mean.hit, mean.body, mean.level,
                mean.wave, mean.fine, mean.crest, mean.stereo, mean.texture, mean.tail, mean.attack,
                mean.wash, mean.flutter);
        }
        return 0;
    }
    if (verb == "judge") {
        // Renders made elsewhere (an earlier engine's, `render`'s files) scored
        // as this one's would be.
        const std::string dir = argc > 3 ? argv[3] : ".";
        for (size_t i = 0; i < spec.targets.size(); ++i) {
            const Target& t = spec.targets[i];
            const Sound y = readWav(dir + "/r" + std::to_string(t.recipe) + "_l" +
                                    std::to_string(t.layer) + ".wav");
            const Rendered m = measureRender(p.sets[i], y);
            Score s;
            for (const Reference& ref : p.sets[i].refs)
                s.add(scoreAgainst(p.sets[i], ref, m), 1.0 / p.sets[i].refs.size());
            std::printf(
                "ROW r%d l%d hits %zu total %.3f hit %.2f body %.2f level %.2f wave %.2f fine "
                "%.2f crest %.2f stereo %.2f ring %.2f texture %.2f tail %.2f ringbin %.2f attack "
                "%.2f wash %.2f flutter %.2f\n",
                t.recipe, t.layer, t.hits.size(), s.total, s.hit, s.body, s.level, s.wave, s.fine,
                s.crest, s.stereo, s.ring, s.texture, s.tail, s.ringBin, s.attack, s.wash,
                s.flutter);
        }
        return 0;
    }
    if (verb == "seed") {
        SeedOptions opt;
        opt.rounds = static_cast<int>(option("rounds", 4));
        opt.modeRounds = static_cast<int>(option("moderounds", 3));
        opt.threads = threads;
        opt.taus = option("taus", 1) != 0.0;
        opt.modes = option("modes", 1) != 0.0;
        opt.blooms = option("blooms", 1) != 0.0;
        opt.verbose = option("verbose", 0) != 0.0;
        opt.step = option("step", 0.6);
        if (options.count("parts")) opt.parts = options["parts"];
        report(p, spec.kit, c);
        seed(spec, p, opt);
        writeBest(spec.path + ".best", spec, spec.kit);
        report(p, spec.kit, c);
        return 0;
    }
    if (verb == "fit") {
        const int evals = static_cast<int>(option("evals", 4000));
        const unsigned seedOf = static_cast<unsigned>(option("seed", 1));
        const double sigma = option("sigma", 0.15);
        if (spec.free.empty()) {
            std::fprintf(stderr, "nothing is free\n");
            return 2;
        }
        std::fprintf(stderr, "fitting %zu parameters to %zu targets, %d threads\n",
                     spec.free.size(), spec.targets.size(), threads);
        report(p, spec.kit, c);
        const double before = evaluate(p, spec.kit, c).cost;
        const Fitted f = cmaes(p, init, sigma, evals, seedOf, threads);
        E::Kit best = f.score < before ? kitAt(spec, f.u) : spec.kit;
        writeBest(spec.path + ".best", spec, best);
        report(p, best, c);
        return 0;
    }
    std::fprintf(stderr, "unknown verb %s\n", verb.c_str());
    return 2;
}
