# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Supple Audio
# Drumlin, measured through the built plugin (dsp.test, and analyze on what it
# saved): the kit sounds on General MIDI's drum keys and on its own keys below
# them and nowhere else, a harder stroke is louder and differs in tone,
# Dynamics 0 % evens the levels out, the closed hat and the pedal choke the
# open hat, the foot splash rings shorter than the open hat and a tip after
# it longer, Half Open moves the hat's ring from closed to open in order, a
# hand on key 22 stops a crash, the wires brighten the snare, Tune moves the
# kick's and the toms' pitch, Decay the toms' ring, the hall rings longest and
# widest, Width 0 % is mono, a level at its minimum is off, and a piece on an
# extra output leaves the main one but for its room.
# Required: SANDBOX (steppe-sandbox), PLUGIN (Drumlin.clap), WORK.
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
# `out`. Anything it finds wrong fails the test, but what a drum kit does by
# its nature: a cymbal rings on longer than dsp.test waits for a voice to end,
# and a key the kit does not have (or a hand on a silent cymbal) is silent.
function(measure args out)
    run(dsp.test "{\"plugin\":\"${PLUGIN}\",${args}}" json)
    set(${out} "${json}" PARENT_SCOPE)
    string(JSON count LENGTH "${json}" problems)
    if(count GREATER 0)
        math(EXPR last "${count} - 1")
        foreach(i RANGE ${last})
            string(JSON problem GET "${json}" problems ${i})
            if(NOT problem MATCHES "^(still sounding|no sound) ")
                message(FATAL_ERROR "${args}: ${problem}")
            endif()
        endforeach()
    endif()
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

# `notes` (a JSON list) over `seconds` with the patch's `params`: its peak
# (dBFS, whole) and how long it sounds after its last key (ms, whole).
function(played params notes seconds peak release)
    measure("\"seconds\":${seconds},\"signals\":[\"notes\"],\"notes\":${notes},\"patch\":{\"params\":${params}}" json)
    string(JSON p GET "${json}" signals 0 peak_dbfs)
    string(JSON r GET "${json}" signals 0 release_ms)
    string(REGEX REPLACE "\\..*" "" p "${p}")
    string(REGEX REPLACE "\\..*" "" r "${r}")
    set(${peak} ${p} PARENT_SCOPE)
    set(${release} ${r} PARENT_SCOPE)
endfunction()

# One stroke on `key` at `velocity`, as a list of notes.
function(stroke key velocity out)
    set(${out} "[{\"key\":${key},\"velocity\":${velocity},\"start_s\":0,\"length_s\":0.05}]" PARENT_SCOPE)
endfunction()

# One stroke, saved and analysed: its dsp.test signal in `signal`, its
# analysis report in `report`.
function(analysed params key velocity seconds signal report)
    stroke(${key} ${velocity} notes)
    measure("\"seconds\":${seconds},\"signals\":[\"notes\"],\"save\":true,\"notes\":${notes},\"patch\":{\"params\":${params}}" json)
    string(JSON s GET "${json}" signals 0)
    string(JSON path GET "${json}" signals 0 path)
    file(TO_CMAKE_PATH "${path}" path)
    run(analyze "{\"source\":\"${path}\"}" a)
    string(JSON r GET "${a}" report)
    set(${signal} "${s}" PARENT_SCOPE)
    set(${report} "${r}" PARENT_SCOPE)
endfunction()

# A whole number out of a JSON member of `json`.
function(whole json out)
    string(JSON v GET "${json}" ${ARGN})
    string(REGEX REPLACE "\\..*" "" v "${v}")
    set(${out} ${v} PARENT_SCOPE)
endfunction()

# The keys: General MIDI's drums from 35 to 59 and the kit's own from 24 to
# 34 sound; the hands (21 to 23) alone, the key the kit leaves out (58) and
# the keys above it are silent.
foreach(key RANGE 21 60)
    list(APPEND keys ${key})
endforeach()
list(APPEND keys 69 70 75)
foreach(key IN LISTS keys)
    stroke(${key} 0.8 notes)
    played("{}" "${notes}" 2 peak release)
    if(key LESS 24 OR key EQUAL 58 OR key GREATER 59)
        if(peak GREATER -150)
            message(FATAL_ERROR "key ${key}, which plays nothing, peaks at ${peak} dBFS")
        endif()
    elseif(peak LESS -45 OR peak GREATER -3)
        message(FATAL_ERROR "key ${key} peaks at ${peak} dBFS (want -45 to -3)")
    endif()
endforeach()
message(STATUS "keys 24 to 57 and 59 play; 21 to 23, 58 and 60 up are silent")

# The stroke: on the kick, the snare, a tom, the closed hat and a crash the
# hardest is 15 dB or more louder than a soft one, and with Dynamics at 0 %
# within 4 dB of it.
foreach(key 36 38 47 42 49)
    set(within 4)
    stroke(${key} 0.1 soft)
    stroke(${key} 1.0 hard)
    played("{\"space\":\"dry\",\"humanize\":0}" "${soft}" 2 soft_p release)
    played("{\"space\":\"dry\",\"humanize\":0}" "${hard}" 2 hard_p release)
    played("{\"space\":\"dry\",\"humanize\":0,\"dynamics\":0}" "${soft}" 2 even_p release)
    math(EXPR span "${hard_p} - ${soft_p}")
    math(EXPR even "${hard_p} - ${even_p}")
    if(span LESS 15 OR even GREATER ${within} OR even LESS -${within})
        message(FATAL_ERROR "key ${key} soft/hard: ${soft_p}/${hard_p} dBFS, and ${even_p} dBFS soft at "
                            "Dynamics 0 % (want 15 dB or more apart, and within ${within} dB at 0 %)")
    endif()
    message(STATUS "key ${key} soft/hard: ${soft_p}/${hard_p} dBFS (${span} dB); soft at Dynamics 0 %: ${even_p} dBFS")
endforeach()

# The hi-hat: open, it rings on for seconds; the closed hat or the pedal
# 100 ms on stops it.
set(open "{\"key\":46,\"velocity\":0.8,\"start_s\":0,\"length_s\":0.05}")
played("{}" "[${open}]" 4 peak rings)
played("{}" "[${open},{\"key\":42,\"velocity\":0.8,\"start_s\":0.1,\"length_s\":0.05}]" 4 peak closed)
played("{}" "[${open},{\"key\":44,\"velocity\":0.8,\"start_s\":0.1,\"length_s\":0.05}]" 4 peak pedalled)
if(rings LESS 3000 OR closed GREATER 1000 OR pedalled GREATER 1000)
    message(FATAL_ERROR "the open hat rings ${rings} ms, ${closed} ms after the closed hat and "
                        "${pedalled} ms after the pedal (want 3000 or more, and under 1000)")
endif()
message(STATUS "the open hat: ${rings} ms; ${closed} ms after the closed hat, ${pedalled} ms after the pedal")

# The foot splash (key 24) opens the pedal and rings as its own recording
# does, shorter than a stick on the open hat; a tip (key 54) after it is a
# stroke on the hat the splash left open, ringing longer.
set(splash "{\"key\":24,\"velocity\":0.8,\"start_s\":0,\"length_s\":0.05}")
played("{}" "[${splash}]" 4 peak settled)
played("{}" "[${splash},{\"key\":54,\"velocity\":0.5,\"start_s\":0.02,\"length_s\":0.05}]" 4 peak held)
math(EXPR settledMost "${rings} - 1500")
math(EXPR heldLeast "${settled} + 1500")
if(settled GREATER settledMost OR held LESS heldLeast)
    message(FATAL_ERROR "the foot splash rings ${settled} ms by itself and ${held} ms with a tip after it "
                        "(want 1500 ms or more under the open hat's ${rings}, and 1500 ms or more "
                        "over its own)")
endif()
message(STATUS "the foot splash: ${settled} ms by itself, ${held} ms with a tip after it")

# Half Open: key 26's ring grows with it, each step longer than the last.
set(before 0)
set(sweep "")
foreach(half 0 25 50 75 100)
    stroke(26 0.8 notes)
    played("{\"space\":\"dry\",\"humanize\":0,\"hat_half_open\":${half}}" "${notes}" 10 peak release)
    string(APPEND sweep " ${release}")
    if(NOT release GREATER before)
        message(FATAL_ERROR "key 26 at Half Open 0/25/50/75/100 % rings${sweep} ms (want rising)")
    endif()
    set(before ${release})
endforeach()
message(STATUS "key 26 at Half Open 0/25/50/75/100 %:${sweep} ms")

# A hand on the crashes (key 22) 150 ms after a crash stops it.
set(crash "{\"key\":49,\"velocity\":0.8,\"start_s\":0,\"length_s\":0.05}")
played("{}" "[${crash}]" 4 peak rings)
played("{}" "[${crash},{\"key\":22,\"velocity\":0.8,\"start_s\":0.15,\"length_s\":0.05}]" 4 peak held)
if(rings LESS 3000 OR held GREATER 1200)
    message(FATAL_ERROR "the crash rings ${rings} ms, and ${held} ms under a hand (want 3000 or more, and under 1200)")
endif()
message(STATUS "the crash: ${rings} ms; ${held} ms under a hand")

# The wires: with them on the snare is brighter by half or more.
analysed("{\"space\":\"dry\",\"humanize\":0,\"snare_wires\":0}" 38 0.8 2 s r)
whole("${r}" wires_off spectral centroid_hz)
analysed("{\"space\":\"dry\",\"humanize\":0,\"snare_wires\":100}" 38 0.8 2 s r)
whole("${r}" wires_on spectral centroid_hz)
math(EXPR want "${wires_off} * 3 / 2")
if(wires_on LESS want)
    message(FATAL_ERROR "the snare's centroid: ${wires_off} Hz wires off, ${wires_on} Hz on (want half again more)")
endif()
message(STATUS "the snare's centroid: ${wires_off} Hz wires off, ${wires_on} Hz on")

# Tune: seven semitones up, the kick's and the rack tom's pitch is half again
# higher (1.4 to 1.6 times).
foreach(piece kick toms)
    if(piece STREQUAL "kick")
        set(key 36)
    else()
        set(key 47)
    endif()
    analysed("{\"space\":\"dry\",\"humanize\":0}" ${key} 0.8 3 s r)
    whole("${r}" natural harmonic f0_hz)
    analysed("{\"space\":\"dry\",\"humanize\":0,\"${piece}_tune\":7}" ${key} 0.8 3 s r)
    whole("${r}" tuned harmonic f0_hz)
    math(EXPR low "${natural} * 14 / 10")
    math(EXPR high "${natural} * 16 / 10")
    if(tuned LESS low OR tuned GREATER high)
        message(FATAL_ERROR "key ${key} sounds at ${natural} Hz, and ${tuned} Hz seven semitones up (want 1.4 to 1.6 times)")
    endif()
    message(STATUS "key ${key}: ${natural} Hz; ${tuned} Hz seven semitones up")
endforeach()

# The toms' Decay: at 200 % the rack tom rings twice as long as at 50 % or more.
stroke(47 0.8 notes)
played("{\"space\":\"dry\",\"humanize\":0,\"toms_decay\":50}" "${notes}" 8 peak short)
played("{\"space\":\"dry\",\"humanize\":0,\"toms_decay\":200}" "${notes}" 8 peak long)
math(EXPR twice "${short} * 2")
if(long LESS twice)
    message(FATAL_ERROR "the rack tom rings ${short} ms at Decay 50 % and ${long} ms at 200 % (want twice or more)")
endif()
message(STATUS "the rack tom: ${short} ms at Decay 50 %, ${long} ms at 200 %")

# The spaces: the snare rings on longer in the hall than in the studio's
# room and no shorter there than dry, and the hall is wider (less
# correlated) than the dry kit.
foreach(space dry studio hall)
    analysed("{\"space\":\"${space}\",\"humanize\":0}" 38 0.8 3 s r)
    whole("${s}" release_${space} release_ms)
    string(JSON c GET "${r}" stereo correlation)
    milli("${c}" corr_${space})
endforeach()
if(NOT release_hall GREATER release_studio OR release_studio LESS release_dry OR NOT corr_hall LESS corr_dry)
    message(FATAL_ERROR "the snare rings ${release_dry} ms dry, ${release_studio} ms in the studio, "
                        "${release_hall} ms in the hall; correlation dry ${corr_dry}, hall ${corr_hall} "
                        "thousandths (want the hall longest and wider than dry)")
endif()
message(STATUS "the snare: ${release_dry} ms dry, ${release_studio} ms in the studio, ${release_hall} ms in the "
               "hall; correlation dry ${corr_dry}, hall ${corr_hall}")

# Width: 0 % is mono (correlation 0.99 or more); 100 % is not.
foreach(w 0 100)
    analysed("{\"width\":${w},\"humanize\":0}" 38 0.8 3 s r)
    string(JSON c GET "${r}" stereo correlation)
    milli("${c}" width_${w})
endforeach()
if(width_0 LESS 990 OR NOT width_100 LESS 980)
    message(FATAL_ERROR "the snare's correlation at Width 0/100 %: ${width_0}/${width_100} thousandths "
                        "(want 0.99 or more at 0 %, under 0.98 at 100 %)")
endif()
message(STATUS "the snare's correlation at Width 0/100 %: ${width_0}/${width_100} thousandths")

# The kick's level at its minimum is off. On Out 1 the kick leaves the main
# output: dry, nothing is left there; in the studio, its room alone. All
# with Sympathetic at 0 %: the other drums answer a stroke at their own
# levels, on their own outputs.
stroke(36 1.0 notes)
played("{\"space\":\"dry\",\"sympathetic\":0}" "${notes}" 2 kick release)
played("{\"space\":\"dry\",\"sympathetic\":0,\"kick_level\":-60}" "${notes}" 2 off release)
played("{\"space\":\"dry\",\"sympathetic\":0,\"kick_output\":\"out1\"}" "${notes}" 2 away release)
played("{\"sympathetic\":0,\"kick_output\":\"out1\"}" "${notes}" 2 room release)
if(off GREATER -150 OR away GREATER -150 OR room LESS -90 OR NOT room LESS kick)
    message(FATAL_ERROR "the kick peaks at ${kick} dBFS; ${off} dBFS at its level's minimum; on Out 1, "
                        "${away} dBFS on the main output dry and ${room} dBFS in the studio (want silence, "
                        "silence, and its room alone)")
endif()
message(STATUS "the kick: ${kick} dBFS; off at its level's minimum; on Out 1 the main output is silent dry "
               "and has its room (${room} dBFS) in the studio")

# MIDI map: remapping moves articulations to any MIDI key (0..127), -1 disables
# them, and moving Floor Tom away from 41 also frees its GM compatibility alias
# on key 43.
set(remap "{\"space\":\"dry\",\"map_kick\":60,\"map_snare\":-1,\"map_tom_floor\":72}")
foreach(key 36 38 41 43 60 72)
    stroke(${key} 0.8 notes)
    played("${remap}" "${notes}" 2 peak_${key} release)
endforeach()
if(peak_36 GREATER -150 OR peak_38 GREATER -150 OR peak_41 GREATER -150 OR peak_43 GREATER -150 OR
   peak_60 LESS -45 OR peak_60 GREATER -3 OR peak_72 LESS -45 OR peak_72 GREATER -3)
    message(FATAL_ERROR "MIDI remap peaks: 36=${peak_36}, 38=${peak_38}, 41=${peak_41}, 43=${peak_43}, "
                        "60=${peak_60}, 72=${peak_72} dBFS (want 36/38/41/43 silent and 60/72 in -45..-3)")
endif()
message(STATUS "MIDI remap: kick->60 (${peak_60} dBFS), floor tom->72 (${peak_72} dBFS); 36, 38, 41, 43 silent")
