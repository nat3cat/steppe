# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Supple Audio
# Alder, measured through the built plugin (dsp.test): the A4 note plays in
# tune in every stereo treatment and at the pickup's extremes, every register
# of the 73 keys sounds, the felt dampers hold a bass note longer than a
# treble one and longer again at Damper 200 %, a hard strike is much louder
# than a soft one, Volume at its minimum is silent, the room lengthens the
# tail, and nothing is wrong with the sound or the silence after it, with
# Oversampling Off (the default) and at 2x, which sounds the same a sample
# later.
# Required: SANDBOX (steppe-sandbox), PLUGIN (Alder.clap), WORK.
foreach(var SANDBOX PLUGIN WORK)
    if(NOT DEFINED ${var} OR "${${var}}" STREQUAL "")
        message(FATAL_ERROR "response: -D${var}=... is required")
    endif()
endforeach()

file(REMOVE_RECURSE "${WORK}")
set(home "${WORK}/home")
file(MAKE_DIRECTORY "${home}")

# dsp.test of the plugin with `args` (members after "plugin"); its result in
# `out`. Anything it finds wrong fails the test unless a third argument says
# silence is expected (Volume at its minimum).
function(measure args out)
    execute_process(
        COMMAND ${CMAKE_COMMAND} -E env "HOME=${home}" "USERPROFILE=${home}" "APPDATA=${home}/config"
                "LOCALAPPDATA=${home}/local" "XDG_DATA_HOME=${home}/data" "${SANDBOX}" exec
                "{\"command\":\"dsp.test\",\"args\":{\"plugin\":\"${PLUGIN}\",${args}}}"
                --workdir "${WORK}/workdir"
        RESULT_VARIABLE result OUTPUT_VARIABLE json ERROR_VARIABLE err)
    if(NOT result EQUAL 0)
        message(FATAL_ERROR "dsp.test failed (${result}) for ${args}:\n${json}\n${err}")
    endif()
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

# The A4 note with these settings must sound within 5 cents of 440 Hz
# (CMake's math has no decimals: 0.3 % is 5 cents).
function(expect params)
    measure("\"seconds\":2,\"signals\":[\"note\",\"silence\"],\"patch\":{\"params\":${params}}" json)
    string(JSON pitch GET "${json}" signals 0 pitch_hz)
    string(REGEX REPLACE "\\..*" "" whole "${pitch}")
    if(whole LESS 438 OR whole GREATER 441)
        message(FATAL_ERROR "${params}: the A4 note sounds at ${pitch} Hz, want 440")
    endif()
    message(STATUS "${params}: ${pitch} Hz")
endfunction()

expect("{}")
expect("{\"stereo_width\":0,\"room\":0}")
expect("{\"stereo_width\":150,\"detune\":12}")
expect("{\"vibrato_mode\":\"per_note\"}")
expect("{\"vibrato_mode\":\"suitcase\",\"drive\":60,\"bass\":6,\"treble\":-6}")
expect("{\"bark\":0,\"age\":0}")
expect("{\"bark\":100,\"age\":100}")
expect("{\"oversampling\":\"x2\"}")
expect("{\"oversampling\":\"x2\",\"bark\":100,\"drive\":60}")

# Oversampling: no latency Off, one sample at 2x (the down filter's).
foreach(setting off x2)
    measure("\"seconds\":1,\"signals\":[\"note\"],\"patch\":{\"params\":{\"oversampling\":\"${setting}\"}}" json)
    string(JSON latency_${setting} GET "${json}" latency)
endforeach()
if(NOT latency_off EQUAL 0 OR NOT latency_x2 EQUAL 1)
    message(FATAL_ERROR "latency is ${latency_off} samples Off and ${latency_x2} at 2x (want 0 and 1)")
endif()
message(STATUS "latency: 0 samples Off, 1 at 2x")

# One note of `key` at `velocity`, held `length` s with the patch's `params`:
# its peak (dB, whole) and how long it sounds after its key (ms, whole).
function(note key velocity length params peak release)
    measure("\"seconds\":6,\"notes\":[{\"key\":${key},\"velocity\":${velocity},\"start_s\":0,\"length_s\":${length}}],\"patch\":{\"params\":${params}}" json)
    string(JSON p GET "${json}" signals 0 peak_dbfs)
    string(JSON r GET "${json}" signals 0 release_ms)
    string(REGEX REPLACE "\\..*" "" p "${p}")
    string(REGEX REPLACE "\\..*" "" r "${r}")
    set(${peak} ${p} PARENT_SCOPE)
    set(${release} ${r} PARENT_SCOPE)
endfunction()

set(dry "{\"room\":0}")

# Every register sounds, E1 to E7, at about the same level (the pickup's gain
# evens out the keys): every key's peak within 15 dB of A4's.
note(69 0.6 1 "${dry}" a4 release)
foreach(key 28 40 52 64 76 88 100)
    note(${key} 0.6 1 "${dry}" peak release)
    math(EXPR apart "${peak} - ${a4}")
    if(apart LESS -15 OR apart GREATER 15)
        message(FATAL_ERROR "key ${key} peaks at ${peak} dBFS, ${apart} dB from A4's ${a4}")
    endif()
endforeach()
message(STATUS "E1 to E7 sound, within 15 dB of A4 (${a4} dBFS)")

# At 2x the voice is the same: A4 and a hard E2 with full Bark peak within a
# dB of Off's (whole dB, so 1 apart at most).
note(69 0.6 1 "{\"room\":0,\"oversampling\":\"x2\"}" a4x2 release)
note(40 1.0 1 "{\"room\":0,\"bark\":100}" bassOff release)
note(40 1.0 1 "{\"room\":0,\"bark\":100,\"oversampling\":\"x2\"}" bassX2 release)
math(EXPR apart "${a4x2} - ${a4}")
math(EXPR apartBass "${bassX2} - ${bassOff}")
if(apart LESS -1 OR apart GREATER 1 OR apartBass LESS -1 OR apartBass GREATER 1)
    message(FATAL_ERROR "at 2x A4 peaks at ${a4x2} dBFS (Off ${a4}) and a hard E2 at ${bassX2} "
                        "(Off ${bassOff})")
endif()
message(STATUS "Oversampling 2x: A4 ${a4x2} dBFS (Off ${a4}), hard E2 ${bassX2} (Off ${bassOff})")

# The dampers: a released bass note (E2) rings on longer than a treble one
# (E6), and Damper 200 % holds it longer than 100 %.
note(40 0.6 1 "${dry}" peak bass)
note(88 0.6 1 "${dry}" peak treble)
note(40 0.6 1 "{\"room\":0,\"release\":200}" peak slow)
if(NOT bass GREATER treble OR NOT slow GREATER bass)
    message(FATAL_ERROR "after the key, E2 rings ${bass} ms, E6 ${treble} ms and E2 at Damper "
                        "200 % ${slow} ms (want E2 > E6 and 200 % > 100 %)")
endif()
message(STATUS "after the key: E2 ${bass} ms, E6 ${treble} ms, E2 at Damper 200 % ${slow} ms")

# The strike: the hardest is far louder than the softest, from the pickup
# alone (Dynamics 0 %) and more with Dynamics.
note(62 0.12 1 "{\"room\":0,\"dynamics\":0}" soft release)
note(62 1.0 1 "{\"room\":0,\"dynamics\":0}" hard release)
math(EXPR span "${hard} - ${soft}")
if(span LESS 12)
    message(FATAL_ERROR "D4 soft peaks at ${soft} dBFS and hard at ${hard} (want 12 dB more)")
endif()
note(62 0.12 1 "{\"room\":0,\"dynamics\":100}" soft release)
note(62 1.0 1 "{\"room\":0,\"dynamics\":100}" hard release)
math(EXPR more "${hard} - ${soft}")
if(NOT more GREATER span)
    message(FATAL_ERROR "Dynamics 100 % spans ${more} dB, no more than 0 %'s ${span}")
endif()
message(STATUS "D4 soft to hard: ${span} dB from the pickup, ${more} dB at Dynamics 100 %")

# Volume at its minimum is off.
measure("\"seconds\":2,\"notes\":[{\"key\":62,\"velocity\":1.0,\"start_s\":0,\"length_s\":1}],\"patch\":{\"params\":{\"volume\":-48}}" json silent)
string(JSON peak GET "${json}" signals 0 peak_dbfs)
string(REGEX REPLACE "\\..*" "" peak "${peak}")
if(peak GREATER -150)
    message(FATAL_ERROR "at Volume's minimum a note still peaks at ${peak} dBFS")
endif()
message(STATUS "Volume at its minimum: silent")

# The room lengthens what sounds after the key.
note(76 0.6 0.5 "${dry}" peak plain)
note(76 0.6 0.5 "{\"room\":80}" peak roomy)
if(NOT roomy GREATER plain)
    message(FATAL_ERROR "after the key E5 sounds ${plain} ms dry and ${roomy} ms in the room")
endif()
message(STATUS "after the key: E5 ${plain} ms dry, ${roomy} ms with Space 80 %")
