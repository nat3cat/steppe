# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Supple Audio
# Spruce, measured through the built plugin (dsp.test, and analyze on what it
# saved): a harder strike is louder and brighter, an open lid and a harder
# hammer sound brighter, Stretch lifts the treble's tuning, Unison's beating
# grows with the setting, the dampers stop a released note sooner at Damper
# 40 % than at 200 % and the top register (from F6) has none, the concert
# hall rings longest and the close room is narrowest, Width 0 % is mono,
# Volume at its minimum is silent, and nothing is wrong with the sound or
# the silence after it.
# Required: SANDBOX (steppe-sandbox), PLUGIN (Spruce.clap), WORK.
foreach(var SANDBOX PLUGIN WORK)
    if(NOT DEFINED ${var} OR "${${var}}" STREQUAL "")
        message(FATAL_ERROR "response: -D${var}=... is required")
    endif()
endforeach()

file(REMOVE_RECURSE "${WORK}")
set(home "${WORK}/home")
file(MAKE_DIRECTORY "${home}")

# One sandbox command with its JSON `args`; its result in `out`.
function(run command args out)
    execute_process(
        COMMAND ${CMAKE_COMMAND} -E env "HOME=${home}" "USERPROFILE=${home}" "APPDATA=${home}/config"
                "LOCALAPPDATA=${home}/local" "XDG_DATA_HOME=${home}/data" "${SANDBOX}" exec
                "{\"command\":\"${command}\",\"args\":${args}}"
                --workdir "${WORK}/workdir"
        RESULT_VARIABLE result OUTPUT_VARIABLE json ERROR_VARIABLE err)
    if(NOT result EQUAL 0)
        message(FATAL_ERROR "${command} failed (${result}) for ${args}:\n${json}\n${err}")
    endif()
    set(${out} "${json}" PARENT_SCOPE)
endfunction()

# dsp.test of the plugin with `args` (members after "plugin"); its result in
# `out`. Anything it finds wrong fails the test unless a third argument says
# silence is expected (Volume at its minimum).
function(measure args out)
    run(dsp.test "{\"plugin\":\"${PLUGIN}\",${args}}" json)
    set(${out} "${json}" PARENT_SCOPE)
    if(ARGC GREATER 2)
        return()
    endif()
    string(JSON problems ERROR_VARIABLE none GET "${json}" problems)
    if(NOT none AND NOT problems STREQUAL "" AND NOT problems STREQUAL "[]")
        message(FATAL_ERROR "${args}: ${problems}")
    endif()
    string(JSON count LENGTH "${json}" signals)
    math(EXPR last "${count} - 1")
    foreach(i RANGE ${last})
        string(JSON problems ERROR_VARIABLE none GET "${json}" signals ${i} problems)
        if(NOT none AND NOT problems STREQUAL "" AND NOT problems STREQUAL "[]")
            message(FATAL_ERROR "${args}: ${problems}")
        endif()
    endforeach()
endfunction()

# A decimal as whole thousandths (CMake's math has no decimals): 0.028 is 28.
function(milli value out)
    if(value MATCHES "^(-?)([0-9]*)\\.?([0-9]*)$")
        set(sign "${CMAKE_MATCH_1}")
        set(whole "${CMAKE_MATCH_2}")
        set(fraction "${CMAKE_MATCH_3}000")
        if(whole STREQUAL "")
            set(whole 0)
        endif()
        string(SUBSTRING "${fraction}" 0 3 fraction)
        string(REGEX REPLACE "^0+([0-9])" "\\1" fraction "${fraction}")
        math(EXPR v "${sign}(${whole} * 1000 + ${fraction})")
        set(${out} ${v} PARENT_SCOPE)
    else()
        message(FATAL_ERROR "not a decimal: ${value}")
    endif()
endfunction()

# Nothing is wrong with the default signals (a note, then a chord; A4; silence).
measure("\"seconds\":4" json)
string(JSON chord GET "${json}" signals 0 peak_dbfs)
string(JSON a4 GET "${json}" signals 1 pitch_hz)
milli("${a4}" a4)
if(a4 LESS 437000 OR a4 GREATER 445000)
    message(FATAL_ERROR "A4 sounds at ${a4} mHz, want 440 Hz (437 to 445)")
endif()
message(STATUS "default signals: no problems (the chord peaks at ${chord} dBFS, A4 at ${a4} mHz)")

# One passage of `notes` (a JSON list) with the patch's `params`, saved and
# analysed: its dsp.test signal in `signal`, its analysis report in `report`.
function(analysed params notes seconds signal report)
    measure("\"seconds\":${seconds},\"signals\":[\"notes\"],\"save\":true,\"notes\":${notes},\"patch\":{\"params\":${params}}" json)
    string(JSON s GET "${json}" signals 0)
    string(JSON path GET "${json}" signals 0 path)
    file(TO_CMAKE_PATH "${path}" path)
    run(analyze "{\"source\":\"${path}\"}" a)
    string(JSON r GET "${a}" report)
    set(${signal} "${s}" PARENT_SCOPE)
    set(${report} "${r}" PARENT_SCOPE)
endfunction()

# A dry C4 at `velocity` with the patch's `params`: its centroid (Hz, whole)
# and its peak (dBFS, whole).
function(c4 velocity params centroid peak)
    set(notes "[{\"key\":60,\"velocity\":${velocity},\"start_s\":0,\"length_s\":1.5}]")
    analysed("${params}" "${notes}" 3 s r)
    string(JSON c GET "${r}" spectral centroid_hz)
    string(REGEX REPLACE "\\..*" "" c "${c}")
    string(JSON p GET "${s}" peak_dbfs)
    string(REGEX REPLACE "\\..*" "" p "${p}")
    set(${centroid} ${c} PARENT_SCOPE)
    set(${peak} ${p} PARENT_SCOPE)
endfunction()

# The strike: the hardest is 20 dB or more louder than the softest, and
# brighter by half or more (the felt's corner sweeps up with the strike).
c4(0.06 "{\"space\":\"dry\"}" soft_c soft_p)
c4(1.0 "{\"space\":\"dry\"}" hard_c hard_p)
math(EXPR span "${hard_p} - ${soft_p}")
math(EXPR brighter "${soft_c} * 3 / 2")
if(span LESS 20 OR hard_c LESS brighter)
    message(FATAL_ERROR "C4 softest/hardest: ${soft_p}/${hard_p} dBFS, centroid ${soft_c}/${hard_c} Hz "
                        "(want 20 dB or more apart and half again brighter)")
endif()
message(STATUS "C4 softest/hardest: ${soft_p}/${hard_p} dBFS (${span} dB), centroid ${soft_c}/${hard_c} Hz")

# The lid and the hammer: open and hard sound brighter than closed and soft,
# by a fifth or more.
c4(0.8 "{\"space\":\"dry\",\"lid\":0}" lid_0 p)
c4(0.8 "{\"space\":\"dry\",\"lid\":100}" lid_100 p)
c4(0.8 "{\"space\":\"dry\",\"hammer\":0}" hammer_0 p)
c4(0.8 "{\"space\":\"dry\",\"hammer\":100}" hammer_100 p)
math(EXPR lid_want "${lid_0} * 6 / 5")
math(EXPR hammer_want "${hammer_0} * 6 / 5")
if(lid_100 LESS lid_want OR hammer_100 LESS hammer_want)
    message(FATAL_ERROR "C4's centroid: Lid 0/100 % ${lid_0}/${lid_100} Hz, Hammer 0/100 % "
                        "${hammer_0}/${hammer_100} Hz (want a fifth more)")
endif()
message(STATUS "C4 centroid: Lid 0/100 % ${lid_0}/${lid_100} Hz, Hammer 0/100 % ${hammer_0}/${hammer_100} Hz")

# Stretch: C7 sounds 15 cents or more higher at 150 % than at 0 % (the
# Railsback stretch lifts the treble), its note read from the analysis.
function(c7_cents params out)
    set(notes "[{\"key\":96,\"velocity\":0.8,\"start_s\":0,\"length_s\":1.5}]")
    analysed("${params}" "${notes}" 2 s r)
    string(JSON note GET "${r}" harmonic note)
    if(NOT note MATCHES "^(C7|B6|C#7)([+-][0-9]+)c$")
        message(FATAL_ERROR "C7 heard as ${note}")
    endif()
    set(c "${CMAKE_MATCH_2}")
    if(CMAKE_MATCH_1 STREQUAL "B6")
        math(EXPR c "${c} - 100")
    elseif(CMAKE_MATCH_1 STREQUAL "C#7")
        math(EXPR c "${c} + 100")
    endif()
    set(${out} ${c} PARENT_SCOPE)
endfunction()
c7_cents("{\"space\":\"dry\",\"stretch\":0,\"character\":0}" flat)
c7_cents("{\"space\":\"dry\",\"stretch\":150,\"character\":0}" stretched)
math(EXPR lift "${stretched} - ${flat}")
if(lift LESS 15)
    message(FATAL_ERROR "C7 at Stretch 0/150 %: ${flat}/${stretched} cents (want 15 or more apart)")
endif()
message(STATUS "C7 at Stretch 0/150 %: ${flat}/${stretched} cents")

# Unison: the strings' beating (the spectrum's change over a held A3) grows
# from 0 % to 100 % and more again at 250 %.
set(a3 "[{\"key\":57,\"velocity\":0.8,\"start_s\":0,\"length_s\":3.5}]")
foreach(amount 0 100 250)
    analysed("{\"space\":\"dry\",\"unison\":${amount},\"sympathetic\":0,\"duplex\":0}" "${a3}" 4 s r)
    string(JSON f GET "${r}" spectral flux)
    milli("${f}" flux_${amount})
endforeach()
if(NOT flux_100 GREATER flux_0 OR NOT flux_250 GREATER flux_100)
    message(FATAL_ERROR "spectral flux (thousandths) at Unison 0/100/250 %: ${flux_0}/${flux_100}/${flux_250} "
                        "(want rising)")
endif()
message(STATUS "Unison 0/100/250 %: flux ${flux_0}/${flux_100}/${flux_250} thousandths")

# One dry note of `key` held 1 s with the patch's `params`: how long it
# sounds after its key (ms, whole).
function(after key params release)
    measure("\"seconds\":6,\"notes\":[{\"key\":${key},\"velocity\":0.8,\"start_s\":0,\"length_s\":1}],\"patch\":{\"params\":${params}}" json)
    string(JSON r GET "${json}" signals 0 release_ms)
    string(REGEX REPLACE "\\..*" "" r "${r}")
    set(${release} ${r} PARENT_SCOPE)
endfunction()

# The dampers: D3 rings on at least twice as long at Damper 200 % as at
# 40 %; from F6 up there are none, so F#6 (undamped) rings on at least
# twice as long as E6 (damped) at Damper 40 %.
after(50 "{\"space\":\"dry\",\"damper\":40}" quick)
after(50 "{\"space\":\"dry\",\"damper\":200}" slow)
after(88 "{\"space\":\"dry\",\"damper\":40}" damped)
after(90 "{\"space\":\"dry\",\"damper\":40}" undamped)
math(EXPR twice "${quick} * 2")
math(EXPR twice_damped "${damped} * 2")
if(slow LESS twice OR undamped LESS twice_damped)
    message(FATAL_ERROR "after the key: D3 ${quick} ms at Damper 40 %, ${slow} ms at 200 %; E6 ${damped} ms, "
                        "F#6 ${undamped} ms (want 200 % twice 40 %'s, and F#6 twice E6's)")
endif()
message(STATUS "after the key: D3 ${quick}/${slow} ms at Damper 40/200 %; E6 ${damped} ms, F#6 (undamped) ${undamped} ms")

# The spaces: with quick dampers (Damper 40 %) and neither the duplex nor
# the harp ringing on, the concert hall rings on
# longer after E5's key than the studio, and the studio longer than the dry
# piano; the close room is narrower (more correlated) than the hall.
set(e5 "[{\"key\":76,\"velocity\":0.8,\"start_s\":0,\"length_s\":0.5}]")
foreach(space hall studio close dry)
    analysed("{\"space\":\"${space}\",\"damper\":40,\"duplex\":0,\"sympathetic\":0}" "${e5}" 5 s r)
    string(JSON t GET "${s}" release_ms)
    string(REGEX REPLACE "\\..*" "" release_${space} "${t}")
    string(JSON c GET "${r}" stereo correlation)
    milli("${c}" corr_${space})
endforeach()
if(NOT release_hall GREATER release_studio OR NOT release_studio GREATER release_dry
   OR NOT corr_close GREATER corr_hall)
    message(FATAL_ERROR "after E5's key: Hall ${release_hall} ms, Studio ${release_studio} ms, "
                        "Close ${release_close} ms, Dry ${release_dry} ms; correlation Hall ${corr_hall}, "
                        "Close ${corr_close} thousandths (want the hall longest, the studio longer than dry, "
                        "and the close room narrower than the hall)")
endif()
message(STATUS "after E5's key: Hall ${release_hall} ms, Studio ${release_studio} ms, Close ${release_close} ms, "
               "Dry ${release_dry} ms; correlation Hall ${corr_hall}, Close ${corr_close}")

# Width: 0 % is mono (correlation 0.99 or more); 100 % is stereo (under 0.95)
# and 150 % wider still.
set(c4 "[{\"key\":60,\"velocity\":0.8,\"start_s\":0,\"length_s\":1.5}]")
foreach(w 0 100 150)
    analysed("{\"width\":${w}}" "${c4}" 3 s r)
    string(JSON c GET "${r}" stereo correlation)
    milli("${c}" width_${w})
endforeach()
if(width_0 LESS 990 OR NOT width_100 LESS 950 OR NOT width_150 LESS width_100)
    message(FATAL_ERROR "C4's correlation at Width 0/100/150 %: ${width_0}/${width_100}/${width_150} thousandths "
                        "(want 0.99 or more at 0 %, under 0.95 at 100 %, less at 150 %)")
endif()
message(STATUS "C4 correlation at Width 0/100/150 %: ${width_0}/${width_100}/${width_150} thousandths")

# Volume at its minimum is off.
measure("\"seconds\":2,\"notes\":[{\"key\":62,\"velocity\":1.0,\"start_s\":0,\"length_s\":1}],\"patch\":{\"params\":{\"volume\":-48}}" json silent)
string(JSON peak GET "${json}" signals 0 peak_dbfs)
string(REGEX REPLACE "\\..*" "" peak "${peak}")
if(peak GREATER -150)
    message(FATAL_ERROR "at Volume's minimum a note still peaks at ${peak} dBFS")
endif()
message(STATUS "Volume at its minimum: silent")
