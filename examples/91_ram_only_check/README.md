# 91_ram_only_check

A `RAM_ONLY` image that only looks at itself - the harmless counterpart of `72_ram_only_nuke`, which
erases the whole flash. It checks that it really runs from RAM, started the way the J-Link script
and the log printer start a RAM image, and counts its loads across the printer's resets.

## What it shows

- **`RAM_ONLY`** in `add_example()`: the chip's RAM-only linker file, no flash region.
- **How a debugger starts a RAM image** (Kvasir_SDK `cmake/jlink.cmake` + `tools/ram_image_jlink.py`
  for the script, uc_log `JLink::flashRamImage` for the printer): every NVIC enable/pending cleared,
  VTOR = the image's own table, MSP and PC from its first two words, `go` - no reset (a reset boots
  flash). Checked from inside: the table, the code and SP in SRAM, VTOR on the table, the reset
  vector in SRAM, nothing pending in the NVIC.
- **A reset of a RAM image is a reload**: `kvasir_bench.py reset` through a printer started with
  `--ram_image` (kvasir_bench adds it for a RAM_ONLY target) downloads the hex again and jumps to it.
  A counter in `.noInit` (not in the hex) survives the reload and counts the loads.
- **The flash is not touched**: its first word is read at the start and at the end of the run. A different
  flash image in between (another first word) starts a new load series.

## Running it

```
python3 Kvasir_SDK/tools/kvasir_bench.py printer start test_examples/build 91_ram_only_check_sanitize --jlink "<your J-Link>"
python3 Kvasir_SDK/tools/kvasir_bench.py flash test_examples/build 91_ram_only_check_sanitize   # a RAM load
python3 Kvasir_SDK/tools/kvasir_bench.py reset test_examples/build 91_ram_only_check_sanitize   # a reload
```

Or with no printer: `cmake --build test_examples/build --target flash_91_ram_only_check_sanitize` (the
J-Link script). A power cycle or a flash image afterwards leaves no trace of it.

## Wiring

None.

## Expected log

```
91_ram_only_check: load 1 of this image since it was first loaded
RAMONLY|CHECK|vector_table_in_ram|0x20000000|SRAM|ok
RAMONLY|CHECK|vtor|0x20000000|the image's own table|ok
RAMONLY|CHECK|code_in_ram|0x2000....|SRAM|ok
RAMONLY|CHECK|sp_in_ram|0x2008....|SRAM|ok
RAMONLY|CHECK|reset_vector_in_ram|0x2000....|SRAM|ok
RAMONLY|INFO|nvic pending[0] 0x02000000, asserted by their sources 0x02000000
RAMONLY|CHECK|nvic_leftover|0x00000000|0: only lines their sources assert|ok
RAMONLY|INFO|nvic pending[1] 0x........, asserted by their sources 0x........
RAMONLY|CHECK|nvic_leftover_hi|0x00000000|0: only lines their sources assert|ok
RAMONLY|CHECK|flash_untouched|0x........|its first word at this boot's start|ok
RAMONLY|DONE|loads=1|ok=8|failed=0
```

(`ok=7` on the RP2040: one NVIC word; a Pico reads `0x00018040` pending and asserted - both cores'
FIFO IRQs and XIP_IRQ. Pending lines that a clear brings back at once are asserted by their sources
right now and are no leftovers; the RP2350's POWMAN_IRQ_TIMER is one after 67/68 left an alarm set.) After each `reset`: `load 2`, `load 3`, ...
