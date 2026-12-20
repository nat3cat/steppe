# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (c) 2026 Supple Audio
# Keep the copies used by a linked build and an installed studio identical.
# The repository guide links to the originals alongside their session builders.
set(source "${CMAKE_CURRENT_LIST_DIR}/..")
if(NOT IS_ABSOLUTE "${dest}")
  message(FATAL_ERROR "Pass the skill staging directory with -Ddest=...")
endif()
file(COPY "${source}/skill/" DESTINATION "${dest}")
set(guide "${dest}/guides/music-code-examples.md")
file(READ "${guide}" text)
foreach(example IN ITEMS stolen-eighth.lua glasshouse/mouth.lua
                         house-on-the-water/skater.lua house-on-the-water/water-piano.lua
                         house-on-the-water/water-piano.instrument show-of-hands/ovation.instrument
                         nobody-moves/hush.instrument nobody-moves/hush.lua nobody-moves/pressure.lua
                         rainbell/rainbell.lua afterimage/afterimage.lua threadwood/threadwood.lua
                         ripple-loom/wheel.cpp ripple-loom/reed.lua ripple-loom/answer.lua)
  configure_file("${source}/docs/demos/${example}" "${dest}/examples/${example}" COPYONLY)
  string(REPLACE "../../docs/demos/${example}" "../examples/${example}" text "${text}")
endforeach()
if(text MATCHES "[.][.]/[.][.]/docs/demos/")
  message(FATAL_ERROR "A music-code example is missing from the agent skill")
endif()
file(WRITE "${guide}" "${text}")
