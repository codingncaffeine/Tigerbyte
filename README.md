<p align="center"><img src="assets/tigerbyte_banner.png" alt="Tigerbyte" width="720"></p>

# Tigerbyte

A work-in-progress [libretro](https://www.libretro.com/) core emulating the
**Tiger Game.com** (1997) — Tiger Electronics' cartridge-based handheld with a
Sharp SM8521 CPU, a 200×160 grayscale LCD, and a resistive touchscreen.

Because it's a libretro core, Tigerbyte runs in libretro frontends — it's being
built for **Emutastic** — across desktop and mobile. On a touchscreen device,
your finger maps directly to the stylus.

## Status

Work in progress. The console's menu and the cartridge games tested so far
start and play. Accuracy work continues, mostly on sound and timing. Save
states are not supported yet.

## Building

Requires a C99 compiler.

- **Windows (MSYS2 mingw64):** `mingw32-make`
- **Linux:** `make platform=unix`
- **macOS:** `make platform=osx` (add `ARCH=arm64` or `ARCH=x86_64` to build for a
  specific kind of Mac)

Produces `tigerbyte_libretro.dll`, `tigerbyte_libretro.so` or
`tigerbyte_libretro.dylib`; load it as a core in your libretro frontend.

## Test programs

`make asm` builds `bin/tbasm`, a small assembler for the SM8521 that is used to
write test programs for the core. `make asmtest` checks it against
`tools/tbasm_forms.asm`, which lists every instruction form with the bytes it
should produce. `make cputest` assembles `tools/addr_modes.asm`, runs it on the
CPU core alone, and checks the memory it leaves against the values stated in
the source.

## System files

Booting requires the console's original system ROM image(s), which are not
included with the core. Place your own copies in your frontend's system directory.

## License

Licensed under the **GNU General Public License v3.0 or later** — see
[LICENSE](LICENSE).

Portions of the SM8521 CPU and hardware emulation were developed with reference
to the MAME project's BSD-3-Clause SM8500 driver (© Wilbert Pol, Robbbert); that
attribution is retained in the relevant source files.
