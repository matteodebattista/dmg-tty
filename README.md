# dmg-tty

A Nintendo Game Boy (DMG-01) emulator that runs in the terminal. Written in C11,
no dependencies.

Status: CPU, timer, serial, PPU, APU (sound), joypad, OAM DMA,
ROM-only/MBC1/MBC3/MBC5 cartridges, battery saves with real-time clock, save
states. Sound output is implemented on Windows only for now.

## Layout

```
src/core/               emulation core: pure C, no OS or terminal dependencies
  sm83.[ch]             CPU, talks only to an sm83_bus (one callback = one M-cycle)
  gb.[ch]               the machine: owns the components, the clock, joypad, DMA
  bus.c                 memory map and I/O register dispatch
  timer.[ch]            DIV/TIMA/TMA/TAC (falling-edge model)
  serial.[ch]           SB/SC with an output hook for test ROMs
  ppu.[ch]              modes, STAT/VBlank interrupts, scanline renderer
  apu.[ch]              four sound channels, frame sequencer, resampler
  cart.[ch], mbc*.c     cartridge loading and mappers
  state.c               save states
src/frontend/headless/  dmg-headless: test runner (serial log, pass/fail exit code)
src/frontend/tty/       dmg-tty: the playable terminal frontend
  render.[ch]           framebuffer -> ANSI half-block stream (portable)
  input.[ch]            key events -> button mask (portable)
  term.h                platform interface: raw input, size, clock
  term_win32.c          Windows console backend
  term_posix.c          termios backend
  audio.h               sound device interface
  audio_win32.c         waveOut backend
  audio_null.c          silent fallback (other platforms)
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
ctest --test-dir build -j 8
```

## Playing

```sh
build/dmg-tty game.gb
```

The picture needs a terminal of at least 160x73 cells for 1:1 output (reduce the
font size or zoom out); smaller windows are scaled down, larger ones use an
integer scale. Use a real console (Windows Terminal, conhost, any Unix
terminal): with redirected stdin there is no keyboard.

| Key | Action |
|---|---|
| Arrows / W A S D | D-pad |
| X / Z | A / B |
| Enter / Backspace | Start / Select |
| P | Pause |
| F | Fast-forward on / off (4x, see `--turbo`) |
| M | Mute / unmute |
| C | Cycle palette: green, gray, dmg, pocket |
| 0-9 | Select the save-state slot |
| K / L | Save / load state in the selected slot (`<rom>.state0` .. `.state9`) |
| O | Debug overlay (registers, timings) |
| Q, Ctrl+C | Quit |

Options: `--color auto|truecolor|256|16`, `--palette NAME`, `--turbo N`,
`--mute`, `--hold-ms N`, `--frames N`, `--unthrottled`, `--stats`.

Sound glitches: the debug overlay (O) shows `snd <latency>@<rate> underruns <n>`.
If the underrun counter goes up when you hear a gap, the emulator could not
feed the sound card in time; if it does not, look at the output device.

Buttons can be remapped with `--bind BUTTON=KEY` (repeatable), for example
`--bind a=j --bind b=k --bind start=space`. Buttons: `up down left right a b
start select`. Keys: a single character, or `up down left right enter backspace
space`. The command keys in the table above cannot be bound.

Battery-backed cartridge RAM lives in `<rom>.sav`. It is written a couple of
seconds after the game changes it and again on exit, always through a
temporary file, so a crash cannot truncate it. On MBC3 cartridges the file also
carries the real-time clock (same 48-byte trailer as VBA/BGB/mGBA), and the
clock catches up with the time the emulator was closed.

Key releases: the Windows console reports real key-up events, so buttons behave
like a gamepad. Byte-stream terminals do not, so there a key stays pressed for
`--hold-ms` after each character received and holding a key relies on the
terminal's key repeat.

## Running a ROM headless

```sh
build/dmg-headless tests/roms/cpu_instrs/cpu_instrs.gb
build/dmg-headless --trace rom.gb > trace.log    # one CPU state line per instruction
build/dmg-headless --dump-frame out.pgm rom.gb   # final LCD picture
build/dmg-headless --dump-audio out.wav rom.gb   # sound output, 48 kHz WAV
```

Exit code: `0` pass, `1` fail, `2` no verdict (timeout or CPU locked), `3` usage/load error.

## Accuracy

- Blargg: `cpu_instrs`, `instr_timing`, `mem_timing`, `mem_timing-2`, `halt_bug`
  and all 12 `dmg_sound` ROMs pass.
- dmg-acid2: pixel-exact against the reference image.
- Mooneye: the ROMs in `tests/mooneye_passing.txt` pass. Known failures on DMG:
  `ppu/hblank_ly_scx_timing-GS`, `ppu/intr_2_mode0_timing_sprites` (mode 3 has a
  fixed length), `ppu/lcdon_timing-GS`, `ppu/lcdon_write_timing-GS`,
  `ppu/stat_lyc_onoff`, `timer/rapid_toggle`, `serial/boot_sclk_align`,
  `mbc1/multicart_rom_8Mb`. MBC2 is not implemented.
