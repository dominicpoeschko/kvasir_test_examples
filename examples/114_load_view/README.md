# 114_load_view

An initialised RAM section that no CMake list names reaches the flash image, because the flash
artefacts are cut from the ELF's load view.

## What it shows

- **The load view decides what is flashed**: `loadViewWords` lives in `.load_view_check`, a section
  of this example's own linker fragment (`load_view.ld`: `INSERT AFTER .data`, its load image right
  after `.data`'s in flash). Neither the SDK nor the chip package knows that name. `_flash.hex`,
  `.bin` and `.uf2` carry it because the linker loads it: `Kvasir_SDK/cmake/tools/elf_image.py` takes
  every section with contents inside a loaded segment, at its load address. Before 2026-10-08 the
  artefacts were cut by a list of section names (`.vectors .text .data` + the chip's
  `TARGET_EXTRA_FLASH_SECTIONS`); such a section linked green and was flashed as erased flash.
- **The image end moves with it**: the fragment also sets `_LINKER_image_end_flash_` (Kvasir_SDK
  `linker/common.ld`, the end of the flash image) past the section, after the chip's script (lld appends the
  fragment's top-level assignment, the last one wins; `MAX` keeps what the chip loads after `.data`). Without that
  line `elf_image.py` fails the link: "section .load_view_check is loaded at ..., 16 bytes past
  _LINKER_image_end_flash_".
- **Load image and copy**: `main()` reads the load image where it was flashed, copies it to its RAM
  address itself (no startup code knows the section) and compares both with the initialisers.

Built in the clang trees only: GNU ld does not take the fragment's `INSERT AFTER .data` next to the
chip's `-T` script (".data not found for insert"). `elf_image.py` itself is checked with GNU ld too, by
`Kvasir_SDK/tests/elf_image`.

## Wiring

None.

## Expected log

```
board: Adafruit Feather RP2350 HSTX (RP2350A, 150 MHz, 8 MiB flash)
114_load_view: 16 bytes, load image at 0x1000xxxx, run at 0x2000xxxx
LOADVIEW|DONE|ok=3|fail=0
```

A missing load image logs `LOADVIEW|FAIL|load image in flash` and `LOADVIEW|FAIL|copy in RAM`
before the DONE line.

## Run it

```bash
K=Kvasir_SDK/tools/kvasir_bench.py B=test_examples/build T=114_load_view_sanitize
python3 $K printer start $B $T
python3 $K flash $B $T
python3 $K wait-for $B $T 'LOADVIEW\|DONE' --timeout 20
python3 $K ub $B $T
```
