cmake_minimum_required(VERSION 3.28)

# Kvasir_SDK: KVASIR_ROOT (variable or environment), else the checkout next to this repository, else fetched. The chip
# package and kvasir_devices are found once the board is known (kvasir_locate below, Kvasir_SDK
# cmake/kvasir_locate.cmake): the variable, else (RP2350 boards: $CHIP_ROOT; RP2040 boards: $CHIP_ROOT_RP2040) the
# checkout next to the SDK, else fetched.
if(NOT KVASIR_ROOT AND DEFINED ENV{KVASIR_ROOT})
    set(KVASIR_ROOT "$ENV{KVASIR_ROOT}")
endif()
if(NOT KVASIR_ROOT AND EXISTS "${CMAKE_CURRENT_LIST_DIR}/../Kvasir_SDK/cmake/kvasir_locate.cmake")
    get_filename_component(KVASIR_ROOT "${CMAKE_CURRENT_LIST_DIR}/../Kvasir_SDK" ABSOLUTE)
elseif(NOT KVASIR_ROOT)
    include(FetchContent)
    FetchContent_Declare(
        kvasir_sdk
        GIT_REPOSITORY https://github.com/kvasir-io/Kvasir_SDK.git
        GIT_TAG master
        GIT_SHALLOW TRUE
        GIT_SUBMODULES "" SOURCE_SUBDIR fetch-only)
    FetchContent_MakeAvailable(kvasir_sdk)
    set(KVASIR_ROOT "${kvasir_sdk_SOURCE_DIR}")
endif()
include("${KVASIR_ROOT}/cmake/kvasir_locate.cmake")

# ---- the board, and with it the chip ---------------------------------------------------------------------------
#
# feather_rp2350 (default): Adafruit Feather RP2350 with HSTX. pico2_w5500: a Pico 2 on the c001 breakout with a W5500
# on SPI0, the board wiznet_playground runs on. pico2_w: a Pico 2 W, whose CYW43439 radio is the net examples' link
# (kvasir/Net/drivers/Cyw43). pico: a Raspberry Pi Pico (RP2040) on the same c001 breakout with the W5500. pico_w: a
# Raspberry Pi Pico W (RP2040), the radio as the link. common/kvasir_config.hpp includes the board header
# EXAMPLES_BOARD_HEADER names, common/Board.hpp its pin table; every example builds for each, except that the RP2040
# boards skip the examples whose block the RP2040 does not have (RP2350_ONLY below) and the four wifi_* examples exist
# for the two radio boards alone.
#
# The RP2040 boards build against the chip_rp2040 package, a sibling checkout next to the SDK: CHIP_ROOT has to be known
# before kvasir.cmake is included, which is why the board is chosen this early.
set(EXAMPLES_BOARD
    "feather_rp2350"
    CACHE STRING
          "Which board the examples are built for: feather_rp2350, pico2_w5500, pico2_w, rp2350b, pico or pico_w")
set_property(
    CACHE EXAMPLES_BOARD
    PROPERTY STRINGS
             feather_rp2350
             pico2_w5500
             pico2_w
             rp2350b
             pico
             pico_w)
set(EXAMPLES_CHIP_RP2040 OFF)
set(EXAMPLES_CHIP_RP2350B OFF)
set(EXAMPLES_BOARD_WIFI OFF)
# The one thing the sources learn from CMake about the board: which header common/Board.hpp includes. The board header
# holds the board's constants (HW::Board::Wifi, FlashBytes, ...); the chip (Kvasir::Chip::part) comes from the chip
# package, which the board picks here: CHIP_ROOT, and on the RP2350 the part (KVASIR_RP2350_MPU, FORCEd so a tree that
# switches its board switches the part too). The CMake variables above stay for what only the configure can decide:
# which examples are in the tree (RP2350_ONLY, RP2350B_ONLY, the wifi_* four).
if(EXAMPLES_BOARD STREQUAL "feather_rp2350")
    set(EXAMPLES_BOARD_HEADER "boards/FeatherRp2350.hpp")
    set(KVASIR_RP2350_MPU
        RP2350A
        CACHE STRING "Which RP2350: RP2350A (QFN-60) or RP2350B (QFN-80)" FORCE)
elseif(EXAMPLES_BOARD STREQUAL "pico2_w5500")
    set(EXAMPLES_BOARD_HEADER "boards/Pico2W5500.hpp")
    set(KVASIR_RP2350_MPU
        RP2350A
        CACHE STRING "Which RP2350: RP2350A (QFN-60) or RP2350B (QFN-80)" FORCE)
elseif(EXAMPLES_BOARD STREQUAL "pico2_w")
    set(EXAMPLES_BOARD_HEADER "boards/Pico2W.hpp")
    set(KVASIR_RP2350_MPU
        RP2350A
        CACHE STRING "Which RP2350: RP2350A (QFN-60) or RP2350B (QFN-80)" FORCE)
    set(EXAMPLES_BOARD_WIFI ON)
elseif(EXAMPLES_BOARD STREQUAL "rp2350b")
    set(EXAMPLES_BOARD_HEADER "boards/Rp2350bGeneric.hpp")
    set(KVASIR_RP2350_MPU
        RP2350B
        CACHE STRING "Which RP2350: RP2350A (QFN-60) or RP2350B (QFN-80)" FORCE)
    set(EXAMPLES_CHIP_RP2350B ON)
elseif(EXAMPLES_BOARD STREQUAL "pico")
    set(EXAMPLES_BOARD_HEADER "boards/Pico.hpp")
    set(EXAMPLES_CHIP_RP2040 ON)
elseif(EXAMPLES_BOARD STREQUAL "pico_w")
    set(EXAMPLES_BOARD_HEADER "boards/PicoW.hpp")
    set(EXAMPLES_CHIP_RP2040 ON)
    set(EXAMPLES_BOARD_WIFI ON)
else()
    message(
        FATAL_ERROR
            "EXAMPLES_BOARD must be feather_rp2350, pico2_w5500, pico2_w, rp2350b, pico or pico_w, not '${EXAMPLES_BOARD}'"
    )
endif()
# The board header holds the chip and the board's constants (read by common/kvasir_config.hpp, before anything else),
# its pin table the same name with "Pins" (read by common/Board.hpp, after the drivers).
string(REGEX REPLACE "\\.hpp$" "Pins.hpp" EXAMPLES_BOARD_PINS_HEADER "${EXAMPLES_BOARD_HEADER}")
set(EXAMPLES_BOARD_DEFINE "EXAMPLES_BOARD_HEADER=\"${EXAMPLES_BOARD_HEADER}\""
                          "EXAMPLES_BOARD_PINS_HEADER=\"${EXAMPLES_BOARD_PINS_HEADER}\"")
# Extra compile options for every example, appended after the SDK's warning set: `just warnings-audit` sets one -W<name>
# at a time to find out which of the SDK's -Wno- suppressions the examples still need. Empty otherwise.
set(EXAMPLES_EXTRA_WARNINGS
    ""
    CACHE STRING "Compile options appended to every example after the SDK's flags (just warnings-audit)")
if(EXAMPLES_CHIP_RP2040)
    # Not USE_ENVIRONMENT: $CHIP_ROOT names the RP2350 package, and taking it would build an RP2040 board against the
    # RP2350 headers.
    if(NOT CHIP_ROOT AND DEFINED ENV{CHIP_ROOT_RP2040})
        set(CHIP_ROOT $ENV{CHIP_ROOT_RP2040})
    endif()
    kvasir_locate(SDK_SUBMODULES ALL CHIP chip_rp2040 DEVICES)
else()
    kvasir_locate(USE_ENVIRONMENT SDK_SUBMODULES ALL CHIP chip_rp2350 DEVICES)
endif()

include(${KVASIR_ROOT}/cmake/kvasir.cmake)

# The board's chip against the package's own identity (its kvasir_chip DEFINITIONS, what every TU gets), not a file in
# it
if(EXAMPLES_CHIP_RP2040)
    set(_examples_chip KVASIR_CHIP_RP2040)
else()
    set(_examples_chip KVASIR_CHIP_RP2350)
endif()
kvasir_chip_get(_examples_chip_ids DEFINITIONS)
if(NOT "${_examples_chip}=1" IN_LIST _examples_chip_ids)
    message(
        FATAL_ERROR "EXAMPLES_BOARD=${EXAMPLES_BOARD} needs the ${_examples_chip} chip package: CHIP_ROOT=${CHIP_ROOT} "
                    "defines ${_examples_chip_ids}")
endif()

project(
    "test_examples"
    VERSION 0.3.0
    DESCRIPTION "Kvasir on the RP2350 and the RP2040: small, self-contained examples, one executable each")

include(${KVASIR_ROOT}/cmake/util.cmake)
# the must-fail builds (188_two_main_tus_link, 190, 216): ctest --test-dir <tree> -L must_fail. Each builds a target in
# this tree: they share RESOURCE_LOCK tree_build, as two ninjas in one tree damage its .ninja_deps under ctest -j
enable_testing()

message(STATUS "test_examples: board ${EXAMPLES_BOARD}, chip package ${CHIP_ROOT}")

# ---- the drawing library and the OLED driver ---------------------------------------------------------------------
#
# gfx (the drawing library) is its own repository, resolved as a sibling checkout (GFX_ROOT); it brings mcufont's
# decoder along, a checked-in face (Sans14) and the AMOLED display driver, all on the gfx::gfx include path. The I2C
# OLEDs are chip descriptions in kvasir_devices that gfx::MonoFrame draws through.
#
# Optional: without a gfx checkout the examples that draw (add_example(... GFX)) are left out of the tree and everything
# else still builds. Point -DGFX_ROOT=<path> at one to get them back.
if(NOT GFX_ROOT)
    if(DEFINED ENV{GFX_ROOT})
        set(GFX_ROOT $ENV{GFX_ROOT})
    else()
        get_filename_component(GFX_ROOT "${CMAKE_CURRENT_LIST_DIR}/../gfx" ABSOLUTE)
    endif()
endif()
if(EXISTS "${GFX_ROOT}/CMakeLists.txt")
    set(EXAMPLES_HAVE_GFX ON)
    add_subdirectory(${GFX_ROOT} ${CMAKE_BINARY_DIR}/gfx_build)
    message(STATUS "test_examples: GFX_ROOT=${GFX_ROOT}")
else()
    set(EXAMPLES_HAVE_GFX OFF)
    message(STATUS "test_examples: no gfx checkout at GFX_ROOT=${GFX_ROOT} - the examples that draw are skipped")
endif()

# ---- physical quantities ------------------------------------------------------------------------------------------
#
# mp-units (https://github.com/mpusz/mp-units), fetched and pinned at v2.5.0. Durations stay std::chrono - the log
# backend serialises those natively, unit and all - and everything else an example *computes* from a reading carries an
# mp-units quantity: volts out of the ADC, degrees Celsius, hectopascals, g, lux. Driver configuration constants stay
# plain integers, because the drivers in the chip and device packages take them as non-type template arguments.
#
# Freestanding, because the target has no operating system: MP_UNITS_API_FREESTANDING drops everything that needs the
# hosted library, and a freestanding build requires the contract checks to be off. The headers are SYSTEM includes (the
# declaration's SYSTEM, as in kvasir_devices, which declares it first), so -Weverything -pedantic-errors applies to the
# examples and not to the library.
include(FetchContent)
set(MP_UNITS_API_FREESTANDING
    ON
    CACHE BOOL "" FORCE)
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
    SYSTEM SOURCE_SUBDIR src
    PATCH_COMMAND git apply --reverse --check ${CMAKE_CURRENT_LIST_DIR}/mp-units.patch || git apply
                  ${CMAKE_CURRENT_LIST_DIR}/mp-units.patch
    UPDATE_DISCONNECTED ON)
FetchContent_MakeAvailable(mp-units)

# ---- one example = one executable in four variants ---------------------------------------------------------------
#
# kvasir_executable_variants("01_blink" ...) produces the targets 01_blink_debug, 01_blink_release, 01_blink_release_log
# and 01_blink_sanitize, each with its flash_<target> and log_<target> companions (cmake/jlink.cmake). The shared board
# description lives in common/, the example itself in examples/<name>/main.cpp.
#
# add_example(<name> [GFX] [RAM_ONLY] [RP2350_ONLY] [RP2040_ONLY] [LIBRARIES ...] [CORE1_STACK_SIZE <size>]
# [MIN_STACK_SIZE <size>] [SOURCE <example>] [CORE1_STACK_PLACEMENT ram|scratch] [SCRATCH_BANKS] [IMAGE_CRC] [HOT_FUNCS
# off|flash|ram] [WARM_FUNCS off|ram] [JLINK_PROBE <nickname or serial>] [JLINK_IP <address>] [KVASIR_DEBUG_PROBE
# <where>] [STACK_BOUND_NOTES <file>] [STACK_BOUND_CHECK] [STACK_BOUND_EXACT] [DEVICE_TEST | DEVICE_DONE <TAG>
# [DEVICE_PASS <regex>]] [CONSTEXPR_STEPS <steps>])
#
# CONSTEXPR_STEPS: the compile-time evaluation budget of the example's static_asserts (the SDK's
# kvasir_constexpr_budget: clang steps, default 1 048 576; gcc gets its share) - a simulation proven at compile time
# that needs more (87).
#
# STACK_BOUND_NOTES / STACK_BOUND_CHECK / STACK_BOUND_EXACT go to kvasir_executable_variants as they are: the example's
# notes for the post-link stack bound (<target>_stack.txt), the bound over MIN_STACK_SIZE / CORE1_STACK_SIZE / the fault
# reserve as a link error (193, 203), and a LOWER BOUND as one too (193 on the RP2350).
#
# SOURCE builds examples/<example>/main.cpp under another name (a variant of an example). CORE1_STACK_PLACEMENT and
# SCRATCH_BANKS go to kvasir_executable_variants as they are: core 1's stack and KVASIR_COREn_* objects in the chip's
# per-core scratch banks (RP2040 SRAM4/5). HOT_FUNCS goes there as it is too: where the image's [[KVASIR_HOT_FUNC]]
# functions run, and WARM_FUNCS where the small ones they call do (210).
#
# PIO programs need nothing here: an example writes its program with the compiler's PIO assembler (chip_rp_common
# pio/Asm.hpp; 22_pio_blink/BlinkProgram.hpp is one).
#
# RP2350_ONLY: the example uses a block the RP2040 lacks; it is left out of an RP2040 board's tree. RP2040_ONLY: the
# example shows something of the RP2040 alone (its package's own mechanism); it exists in the RP2040 trees only.
# RP2350B_ONLY: the example names a GPIO above 29, which only the 80-pin RP2350B has, so it exists in the rp2350b tree
# alone. NO_DEVICES: the example links neither kvasir::devices (which carries the network stack, Kvasir::Net, and its
# link drivers) nor mp-units (every other one gets both). RAM_ONLY: the image lives in SRAM (the chip's RAM-only linker
# file); loaded, not flashed. IMAGE_CRC: the build writes the image CRC descriptor for Kvasir::ImageCheck (102; with
# RAM_ONLY 111). GFX: the example draws with the gfx library (gfx::gfx, which carries the OLED driver, and the constexpr
# budget the library's compile-time text measuring needs).
#
# GFX names an optional sibling repository: when the checkout is not there, the example is quietly left out of the tree
# (the same way RP2350_ONLY leaves one out on an RP2040 board) rather than breaking the configure.
function(add_example name)
    cmake_parse_arguments(
        PARSE_ARGV
        1
        ARG
        "GFX;NO_DEVICES;RAM_ONLY;RP2350_ONLY;RP2040_ONLY;RP2350B_ONLY;SCRATCH_BANKS;IMAGE_CRC;COVERAGE;STACK_BOUND_CHECK;STACK_BOUND_EXACT;DEVICE_TEST"
        "CORE1_STACK_SIZE;MIN_STACK_SIZE;SOURCE;CORE1_STACK_PLACEMENT;HEAP_SIZE;HOT_FUNCS;WARM_FUNCS;JLINK_PROBE;JLINK_IP;KVASIR_DEBUG_PROBE;LOG_REFLECTED_STRUCTS;STACK_BOUND_NOTES;DEVICE_DONE;DEVICE_PASS;CONSTEXPR_STEPS"
        "LIBRARIES;VARIANTS;EXTRA_SOURCES")
    if(ARG_UNPARSED_ARGUMENTS)
        message(FATAL_ERROR "add_example(${name}): unknown argument ${ARG_UNPARSED_ARGUMENTS}")
    endif()
    if(ARG_RP2350_ONLY AND EXAMPLES_CHIP_RP2040)
        return()
    endif()
    if(ARG_RP2040_ONLY AND NOT EXAMPLES_CHIP_RP2040)
        return()
    endif()
    if(ARG_RP2350B_ONLY AND NOT EXAMPLES_CHIP_RP2350B)
        return()
    endif()
    if(ARG_GFX AND NOT EXAMPLES_HAVE_GFX)
        list(APPEND EXAMPLES_SKIPPED_GFX ${name})
        set(EXAMPLES_SKIPPED_GFX
            "${EXAMPLES_SKIPPED_GFX}"
            PARENT_SCOPE)
        return()
    endif()
    # every image keyword, the example's own debug probe (JLINK_PROBE / JLINK_IP / KVASIR_DEBUG_PROBE over the tree's
    # cache variables) too, forwarded as given (cmake/kvasir_variants.cmake)
    kvasir_forward_arguments(
        _extra
        ARG
        "RAM_ONLY;SCRATCH_BANKS;IMAGE_CRC;COVERAGE;STACK_BOUND_CHECK;STACK_BOUND_EXACT"
        "CORE1_STACK_SIZE;MIN_STACK_SIZE;CORE1_STACK_PLACEMENT;HEAP_SIZE;HOT_FUNCS;WARM_FUNCS;JLINK_PROBE;JLINK_IP;KVASIR_DEBUG_PROBE;LOG_REFLECTED_STRUCTS;STACK_BOUND_NOTES"
        "VARIANTS")
    if(NOT ARG_SOURCE)
        set(ARG_SOURCE ${name})
    endif()
    # EXTRA_SOURCES: more TUs of the image, next to main.cpp in the example's folder (the main TU alone includes
    # kvasir/StartUp/StartUp.hpp, 188)
    list(TRANSFORM ARG_EXTRA_SOURCES PREPEND examples/${ARG_SOURCE}/)

    # NO_DEVICES: the image links neither kvasir_devices nor mp-units (173: the lean chip core alone).
    # kvasir::cyw43_firmware: the radio's firmware images, which common/Net.hpp's radio driver includes on every board
    # (kvasir_cyw43_firmware() below the function)
    set(_devices kvasir::devices kvasir::cyw43_firmware mp-units::mp-units)
    if(ARG_NO_DEVICES)
        set(_devices)
    endif()
    kvasir_executable_variants(
        ${name}
        SOURCES
        examples/${ARG_SOURCE}/main.cpp
        ${ARG_EXTRA_SOURCES}
        LIBRARIES
        ${_devices}
        ${ARG_LIBRARIES}
        OPTIMIZATION
        size
        # the log backend, the log clock and the board's chip: uc_log/uc_log.hpp reads it first (UC_LOG_CONFIG_HEADER)
        CONFIG_HEADER
        common/kvasir_config.hpp
        OUT_TARGETS
        _targets
        ${_extra})

    foreach(t IN LISTS _targets)
        target_include_directories(${t} PRIVATE ${CMAKE_CURRENT_LIST_DIR}/common)
        target_compile_definitions(${t} PRIVATE ${EXAMPLES_BOARD_DEFINE})
        # After the SDK's own flags, so a -W<name> here re-enables a -Wno-<name> of theirs (`just warnings-audit`).
        if(EXAMPLES_EXTRA_WARNINGS)
            target_compile_options(${t} PRIVATE ${EXAMPLES_EXTRA_WARNINGS})
        endif()
        if(ARG_GFX)
            target_link_libraries(${t} gfx::gfx)
            # A checked literal is measured at compile time, kerning included; a kerning pair decodes two glyphs, which
            # exceeds clang's default million steps for a handful of labels. The same budget as defender_display.
            kvasir_constexpr_budget(16777216 ${t})
        elseif(ARG_CONSTEXPR_STEPS)
            kvasir_constexpr_budget(${ARG_CONSTEXPR_STEPS} ${t})
        endif()
    endforeach()

    # One umbrella per example ("cmake --build build --target 05_pwm_fade") and one per variant over all examples
    # ("cmake --build build --target all_release_log").
    set(_variants ${_targets})
    list(TRANSFORM _variants REPLACE "^${name}_" "")
    list(REMOVE_ITEM _targets ${name}_coverage)
    add_custom_target(${name} DEPENDS ${_targets})
    foreach(variant IN LISTS _variants)
        if(variant STREQUAL "coverage")
            continue()
        endif()
        if(NOT TARGET all_${variant})
            add_custom_target(all_${variant})
        endif()
        add_dependencies(all_${variant} ${name}_${variant})
    endforeach()

    # DEVICE_TEST: a Kvasir::Test image (194); DEVICE_DONE <TAG> [DEVICE_PASS <regex>]: an example that judges itself in
    # one "<TAG>|DONE|..." line, passing when the line matches DEVICE_PASS (default: its fail count is 0). Both are
    # ctests only with -DKVASIR_DEVICE_TESTS=ON (Kvasir_SDK cmake/kvasir_device_test.cmake): `ctest -L device`.
    if(ARG_DEVICE_TEST)
        kvasir_device_test_ctests(${name} LABELS examples)
    elseif(ARG_DEVICE_DONE)
        if(NOT ARG_DEVICE_PASS)
            set(ARG_DEVICE_PASS "\\|fail(ed)?=0(\\||$)")
        endif()
        kvasir_device_test_ctests(
            ${name}
            DONE
            "${ARG_DEVICE_DONE}\\|DONE"
            PASS
            "${ARG_DEVICE_PASS}"
            LABELS
            examples)
    endif()
endfunction()

# The CYW43439's firmware images (kvasir_devices cmake/cyw43_firmware.cmake: fetched from the cyw43-driver at a pinned
# tag, under its licence - Raspberry Pi devices only; kvasir_devices docs/Net/NOTICE.md), for every example's _devices
# above.
kvasir_cyw43_firmware()

# ---- the basics ----

add_example(01_blink)
add_example(02_hello_log)
add_example(03_gpio_input)
# the button of 03 through kvasir_devices' Kvasir::Debounce (Devices/Debounce.hpp): raw and debounced edges logged
add_example(213_debounce)
add_example(04_gpio_irq)
add_example(05_pwm_fade)
add_example(06_adc)
add_example(07_uart_echo)
add_example(08_i2c_scan)
# the RP2350's own pull-ups on SDA / SCL
add_example(233_i2c_internal_pullup RP2350_ONLY)
add_example(09_spi_loopback)
add_example(10_timer_clock)
add_example(11_watchdog)
add_example(12_dma_memcpy)
add_example(13_ws2812_neopixel)
# A second core needs its own stack; CORE1_STACK_SIZE also defines KVASIR_MULTICORE for every translation unit of the
# example, which is what switches common/HWConfigCommon.hpp to the per-core log backend and the chip-wide TIMER0 clock.
add_example(14_multicore CORE1_STACK_SIZE 8k)
# The same on the RP2040 with core 1's stack and core1Main's code in SRAM4 and core 0's ring counter in SRAM5
# (CORE1_STACK_PLACEMENT / SCRATCH_BANKS). 3k, because stack and code share the 4 KiB bank (4k plus core1Main does not
# link). A variant, not the default: the log's "core 1 stack high water" shows whether core 1 stays below the 3 KiB cap.
if(EXAMPLES_CHIP_RP2040)
    add_example(
        14_multicore_scratch
        SOURCE
        14_multicore
        CORE1_STACK_SIZE
        3k
        CORE1_STACK_PLACEMENT
        scratch
        SCRATCH_BANKS)
endif()
# Core 1's working set in SRAM4 against the striped banks, under three loads, with the bus fabric's counters; an
# interrupt handler in SRAM5 against one in flash (plans/modm_ideas 01 step 0, the RP2040 half).
add_example(192_scratch_bank_contention RP2040_ONLY CORE1_STACK_SIZE 4k SCRATCH_BANKS)
add_example(15_flash_eeprom)
add_example(16_utilities)

# ---- a display, devices, and what the chip layer gained for these examples ----
add_example(17_oled_hello GFX)
add_example(18_oled_dashboard GFX)
add_example(19_i2c_bh1750)
add_example(20_encoder_menu GFX)
add_example(21_onewire_ds18b20)
# 21's sensor with OneWireSlotTiming::masked against checked + a SlotGate, judged by a 1 ms alarm's lateness
add_example(215_onewire_checked_slots DEVICE_DONE ONEWIRE)
add_example(22_pio_blink)
add_example(23_timer_alarm)
add_example(24_adc_dma_capture)
add_example(25_usb_serial)

# ---- the network: a W5500 and the net repository's TCP/IP stack ----
#
# The stack's call depth is deeper than a blink's: MIN_STACK_SIZE is the link-time floor for what is left of RAM for the
# stack (wiznet_playground measured a 17 KB peak on its full application).
add_example(26_net_hello MIN_STACK_SIZE 24k)
add_example(27_net_udp_echo MIN_STACK_SIZE 24k)
add_example(28_net_tcp_echo MIN_STACK_SIZE 24k)
add_example(29_net_http_server MIN_STACK_SIZE 24k)
add_example(30_net_sntp_clock GFX MIN_STACK_SIZE 24k)
add_example(31_net_tcp_client MIN_STACK_SIZE 24k)
# The same stack over a WCH CH390 (kvasir/Net/drivers/Ch390) on the board's SPI header instead of the board's own link:
# builds on every board, runs where the module is plugged in.
add_example(220_ch390_net_hello MIN_STACK_SIZE 24k)
# The CH390 alone on the PIO SPI master at 50 MHz (three machine cycles a bit at 150 MHz): register and memory accesses
# checked, polled and by DMA. Builds on every RP2350 board, runs where the module is plugged in.
add_example(235_ch390_pio_spi RP2350_ONLY)
# The same stack on a 10BASE-T1S segment through a Microchip LAN8650/1 (kvasir/Net/drivers/Tc6) on GP2..GP7 (SPI0):
# builds on every board, runs where the module is wired that way.
add_example(224_t1s_net_hello MIN_STACK_SIZE 24k)
add_example(227_net_loss_recovery MIN_STACK_SIZE 24k)
# A planned restart keeps the W5500's link (W5500Raw::startWarm after a planned BootGuard verdict).
add_example(228_net_warm_restart MIN_STACK_SIZE 24k)
# Other hosts' names from the board: `.local` ones by the mDNS querier (ServiceSizing::mdnsQueries), the rest by DNS.
add_example(236_net_mdns_lookup MIN_STACK_SIZE 24k)
# 220's CH390 under more traffic than its bus carries: pause frames for what arrives, a reserve of the transmit staging
# ring (ServiceSizing::txStagingReserve) for what leaves. Builds on every board, runs where the module is plugged in.
add_example(237_ch390_backpressure MIN_STACK_SIZE 24k)
# Twelve TCP connections on one slab of buffers (TcpSizing::arenaBlocks): what is promised, lent and kept back, a port
# of PortClass::service beside connections nobody reads, and uploads that take turns in the link's receive ring.
add_example(243_net_shared_arena MIN_STACK_SIZE 24k)

# ---- the pico-examples gap plan (doc/pico-examples-gap-analysis.md, section 5) ----
#
# The numbers are the plan's; an item that was not chosen leaves a gap.
add_example(32_pwm_measure_duty)
add_example(33_uart_fifo)
add_example(34_dma_crc32)
add_example(35_dma_control_blocks)
add_example(36_pio_uart_tx)
add_example(37_pio_uart_rx)
add_example(39_pio_quadrature_encoder)
add_example(40_pio_squarewave)
add_example(41_trng RP2350_ONLY)
add_example(42_clock_gpout)
add_example(43_clock_resus)
add_example(44_frequency_counter)
add_example(47_i2c_bmp280)
add_example(48_i2c_mpu6050)
add_example(49_i2c_mcp9808)
add_example(50_i2c_rtc)
add_example(51_i2c_ht16k33)
add_example(52_i2c_lcd1602)
add_example(53_i2c_gps)
# an RGB LED driver's own flash timer and ramps (kvasir_devices chips/Ktd2026.hpp): a colour with a period, an on-time,
# a rise and a fall
add_example(247_i2c_ktd2026)
add_example(54_spi_bme280)
add_example(55_spi_max7219)
add_example(56_spi_flash)
add_example(240_sd_card)
add_example(79_spi_display_pack)
add_example(80_panic_reboot)
add_example(81_panic_halt)
add_example(82_main_loop_hooks DEVICE_DONE HOOKS DEVICE_PASS "order_errors=0")
add_example(83_shared_irq DEVICE_DONE SHIRQ)
# a multicore build, as 14_multicore: core 1 increments the shared counter
add_example(84_critical_section CORE1_STACK_SIZE 8k DEVICE_DONE CRIT)
# a multicore build: core 1 reads what core 0 publishes (Atomic::Seqlock), on one time base (Multicore::ClockSync)
add_example(239_two_core_snapshot CORE1_STACK_SIZE 8k DEVICE_DONE SNAPSHOT)
add_example(85_register_semantics DEVICE_DONE REGS)
add_example(86_stack_canary DEVICE_DONE CANARY)
# the float and the fixed-point PID's closed loops at compile time: ~2 M clang steps
add_example(87_control_filters DEVICE_DONE CONTROL CONSTEXPR_STEPS 4194304)
add_example(88_rate_check DEVICE_DONE RATE)
add_example(89_watchdog_check DEVICE_DONE WATCHDOG)
add_example(90_announced_reset DEVICE_DONE ANNOUNCE)
add_example(59_net_iperf MIN_STACK_SIZE 24k)
add_example(65_sha256 RP2350_ONLY)
add_example(67_aon_timer)
add_example(68_aon_alarm)
add_example(69_flash_xip_perf)
add_example(70_flash_partitions RP2350_ONLY)
add_example(71_otp RP2350_ONLY)
add_example(72_ram_only_nuke RAM_ONLY)
add_example(91_ram_only_check RAM_ONLY DEVICE_DONE RAMONLY)
add_example(92_pio_foreign_pad DEVICE_DONE FOREIGN)
add_example(93_soft_float_check DEVICE_DONE SOFTFP)
add_example(94_selftest_variant DEVICE_DONE SELFTEST DEVICE_PASS "runtime_fail=0")
add_example(95_crc_engine)
add_example(96_fault_records)
add_example(97_boot_loop_guard)
add_example(98_health_watchdog)
add_example(99_checked_asserts)
add_example(101_bounded_wait)
# Clock::ShortInterval (core_cortex_common Systick.hpp): short intervals on the SysTick counter alone, against the TIMER
add_example(214_systick_short_interval DEVICE_DONE SHORT)
# the image CRC descriptor (IMAGE_CRC); the test hook that flips one byte of a software pass in debug and sanitize
add_example(102_flash_selfcheck IMAGE_CRC)
foreach(_v debug sanitize)
    target_compile_definitions(102_flash_selfcheck_${_v} PRIVATE KVASIR_IMAGE_CRC_TEST=1)
endforeach()
add_example(107_flash_cells)
add_example(103_loop_profiler)
add_example(104_deadline_executor)
add_example(100_named_diagnostics RP2350_ONLY)
add_example(105_bus_cancel)
add_example(106_uart_dma_stream)
# cycle counts of the runtime: memcpy/memset/memmove, atomics, division, floating point, the clock, a log line
add_example(108_runtime_cost)
# 108 without remote_fmt's frame check: what the check costs a log line
add_example(108_runtime_cost_nocheck SOURCE 108_runtime_cost)
foreach(variant debug release release_log sanitize coverage)
    if(TARGET 108_runtime_cost_nocheck_${variant})
        target_compile_definitions(108_runtime_cost_nocheck_${variant} PRIVATE REMOTE_FMT_FRAME_CHECK=0)
    endif()
endforeach()
# the integer division runtime (__aeabi_uldivmod and friends) against the compiler's constant evaluation
add_example(109_division_check)
# memcpy / memmove / memset and their AEABI entry points against byte loops: lengths, alignments, overlaps
add_example(110_memory_check)
# a RAM image that checks its own read-only part where it runs: the descriptor's segments are in SRAM, .data left out;
# the test hook flips one byte of its passes in every variant (the example judges itself in each)
add_example(111_ram_image_check RAM_ONLY IMAGE_CRC)
foreach(_v debug release release_log sanitize)
    target_compile_definitions(111_ram_image_check_${_v} PRIVATE KVASIR_IMAGE_CRC_TEST=1)
endforeach()
# lines written 5..1500 ms after the boot, each with a .noInit boot number: does a printer keep every line of a boot it
# started
add_example(112_late_boot_lines)
# every libc entrypoint the vendored llvm-libc builds, linked into one image per flavour (a source switched on without
# the object it needs fails here, not in the first firmware that calls it); errno, strdup and the heap's free at run
# time
add_example(113_libc_link_check HEAP_SIZE 2k)
if("${CLIB}" STREQUAL "llvm")
    set(_probe ${CMAKE_CURRENT_BINARY_DIR}/libc_link_probe.S)
    add_custom_command(
        OUTPUT ${_probe}
        COMMAND ${Python3_EXECUTABLE} -X pycache_prefix=${CMAKE_BINARY_DIR}/__pycache__
                ${KVASIR_ROOT}/cmake/tools/libc_link_probe.py ${KVASIR_ROOT}/lib/libc/libc.cmake ${_probe}
        DEPENDS ${KVASIR_ROOT}/cmake/tools/libc_link_probe.py ${KVASIR_ROOT}/lib/libc/libc.cmake
        VERBATIM)
    foreach(_v debug release release_log sanitize)
        target_sources(113_libc_link_check_${_v} PRIVATE ${_probe})
        target_compile_definitions(113_libc_link_check_${_v} PRIVATE KVASIR_LIBC_LINK_PROBE=1)
    endforeach()
endif()
# a LIBC_ASSERT inside llvm-libc (free() of a foreign pointer): a panic record with the exit status as its detail and
# the asserting code as its site; llvm-libc trees only
if("${CLIB}" STREQUAL "llvm")
    add_example(135_libc_exit_record HEAP_SIZE 1k)
endif()
# Atomic::Queue named by its capacity (Fifo<T, N>, capacity()), peek() - the oldest element or nullptr - and a full
# Queue<T, 255> with one-byte indices
add_example(137_queue_fifo_peek)
# the fault record with a wild stack pointer: no read of the unreadable frame, a record without the frame (frameValid
# clear) and no line, the fault action; the _scratch variant adds a control fault on core 1's stack in the RP2040's
# SRAM4 scratch bank, outside the linker's `ram` region
add_example(136_fault_unreadable_frame)
add_example(
    136_fault_unreadable_frame_scratch
    SOURCE
    136_fault_unreadable_frame
    RP2040_ONLY
    CORE1_STACK_SIZE
    3k
    CORE1_STACK_PLACEMENT
    scratch
    SCRATCH_BANKS)
# an initialised RAM section of the example's own linker fragment, which no list names, in the flash image: the
# artefacts are cut from the load view. lld only: GNU ld's INSERT next to the chip's -T script fails (".data not found
# for insert"); the image tool itself is checked with GNU ld by Kvasir_SDK tests/elf_image.
if(CMAKE_CXX_COMPILER_ID STREQUAL "Clang")
    add_example(114_load_view)
    foreach(_v debug release release_log sanitize)
        target_link_options(114_load_view_${_v} PRIVATE
                            "${LINKER_PREFIX}--script=${CMAKE_CURRENT_LIST_DIR}/examples/114_load_view/load_view.ld")
        set_property(
            TARGET 114_load_view_${_v}
            APPEND
            PROPERTY LINK_DEPENDS ${CMAKE_CURRENT_LIST_DIR}/examples/114_load_view/load_view.ld)
    endforeach()
endif()
# llvm source coverage of a running board: the `coverage` variant, Kvasir::Coverage, kvasir_bench.py coverage
add_example(115_coverage COVERAGE)
# aglio's serializer and packager: a command protocol of plain structs, every type aglio serializes, CRC framing into a
# StaticVector, a damaged stream decoded
add_example(116_aglio_wire)
# aglio between two machines: every type aglio serializes, board <-> a host tool over the board's USB serial port
# (examples/219_aglio_usb/host, built in tests/ as aglio_usb_host). Its quantities go over the wire: aglio's serializer
# for them is behind AGLIO_USE_MP_UNITS.
add_example(219_aglio_usb)
foreach(_variant debug release release_log sanitize)
    if(TARGET 219_aglio_usb_${_variant})
        target_compile_definitions(219_aglio_usb_${_variant} PRIVATE AGLIO_USE_MP_UNITS)
    endif()
endforeach()
# the Kvasir probe (kvasir_probe) as the printer's link: numbered log lines a host check follows across a flash, a
# killed printer and the probe on TCP and USB (examples/229_probe_line_numbers/host)
add_example(229_probe_line_numbers)
# a profile taken from outside (the probe samples DWT_PCSR): an image that spends known shares of its time in two named
# functions and measures them itself (examples/230_probe_profile/host/check_profile.py holds the profile against them);
# a word that goes up every 5 s for a wait done by the probe (host/check_wait.py)
add_example(230_probe_profile)
# undefined behaviour met in the sanitize variant: reported, counted (kvasir_bench.py ub), and the program goes on
add_example(244_sanitizer_report)
# a DMA bus error, on purpose: a plain copy and a UART frame from addresses the DMA cannot read (DmaBase::busError,
# busErrors, UartBehavior's `failed`), and the next transfer on the channel
add_example(245_dma_bus_error)
# two DMA copies out of the flash go on over erases and flash commands: Flash::XipDisabler pauses their channels.
# EXAMPLES_DMA_FLASH_UNPAUSED: some commands without the pause, to see the wrong words (RP2350)
option(EXAMPLES_DMA_FLASH_UNPAUSED "246_dma_flash_pause also shows flash commands without the pause" OFF)
add_example(246_dma_flash_pause)
if(EXAMPLES_DMA_FLASH_UNPAUSED)
    foreach(_v debug release release_log sanitize)
        target_compile_definitions(246_dma_flash_pause_${_v} PRIVATE EXAMPLES_DMA_FLASH_UNPAUSED=1)
    endforeach()
endif()
# SimpleBulk with a session protocol of its own: vendor open/alive/close requests, newSession() at each open, halt()
# when the host went quiet (examples/231_usb_bulk_sessions/host, built in tests/ as usb_sessions_host with libusb)
add_example(231_usb_bulk_sessions)
# text on a USB serial port plus the reset interface picotool looks for: the next image is loaded over the cable, no
# button and no debug probe
add_example(238_usb_dev_loop)
# this board as a debug probe for a second RP2350: PioSwd (the Phy) + Kvasir::Swd + Rp2350::FlashWriter write, read back
# and time one sector of the other chip's flash (its SWCLK/SWDIO on GP0/GP1)
add_example(232_swd_flash_writer)
# a UART that starts detached (pins floating, receive masked) for an unpowered peer, attached and detached at run time
add_example(117_uart_detach)
# a callback slot an interrupt calls, replaced from thread code: plain assignment tears, StaticFunction::publish does
# not
add_example(118_static_function_publish)
# a log backend of the firmware's own (a black box for warn and up) with kLevelFloor: one instantiation for warn..crit
add_example(119_log_level_floor)
# an I2C device through its chip's table (the default) and with EngineFeatures::directOps, on the bench's TCA9548A
add_example(120_i2c_direct_ops)
# the same with the queued I2C master's optional parts off (Bus::QueueFeatures: latency, counters, timeout snapshot)
add_example(120_i2c_direct_ops_lean SOURCE 120_i2c_direct_ops)
foreach(variant debug release release_log sanitize coverage)
    if(TARGET 120_i2c_direct_ops_lean_${variant})
        target_compile_definitions(120_i2c_direct_ops_lean_${variant} PRIVATE I2C_DIRECT_OPS_LEAN=1)
    endif()
endforeach()
# a debug probe of the example's own: its flash and log targets use EXAMPLES_OWN_JLINK / EXAMPLES_OWN_JLINK_IP - or a
# Kvasir probe, EXAMPLES_OWN_DEBUG_PROBE - not the tree's JLINK_PROBE / JLINK_IP / KVASIR_DEBUG_PROBE (a desk with one
# probe per board). All three empty, the default: the tree's probe as it is NOW, named for the image all the same (the
# keyword is what the example shows), so the example flashes wherever the rest does.
#
# No copy of JLINK_PROBE as a default: a cache entry's default is taken once, at the tree's first configure. The J-Link
# variable was such a copy (EXAMPLES_OWN_JLINK_PROBE, hence the new name: an old tree's frozen value is not read), and a
# tree whose JLINK_PROBE had changed since - or that went onto a Kvasir probe - kept this one example on the J-Link of
# its first day while every other image followed the tree.
set(EXAMPLES_OWN_JLINK
    ""
    CACHE STRING "121_own_probe: the J-Link its flash and log targets use (nickname or serial number)")
set(EXAMPLES_OWN_JLINK_IP
    ""
    CACHE STRING "121_own_probe: a network J-Link for it instead (empty: the USB probe above)")
set(EXAMPLES_OWN_DEBUG_PROBE
    ""
    CACHE
        STRING
        "121_own_probe: a Kvasir debug probe for it instead of a J-Link (usb, usb:<serial>, net, net:<name or serial>, host:<address>[:<port>])"
)
# Which probe the example names: its own Kvasir probe, else its own J-Link, else the tree's (Kvasir probe, else J-Link).
set(_own_jlink_probe "")
set(_own_jlink_ip "")
set(_own_kvasir_probe "")
if(EXAMPLES_OWN_DEBUG_PROBE)
    set(_own_kvasir_probe "${EXAMPLES_OWN_DEBUG_PROBE}")
elseif(EXAMPLES_OWN_JLINK OR EXAMPLES_OWN_JLINK_IP)
    set(_own_jlink_probe "${EXAMPLES_OWN_JLINK}")
    set(_own_jlink_ip "${EXAMPLES_OWN_JLINK_IP}")
elseif(KVASIR_DEBUG_PROBE)
    set(_own_kvasir_probe "${KVASIR_DEBUG_PROBE}")
else()
    set(_own_jlink_probe "${JLINK_PROBE}")
    set(_own_jlink_ip "${JLINK_IP}")
endif()
set(_own_probe "")
if(_own_kvasir_probe)
    set(_own_probe KVASIR_DEBUG_PROBE "${_own_kvasir_probe}")
else()
    if(_own_jlink_probe)
        list(APPEND _own_probe JLINK_PROBE "${_own_jlink_probe}")
    endif()
    if(_own_jlink_ip)
        list(APPEND _own_probe JLINK_IP "${_own_jlink_ip}")
    endif()
endif()
add_example(121_own_probe ${_own_probe})
# What the SDK made of it, checked at configure time: every variant carries the example's probe, a neighbour the tree's.
foreach(_variant debug release release_log sanitize)
    get_target_property(_probe 121_own_probe_${_variant} KVASIR_JLINK_PROBE)
    get_target_property(_ip 121_own_probe_${_variant} KVASIR_JLINK_IP)
    get_target_property(_kvasir 121_own_probe_${_variant} KVASIR_DEBUG_PROBE)
    # an unset property reads as <var>-NOTFOUND, which stands for "none" (a tree without JLINK_PROBE / JLINK_IP)
    if(NOT _probe)
        set(_probe "")
    endif()
    if(NOT _ip)
        set(_ip "")
    endif()
    if(NOT _kvasir)
        set(_kvasir "")
    endif()
    if(NOT _probe STREQUAL "${_own_jlink_probe}"
       OR NOT _ip STREQUAL "${_own_jlink_ip}"
       OR NOT _kvasir STREQUAL "${_own_kvasir_probe}")
        message(FATAL_ERROR "121_own_probe_${_variant}: J-Link '${_probe}' / '${_ip}', Kvasir probe '${_kvasir}', "
                            "wanted '${_own_jlink_probe}' / '${_own_jlink_ip}', '${_own_kvasir_probe}'")
    endif()
endforeach()
get_target_property(_probe 01_blink_sanitize KVASIR_JLINK_PROBE)
if(_probe)
    message(FATAL_ERROR "01_blink_sanitize has a J-Link of its own ('${_probe}'): it should use the tree's")
endif()
get_target_property(_kvasir 01_blink_sanitize KVASIR_DEBUG_PROBE)
if(NOT _kvasir)
    set(_kvasir "")
endif()
if(NOT _kvasir STREQUAL "${KVASIR_DEBUG_PROBE}")
    message(FATAL_ERROR "01_blink_sanitize is on the Kvasir probe '${_kvasir}': it should be on the tree's "
                        "('${KVASIR_DEBUG_PROBE}')")
endif()
# a log burst far over the RTT ring from the thread and an ISR, then a panic through a full ring: the counting backend
# (LossPolicy::Counted in common/HWConfigCommon.hpp) drops whole records and says "N log records lost"
add_example(123_log_loss)
# the MPU over the image's layout, the FPU's exception flags, the stack's high-water mark (M33 only); the RAM image's
# layout is another one, so it is built too
add_example(122_image_protection RP2350_ONLY)
add_example(122_image_protection_ram SOURCE 122_image_protection RAM_ONLY RP2350_ONLY)
# an image started the way a bootloader or a debugger starts it (a jump into its own reset vector) with SysTick running,
# PendSV pending, CONTROL.SPSEL, a stale MSPLIM, FAULTMASK, a divided clk_sys, an old CFSR: Startup's naked entry,
# cleanCore() and the RP clock switches put every piece back
add_example(127_clean_start)
# a self-checking log stream from six producers on both cores for the host checker (uc_log_log_stress_check)
# STACK_BOUND_CHECK on every 128 target: core 0's bound reaches ~7.3 KB in clang sanitize and 8.2 KB in gcc debug
# (2026-11-13, past the 8k it had: MIN_STACK_SIZE 12k), core 1's ~3 KB stays under its 4 KiB fault reserve (main.cpp)
add_example(128_log_stress CORE1_STACK_SIZE 8k MIN_STACK_SIZE 12k STACK_BOUND_CHECK)
# a reset of core 0 alone while core 1 runs from flash: Kvasir::CoreResetGuard makes it a clean boot (RP2040)
add_example(129_core_reset_guard RP2040_ONLY CORE1_STACK_SIZE 8k)
# the same reset on the RP2350: core 1 and DMA stopped before the boot ROM touches the QMI
add_example(130_core_reset_guard_rp2350 RP2350_ONLY CORE1_STACK_SIZE 8k)
# the same stream from an image laid out differently (other call-site addresses, so another catalog): the "new image"
# transition, flashed in turn with 128_log_stress under one printer
add_example(
    128_log_stress_alt
    SOURCE
    128_log_stress
    CORE1_STACK_SIZE
    8k
    MIN_STACK_SIZE
    12k
    STACK_BOUND_CHECK)
# the same stream through the other backends and ISR policies (one core each), and without remote_fmt's frame check
add_example(128_log_stress_single SOURCE 128_log_stress MIN_STACK_SIZE 12k STACK_BOUND_CHECK)
add_example(128_log_stress_perlevel SOURCE 128_log_stress MIN_STACK_SIZE 12k STACK_BOUND_CHECK)
add_example(128_log_stress_split SOURCE 128_log_stress MIN_STACK_SIZE 12k STACK_BOUND_CHECK)
# both cores x a level split (uc_log RingLayout<TwoCores<CpuId>, LevelSplitRouter>): 8 log rings
add_example(
    128_log_stress_cores_split
    SOURCE
    128_log_stress
    CORE1_STACK_SIZE
    8k
    MIN_STACK_SIZE
    12k
    STACK_BOUND_CHECK)
add_example(
    128_log_stress_nocheck
    SOURCE
    128_log_stress
    CORE1_STACK_SIZE
    8k
    MIN_STACK_SIZE
    12k
    STACK_BOUND_CHECK)
add_example(
    128_log_stress_levels
    SOURCE
    128_log_stress
    CORE1_STACK_SIZE
    8k
    MIN_STACK_SIZE
    12k
    STACK_BOUND_CHECK)
foreach(variant debug release release_log sanitize coverage)
    if(TARGET 128_log_stress_alt_${variant})
        target_compile_definitions(128_log_stress_alt_${variant} PRIVATE LOG_STRESS_ALT=1)
    endif()
    if(TARGET 128_log_stress_perlevel_${variant})
        target_compile_definitions(
            128_log_stress_perlevel_${variant}
            PRIVATE
                EXAMPLES_LOG_BACKEND_HEADER="${CMAKE_CURRENT_SOURCE_DIR}/examples/128_log_stress/BackendPerLevel.hpp")
    endif()
    if(TARGET 128_log_stress_split_${variant})
        target_compile_definitions(
            128_log_stress_split_${variant}
            PRIVATE EXAMPLES_LOG_BACKEND_HEADER="${CMAKE_CURRENT_SOURCE_DIR}/examples/128_log_stress/BackendSplit.hpp"
                    LOG_STRESS_ISR_WARN=1)
    endif()
    if(TARGET 128_log_stress_cores_split_${variant})
        target_compile_definitions(
            128_log_stress_cores_split_${variant}
            PRIVATE
                EXAMPLES_LOG_BACKEND_HEADER="${CMAKE_CURRENT_SOURCE_DIR}/examples/128_log_stress/BackendCoresSplit.hpp"
                LOG_STRESS_ISR_WARN=1)
    endif()
    # each shape at a level of its own and a compile-time floor at info: trace and debug shapes compile to nothing
    if(TARGET 128_log_stress_levels_${variant})
        target_compile_definitions(128_log_stress_levels_${variant} PRIVATE LOG_STRESS_LEVELS=1 UC_LOG_MIN_LEVEL=info)
    endif()
    # an image built without the frame check: the printer must still decode it
    if(TARGET 128_log_stress_nocheck_${variant})
        target_compile_definitions(128_log_stress_nocheck_${variant} PRIVATE REMOTE_FMT_FRAME_CHECK=0)
    endif()
endforeach()
# a health check's own recovery before the policy (onStarved: a ladder of rungs, the watchdog fed through it), a core 1
# check recovered from core 0, the KHRV record, the boot guard's `starvation` kind; core 1 for the core 1 check
add_example(126_health_recovery CORE1_STACK_SIZE 8k)
# the same supervisor serviced from a timer interrupt, its recoveries run by the main loop (deferRecoveries): a hung
# loop is a named starvation
add_example(131_health_deferred)
# one record to several log backends (FanOutBackend): a level-routing RTT backend, a sink that keeps warn and up, a
# level-blind counter; its backend header replaces HWConfigCommon's
add_example(132_log_fan_out)
foreach(variant debug release release_log sanitize coverage)
    if(TARGET 132_log_fan_out_${variant})
        target_compile_definitions(
            132_log_fan_out_${variant}
            PRIVATE EXAMPLES_LOG_BACKEND_HEADER="${CMAKE_CURRENT_SOURCE_DIR}/examples/132_log_fan_out/Backend.hpp")
    endif()
endforeach()
# a fan-out log backend on both cores (FanOutBackendMulticore): a two-core RTT backend and a counter per core and
# context, the per-core ISR contract handed on to Startup; its backend header replaces HWConfigCommon's
add_example(166_log_fan_out_multicore CORE1_STACK_SIZE 8k)
foreach(variant debug release release_log sanitize coverage)
    if(TARGET 166_log_fan_out_multicore_${variant})
        target_compile_definitions(
            166_log_fan_out_multicore_${variant}
            PRIVATE
                EXAMPLES_LOG_BACKEND_HEADER="${CMAKE_CURRENT_SOURCE_DIR}/examples/166_log_fan_out_multicore/Backend.hpp"
        )
    endif()
endforeach()
# the compiler runtime's double functions on the RP2350's double-precision coprocessor (chip_rp2350 dcp_double.S, linked
# with --wrap): each against the soft-float one it replaced, cycles, under a 13 us interrupt, on core 1
add_example(133_dcp_double RP2350_ONLY CORE1_STACK_SIZE 8k)
# flash data read past the QMI's address translation (as an image launched from an A/B partition must), the placement
# check in flash bytes; RP2350: the boot ROM's BOOT_INFO, the TBYB trial check, explicit_buy on an image that is no
# trial
add_example(134_boot_info)
# DMA paced by each PIO instance's own DREQs, PIO2 included (the RP2040 has no PIO2)
add_example(138_pio_dma_all_instances RP2350_ONLY)
# the SSD1680 e-paper driver failing on a scripted BUSY line (no panel fitted) and bringing itself up again
add_example(139_epaper_recovery)
# the 11AA02E48's EUI-48 over UNI/O, bit-banged on the onewire pin with interrupts masked on the TIMER's delay
add_example(140_eeprom_eui48)
# the 8-byte Every32 / Deadline32 and Every::setPeriod / Every32::setPeriod, measured on the core clock
add_example(141_periodic_32bit)
# Prescaler::fromList / fromPowerOfTwo (Pow2) on the SAM D21 TC and GCLK dividers, Result::errorPpb
add_example(142_prescaler_search)
# the ISR profiler with an exclusion list (ProfileAllExceptPolicy); DWT CYCCNT, as 78
add_example(143_isr_profiler_except RP2350_ONLY)
# a boot loop that ends in BootGuard::Halt next to a gated watchdog: Halt<Startup, Health::Supervisor>
add_example(144_boot_guard_halt)
# a Kvasir::Trace::Ring recorded from TIMER0's alarm interrupt, read back oldest first after the wrap (forEach, count,
# clear); the outside view is kvasir_bench.py trace
add_example(145_trace_ring)
# the config header (common/kvasir_config.hpp, CONFIG_HEADER): a driver, Health, uc_log and the chip included before
# Board.hpp, a log line from before the chip
add_example(146_any_include_order)
# the chip identity from the package (Chip::part, partName, the KVASIR_CHIP_* macros), SYSINFO.CHIP_ID, and on the
# RP2350 PACKAGE_SEL against the KVASIR_RP2350_MPU choice
add_example(147_chip_identity)
# what a driver on the queued SPI master uses (kvasir_devices SPI/Client.hpp): ChipSelect's lines and OneFrame's one
# frame in flight - refused second start, a refused submit and refuse(), a timed-out frame, one verdict per frame
add_example(148_spi_client)
# a CrashRecord format of the application's own (CrashRecord::Format, the extension point): Full's panic record plus a
# count of every panic in a .noInit record of its own, read back across reboots through the SDK's readers
add_example(149_crash_record_format)
# Register::RegisterTraits (a register's facts from its Addr, a field or an action; a register picked at run time read
# with one load), Register::Mmio (the layer's one raw access), Identity / masksMatchFields on generated registers,
# Kvasir::Memory reading the boot ROM's magic
add_example(150_register_traits)
# the one config idiom (kvasir/Util/Config.hpp): KVASIR_CONFIG_OR, Config::TypeOr, lowerCamel members; an empty and a
# tuned config side by side, and Executor's knobs read the same way
add_example(151_config_knobs)
# the recovery kit: Backoff, LinkTracker / FailureStreak, a counted FaultLog, KVASIR_LOG_LIMITED, Result + discard,
# Bus::Outcome's values, on made-up time points
add_example(154_recovery_kit)
# the HAL vocabulary (Kvasir_SDK kvasir/Hal/): a UART used only through Hal::Uart::ByteSource/ByteSink (looped back over
# the Feather's TX -> RX jumper), Hal::hzOf, the list's Hal::Owns block owners and Hal::DmaChannel claims
add_example(155_hal_vocabulary)
# the core contract: core/Features.hpp's KVASIR_CORE_*, Core::haltingDebug(), Core::exceptionNumber() in and out of an
# interrupt, nested Core::IrqGuards, an IrqState taking a pended line at restore(), Nvic::IsrsFor and a nested
# Nvic::CountedLineMask
add_example(152_core_contract)
# the port contract (Kvasir_SDK kvasir/Port/): the KVASIR_CORE_* the SDK derives, PM::resetKind(), the interrupt range,
# Port::checkCore0 for this Startup
add_example(153_port_contract)
# the chip runtime contract: Chip::debuggerPresent() and its uc_log functor, Chip::reboot() and Chip::Reboot, and the
# reset cause each reboot leaves (a tour across two reboots)
add_example(156_chip_runtime)
# one safe state: Hook::SafeState entries of both cores (LED, a PWM's safeDuty, core 1) as the image's fatal start
add_example(157_safe_state CORE1_STACK_SIZE 8k)
# the default fatal end: no handler of the image's own, a panic and a fault each reboot the chip by themselves
add_example(158_default_fatal_end)
# StackProtector: an overwritten sentinel is Panic::Cause::stackOverflow (pc 0, detail = words); a deep stack is not
add_example(159_stack_protector)
# the Count reactions through their hooks (Port/Hooks.hpp's table): a starved health check, a failed soft check, a
# corrupt image check pass - counted, the run goes on (KVASIR_IMAGE_CRC_TEST flips one byte in debug and sanitize)
add_example(160_reaction_count IMAGE_CRC)
foreach(_v debug sanitize)
    target_compile_definitions(160_reaction_count_${_v} PRIVATE KVASIR_IMAGE_CRC_TEST=1)
endforeach()
# the Call<&fn> reactions through their hooks: a register wait's timeout, a failed soft check, a starved health check
# (then the watchdog's reset) and the boot guard at its limit after it - a tour across one reboot
add_example(161_reaction_call)
# Ignore on every component, the register wait's Log (also a Startup entry) and the boot guard's Count, a tour across
# one panic's reboot (KVASIR_IMAGE_CRC_TEST flips one byte in debug and sanitize)
add_example(162_reaction_ignore IMAGE_CRC)
foreach(_v debug sanitize)
    target_compile_definitions(162_reaction_ignore_${_v} PRIVATE KVASIR_IMAGE_CRC_TEST=1)
endforeach()
# PanicAfter<N> on the register wait, the soft check, the health supervisor and the boot guard, a panic's and a fault's
# Call<&fn> - a tour across five reboots
add_example(163_reaction_panic_after)
# the boot report as a Startup entry (Boot::Report) and Runtime::Standard, a group entry
add_example(164_runtime_standard)
# the variant table read back from the image; VARIANTS: no release image here
add_example(165_variant_policy VARIANTS debug release_log sanitize)
# the main-loop vocabulary: turn() everywhere, Health::Service<> (the supervisor as a Startup entry) in a sleeping loop,
# Startup::DrivenByHand<...>; a tour across one watchdog reset
add_example(167_loop_turns)
add_example(168_block_gates)
# a health check fed from a part's link: Kvasir::Health::LinkCheck / PolledCheck (Health/LinkCheck.hpp)
add_example(170_link_health)
# I2C parts behind bridges (kvasir_devices I2C/Bridge.hpp) on the i2c bench's channel 0: GPIO and sensed bridges
add_example(171_i2c_bridge)
# switched bridges of one ExclusiveGroup, a front gate, a bridge on a port-expander output
add_example(172_i2c_bridge_switched)
add_example(173_lean_chip_header NO_DEVICES)
# the logging switches: an image without the aglio formatter (LOG_REFLECTED_STRUCTS OFF)
add_example(174_log_switches LOG_REFLECTED_STRUCTS OFF)
# StateMachine::execWait bounded (chip_rp_common PioStateMachine.hpp, WaitBounds.hpp PioExecBound): a stall that never
# ends times out, the NOP clears it, the program runs on
add_example(175_pio_exec_wait)
# the DMA ADC stream checks every buffer's channel attribution against AINSEL (chip_rp_common ADC.hpp): a shifted or
# overrun buffer is dropped and counted, at DIV = 0 and paced
add_example(176_adc_channel_attribution)
# BootGuard countExternal + restore/mirror: a reset through the pin (the probe's --line) as a failed run, the state
# mirrored into flash because that reset powers the RP2350's SRAM down
add_example(177_boot_guard_external)
# the interrupt-driven ADC stream checks each drained batch's channel attribution against AINSEL before delivering it
# (chip_rp_common ADC.hpp ADCIsrBehavior): an overrun or a stolen sample is dropped, counted and realigned
add_example(178_adc_isr_attribution)
# an IO_BANK0 edge interrupt on each core: both vector tables take io_bank0 (a per-core line on both chips), each core
# enables its own pin
add_example(179_gpio_irq_per_core CORE1_STACK_SIZE 8k)
# a UART transmit whose DMA completion is lost (channel aborted, UART reset, DMA held in reset) is given up after its
# timeout, the UART and the DMA set up again, `failed` until the next send (chip_rp_common UART.hpp)
add_example(180_uart_tx_timeout)
# an application's own remote_fmt formatters: a declared sub format, a type entry, "the same as U", `*` (remote_fmt
# README "Writing a formatter")
add_example(181_custom_formatter)
# PIO machines started in step (startInSync), a bypassed input synchroniser, drainTxFifo, and on the RP2350 the RX FIFO
# as registers (rxEntry / setRxEntry)
add_example(182_pio_lockstep)
# the device engine's fault-backoff knobs (kvasir_devices EngineDefaults faultBackoff, faultBackoffLongest,
# faultBackoffResetOn), measured on a simulated bus whose parts NAK the third step of their bring-up
add_example(183_fault_backoff)
# the device engine's read-back of every write group (kvasir_devices EngineDefaults readBackInterval, readBackDelay):
# parts reset behind the engine's back on a simulated bus are configured again - written again, or brought up again when
# their Init writes - and counted in bringUps()
add_example(212_i2c_read_back DEVICE_DONE READBACK)
# a sensor that answers and has nothing new any more (kvasir_devices, staleAfter of a cyclic read group): not valid past
# the limit, said once, and brought up again until it measures
add_example(241_stale_sensor DEVICE_DONE STALE)
# a device object turned by the Startup list (Kvasir_SDK Startup::Turned), beside one that nobody turns
add_example(242_turned_device DEVICE_DONE TURNED)
# the QSPI panel transport (chip_rp_common pio/PioQspi.hpp) on a bare board: a PIO sampler on another block checks every
# clock edge, a machine on the transport's block answers the register read
add_example(184_pio_qspi)
# the audio pair defender_display uses (chip_rp_common pio/ClockOut.hpp, pio/I2sOut.hpp): the master clock and the I2S
# master measured by PIO edge counters, the stream and a slave following it sampled by a PIO on the other block
add_example(185_pio_audio)
# a tone out of an ES8311 codec, muted and unmuted (MCLK on GPIO13: a GPOUT pin on the RP2350 only)
add_example(234_i2s_codec_es8311 RP2350_ONLY)
# every RP clock-init wait bounded: a PLL that does not lock or a crystal that does not start makes the init give up,
# Clocks::initResult() says where; at boot that is Panic::Cause::clockInit and a reboot (chip_rp_common
# clock_config.hpp)
add_example(186_clock_init_bounded)
# a UartStream's transmit side tells a peer that holds CTS from a lost DMA completion: the stall is waited out, the loss
# given up after twice a character frame + 1 ms without progress (chip_rp_common UARTStream.hpp)
add_example(187_uart_stream_tx_timeout)
# the same without CTS: no progress for the bound is a lost completion whatever the line does
add_example(187_uart_stream_tx_timeout_nocts SOURCE 187_uart_stream_tx_timeout)
# an image of two TUs: main.cpp alone includes the Startup header (before the board's: any order), second.cpp the board
# header and every driver; both cores call into the second TU (the one-TU rule, Kvasir_SDK Port/README.md)
add_example(188_two_translation_units CORE1_STACK_SIZE 4k EXTRA_SOURCES second.cpp)
# the one-TU rule as a test of a real image link (LTO, the image's linker script, --gc-sections): 188 once more with
# kvasir/StartUp/StartUp.hpp forced into every TU, so second.cpp is a main TU too. Out of `all`; ctest
# 188_two_main_tus_link (label must_fail) builds it and passes only on the guard's duplicate symbol (Kvasir_SDK
# StartUp/Runtime/All.hpp). `ctest --test-dir <tree> -L must_fail`.
kvasir_executable_variants(
    188_two_main_tus
    SOURCES
    examples/188_two_translation_units/main.cpp
    examples/188_two_translation_units/second.cpp
    VARIANTS
    release
    LIBRARIES
    kvasir::devices
    mp-units::mp-units
    OPTIMIZATION
    size
    CONFIG_HEADER
    common/kvasir_config.hpp
    CORE1_STACK_SIZE
    4k
    OUT_TARGETS
    _two_main_tus)
foreach(t IN LISTS _two_main_tus)
    set_target_properties(${t} PROPERTIES EXCLUDE_FROM_ALL TRUE)
    target_include_directories(${t} PRIVATE ${CMAKE_CURRENT_LIST_DIR}/common)
    target_compile_definitions(${t} PRIVATE ${EXAMPLES_BOARD_DEFINE})
    target_compile_options(${t} PRIVATE "$<$<COMPILE_LANGUAGE:CXX>:SHELL:-include kvasir/StartUp/StartUp.hpp>")
    if(CMAKE_CXX_COMPILER_ID STREQUAL "Clang")
        # lld stops at 20 errors; the guard is one duplicate among the runtime library's
        target_link_options(${t} PRIVATE "${LINKER_PREFIX}--error-limit=0")
    endif()
    add_test(NAME 188_two_main_tus_link COMMAND ${CMAKE_COMMAND} --build ${CMAKE_BINARY_DIR} --target ${t})
    set_tests_properties(
        188_two_main_tus_link
        PROPERTIES
            PASS_REGULAR_EXPRESSION
            "(duplicate symbol|multiple definition of)[^\n]*kvasir_StartUp_hpp_is_included_by_two_TUs_of_one_image"
            LABELS must_fail RESOURCE_LOCK tree_build)
endforeach()
foreach(variant debug release release_log sanitize coverage)
    if(TARGET 187_uart_stream_tx_timeout_nocts_${variant})
        target_compile_definitions(187_uart_stream_tx_timeout_nocts_${variant} PRIVATE EXAMPLE187_NO_CTS=1)
    endif()
endforeach()
# the register layer's byte copy, fieldAt, bit<N, bool> and atomic(set(trigger)) next to what they replace
add_example(189_register_forms)
# StateMachine::setWrap<>() and restartState(); the must-fail ctest 190_pio_set_wrap_outside (label must_fail) builds it
# with -DEXAMPLE190_WRAP_OUTSIDE (a wrap past the program) and passes only on setWrap's static_assert. Out of `all`.
add_example(190_pio_set_wrap)
# when the RP clock init takes the crystal as started: Clocks::XoscStartupConfig with a stricter XoscMeasured, the
# frequency counts after STARTUP.DELAY, judged at every boot; run with RUN-pin resets (chip_rp_common clock_config.hpp)
add_example(191_xosc_startup)
# the static stack bound (Kvasir_SDK cmake/tools/stack_bound.py, <target>_stack.txt) beside the measured high water: a
# deep path the loop takes on request, one through a pointer its notes resolve, two alarms nesting by priority level;
# STACK_BOUND_CHECK fails the link when the bound is over MIN_STACK_SIZE (sanitize's ~4.1 KB: 8k, not the default 4k)
# STACK_BOUND_EXACT on the RP2350: chip_rp2350's notes budget every boot ROM call 193 makes (measured on the ROM), so
# its bound is exact and a LOWER BOUND would fail the link; chip_rp2040's do not, its trees keep STACK_BOUND_CHECK alone
if(EXAMPLES_CHIP_RP2040)
    set(_193_exact)
else()
    set(_193_exact STACK_BOUND_EXACT)
endif()
add_example(
    193_stack_bound
    MIN_STACK_SIZE
    8k
    STACK_BOUND_CHECK
    ${_193_exact}
    STACK_BOUND_NOTES
    examples/193_stack_bound/notes.txt)
# on-device tests: Kvasir::Test, a run across a panic, a fault and a watchdog reset, judged by kvasir_test.py
add_example(194_device_tests DEVICE_TEST)
# an application's self-test: Kvasir::Test::OnRequest runs listed tests from the main loop on a host's request
add_example(195_self_test_on_request)
# the queued SPI master's polled path: a short request on an idle bus done inside submit() (QueueCore `pollUpTo`), one
# request per register access, what stays on DMA, the cycles saved
add_example(196_spi_polled_transfer)
# the boot ROM's serial 03h read after a RAM image load: XipReadMode::apply() turns it into 0Bh Fast Read
add_example(197_xip_serial_read RAM_ONLY RP2350_ONLY)
# the boot ROM's boot locks around the ROM calls that check them, load_partition_table under XIP off, and the boot ROM's
# block walk read back from the image's own flash (chip/PicobinReader.hpp)
add_example(198_boot_locks RP2350_ONLY)
# an A/B update with try-before-you-buy done by the image to itself on a board it partitions itself: rebootFlashUpdate,
# a trial left unbought, explicitBuy, checked with chip/PicobinReader.hpp at every boot
add_example(199_tbyb_ab_update RP2350_ONLY)
# core 0 erases and programs the flash while core 1 runs from it: Multicore::Core1Lockout parks core 1 in RAM (its NMI)
add_example(200_core1_lockout CORE1_STACK_SIZE 8k)
# the boot ROM's reboots under a health supervisor that feeds the watchdog from a 1 ms timer alarm: Bootrom::reboot()
# and rebootFlashUpdate() mask interrupts, so no turn undoes the reboot; ten reboots, each judged by the next boot
add_example(201_rom_reboot_masked)
# the same with code on both cores: a reboot from either core stops the other one (Port::StopOtherCore), so neither
# core's supervisor tick undoes it; twelve reboots, calling core and NORMAL / FLASH_UPDATE in turn
add_example(202_rom_reboot_other_core CORE1_STACK_SIZE 8k)
# the fault handler on a stack of its own: main holds more than the default reserve, the bound check passes
add_example(203_fault_own_stack MIN_STACK_SIZE 32k STACK_BOUND_CHECK)
# the clock init's crystal check record, the ROSC as picotool's decryption stage leaves it, flash writes refused at a
# clk_sys the flash timing was not made for (and the one-bit shifted read there): a RAM image, data only through XIP
add_example(204_clock_tree_checks RAM_ONLY RP2350_ONLY DEVICE_DONE CLKTREE)
# the same image's switches off (XoscStartupConfig recordCheck / verifyClkSys): no record, the registers' word
add_example(205_clock_checks_off DEVICE_DONE CLKOFF)
# every flash erase and program recorded in .noInit while it runs, and timed: a watchdog bite in the middle of a
# program, named by the next boot's report (Flash::opInFlightAtBoot), then a clean reset that names none
add_example(206_flash_op_record DEVICE_DONE FLASHOP)
# a watchdog bite in the middle of a sector erase boots the image again, not BOOTSEL (the watchdog boot vector waits for
# the busy flash, resets once more and carries the bite's REASON); explicit_buy keeps the watchdog on; the block
# reader's footprint and signer key of the image itself
add_example(211_flash_busy_boot RP2350_ONLY DEVICE_DONE BUSYBOOT)
# a log made to be looked at in the printer's window: levels, modules, several-line messages, styled values, a metric, a
# cut long line, markup as text, and every 20th round a 3 s flood the window has to keep up with
add_example(207_log_window)
# metrics with their units from mp-units types (c℃, mA s, mA x timer counts, a scaled gain, µs): the printer shows them
# in °C, A·s, 1/°C, µs, and kvasir_bench's metrics --until takes a unit
add_example(217_metric_units)
# a DMA transfer's sides as they are: a pointer for memory, a register's address for a register (Kvasir::BusAddress), no
# cast at the call; memory to memory, a register read into a buffer, a fill from one word
add_example(218_dma_addresses DEVICE_DONE DMAADDR)
# the flash by flash byte offset (Flash::Chip: erase, program, read through the uncached window, timingTrusted) and the
# OTP row by row (Otp: otp_access reads, the raw window for lock rows, a soft lock tightened); no OTP write
add_example(221_otp_flash_chip RP2350_ONLY DEVICE_DONE OTPCHIP)
# an image chains itself through the boot ROM's chain_image (Bootrom::chainImageOrReboot): the walk's loadTargets()
# first (none: it runs in place), then BOOT_INFO's CHAINED flag in the chained run, gone after a normal reboot
add_example(222_chain_image RP2350_ONLY DEVICE_DONE CHAIN)
# an INA238 or an INA228 at one address, each at its own width (Chips::Ina238Or228: the engine's state counts), averaged
# conversions from the Timing's ADC_CONFIG knobs
add_example(223_i2c_ina238_or_228)
# the watchdog an image binds (AnnouncedReset::WatchdogFor) fed while an announced reset waits for a printer that never
# answers: a 200 ms watchdog through a ~0.5 s wait, then the same wait unfed, which the watchdog's reset cuts short
add_example(225_announced_reset_feed DEVICE_DONE WDFEED)
# the raw burn of an OTP row through the SBPI bridge (Otp::burnBySbpi) and its caller's part: the page's locks, the
# word, the read-back; dry unless `burn` in main.cpp is set (a burnt bit stays for good)
add_example(226_otp_sbpi_burn RP2350_ONLY DEVICE_DONE SBPI)
# a [[KVASIR_HOT_FUNC]] function in an image built with HOT_FUNCS ram: copied to SRAM at boot, against its unmarked twin
# in flash, cold (XIP cache evicted) and warm
add_example(210_hot_funcs RP2350_ONLY HOT_FUNCS ram WARM_FUNCS ram)
kvasir_executable_variants(
    190_pio_set_wrap_outside
    SOURCES
    examples/190_pio_set_wrap/main.cpp
    VARIANTS
    release
    LIBRARIES
    kvasir::devices
    mp-units::mp-units
    OPTIMIZATION
    size
    CONFIG_HEADER
    common/kvasir_config.hpp
    OUT_TARGETS
    _wrap_outside)
foreach(t IN LISTS _wrap_outside)
    set_target_properties(${t} PROPERTIES EXCLUDE_FROM_ALL TRUE)
    target_include_directories(${t} PRIVATE ${CMAKE_CURRENT_LIST_DIR}/common)
    target_compile_definitions(${t} PRIVATE ${EXAMPLES_BOARD_DEFINE} EXAMPLE190_WRAP_OUTSIDE=1)
    add_test(NAME 190_pio_set_wrap_outside COMMAND ${CMAKE_COMMAND} --build ${CMAKE_BINARY_DIR} --target ${t})
    set_tests_properties(
        190_pio_set_wrap_outside
        PROPERTIES PASS_REGULAR_EXPRESSION "setWrap<Bottom, Top>: both are offsets inside the program" LABELS must_fail
                   RESOURCE_LOCK tree_build)
endforeach()
# a pin's level once per apply() list and per Startup phase, read back at boot and on a line that idles high: the RP
# pin-order guard (chip_rp_common RegisterAlias.hpp on Register::SharedState). The must-fail ctests
# 216_pin_level_once_refused_1..3 (label must_fail) build it with -DEXAMPLE216_PIN_FAIL=1..3 - makeOutputInitHigh with
# clear, makeOutput with toggle, a second entry's level of the same pin in one phase - and pass only on the guard's
# message naming the pin. Out of `all`.
add_example(216_pin_level_once DEVICE_DONE PINS)
foreach(_case 1 2 3)
    kvasir_executable_variants(
        216_pin_level_once_refused_${_case}
        SOURCES
        examples/216_pin_level_once/main.cpp
        VARIANTS
        release
        LIBRARIES
        kvasir::devices
        mp-units::mp-units
        OPTIMIZATION
        size
        CONFIG_HEADER
        common/kvasir_config.hpp
        OUT_TARGETS
        _pin_refused)
    foreach(t IN LISTS _pin_refused)
        set_target_properties(${t} PROPERTIES EXCLUDE_FROM_ALL TRUE)
        target_include_directories(${t} PRIVATE ${CMAKE_CURRENT_LIST_DIR}/common)
        target_compile_definitions(${t} PRIVATE ${EXAMPLES_BOARD_DEFINE} EXAMPLE216_PIN_FAIL=${_case})
        add_test(NAME 216_pin_level_once_refused_${_case} COMMAND ${CMAKE_COMMAND} --build ${CMAKE_BINARY_DIR} --target
                                                                  ${t})
        set_tests_properties(
            216_pin_level_once_refused_${_case}
            PROPERTIES PASS_REGULAR_EXPRESSION
                       "one hardware state through two registers.*RP SIO GPIO[0-9]+, its output level[.:]" LABELS
                       must_fail RESOURCE_LOCK tree_build)
    endforeach()
endforeach()
add_example(77_uart_gps)
# the ISR profiler times with DWT CYCCNT, which the Cortex-M0+ does not have
add_example(78_isr_profiler RP2350_ONLY)
# the same on both cores: IsrProfiling in a SecondaryCore's list, each core's own SysTick and cycle counter
add_example(169_isr_profiler_core1 RP2350_ONLY CORE1_STACK_SIZE 8k)

# ---- the radio alone (pico2_w and pico_w only) ----
if(EXAMPLES_BOARD_WIFI)
    add_example(73_wifi_blink MIN_STACK_SIZE 24k)
    add_example(74_wifi_scan MIN_STACK_SIZE 24k)
    add_example(75_wifi_access_point MIN_STACK_SIZE 24k)
    add_example(76_wifi_roam MIN_STACK_SIZE 24k)

    # flash_wifi_settings: the network the examples join, from a private file into the two flash sectors they read it
    # from (common/WifiNetwork.hpp), through the probe the tree's images go through. The tree knows the file's path;
    # what is in it goes past the build into the flash (scripts/flash_wifi_settings.py).
    set(EXAMPLES_WIFI_CREDENTIALS
        "$ENV{HOME}/.config/kvasir/wiznet_wifi.conf"
        CACHE FILEPATH "The private file the target flash_wifi_settings stores on the board: mode 600, KEY=value lines")
    set(_wifi_route)
    if(KVASIR_DEBUG_PROBE)
        get_target_property(_probe_tool uc_log_probe_tool HOST_EXECUTABLE_PATH)
        set(_wifi_route --args-file ${CMAKE_CURRENT_BINARY_DIR}/debug_probe.args --probe-tool ${_probe_tool})
    elseif(jlinkexe)
        set(_wifi_route --args-file ${CMAKE_CURRENT_BINARY_DIR}/73_wifi_blink_release_log.printer_args --jlink
                        ${jlinkexe} --reset-script ${CMAKE_CURRENT_BINARY_DIR}/reset.jlink)
    endif()
    if(_wifi_route)
        add_custom_target(
            flash_wifi_settings
            COMMAND ${Python3_EXECUTABLE} -B ${CMAKE_CURRENT_LIST_DIR}/scripts/flash_wifi_settings.py --credentials
                    ${EXAMPLES_WIFI_CREDENTIALS} --writer ${KVASIR_DEVICES_ROOT}/tools/cyw43_networks.py ${_wifi_route}
            USES_TERMINAL VERBATIM)
        if(KVASIR_DEBUG_PROBE)
            add_dependencies(flash_wifi_settings uc_log_probe_tool)
        endif()
    endif()
endif()

# ---- the Pico 2 + W5500 alone (EXAMPLES_BOARD=pico2_w5500) ----
#
# Drive the W5500's own SPI pins (eth_*) from a PIO machine: the chip has to be there to answer.
if(EXAMPLES_BOARD STREQUAL "pico2_w5500")
    add_example(208_w5500_pio_spi_probe)
    add_example(209_pio_spi_queued)
endif()

# ---- the 80-pin RP2350B alone (EXAMPLES_BOARD=rp2350b) ----
#
# GPIO 37 is past the 30 pins of the RP2350A every other RP2350 tree builds for, so this one exists only where the chip
# has 48. It is what covers the PIO GPIO window (GPIOBASE): a state machine names a pin in five bits, so a pin above 31
# is reachable only with the window at 16, and both drivers on the instance have to agree on it.
add_example(76_ws2812_gpio37 RP2350B_ONLY)

# What the missing sibling repositories cost this tree, named once at the end rather than per example.
if(EXAMPLES_SKIPPED_GFX)
    list(JOIN EXAMPLES_SKIPPED_GFX ", " _skipped)
    message(STATUS "test_examples: no gfx checkout, so these are not built: ${_skipped}")
endif()
