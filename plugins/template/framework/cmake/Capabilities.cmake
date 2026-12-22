# What the build has to know about the plugin that its script says when it
# runs (core/Definition.h): PRODUCT_KIND, for the Audio Unit's type, and
# PRODUCT_CHANNELS, for the layouts host-smoke tests.
#
#   PRODUCT_KIND      effect | instrument | note-effect
#   PRODUCT_CHANNELS  the main bus's widths, 1 to 64; none for a note effect

if (PRODUCT_KIND STREQUAL "instrument")
    set(au_type "aumu")  # a music device
elseif (PRODUCT_KIND STREQUAL "note-effect")
    set(au_type "aumi")  # a MIDI processor
else()
    set(au_type "aufx")
endif()

if (PRODUCT_KIND STREQUAL "note-effect")
    if (NOT "${PRODUCT_CHANNELS}" STREQUAL "")
        message(FATAL_ERROR "A note effect has no audio: leave PRODUCT_CHANNELS unset")
    endif()
    set(SUPPLE_LAYOUTS none)
else()
    set(SUPPLE_LAYOUTS ${PRODUCT_CHANNELS})
endif()
foreach(channels ${PRODUCT_CHANNELS})
    if (NOT channels MATCHES "^[0-9]+$" OR channels LESS 1 OR channels GREATER 64)
        message(FATAL_ERROR "PRODUCT_CHANNELS: '${channels}' is not a width from 1 to 64")
    endif()
endforeach()
