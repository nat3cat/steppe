// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
#include "Catalog.h"

#include <memory>
#include <string>
#include <utility>

#include "core/Assets.h"
#include "core/Catalog.h"
#include "core/Param.h"
#include "core/Property.h"
#include "plugin/Layer.h"
#include "ProductInfo.h"

namespace product {

namespace info {
const char* const kName = "Framework Tests";
const char* const kVendor = "Supple Audio";
}  // namespace info

namespace {

constexpr const char* kSlopes[] = {"12 dB/oct", "24 dB/oct"};
constexpr const char* kLookaheads[] = {"Off", "2 ms", "10 ms"};
constexpr const char* kModes[] = {"Poly", "Mono", "Legato"};

supple::PluginInfo identity(std::string id, std::string name) {
    supple::PluginInfo p;
    p.id = std::move(id);
    p.name = std::move(name);
    p.vendor = "Supple Audio";
    p.url = "https://example.com";
    p.version = "1.2.3";
    p.description = "What the framework's tests run against.";
    p.presets = true;
    return p;
}

supple::DefinitionPtr effect() {
    using namespace supple;
    PluginInfo p = identity("com.example.framework-effect", "Framework Effect");
    p.features = {"audio-effect", "utility"};
    p.stateTag = "FwEf";
    p.channels = {2, 1};
    p.sidechain = true;
    p.auxOutputs = {"Removed"};

    ParamTable::Builder b;
    b.add(decibels(kInput, "Input Gain", -24.0, 24.0, 0.0).modulatable()
              .help("Gain before the filter."))
        .add(frequency(kCut, "Low Cut", 20.0, 2000.0, 80.0).in("Filter").modulatable())
        .add(toggle(kCutOn, "Low Cut Enabled", false).in("Filter"))
        .add(choice(kSlope, "Slope", kSlopes, 0).in("Filter"))
        .add(integer(kPasses, "Passes", 0, 4, 0).in("Filter").offAtMinimum())
        .add(decibels(kThreshold, "Threshold", -60.0, 0.0, -24.0).in("Ducking").modulatable())
        .add(milliseconds(kRelease, "Release", 1.0, 2000.0, 120.0).in("Ducking").modulatable())
        .add(decibels(kReduction, "Reduction", -60.0, 0.0, 0.0).in("Ducking").output())
        .add(choice(kLookahead, "Lookahead", kLookaheads, 0).restartOnChange())
        .add(continuous(kTilt, "Tilt", -1.0, 1.0, 0.0).smoothed(20.0).modulatable())
        .add(percent(kMix, "Mix", 100.0).modulatable())
        .add(decibels(kOutput, "Output Gain", -60.0, 24.0, 0.0).offAtMinimum()
                 .modulatable())
        .add(decibels(kOldGain, "Old Gain", -24.0, 24.0, 0.0).retired())
        .add(toggle(kBypass, "Bypass", false).bypass());

    PropertyList::Builder texts;
    texts.add(property(kLabel, "Label").perProject().maxBytes(64))
        .add(property(kNotes, "Notes", "none").help("Anything worth keeping."))
        .add(property(kSample, "Sample").audioFile());

    std::vector<FactoryPreset> presets;
    presets.push_back({"Warm", "Tone", {{kInput, 3.0}, {kCutOn, 1.0}, {kCut, 120.0}}, {{kNotes, "warm"}}});
    presets.push_back({"Duck", "Dynamics", {{kThreshold, -40.0}, {kRelease, 300.0}}, {}});
    return std::make_shared<Definition>(std::move(p), b.build(), texts.build(), std::move(presets));
}

supple::DefinitionPtr instrument() {
    using namespace supple;
    PluginInfo p = identity("com.example.framework-instrument", "Framework Instrument");
    p.features = {"instrument", "synthesizer"};
    p.stateTag = "FwIn";
    p.kind = PluginKind::Instrument;
    p.channels = {2, 1};
    p.noteInput = true;
    p.noteExpressions = 1u << 0 | 1u << 2;  // volume, tuning
    p.voices = 8;
    p.overlappingNotes = true;

    ParamTable::Builder b;
    b.add(decibels(kLevel, "Level", -60.0, 6.0, -6.0).polyModulatable())
        .add(milliseconds(kAttack, "Attack", 0.1, 2000.0, 5.0).in("Envelope").modulatable())
        .add(milliseconds(kDecay, "Release", 1.0, 5000.0, 80.0).in("Envelope").modulatable())
        .add(choice(kMode, "Mode", kModes, 0).in("Voices"))
        .add(milliseconds(kGlide, "Glide", 0.0, 1000.0, 0.0).in("Voices").offAtMinimum());

    std::vector<FactoryPreset> presets;
    presets.push_back({"Slow", "Pads", {{kAttack, 400.0}, {kDecay, 900.0}}, {}});
    return std::make_shared<Definition>(std::move(p), b.build(), PropertyList{}, std::move(presets));
}

class TestCatalog final : public supple::Catalog {
  public:
    std::vector<supple::DefinitionPtr> list() override {
        auto all = plugins();
        all.push_back(noteEffect());
        return all;
    }
};

}  // namespace

const std::vector<supple::DefinitionPtr>& plugins() {
    static const std::vector<supple::DefinitionPtr> all = {effect(), instrument()};
    return all;
}

const supple::DefinitionPtr& noteEffect() {
    static const supple::DefinitionPtr octave = [] {
        supple::PluginInfo p = identity("com.example.framework-note-effect", "Framework Note Effect");
        p.features = {"note-effect"};
        p.stateTag = "FwNe";
        p.kind = supple::PluginKind::NoteEffect;
        p.channels = {};
        p.presets = false;
        return std::make_shared<supple::Definition>(std::move(p), supple::ParamTable{}, supple::PropertyList{},
                                                    std::vector<supple::FactoryPreset>{});
    }();
    return octave;
}

supple::DefinitionPtr& current() {
    static supple::DefinitionPtr plugin = plugins().front();
    return plugin;
}

std::unique_ptr<supple::Catalog> makeCatalog() { return std::make_unique<TestCatalog>(); }

}  // namespace product

extern "C" {
static const unsigned char kNote[] = {'h', 'e', 'l', 'l', 'o', 0};
const supple_asset supple_assets[] = {{"hello.txt", kNote, 5}};
const size_t supple_asset_count = 1;
}

std::unique_ptr<supple::plugin::Layer> product::makeLayer(supple::plugin::Instance&) { return nullptr; }
