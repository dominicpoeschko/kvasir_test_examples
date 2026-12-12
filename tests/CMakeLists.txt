cmake_minimum_required(VERSION 3.28)

# A host build of what in common/ does not need the chip: Units.hpp (the ADC conversions, the barometric formula, the
# UART wire time) and AssertMessage.hpp, checked against numbers computed independently in units_test.cpp. Standalone,
# not part of the firmware trees:
#
# cmake -S tests -B build_host && cmake --build build_host && ctest --test-dir build_host
#
# clang++ on PATH (the same clang the firmware is built with, here targeting the host) and the system C++ library.
# mp-units is fetched exactly as the top-level CMakeLists.txt fetches it, hosted rather than freestanding since the host
# has an operating system. The firmware's compiler is clang; the host test wants the same one so the warning set and the
# constexpr evaluation match what the examples see. Chosen here, before project(), unless the caller named one (CXX or
# -DCMAKE_CXX_COMPILER); a system whose default c++ is g++ still works, with g++'s warning set instead.
if(NOT CMAKE_CXX_COMPILER AND NOT DEFINED ENV{CXX})
    find_program(_clangxx clang++)
    if(_clangxx)
        set(CMAKE_CXX_COMPILER "${_clangxx}")
    endif()
endif()
project(test_examples_host_tests LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 26)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

# The device package's quantities (kvasir/Devices/Quantities.hpp), which Units.hpp aliases as HW::Units. A sibling
# checkout, like the firmware build's.
if(NOT KVASIR_DEVICES_ROOT)
    get_filename_component(KVASIR_DEVICES_ROOT "${CMAKE_CURRENT_LIST_DIR}/../../kvasir_devices" ABSOLUTE)
endif()
if(NOT EXISTS "${KVASIR_DEVICES_ROOT}/src/kvasir/Devices/Quantities.hpp")
    message(FATAL_ERROR "KVASIR_DEVICES_ROOT=${KVASIR_DEVICES_ROOT} has no src/kvasir/Devices/Quantities.hpp")
endif()

include(FetchContent)
set(MP_UNITS_API_CONTRACTS
    "NONE"
    CACHE STRING "" FORCE)
set(MP_UNITS_API_NATURAL_UNITS
    OFF
    CACHE BOOL "" FORCE)
set(MP_UNITS_BUILD_CXX_MODULES
    OFF
    CACHE BOOL "" FORCE)
set(MP_UNITS_BUILD_INSTALL
    OFF
    CACHE BOOL "" FORCE)
FetchContent_Declare(
    mp-units
    GIT_REPOSITORY https://github.com/mpusz/mp-units.git
    GIT_TAG v2.5.0
    GIT_SHALLOW ON
    SOURCE_SUBDIR src
    PATCH_COMMAND git apply --reverse --check ${CMAKE_CURRENT_LIST_DIR}/../mp-units.patch || git apply
                  ${CMAKE_CURRENT_LIST_DIR}/../mp-units.patch
    UPDATE_DISCONNECTED ON)
FetchContent_MakeAvailable(mp-units)

foreach(_t mp-units-core mp-units-systems)
    if(TARGET ${_t})
        get_target_property(_dirs ${_t} INTERFACE_INCLUDE_DIRECTORIES)
        if(_dirs)
            target_include_directories(${_t} SYSTEM INTERFACE ${_dirs})
        endif()
    endif()
endforeach()

enable_testing()

add_executable(units_test units_test.cpp)
target_include_directories(units_test PRIVATE ${CMAKE_CURRENT_LIST_DIR}/../common)
target_include_directories(units_test SYSTEM PRIVATE ${KVASIR_DEVICES_ROOT}/src)
target_link_libraries(units_test PRIVATE mp-units::mp-units)
# The firmware's warning set (the SDK turns these same ones off), minus what only the freestanding build turns off;
# -Wdouble-promotion because the test compares the float quantities against double formulas.
if(CMAKE_CXX_COMPILER_ID STREQUAL "GNU")
    target_compile_options(units_test PRIVATE -Wall -Wextra -Wconversion -pedantic-errors)
else()
    target_compile_options(
        units_test
        PRIVATE -Weverything
                -Wno-c++98-compat
                -Wno-c++98-compat-pedantic
                -Wno-c++20-compat
                -Wno-pre-c2x-compat
                -Wno-padded
                -Wno-float-equal
                -Wno-double-promotion
                -Wno-unsafe-buffer-usage
                -Wno-unknown-warning-option
                -pedantic-errors
                # clang's [[clang::lifetimebound]] suggestions, off as in the firmware
                # (Kvasir_SDK/cmake/kvasir_warnings.cmake); the dangling checks stay on
                -Wno-lifetime-safety-intra-tu-suggestions
                -Wno-lifetime-safety-intra-tu-constructor-suggestions)
endif()
add_test(NAME units_test COMMAND units_test)

# aglio_usb_host: the PC's end of examples/219_aglio_usb (every type aglio serializes, board <-> host over the board's
# USB serial port). Built here because it is host code; its ctest runs it without a board, against the board's own logic
# (examples/219_aglio_usb/Device.hpp). aglio: the sibling checkout, else fetched; it takes this tree's mp-units.
if(NOT DEFINED FETCHCONTENT_SOURCE_DIR_AGLIO AND EXISTS ${CMAKE_CURRENT_LIST_DIR}/../../aglio/CMakeLists.txt)
    set(FETCHCONTENT_SOURCE_DIR_AGLIO ${CMAKE_CURRENT_LIST_DIR}/../../aglio)
endif()
set(AGLIO_USE_MP_UNITS
    ON
    CACHE BOOL "" FORCE)
FetchContent_Declare(
    aglio
    GIT_REPOSITORY https://github.com/dominicpoeschko/aglio.git
    GIT_TAG master
    SYSTEM)
FetchContent_MakeAvailable(aglio)

add_executable(aglio_usb_host ${CMAKE_CURRENT_LIST_DIR}/../examples/219_aglio_usb/host/main.cpp)
target_link_libraries(aglio_usb_host PRIVATE aglio::aglio mp-units::mp-units)
if(CMAKE_CXX_COMPILER_ID STREQUAL "GNU")
    target_compile_options(aglio_usb_host PRIVATE -Wall -Wextra -Wconversion -pedantic-errors)
else()
    target_compile_options(
        aglio_usb_host
        PRIVATE -Weverything
                -Wno-c++98-compat
                -Wno-c++98-compat-pedantic
                -Wno-c++20-compat
                -Wno-pre-c2x-compat
                -Wno-padded
                -Wno-unsafe-buffer-usage
                -Wno-unknown-warning-option
                -pedantic-errors
                -Wno-lifetime-safety-intra-tu-suggestions
                -Wno-lifetime-safety-intra-tu-constructor-suggestions)
endif()
add_test(NAME aglio_usb_loopback COMMAND aglio_usb_host --loopback)
