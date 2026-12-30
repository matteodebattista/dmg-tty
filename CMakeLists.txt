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
    src/core/apu.c
    src/core/bus.c
    src/core/cart.c
    src/core/gb.c
    src/core/mbc1.c
    src/core/mbc3.c
    src/core/mbc5.c
    src/core/ppu.c
    src/core/serial.c
    src/core/sm83.c
    src/core/state.c
    src/core/timer.c)
target_include_directories(dmgcore PUBLIC src)
if(UNIX)
    target_link_libraries(dmgcore PUBLIC m)
endif()

# --- Frontends -------------------------------------------------------------
add_executable(dmg-headless src/frontend/headless/main.c)
target_link_libraries(dmg-headless PRIVATE dmgcore)

# Terminal frontend: portable logic (renderer, input) + one platform file.
add_library(dmgtty STATIC
    src/frontend/tty/input.c
    src/frontend/tty/render.c)
target_include_directories(dmgtty PUBLIC src)
if(WIN32)
    target_sources(dmgtty PRIVATE
        src/frontend/tty/term_win32.c
        src/frontend/tty/audio_win32.c)
    target_link_libraries(dmgtty PUBLIC winmm)
else()
    target_sources(dmgtty PRIVATE
        src/frontend/tty/term_posix.c
        src/frontend/tty/audio_null.c)
endif()

add_executable(dmg-tty src/frontend/tty/main.c)
target_link_libraries(dmg-tty PRIVATE dmgcore dmgtty)

# --- Tests -----------------------------------------------------------------
enable_testing()

foreach(name test_sm83 test_system test_video test_apu test_tty)
    add_executable(${name} tests/unit/${name}.c)
    target_link_libraries(${name} PRIVATE dmgcore dmgtty)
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
    "halt_bug.gb"
    "dmg_sound/rom_singles/01-registers.gb"
    "dmg_sound/rom_singles/02-len ctr.gb"
    "dmg_sound/rom_singles/03-trigger.gb"
    "dmg_sound/rom_singles/04-sweep.gb"
    "dmg_sound/rom_singles/05-sweep details.gb"
    "dmg_sound/rom_singles/06-overflow on trigger.gb"
    "dmg_sound/rom_singles/07-len sweep period sync.gb"
    "dmg_sound/rom_singles/08-len ctr during power.gb"
    "dmg_sound/rom_singles/09-wave read while on.gb"
    "dmg_sound/rom_singles/10-wave trigger while on.gb"
    "dmg_sound/rom_singles/11-regs after power.gb"
    "dmg_sound/rom_singles/12-wave write while on.gb")

foreach(rom IN LISTS DMG_TEST_ROMS)
    if(EXISTS "${DMG_TEST_ROM_DIR}/${rom}")
        add_test(NAME "rom.${rom}"
                 COMMAND dmg-headless --quiet --max-seconds 120 "${DMG_TEST_ROM_DIR}/${rom}")
    endif()
endforeach()

# dmg-acid2 is a visual test: the expected hash is the frame that matches the
# project's reference image (reference-dmg.png) pixel for pixel.
if(EXISTS "${DMG_TEST_ROM_DIR}/acid2/dmg-acid2.gb")
    add_test(NAME "rom.acid2/dmg-acid2.gb"
             COMMAND dmg-headless --quiet --max-seconds 2 --expect-frame B312E6F6
                     "${DMG_TEST_ROM_DIR}/acid2/dmg-acid2.gb")
endif()

# Mooneye: only the ROMs listed as passing are registered (regression net).
file(STRINGS "${CMAKE_SOURCE_DIR}/tests/mooneye_passing.txt" DMG_MOONEYE_ROMS REGEX "^[^#]")
foreach(rom IN LISTS DMG_MOONEYE_ROMS)
    if(EXISTS "${DMG_TEST_ROM_DIR}/mooneye/${rom}")
        add_test(NAME "rom.mooneye/${rom}"
                 COMMAND dmg-headless --quiet --max-seconds 20 "${DMG_TEST_ROM_DIR}/mooneye/${rom}")
    endif()
endforeach()
