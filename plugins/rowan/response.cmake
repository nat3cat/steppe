# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Supple Audio
# Rowan, measured through the built plugin (dsp.test): the A4 note plays in
# tune with every pickup, pluck, stereo and amp setting, every register from
# E1 up sounds at about the same level, a hard pluck is louder than a soft
# one, the palm mute deadens a note, Sustain lengthens it, a glide down from
# far up the neck strikes no louder than the note struck again, Volume at its
# minimum is silent, moving from note to note on one string (a drag across
# the fretboard) strikes no louder than the notes alone in any play mode,
# and nothing is wrong with the sound or the silence after it.
# Required: SANDBOX (steppe-sandbox), PLUGIN (Rowan.clap), WORK.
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

# The A4 note (velocity 0.8, on the G string's 26th fret) with these settings
# must sound at 440 Hz. dsp.test hears it from 30 ms, while a pluck that
# firm still bends down from sharp (the string's tension glide: up to about
# 25 cents for the thumb), so the window is 437 to 448 Hz (-12 to +31
# cents): a tuning fault is a semitone, or the loop's delay a whole sample.
function(expect params)
    measure("\"seconds\":2,\"signals\":[\"note\",\"silence\"],\"patch\":{\"params\":${params}}" json)
    string(JSON pitch GET "${json}" signals 0 pitch_hz)
    string(REGEX REPLACE "\\..*" "" whole "${pitch}")
    if(whole LESS 437 OR whole GREATER 447)
        message(FATAL_ERROR "${params}: the A4 note sounds at ${pitch} Hz, want 440")
    endif()
    message(STATUS "${params}: ${pitch} Hz")
endfunction()

expect("{}")
expect("{\"pickup\":\"neck\",\"neck_tone\":0}")
expect("{\"pickup\":\"bridge\",\"vintage_cap\":false}")
expect("{\"output_mode\":\"stereo\"}")
expect("{\"style\":100}")
expect("{\"growl\":200,\"clank\":200}")
expect("{\"drive\":60,\"cabinet\":\"cab_4x10\"}")
expect("{\"cabinet\":\"cab_1x15\",\"bass\":6,\"treble\":-6}")

# One note of `key` at `velocity`, held `length` s in `seconds`, with the
# patch's `params`: its peak and RMS (dB, whole).
function(note key velocity length seconds params peak rms)
    measure("\"seconds\":${seconds},\"notes\":[{\"key\":${key},\"velocity\":${velocity},\"start_s\":0,\"length_s\":${length}}],\"patch\":{\"params\":${params}}" json)
    string(JSON p GET "${json}" signals 0 peak_dbfs)
    string(JSON r GET "${json}" signals 0 rms_dbfs)
    string(REGEX REPLACE "\\..*" "" p "${p}")
    string(REGEX REPLACE "\\..*" "" r "${r}")
    set(${peak} ${p} PARENT_SCOPE)
    set(${rms} ${r} PARENT_SCOPE)
endfunction()

# Every register sounds at about the same level, as the instrument does (the
# strings and pickups alone would give a high note far more): every key's
# RMS from E1 to G4 within 8 dB of D2's.
note(38 0.7 1 2 "{}" peak d2)
foreach(key 28 33 43 48 55 62 67)
    note(${key} 0.7 1 2 "{}" peak rms)
    math(EXPR apart "${rms} - ${d2}")
    if(apart LESS -8 OR apart GREATER 8)
        message(FATAL_ERROR "key ${key} sounds at ${rms} dBFS RMS, ${apart} dB from D2's ${d2}")
    endif()
endforeach()
message(STATUS "E1 to G4 sound within 8 dB of D2 (${d2} dBFS RMS)")

# The pluck: the hardest is louder than the softest, by about the measured
# 9 dB (at least 6).
note(50 0.12 1 2 "{}" soft rms)
note(50 1.0 1 2 "{}" hard rms)
math(EXPR span "${hard} - ${soft}")
if(span LESS 6)
    message(FATAL_ERROR "D3 soft sounds at ${soft} dBFS RMS and hard at ${hard} (want 6 dB more)")
endif()
message(STATUS "D3 soft to hard: ${span} dB")

# The palm mute: an E2 held 3 s is far quieter fully muted (it dies in about
# 75 ms) than open, and Sustain 200 % rings it longer than 40 %.
note(40 0.7 3 3 "{}" peak open)
note(40 0.7 3 3 "{\"mute\":100}" peak muted)
math(EXPR less "${open} - ${muted}")
if(less LESS 10)
    message(FATAL_ERROR "E2 held 3 s: ${open} dBFS RMS open, ${muted} muted (want 10 dB less)")
endif()
message(STATUS "E2 held 3 s: ${open} dBFS RMS open, ${muted} at Mute 100 %")
note(40 0.7 4 4 "{\"decay\":40}" peak short)
note(40 0.7 4 4 "{\"decay\":200}" peak long)
if(NOT long GREATER short)
    message(FATAL_ERROR "E2 held 4 s: ${short} dBFS RMS at Sustain 40 %, ${long} at 200 %")
endif()
message(STATUS "E2 held 4 s: ${short} dBFS RMS at Sustain 40 %, ${long} at 200 %")

# A glide from far up the neck, in Mono and Legato, at both oversampling
# settings: E1 struck after C6 (gliding down 56 semitones in 25 or 5 ms)
# peaks no more than 3 dB over E1 struck after E1, and under 0 dBFS. (The
# loop's length and its dispersion swept that fast once piled the string's
# energy up into a first hit some 15 dB too loud, hard against the clip.)
# Growl 0: the bridge channel's bend on its positive peaks gives C6 a small
# DC offset of its own, which dsp.test would report.
function(slide first mode glide os peak)
    measure("\"seconds\":1.2,\"notes\":[{\"key\":${first},\"velocity\":0.3,\"start_s\":0,\"length_s\":0.3},{\"key\":28,\"velocity\":0.8,\"start_s\":0.5,\"length_s\":0.4}],\"patch\":{\"params\":{\"play_mode\":\"${mode}\",\"glide\":${glide},\"growl\":0,\"oversampling\":\"${os}\"}}" json)
    string(JSON p GET "${json}" signals 0 peak_dbfs)
    set(${peak} ${p} PARENT_SCOPE)
endfunction()
foreach(os off x2)
    foreach(mode mono legato)
        slide(28 ${mode} 25 ${os} again)
        foreach(glide 25 5)
            slide(84 ${mode} ${glide} ${os} down)
            if(NOT down MATCHES "^-")
                message(FATAL_ERROR "${mode}, glide ${glide} ms, ${os}: E1 after C6 peaks at ${down} dBFS")
            endif()
            string(REGEX REPLACE "\\..*" "" d "${down}")
            string(REGEX REPLACE "\\..*" "" a "${again}")
            math(EXPR over "${d} - ${a}")
            if(over GREATER 3)
                message(FATAL_ERROR "${mode}, glide ${glide} ms, ${os}: E1 after C6 peaks at ${down} dBFS, ${over} dB over E1 after E1 (${again})")
            endif()
            message(STATUS "${mode}, glide ${glide} ms, ${os}: E1 after C6 ${down} dBFS, after E1 ${again}")
        endforeach()
    endforeach()
endforeach()

# From note to note on one string, as a drag across the editor's fretboard
# plays it: each key up as the next goes down, 37 ms apart, up and down the
# E string's first frets (E1 to G#1; Poly takes A1 on the open A string),
# the last note held 1.8 s, in every play mode, at both oversampling settings, at
# 48 and 96 kHz. No change of note strikes louder than the same keys struck
# alone, and the last note rings at its own level. (A choke switched on at
# once was a seam in the string, which the pickups heard as a thump 9 dB
# over the notes, dull as if fully muted; a restarted voice's last sample,
# held for its fade, struck up to 3 dB over them in Mono; a hammer-on's tap
# on the low strings, 8 dB in Legato.) In Poly the note before still sounds
# under the new pluck while its choke comes on, and a Legato slide's tap
# adds onto the string's own swing: up to 3 dB over; plucked one note at a
# time, 2 dB (where a pluck lands on the pickups' swing moves a peak about
# 1 dB). Velocity 0.6: the clip, which dsp.test reports, is not what is
# measured.
# `ms` milliseconds as seconds, "0.087".
function(seconds ms out)
    math(EXPR whole "${ms} / 1000")
    math(EXPR frac "${ms} % 1000 + 1000")
    string(SUBSTRING "${frac}" 1 3 frac)
    set(${out} "${whole}.${frac}" PARENT_SCOPE)
endfunction()
# The notes, `gap` ms apart from 50 ms, each `length` ms long (the last
# `last` ms), as dsp.test's notes.
function(keyed keys gap length last out)
    set(json "")
    set(at 50)
    list(LENGTH keys count)
    set(i 0)
    foreach(key ${keys})
        math(EXPR i "${i} + 1")
        set(len ${length})
        if(i EQUAL count)
            set(len ${last})
        endif()
        seconds(${at} start)
        seconds(${len} held)
        if(NOT json STREQUAL "")
            string(APPEND json ",")
        endif()
        string(APPEND json "{\"key\":${key},\"velocity\":0.6,\"start_s\":${start},\"length_s\":${held}}")
        math(EXPR at "${at} + ${gap}")
    endforeach()
    set(${out} "[${json}]" PARENT_SCOPE)
endfunction()
# dsp.test of `notes` for `ms` at `rate` with `params`: peak and RMS (dB).
function(heard notes ms rate params peak rms)
    seconds(${ms} s)
    measure("\"seconds\":${s},\"sample_rate\":${rate},\"notes\":${notes},\"patch\":{\"params\":${params}}" json)
    string(JSON p GET "${json}" signals 0 peak_dbfs)
    string(JSON r GET "${json}" signals 0 rms_dbfs)
    set(${peak} ${p} PARENT_SCOPE)
    set(${rms} ${r} PARENT_SCOPE)
endfunction()
# A dB value from dsp.test in tenths of a dB, truncated.
function(tenths x out)
    string(REGEX MATCH "^-?[0-9]+" whole "${x}")
    string(REGEX REPLACE "^(-?)0+([0-9])" "\\1\\2" whole "${whole}")
    set(digit 0)
    if(x MATCHES "\\.([0-9])")
        set(digit ${CMAKE_MATCH_1})
    endif()
    if(x MATCHES "^-")
        math(EXPR t "${whole} * 10 - ${digit}")
    else()
        math(EXPR t "${whole} * 10 + ${digit}")
    endif()
    set(${out} ${t} PARENT_SCOPE)
endfunction()
# a - b, in tenths of a dB.
function(apart a b out)
    tenths(${a} ta)
    tenths(${b} tb)
    math(EXPR d "${ta} - ${tb}")
    set(${out} ${d} PARENT_SCOPE)
endfunction()
set(up 28 29 30 31 32)
set(down ${up})
list(REVERSE down)
foreach(rate 48000 96000)
    foreach(os off x2)
        keyed("${up}" 400 37 37 alone)
        heard("${alone}" 2200 ${rate} "{\"oversampling\":\"${os}\"}" ref rms)
        foreach(dir up down)
            list(GET ${dir} -1 final)
            # The last key alone where the drag's last note starts, held.
            math(EXPR at "50 + 4 * 37")
            seconds(${at} start)
            heard("[{\"key\":${final},\"velocity\":0.6,\"start_s\":${start},\"length_s\":1.8}]" 2000
                  ${rate} "{\"oversampling\":\"${os}\"}" peak own)
            foreach(mode poly mono legato slide)
                set(length 37)
                set(play ${mode})
                set(most 20)
                if(mode STREQUAL "poly")
                    set(most 30)
                elseif(mode STREQUAL "slide")
                    # Legato with each key down 20 ms before the last is up.
                    set(length 57)
                    set(play legato)
                    set(most 30)
                endif()
                keyed("${${dir}}" 37 ${length} 1800 notes)
                heard("${notes}" 2000 ${rate}
                      "{\"play_mode\":\"${play}\",\"oversampling\":\"${os}\"}" peak level)
                apart(${peak} ${ref} over)
                if(over GREATER most)
                    math(EXPR whole "${most} / 10")
                    math(EXPR frac "${most} % 10")
                    message(FATAL_ERROR "${mode} ${dir} the E string, ${os} at ${rate} Hz: peaks at "
                                        "${peak} dBFS, the keys alone at ${ref} (want at most "
                                        "${whole}.${frac} dB over)")
                endif()
                apart(${level} ${own} more)
                if(more LESS -10)
                    message(FATAL_ERROR "${mode} ${dir} the E string, ${os} at ${rate} Hz: ${level} dBFS "
                                        "RMS, under the last key alone at ${own}: a note was choked")
                endif()
                message(STATUS "${mode} ${dir}, ${os} at ${rate} Hz: ${peak} dBFS (alone ${ref}), "
                               "RMS ${level} (last key alone ${own})")
            endforeach()
        endforeach()
    endforeach()
endforeach()

# Volume at its minimum is off.
measure("\"seconds\":2,\"notes\":[{\"key\":40,\"velocity\":1.0,\"start_s\":0,\"length_s\":1}],\"patch\":{\"params\":{\"volume\":-48}}" json silent)
string(JSON peak GET "${json}" signals 0 peak_dbfs)
string(REGEX REPLACE "\\..*" "" peak "${peak}")
if(peak GREATER -150)
    message(FATAL_ERROR "at Volume's minimum a note still peaks at ${peak} dBFS")
endif()
message(STATUS "Volume at its minimum: silent")
