cmake_minimum_required(VERSION 3.27)

# A plugin built from its DSP script: product/ says what it is, framework/
# and suite/ build it. This file only has to exist because project() must be
# called from the top-level CMakeLists.txt.
include(product/product.cmake)
include(framework/cmake/Prelude.cmake)

if (APPLE)
    project(${PRODUCT_CODE} VERSION ${PRODUCT_VERSION} LANGUAGES C CXX OBJC OBJCXX)
else()
    project(${PRODUCT_CODE} VERSION ${PRODUCT_VERSION} LANGUAGES C CXX)
endif()

include(framework/cmake/Framework.cmake)
