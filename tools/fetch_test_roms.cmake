# Downloads the third-party test ROMs into tests/roms/ (git-ignored):
# Blargg's CPU/timing ROMs, dmg-acid2 and the Mooneye test suite.
#
#   cmake -P tools/fetch_test_roms.cmake
#
# The ROMs are third-party binaries and are intentionally not committed.

set(BASE_URL "https://raw.githubusercontent.com/retrio/gb-test-roms/master")
get_filename_component(DEST "${CMAKE_CURRENT_LIST_DIR}/../tests/roms" ABSOLUTE)

set(ROMS
    "cpu_instrs/cpu_instrs.gb"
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
    "instr_timing/instr_timing.gb"
    "mem_timing/mem_timing.gb"
    "mem_timing/individual/01-read_timing.gb"
    "mem_timing/individual/02-write_timing.gb"
    "mem_timing/individual/03-modify_timing.gb"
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

# Prefer the system curl: it uses the OS certificate store, while the libcurl
# bundled with some CMake builds ships without a CA bundle and fails TLS
# verification. Verification is never disabled.
find_program(CURL curl)

foreach(rom IN LISTS ROMS)
    set(out "${DEST}/${rom}")
    if(EXISTS "${out}")
        continue()
    endif()
    string(REPLACE " " "%20" url "${rom}")
    string(REPLACE "," "%2C" url "${url}")
    string(REPLACE "(" "%28" url "${url}")
    string(REPLACE ")" "%29" url "${url}")
    message(STATUS "Fetching ${rom}")
    if(CURL)
        execute_process(
            COMMAND "${CURL}" --fail --silent --show-error --location --create-dirs
                    --output "${out}" "${BASE_URL}/${url}"
            RESULT_VARIABLE code ERROR_VARIABLE status)
    else()
        file(DOWNLOAD "${BASE_URL}/${url}" "${out}" STATUS status TLS_VERIFY ON)
        list(GET status 0 code)
    endif()
    if(NOT code EQUAL 0)
        file(REMOVE "${out}")
        message(WARNING "Failed to download ${rom}: ${status}")
    endif()
endforeach()

# --- single files and archives from other sources ---------------------------
function(fetch url out)
    if(EXISTS "${out}")
        return()
    endif()
    message(STATUS "Fetching ${url}")
    if(CURL)
        execute_process(
            COMMAND "${CURL}" --fail --silent --show-error --location --create-dirs
                    --output "${out}" "${url}"
            RESULT_VARIABLE code ERROR_VARIABLE status)
    else()
        file(DOWNLOAD "${url}" "${out}" STATUS status TLS_VERIFY ON)
        list(GET status 0 code)
    endif()
    if(NOT code EQUAL 0)
        file(REMOVE "${out}")
        message(WARNING "Failed to download ${url}: ${status}")
    endif()
endfunction()

fetch("https://github.com/mattcurrie/dmg-acid2/releases/download/v1.0/dmg-acid2.gb"
      "${DEST}/acid2/dmg-acid2.gb")
fetch("https://raw.githubusercontent.com/mattcurrie/dmg-acid2/master/img/reference-dmg.png"
      "${DEST}/acid2/reference-dmg.png")

# Mooneye: prebuilt ROMs come as one archive with a single top-level folder.
set(MTS "mts-20240926-1737-443f6e1")
if(NOT EXISTS "${DEST}/mooneye/acceptance")
    fetch("https://gekkio.fi/files/mooneye-test-suite/${MTS}/${MTS}.tar.xz" "${DEST}/${MTS}.tar.xz")
    if(EXISTS "${DEST}/${MTS}.tar.xz")
        file(ARCHIVE_EXTRACT INPUT "${DEST}/${MTS}.tar.xz" DESTINATION "${DEST}")
        file(REMOVE_RECURSE "${DEST}/mooneye")
        file(RENAME "${DEST}/${MTS}" "${DEST}/mooneye")
        file(REMOVE "${DEST}/${MTS}.tar.xz")
    endif()
endif()
