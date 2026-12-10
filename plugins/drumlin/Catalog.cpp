// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
//
// The plugin this product offers (core/Catalog.h): the script in
// product/script/, compiled as C++ (supple/script_native.h) and run by the
// suite's glue as the script player runs it.
//
// Below, each Param member's patch key. C++ cannot see a member's name,
// which a key is made from, so they are listed by member; a Param missing
// from the list takes the key withKey() gives, or else its name's in
// snake_case. List a Param you add, under the key its member's name gives
// (lowCut: low_cut), and keep a key once sessions use it.
#include <cstdio>
#include <memory>
#include <string>
#include <vector>

#include "core/Catalog.h"
#include "supple/script_native.h"
#include "supple/suite/script_definition.h"

namespace supple::script::user {
#include "script/drumlin.cpp"
}  // namespace supple::script::user

namespace {

using Script = supple::script::user::Drumlin;
using Code = supple::script::detail::NativeCode<Script>;

class OneScript final : public supple::Catalog {
  public:
    std::vector<supple::DefinitionPtr> list() override {
        if (!made_) {
            made_ = true;
            auto code = std::make_shared<const Code>(std::vector<Code::Key>{
                {&Script::kickTune, "kick_tune"},
                {&Script::kickDecay, "kick_decay"},
                {&Script::kickBeater, "kick_beater"},
                {&Script::kickLevel, "kick_level"},
                {&Script::kickPan, "kick_pan"},
                {&Script::kickOutput, "kick_output"},
                {&Script::snareTune, "snare_tune"},
                {&Script::snareDecay, "snare_decay"},
                {&Script::snareWires, "snare_wires"},
                {&Script::snareWireTension, "snare_wire_tension"},
                {&Script::snareLevel, "snare_level"},
                {&Script::snare2Tune, "snare2_tune"},
                {&Script::snare2Wires, "snare2_wires"},
                {&Script::snare2Level, "snare2_level"},
                {&Script::snarePan, "snare_pan"},
                {&Script::snareOutput, "snare_output"},
                {&Script::tomsTune, "toms_tune"},
                {&Script::tomsSpread, "toms_spread"},
                {&Script::tomsDecay, "toms_decay"},
                {&Script::tomsBend, "toms_bend"},
                {&Script::tomsLevel, "toms_level"},
                {&Script::tomsWidth, "toms_width"},
                {&Script::tomsOutput, "toms_output"},
                {&Script::hatTune, "hat_tune"},
                {&Script::hatDecay, "hat_decay"},
                {&Script::hatHalfOpen, "hat_half_open"},
                {&Script::hatTightness, "hat_tightness"},
                {&Script::hatLevel, "hat_level"},
                {&Script::hatPan, "hat_pan"},
                {&Script::hatOutput, "hat_output"},
                {&Script::rideTune, "ride_tune"},
                {&Script::rideDecay, "ride_decay"},
                {&Script::rideBell, "ride_bell"},
                {&Script::rideWash, "ride_wash"},
                {&Script::rideLevel, "ride_level"},
                {&Script::ridePan, "ride_pan"},
                {&Script::rideOutput, "ride_output"},
                {&Script::crashTune, "crash_tune"},
                {&Script::crashDecay, "crash_decay"},
                {&Script::crashBloom, "crash_bloom"},
                {&Script::crashLevel, "crash_level"},
                {&Script::chinaLevel, "china_level"},
                {&Script::crashWidth, "crash_width"},
                {&Script::crashOutput, "crash_output"},
                {&Script::percTune, "perc_tune"},
                {&Script::percDecay, "perc_decay"},
                {&Script::percLevel, "perc_level"},
                {&Script::percPan, "perc_pan"},
                {&Script::percOutput, "perc_output"},
                {&Script::humanize, "humanize"},
                {&Script::dynamics, "dynamics"},
                {&Script::stick, "stick"},
                {&Script::sympathetic, "sympathetic"},
                {&Script::width, "width"},
                {&Script::space, "space"},
                {&Script::spaceMix, "space_mix"},
                {&Script::spaceDecay, "space_decay"},
                {&Script::tone, "tone"},
                {&Script::punch, "punch"},
                {&Script::glue, "glue"},
                {&Script::output, "output"},
                {&Script::mapKick, "map_kick"},
                {&Script::mapKickRound, "map_kick_round"},
                {&Script::mapSnare, "map_snare"},
                {&Script::mapSnareGhost, "map_snare_ghost"},
                {&Script::mapSnareStick, "map_snare_stick"},
                {&Script::mapSnareOff, "map_snare_off"},
                {&Script::mapSnare2, "map_snare2"},
                {&Script::mapSnare2Ghost, "map_snare2_ghost"},
                {&Script::mapSnare2Off, "map_snare2_off"},
                {&Script::mapTomFloor, "map_tom_floor"},
                {&Script::mapTomLow, "map_tom_low"},
                {&Script::mapTomMid, "map_tom_mid"},
                {&Script::mapTomHigh, "map_tom_high"},
                {&Script::mapHatClosed, "map_hat_closed"},
                {&Script::mapHatHalf, "map_hat_half"},
                {&Script::mapHatOpen, "map_hat_open"},
                {&Script::mapHatChick, "map_hat_chick"},
                {&Script::mapHatSplash, "map_hat_splash"},
                {&Script::mapHatTip, "map_hat_tip"},
                {&Script::mapRide, "map_ride"},
                {&Script::mapRideBell, "map_ride_bell"},
                {&Script::mapRide2, "map_ride2"},
                {&Script::mapRide2Bell, "map_ride2_bell"},
                {&Script::mapRide2Edge, "map_ride2_edge"},
                {&Script::mapCrash1, "map_crash1"},
                {&Script::mapCrash2, "map_crash2"},
                {&Script::mapCrash3, "map_crash3"},
                {&Script::mapChina1, "map_china1"},
                {&Script::mapChina2, "map_china2"},
                {&Script::mapSplash, "map_splash"},
                {&Script::mapBell, "map_bell"},
                {&Script::mapCowbell, "map_cowbell"},
                {&Script::mapChokeRide, "map_choke_ride"},
                {&Script::mapChokeCrash, "map_choke_crash"},
                {&Script::mapChokeChina, "map_choke_china"},
            }, std::vector<Code::FileKey>{

            });
            std::string problems;
            definition_ = supple::suite::makeScriptDefinition(std::move(code), {}, {}, &problems);
            if (!definition_) std::fprintf(stderr, "Drumlin: %s\n", problems.c_str());
        }
        if (!definition_) return {};
        return {definition_};
    }

  private:
    bool made_ = false;
    supple::DefinitionPtr definition_;
};

}  // namespace

std::unique_ptr<supple::Catalog> product::makeCatalog() { return std::make_unique<OneScript>(); }
