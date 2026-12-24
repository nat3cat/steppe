# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Supple Audio
# The framework's sources by part, for whoever builds it: a product
# (Framework.cmake), or a tree of several plugins with targets of its own.
# SUPPLE_FRAMEWORK is the framework's folder.

# Round the scale before adding the minimum. A fused multiply-add here
# turns a normalized unity gain into a small but nonzero trim on Arm.
if (MSVC AND CMAKE_CXX_COMPILER_ID STREQUAL "Clang")
    set_property(SOURCE ${SUPPLE_FRAMEWORK}/core/Param.cpp APPEND PROPERTY COMPILE_OPTIONS /clang:-ffp-contract=off)
elseif (NOT MSVC)
    set_property(SOURCE ${SUPPLE_FRAMEWORK}/core/Param.cpp APPEND PROPERTY COMPILE_OPTIONS -ffp-contract=off)
endif()

set(SUPPLE_PLUGIN_SOURCES Plugin.cpp PluginFactory.cpp PluginGui.cpp PluginParams.cpp PluginPorts.cpp
    PresetDiscovery.cpp)
list(TRANSFORM SUPPLE_PLUGIN_SOURCES PREPEND "${SUPPLE_FRAMEWORK}/plugin/")
set(SUPPLE_GUI_SOURCES AutoEditor.cpp EditorBase.cpp Fonts.cpp Gui.cpp NativeFiles.cpp Offscreen.cpp Ui.cpp
    UiInput.cpp UiMenus.cpp UiPresets.cpp UiText.cpp Widgets.cpp Window.cpp)
list(TRANSFORM SUPPLE_GUI_SOURCES PREPEND "${SUPPLE_FRAMEWORK}/gui/")
