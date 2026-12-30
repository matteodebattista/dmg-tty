cmake_minimum_required(VERSION 3.19) # CMP0110: test names with spaces
project(dmg-tty LANGUAGES C)

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_C_EXTENSIONS OFF)
if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
    set(CMAKE_BUILD_TYPE Release)
endif()

if(MSVC)
    add_compile_options(/W4)
else()
    add_compile_options(-Wall -Wextra -Wpedantic -Wshadow -Wconversion -Wno-sign-conversion)
endif()

# --- Emulation core: pure C, no OS / terminal dependencies -----------------
add_library(dmgcore STATIC
    src/core/bus.c
    src/core/cart.c
    src/core/gb.c
    src/core/mbc1.c
    src/core/ppu.c
    src/core/serial.c
    src/core/sm83.c
    src/core/timer.c)
target_include_directories(dmgcore PUBLIC src)

# --- Frontends -------------------------------------------------------------
add_executable(dmg-headless src/frontend/headless/main.c)
target_link_libraries(dmg-headless PRIVATE dmgcore)

# --- Tests -----------------------------------------------------------------
enable_testing()

foreach(name test_sm83 test_system)
    add_executable(${name} tests/unit/${name}.c)
    target_link_libraries(${name} PRIVATE dmgcore)
    add_test(NAME unit.${name} COMMAND ${name})
endforeach()

# Test ROMs are not redistributed with the project. Fetch them with
#   cmake -P tools/fetch_test_roms.cmake
# and re-run cmake: every ROM found below becomes a CTest case.
set(DMG_TEST_ROM_DIR "${CMAKE_SOURCE_DIR}/tests/roms" CACHE PATH "Directory with test ROMs")
set(DMG_TEST_ROMS
    "cpu_instrs/individual/01-special.gb"
    "cpu_instrs/individual/02-interrupts.gb"
    "cpu_instrs/individual/03-op sp,hl.gb"
    "cpu_instrs/individual/04-op r,imm.gb"
    "cpu_instrs/individual/05-op rp.gb"
    "cpu_instrs/individual/06-ld r,r.gb"
    "cpu_instrs/individual/07-jr,jp,call,ret,rst.gb"
    "cpu_instrs/individual/08-misc instrs.gb"
    "cpu_instrs/individual/09-op r,r.gb"
    "cpu_instrs/individual/10-bit ops.gb"
    "cpu_instrs/individual/11-op a,(hl).gb"
    "cpu_instrs/cpu_instrs.gb"
    "instr_timing/instr_timing.gb"
    "mem_timing/individual/01-read_timing.gb"
    "mem_timing/individual/02-write_timing.gb"
    "mem_timing/individual/03-modify_timing.gb"
    "mem_timing/mem_timing.gb"
    "mem_timing-2/mem_timing.gb"
    "halt_bug.gb")

foreach(rom IN LISTS DMG_TEST_ROMS)
    if(EXISTS "${DMG_TEST_ROM_DIR}/${rom}")
        add_test(NAME "rom.${rom}"
                 COMMAND dmg-headless --quiet --max-seconds 120 "${DMG_TEST_ROM_DIR}/${rom}")
    endif()
endforeach()
