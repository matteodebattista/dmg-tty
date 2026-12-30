# Downloads Blargg's Game Boy test ROMs into tests/roms/ (git-ignored).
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
    "halt_bug.gb")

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
