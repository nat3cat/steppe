# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Supple Audio
# All scripts and the player use the same runtime, editor and CLAP implementation.
# Compile them once and link each product's catalog, assets and layer into
# a separate module. No shared library has to be installed alongside it.
add_executable(stock-catalog catalog.cpp)
target_link_libraries(stock-catalog PRIVATE supple::script-compiler)
supple_target_defaults(stock-catalog)

set(SUPPLE_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/../template")
set(SUPPLE_FRAMEWORK "${SUPPLE_ROOT}/framework")
set(SUPPLE_SUITE "${CMAKE_CURRENT_SOURCE_DIR}/../suite")
set(product_files "${SUPPLE_SUITE}/export/product")
set(SUPPLE_BUILD_PLUGIN ON)
set(SUPPLE_BUILD_VST3 ${SUPPLE_PLUGIN_VST3})
if(SUPPLE_PACKAGE_ONLY)
  set(SUPPLE_BUILD_VST3 OFF)
endif()
set(SUPPLE_METAL OFF)
set(CMAKE_POSITION_INDEPENDENT_CODE ON)
set(CMAKE_C_VISIBILITY_PRESET hidden)
set(CMAKE_CXX_VISIBILITY_PRESET hidden)
set(CMAKE_VISIBILITY_INLINES_HIDDEN ON)
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
if(APPLE)
  set(SUPPLE_METAL ON)
  set(CMAKE_OBJC_VISIBILITY_PRESET hidden)
  set(CMAKE_OBJCXX_VISIBILITY_PRESET hidden)
endif()

# Only RT and thread sanitizers have to instrument plug-in modules too.
function(supple_sanitize target)
  if(SUPPLE_SANITIZE MATCHES "^(thread|realtime)$")
    target_compile_options(${target} PRIVATE ${_supple_sanitize_flags})
    target_link_options(${target} PRIVATE ${_supple_sanitize_flags})
    if(SUPPLE_SANITIZE STREQUAL "realtime")
      target_compile_definitions(${target} PRIVATE SUPPLE_RTSAN=1)
      if(UNIX AND NOT APPLE)
        # The host supplies the RTSan runtime to the modules it loads.
        get_target_property(type ${target} TYPE)
        if(type STREQUAL "EXECUTABLE")
          target_link_options(${target} PRIVATE -rdynamic)
        elseif(type MATCHES "^(MODULE|SHARED)_LIBRARY$")
          target_link_libraries(${target} PRIVATE "-Wl,-z,undefs")
        endif()
      endif()
    endif()
  endif()
endfunction()

function(supple_defaults target)
  target_compile_options(${target} PRIVATE ${_supple_frame_pointer_flags})
  if(MSVC)
    target_compile_options(${target} PRIVATE /utf-8)
  else()
    target_compile_options(${target} PRIVATE -Wall -Wextra -Wpedantic)
  endif()
  supple_sanitize(${target})
endfunction()

# Use the template's dependency pins, wrapper patches, fonts and native backends.
set(FETCHCONTENT_FULLY_DISCONNECTED ON)
set(tp "${PROJECT_SOURCE_DIR}/third_party")
foreach(dep clap clap-wrapper pugl nanovg nanovg_metal nanosvg)
  string(TOUPPER "${dep}" upper)
  set(FETCHCONTENT_SOURCE_DIR_${upper} "${tp}/${dep}")
endforeach()
set(FETCHCONTENT_SOURCE_DIR_DR_LIBS "${tp}/dr_libs/include")
set(AUDIOUNIT_SDK_ROOT "${tp}/AudioUnitSDK-1.1.0")
include("${SUPPLE_FRAMEWORK}/cmake/Dependencies.cmake")
find_package(Threads REQUIRED)

set(fw "${SUPPLE_FRAMEWORK}")
add_library(product-core STATIC
  ${fw}/core/Catalog.cpp
  ${fw}/core/Files.cpp
  ${fw}/core/PresetLibrary.cpp
  ${fw}/dsp/AudioFile.cpp)
target_include_directories(product-core PUBLIC ${fw} ${CMAKE_CURRENT_SOURCE_DIR} ${product_files})
target_link_libraries(product-core PUBLIC supple-drlibs Threads::Threads)
supple_defaults(product-core)
supple_hot_sources(${fw}/core/Definition.cpp
  ${SUPPLE_SUITE}/glue/src/script_files.cpp ${SUPPLE_SUITE}/runtime/src/runtime.cpp)
add_library(product-impl STATIC ${fw}/plugin/Plugin.cpp ${fw}/plugin/PresetDiscovery.cpp)
target_link_libraries(product-impl PUBLIC product-core clap)
target_include_directories(product-impl PRIVATE ${clap-wrapper_SOURCE_DIR}/include)
target_compile_definitions(product-impl PUBLIC SUPPLE_WITH_GUI=$<BOOL:${SUPPLE_BUILD_GUI}>)
supple_defaults(product-impl)

# The framework's editor code on top of `core`, which chooses the product.
function(framework_gui target core)
  set(gui "${fw}/gui")
  add_library(${target} STATIC
    ${gui}/AutoEditor.cpp
    ${gui}/EditorBase.cpp
    ${gui}/Fonts.cpp
    ${gui}/Gui.cpp
    ${gui}/Images.cpp
    ${gui}/NativeFiles.cpp
    ${gui}/Offscreen.cpp
    ${gui}/Ui.cpp
    ${gui}/Widgets.cpp
    ${gui}/Window.cpp)
  target_link_libraries(${target} PUBLIC ${core} supple-fonts supple-nanosvg supple-nanovg ${CMAKE_DL_LIBS})
  target_compile_definitions(${target} PUBLIC SUPPLE_METAL=$<BOOL:${SUPPLE_METAL}>)
  if(APPLE)
    target_sources(${target} PRIVATE ${gui}/NativeFilesMac.mm ${gui}/CanvasMetal.m)
    set_source_files_properties(${gui}/NativeFilesMac.mm ${gui}/CanvasMetal.m PROPERTIES COMPILE_OPTIONS -fno-objc-arc)
    target_include_directories(${target} SYSTEM PRIVATE ${pugl_SOURCE_DIR}/include
      ${nanovg_metal_SOURCE_DIR}/src)
    target_compile_definitions(${target} PRIVATE PUGL_STATIC)
    # Objective-C classes must have a different prefix in every module.
    set_target_properties(supple-pugl supple-nanovg-mtl PROPERTIES EXCLUDE_FROM_ALL TRUE)
  else()
    target_sources(${target} PRIVATE ${gui}/CanvasGL.c)
    target_link_libraries(${target} PUBLIC supple-pugl)
    if(WIN32)
      target_link_libraries(${target} PUBLIC ole32 shell32 uuid)
    endif()
  endif()
  supple_defaults(${target})
endfunction()
if(SUPPLE_BUILD_GUI)
  framework_gui(product-gui product-core)
  target_link_libraries(product-impl PUBLIC product-gui)
endif()
# The Windows CLAPs use the static CRT. ASan/UBSan instrument only the host.
# Share everything the host already compiled when the ABI and flags match.
if(MSVC OR SUPPLE_SANITIZE MATCHES "address|undefined")
  target_sources(product-core PRIVATE ${fw}/core/Param.cpp ${fw}/core/Definition.cpp)
else()
  set_target_properties(tp-mir PROPERTIES C_VISIBILITY_PRESET hidden)
  set_target_properties(core-base core-json PROPERTIES CXX_VISIBILITY_PRESET hidden VISIBILITY_INLINES_HIDDEN ON)
  add_library(suite-runtime ALIAS script-runtime)
  add_library(suite-compiler ALIAS script-compiler)
  target_link_libraries(product-core PUBLIC supple::suite-semantic)
endif()
include("${SUPPLE_SUITE}/suite.cmake")
if(NOT TARGET suite-compiler)
  include("${SUPPLE_SUITE}/compiler/Compiler.cmake")
  supple_player_compiler()
endif()
add_library(stock-layer OBJECT ${product_files}/Layer.cpp)
target_link_libraries(stock-layer PRIVATE product-impl)
supple_defaults(stock-layer)

# Use the same product notices and license as a standalone build.
set(stage "${CMAKE_BINARY_DIR}/plugins/clap")
set(license "${SUPPLE_ROOT}/LICENSE")
function(module_notices output source)
  set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS ${fw}/NOTICES.txt ${source}/NOTICES.txt)
  file(READ "${fw}/NOTICES.txt" framework_notices)
  file(READ "${source}/NOTICES.txt" suite_notices)
  file(CONFIGURE OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/${output}"
       CONTENT "${framework_notices}\n\n${suite_notices}" @ONLY)
endfunction()
module_notices(NOTICES.txt "${product_files}")
module_notices(Player-NOTICES.txt "${SUPPLE_SUITE}/player")

# Embed factory samples as ordinary object files. Their lengths come from
# Bin2c's output so replacing a sample needs no CMake reconfigure.
function(stock_assets target folder)
  file(GLOB samples CONFIGURE_DEPENDS "${folder}/samples/*.flac")
  set(table "#include \"core/Assets.h\"\n")
  set(entries "")
  set(i 0)
  foreach(sample IN LISTS samples)
    set(symbol supple_asset_${i})
    set(source "${CMAKE_CURRENT_BINARY_DIR}/${target}/${symbol}.c")
    add_custom_command(OUTPUT "${source}"
      COMMAND ${CMAKE_COMMAND} "-DINPUT=${sample}" "-DOUTPUT=${source}" -DSYMBOL=${symbol} -P ${fw}/cmake/Bin2c.cmake
      DEPENDS "${sample}" ${fw}/cmake/Bin2c.cmake VERBATIM)
    target_sources(${target} PRIVATE "${source}")
    get_filename_component(file "${sample}" NAME)
    string(APPEND table "extern \"C\" const unsigned char ${symbol}[];\nextern \"C\" const size_t ${symbol}_size;\n")
    string(APPEND entries "    {\"${file}\", ${symbol}, ${symbol}_size},\n")
    math(EXPR i "${i} + 1")
  endforeach()
  if(NOT samples)
    set(entries "    {},\n")
  endif()
  set(source "${CMAKE_CURRENT_BINARY_DIR}/${target}/assets.cpp")
  file(CONFIGURE OUTPUT "${source}" CONTENT
    "${table}const supple_asset supple_assets[] = {\n${entries}};\nconst size_t supple_asset_count = ${i};\n" @ONLY)
  target_sources(${target} PRIVATE "${source}")
endfunction()

function(stock_plugin artifact knob)
  string(TOLOWER "${artifact}" name)
  set(target "stock-${name}")
  if(name STREQUAL "player")
    set(folder "${SUPPLE_SUITE}/player")
    include("${folder}/product.cmake")
    set(artifact "${PRODUCT_NAME}")
    set(version "${PRODUCT_VERSION}")
    set(notices "${CMAKE_CURRENT_BINARY_DIR}/Player-NOTICES.txt")
    set(info "${CMAKE_CURRENT_BINARY_DIR}/PlayerInfo.cpp")
    file(CONFIGURE OUTPUT "${info}" CONTENT [=[
#include "ProductInfo.h"
namespace product::info {
const char* const kName = "@PRODUCT_NAME@";
const char* const kVendor = "@PRODUCT_VENDOR@";
}
]=] @ONLY)
    add_library(${target} OBJECT "${folder}/Catalog.cpp" "${folder}/Layer.cpp" "${info}")
    target_include_directories(${target} PUBLIC "${folder}")
    target_link_libraries(${target} PUBLIC suite-compiler ${CMAKE_DL_LIBS})
  else()
    set(PRODUCT_ID "com.suppleaudio.${name}")
    set(version "1.0.0")
    set(folder "${CMAKE_CURRENT_SOURCE_DIR}/../${name}")
    set(notices "${CMAKE_CURRENT_BINARY_DIR}/NOTICES.txt")
    set(script "${folder}/script/${name}.cpp")
    # Beside the catalog, the script whole: with the text of what it includes.
    set(catalog "${CMAKE_CURRENT_BINARY_DIR}/${target}/Catalog.cpp")
    set(whole "${CMAKE_CURRENT_BINARY_DIR}/${target}/${name}.cpp")
    set(input "${product_files}/Catalog.cpp.in")
    add_custom_command(OUTPUT "${catalog}" "${whole}"
      COMMAND stock-catalog "${script}" "${input}" "${catalog}" "${artifact}" "${PRODUCT_ID}" "${version}"
      DEPENDS stock-catalog "${input}" "${script}" DEPFILE "${catalog}.d" VERBATIM)
    add_library(${target} OBJECT "${catalog}")
    target_include_directories(${target} PRIVATE "${folder}")
    # Every consumer of the catalog needs its layer, including processor
    # tests when the linker pulls in the framework's plug-in entry points.
    if(EXISTS "${folder}/Layer.cpp")
      target_sources(${target} PRIVATE "${folder}/Layer.cpp")
    else()
      target_sources(${target} INTERFACE $<TARGET_OBJECTS:stock-layer>)
    endif()
  endif()
  target_link_libraries(${target} PUBLIC product-impl)
  supple_defaults(${target})
  if(NOT name STREQUAL "player")
    supple_compile_options(${target} PRIVATE -ffp-contract=off -fwrapv -Wno-missing-braces ${_supple_kernel_flags})
  endif()
  stock_assets(${target} "${folder}")
  if(APPLE AND SUPPLE_BUILD_GUI)
    supple_pugl(${target}-pugl ON)
    add_library(${target}-metal STATIC ${nanovg_metal_SOURCE_DIR}/src/nanovg_mtl.m)
    target_include_directories(${target}-metal SYSTEM PRIVATE ${nanovg_metal_SOURCE_DIR}/src)
    target_link_libraries(${target}-metal PUBLIC supple-nanovg "-framework Metal" "-framework QuartzCore")
    supple_vendored(${target}-metal)
    supple_objc_prefix(${target}-metal)
    target_link_libraries(${target} PUBLIC ${target}-pugl ${target}-metal)
  endif()

  set(output "${CMAKE_BINARY_DIR}/plugins/${name}/plugins")
  set(formats CLAP)
  if(SUPPLE_BUILD_VST3)
    list(APPEND formats VST3)
    # The wrapper accepts a pre-existing library. All stock targets use
    # the same note-expression policy and derive the TUID from the CLAP.
    set(wrapper ${target}_vst3-clap-wrapper-vst3-lib)
    if(stock_vst_wrapper)
      add_library(${wrapper} ALIAS ${stock_vst_wrapper})
    else()
      set(stock_vst_wrapper ${wrapper} PARENT_SCOPE)
    endif()
  endif()
  make_clapfirst_plugins(TARGET_NAME ${target} IMPL_TARGET ${target} OUTPUT_NAME "${artifact}"
    ENTRY_SOURCE "${fw}/plugin/Entry.cpp" BUNDLE_IDENTIFIER "${PRODUCT_ID}" BUNDLE_VERSION "${version}"
    COPY_AFTER_BUILD FALSE PLUGIN_FORMATS ${formats} ASSET_OUTPUT_DIRECTORY "${output}")
  set(clap "${stage}/${artifact}.clap")
  set_property(GLOBAL APPEND PROPERTY SUPPLE_STAGED_PLUGINS "${artifact}")
  foreach(format IN LISTS formats)
    string(TOLOWER "${format}" ext)
    set(module ${target}_${ext})
    supple_sanitize(${module})
    if(UNIX AND NOT APPLE)
      set(map "${fw}/cmake/exports-${ext}.map")
      target_link_options(${module} PRIVATE "LINKER:--version-script=${map}")
      set_property(TARGET ${module} APPEND PROPERTY LINK_DEPENDS "${map}")
    endif()
  endforeach()
  set_target_properties(${target}_clap PROPERTIES LIBRARY_OUTPUT_DIRECTORY "${stage}")
  # A bundle must carry its own notices when copied out of the build tree.
  # File outputs also restage a notice edited without relinking a module.
  set(destinations "${stage}/${artifact}-")
  if(APPLE)
    list(APPEND destinations "${clap}/Contents/Resources/")
  endif()
  if(SUPPLE_BUILD_VST3)
    if(WIN32)
      set_target_properties(${target}_vst3 PROPERTIES LIBRARY_OUTPUT_DIRECTORY "${output}")
      list(APPEND destinations "${output}/${artifact}-")
    else()
      list(APPEND destinations "${output}/${artifact}.vst3/Contents/Resources/")
    endif()
  endif()
  set(legal)
  foreach(prefix IN LISTS destinations)
    list(APPEND legal "${prefix}LICENSE.txt" "${prefix}NOTICES.txt")
    add_custom_command(OUTPUT "${prefix}LICENSE.txt" "${prefix}NOTICES.txt"
      COMMAND ${CMAKE_COMMAND} -E copy_if_different "${license}" "${prefix}LICENSE.txt"
      COMMAND ${CMAKE_COMMAND} -E copy_if_different "${notices}" "${prefix}NOTICES.txt"
      DEPENDS "${license}" "${notices}" VERBATIM)
  endforeach()
  add_custom_target(plugin-${name} ALL DEPENDS ${target}_all ${legal})
  if(SUPPLE_BUILD_TESTS)
    stock_tests(${name} "${PRODUCT_ID}" "${knob}" ${ARGN})
  endif()
endfunction()

if(SUPPLE_BUILD_TESTS)
  include(Tests.cmake)
endif()

# Product name, and the knob and optional latency control to exercise in the host.
stock_plugin(Yarrow "Output")
stock_plugin(Sundew "Output" LATENCY "Lookahead")
stock_plugin(Treeline "Gain")
stock_plugin(Gorse "Output")
stock_plugin(Hickory "Gain")
stock_plugin(Sorrel "Threshold" LATENCY "Lookahead")
stock_plugin(Teasel "Drive" LATENCY "Quality")
stock_plugin(Bracken "Output")
stock_plugin(Ghyll "Room Width")
stock_plugin(Lichen "Target" TRANSPARENT)
stock_plugin(Marram "Osc 1 Level" INSTRUMENT LATENCY "Oversampling")
stock_plugin(Withy "Delay")
stock_plugin(Pollia "Output")
stock_plugin(Umber "Drive" LATENCY "Latency")
stock_plugin(Sedge "Tolerance" TRANSPARENT)
stock_plugin(Gain "Gain")
stock_plugin(Hornbeam "Gain" LATENCY "Quality")
stock_plugin(Coppice "Gain" INSTRUMENT LATENCY "Oversampling")
stock_plugin(Pollard "Pad 1 Level" INSTRUMENT LATENCY "Oversampling")
stock_plugin(Drumlin "Kick Level" INSTRUMENT)
stock_plugin(Alder "Volume" INSTRUMENT LATENCY "Oversampling")
stock_plugin(Rowan "Drive" INSTRUMENT LATENCY "Oversampling")
stock_plugin(Larch "Volume" INSTRUMENT)
stock_plugin(Spruce "Volume" INSTRUMENT)
stock_plugin(Player "Gain")
