# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Supple Audio
# Larch, measured through the built plugin (dsp.test, and analyze on what it
# saved): the old tuning (Age 100) sounds sharper than the modern one (Age
# 0), Honky-Tonk's beating grows with the setting, the saloon rings longer
# and wider than the dry piano and the parlor, a harder hammer and more Tone
# sound brighter, the dampers hold a released note longer at Damper 100 %
# and the top register (above F#6) has none, Width 0 % is mono, Volume at its
# minimum is silent, and nothing is wrong with the sound or the silence after
# it.
# Required: SANDBOX (steppe-sandbox), PLUGIN (Larch.clap), WORK.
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
message(STATUS "default signals: no problems (the chord peaks at ${chord} dBFS)")

# The A4 note's pitch heard (Hz, in thousandths) with these settings.
function(pitch params out)
    measure("\"seconds\":2,\"signals\":[\"note\",\"silence\"],\"patch\":{\"params\":${params}}" json)
    string(JSON p GET "${json}" signals 0 pitch_hz)
    milli("${p}" p)
    set(${out} ${p} PARENT_SCOPE)
endfunction()

# The tuning: the modern stretch (Age 0) puts A4's pitch heard within a
# quarter-tone-and-less of 440 Hz (its partials' stretch lifts it a little
# above the fundamental's 440); the old tuning's measured stretch and drift
# (Age 100) lift it at least 2 Hz more.
pitch("{\"age\":0,\"honky_tonk\":0}" modern)
pitch("{\"age\":100,\"honky_tonk\":0}" old)
if(modern LESS 437000 OR modern GREATER 445000)
    message(FATAL_ERROR "at Age 0 A4 sounds at ${modern} mHz, want 440 Hz (437 to 445)")
endif()
math(EXPR lift "${old} - ${modern}")
if(lift LESS 2000)
    message(STATUS "at Age 100 A4 sounds at ${old} mHz, only ${lift} mHz above Age 0's ${modern}")
    message(FATAL_ERROR "Age 100 does not lift A4 by 2 Hz or more")
endif()
message(STATUS "A4: ${modern} mHz at Age 0, ${old} mHz at Age 100")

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

# Honky-Tonk: the unison strings' beating (the spectrum's change over a
# held A3) grows from none at 0 % to more at 100 % and more again at 200 %.
set(a3 "[{\"key\":57,\"velocity\":0.8,\"start_s\":0,\"length_s\":3.5}]")
foreach(amount 0 100 200)
    analysed("{\"space\":\"dry\",\"honky_tonk\":${amount}}" "${a3}" 4 s r)
    string(JSON f GET "${r}" spectral flux)
    milli("${f}" flux_${amount})
endforeach()
if(NOT flux_100 GREATER flux_0 OR NOT flux_200 GREATER flux_100 OR flux_0 GREATER 10)
    message(FATAL_ERROR "spectral flux (thousandths) at Honky-Tonk 0/100/200 %: ${flux_0}/${flux_100}/${flux_200} "
                        "(want rising, and 0 % steady)")
endif()
message(STATUS "Honky-Tonk 0/100/200 %: flux ${flux_0}/${flux_100}/${flux_200} thousandths")

# Brightness: a harder hammer and more Tone raise a dry C4's centroid by a
# third or more.
set(c4 "[{\"key\":60,\"velocity\":0.8,\"start_s\":0,\"length_s\":1.5}]")
foreach(setting "hammer:0" "hammer:100" "tone:-6" "tone:6")
    string(REPLACE ":" ";" kv "${setting}")
    list(GET kv 0 param)
    list(GET kv 1 value)
    analysed("{\"space\":\"dry\",\"${param}\":${value}}" "${c4}" 3 s r)
    string(JSON c GET "${r}" spectral centroid_hz)
    string(REGEX REPLACE "\\..*" "" c "${c}")
    string(REPLACE "-" "m" name "${param}_${value}")
    set(${name} ${c})
endforeach()
math(EXPR soft "${hammer_0} * 4 / 3")
math(EXPR dark "${tone_m6} * 4 / 3")
if(hammer_100 LESS soft OR tone_6 LESS dark)
    message(FATAL_ERROR "C4's centroid: Hammer 0/100 % ${hammer_0}/${hammer_100} Hz, Tone -6/+6 dB "
                        "${tone_m6}/${tone_6} Hz (want a third more)")
endif()
message(STATUS "C4 centroid: Hammer 0/100 % ${hammer_0}/${hammer_100} Hz, Tone -6/+6 dB ${tone_m6}/${tone_6} Hz")

# The spaces: the saloon rings on longer after E5's key than the dry piano,
# and longer and wider (less correlated) than the parlor.
set(e5 "[{\"key\":76,\"velocity\":0.8,\"start_s\":0,\"length_s\":0.5}]")
foreach(space saloon parlor dry)
    analysed("{\"space\":\"${space}\"}" "${e5}" 4 s r)
    string(JSON t GET "${s}" release_ms)
    string(REGEX REPLACE "\\..*" "" release_${space} "${t}")
    string(JSON c GET "${r}" stereo correlation)
    milli("${c}" corr_${space})
endforeach()
if(NOT release_saloon GREATER release_dry OR NOT release_saloon GREATER release_parlor
   OR NOT corr_parlor GREATER corr_saloon)
    message(FATAL_ERROR "after E5's key: Saloon ${release_saloon} ms, Parlor ${release_parlor} ms, "
                        "Dry ${release_dry} ms; correlation Saloon ${corr_saloon}, Parlor ${corr_parlor} "
                        "thousandths (want the saloon longest and the parlor narrower)")
endif()
message(STATUS "after E5's key: Saloon ${release_saloon} ms, Parlor ${release_parlor} ms, Dry ${release_dry} ms; "
               "correlation Saloon ${corr_saloon}, Parlor ${corr_parlor}")

# One dry note of `key` held 1 s with the patch's `params`: how long it
# sounds after its key (ms, whole).
function(after key params release)
    measure("\"seconds\":6,\"notes\":[{\"key\":${key},\"velocity\":0.8,\"start_s\":0,\"length_s\":1}],\"patch\":{\"params\":${params}}" json)
    string(JSON r GET "${json}" signals 0 release_ms)
    string(REGEX REPLACE "\\..*" "" r "${r}")
    set(${release} ${r} PARENT_SCOPE)
endfunction()

# The dampers: D3 rings on at least twice as long at Damper 100 % as at 0 %;
# above F#6 there are none, so G6 (undamped) rings on at least three times as
# long as F6 (damped) at Damper 0 %.
after(50 "{\"space\":\"dry\",\"damper\":0}" quick)
after(50 "{\"space\":\"dry\",\"damper\":100}" slow)
after(89 "{\"space\":\"dry\",\"damper\":0}" damped)
after(91 "{\"space\":\"dry\",\"damper\":0}" undamped)
math(EXPR twice "${quick} * 2")
math(EXPR thrice "${damped} * 3")
if(slow LESS twice OR undamped LESS thrice)
    message(FATAL_ERROR "after the key: D3 ${quick} ms at Damper 0 %, ${slow} ms at 100 %; F6 ${damped} ms, "
                        "G6 ${undamped} ms (want 100 % twice 0 %'s, and G6 three times F6's)")
endif()
message(STATUS "after the key: D3 ${quick}/${slow} ms at Damper 0/100 %; F6 ${damped} ms, G6 (undamped) ${undamped} ms")

# Width: 0 % is mono (correlation 0.99 or more); 100 % is stereo (under 0.95)
# and 150 % wider still.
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

# Knock follows velocity steeper than the strings so soft playing stays clean:
# at velocity 0.08, Knock 100 % adds under 1 dB to a dry C4's peak over Knock 0 %.
set(soft_c4 "[{\"key\":60,\"velocity\":0.08,\"start_s\":0,\"length_s\":0.5}]")
foreach(kn 0 100)
    measure("\"seconds\":1,\"signals\":[\"notes\"],\"notes\":${soft_c4},\"patch\":{\"params\":{\"space\":\"dry\",\"knock\":${kn}}}" json)
    string(JSON p GET "${json}" signals 0 peak_dbfs)
    milli("${p}" soft_peak_${kn})
endforeach()
math(EXPR knock_delta "${soft_peak_100} - ${soft_peak_0}")
if(knock_delta GREATER 1000)
    message(FATAL_ERROR "soft C4 (vel 0.08): Knock 0/100 % peaks at ${soft_peak_0}/${soft_peak_100} mdB "
                        "(+${knock_delta} mdB, want at most 1000 mdB)")
endif()
message(STATUS "soft C4 (vel 0.08): Knock 0/100 % peak delta ${knock_delta} mdB")

# Volume at its minimum is off.
measure("\"seconds\":2,\"notes\":[{\"key\":62,\"velocity\":1.0,\"start_s\":0,\"length_s\":1}],\"patch\":{\"params\":{\"volume\":-48}}" json silent)
string(JSON peak GET "${json}" signals 0 peak_dbfs)
string(REGEX REPLACE "\\..*" "" peak "${peak}")
if(peak GREATER -150)
    message(FATAL_ERROR "at Volume's minimum a note still peaks at ${peak} dBFS")
endif()
message(STATUS "Volume at its minimum: silent")
