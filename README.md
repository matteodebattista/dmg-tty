# dmg-tty

A Nintendo Game Boy (DMG-01) emulator that runs in the terminal. Written in C11.

Status: **Milestone 1** — CPU core, memory bus, timer, serial hook, ROM-only/MBC1
cartridges and a headless test runner. No video or input yet.

## Layout

```
src/core/               emulation core: pure C, no OS or terminal dependencies
  sm83.[ch]             CPU, talks only to an sm83_bus (one callback = one M-cycle)
  gb.[ch]               the machine: owns the components and the clock
  bus.c                 memory map and I/O register dispatch
  timer.[ch]            DIV/TIMA/TMA/TAC (falling-edge model)
  serial.[ch]           SB/SC with an output hook for test ROMs
  ppu.[ch]              placeholder: LY timing + VBlank IRQ only
  cart.[ch], mbc1.c     cartridge loading and mappers
src/frontend/headless/  dmg-headless: test runner (serial log, pass/fail exit code)
tests/unit/             dependency-free unit tests
tests/roms/             third-party test ROMs (git-ignored, see below)
tools/                  helper scripts
```

## Build and test

```sh
cmake -S . -B build -G Ninja
cmake --build build
ctest --test-dir build --output-on-failure
```

Test ROMs are not part of the repository. Fetch them once, then re-run CMake so
they are registered as CTest cases:

```sh
cmake -P tools/fetch_test_roms.cmake
cmake -S . -B build
ctest --test-dir build
```

## Running a ROM headless

```sh
build/dmg-headless tests/roms/cpu_instrs/cpu_instrs.gb
build/dmg-headless --trace rom.gb > trace.log   # one CPU state line per instruction
```

Exit code: `0` pass, `1` fail, `2` no verdict (timeout or CPU locked), `3` usage/load error.
