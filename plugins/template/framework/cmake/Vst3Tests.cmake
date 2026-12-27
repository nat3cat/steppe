# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Supple Audio
#
# supple_vst3_test(<target> <source>): a test that hosts a built VST3
# (test/vst3_host.h). A host needs the SDK's interface IDs and nothing else of
# it. No target is made where the SDK isn't known.
function(supple_vst3_test target source)
    set(sdk "${CPM_PACKAGE_vst3sdk_SOURCE_DIR}")
    if (NOT sdk)
        set(sdk "${VST3_SDK_ROOT}")  # vendored
    endif()
    if (NOT sdk OR NOT EXISTS "${sdk}/pluginterfaces/base/funknown.cpp")
        return()
    endif()
    if (NOT TARGET supple-vst3-iids)
        add_library(supple-vst3-iids OBJECT ${sdk}/pluginterfaces/base/funknown.cpp
            ${sdk}/pluginterfaces/base/coreiids.cpp ${sdk}/public.sdk/source/vst/vstinitiids.cpp)
        target_include_directories(supple-vst3-iids SYSTEM PRIVATE ${sdk})
        target_compile_options(supple-vst3-iids PRIVATE -w)
        supple_sanitize(supple-vst3-iids)
    endif()
    add_executable(${target} ${SUPPLE_FRAMEWORK}/test/${source} $<TARGET_OBJECTS:supple-vst3-iids>)
    target_include_directories(${target} SYSTEM PRIVATE ${sdk})
    target_include_directories(${target} PRIVATE ${SUPPLE_FRAMEWORK}/test)
    target_link_libraries(${target} PRIVATE ${CMAKE_DL_LIBS})
    supple_defaults(${target})
    # The SDK's interfaces have no virtual destructors, by design.
    target_compile_options(${target} PRIVATE -Wno-non-virtual-dtor)
endfunction()
