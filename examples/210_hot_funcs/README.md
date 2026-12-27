# 210_hot_funcs

RP2350 only. A function marked `[[KVASIR_HOT_FUNC]]` (Kvasir_SDK `kvasir/Util/attributes.hpp`) in an image built with
`HOT_FUNCS ram` (`add_example(210_hot_funcs RP2350_ONLY HOT_FUNCS ram WARM_FUNCS ram)`, i.e.
`target_configure_kvasir(... HOT_FUNCS ram WARM_FUNCS ram)`). The image's option decides where its marked functions run:

| `HOT_FUNCS` | where a `[[KVASIR_HOT_FUNC]]` function goes |
|---|---|
| `off` (default) | nowhere special: the attribute is empty, the image is byte for byte what it was without it |
| `flash` | grouped at the start of `.text` (input section `.text.hotfunc`) |
| `ram` | copied from flash with `.data` at boot (input section `.hotfunc`) and run from SRAM |

`[[KVASIR_WARM_FUNC]]` is its companion, for the small functions a hot one calls out of line. They stay in flash unless the
image also has `WARM_FUNCS ram` (`off` is the default, and the attribute is empty then); it needs `HOT_FUNCS ram`. In
flash each of them takes lines of the XIP cache, and which push each other out is an accident of the link; in RAM they
cost their size. The build writes `<image>_warm.txt` for such an image: which flash functions the RAM code still calls,
with their size, how often they are called and where they are defined.

It is a speed placement, not a RAM function (`KVASIR_RAM_FUNC_ATTRIBUTES`). It may call flash, keeps its sanitizer
checks, and `check_ram_funcs.py` does not check it. clang only: with gcc the attribute is empty.

Why it exists: on the RP2350 code runs from flash through a 16 KiB XIP cache (datasheet 4.4.1). A main loop larger than
the cache keeps evicting its own code, and every evicted 8-byte line is a flash read again. wiznet_playground's network
loop measured that way (wiznet TODO 000018): the same image run from SRAM gave +65 % TCP throughput.

## What it shows

- **Placement:** `crcHot` (marked) lies in SRAM (RP2350 datasheet 2.2: 0x20000000..0x20082000), and `crcFlash`, its
  unmarked twin, lies in the flash window. The twin uses another CRC polynomial: two identical bodies would be folded
  into one by the link's `--icf=all`.
- **A cold call:** before it, 32 KiB of constant data are read through the cached XIP window. That is twice the
  cache, so none of the twin's code is cached any more, as in a main loop larger than the cache. Each function is
  128 unrolled CRC steps of straight-line code, about 1 KiB, the shape of a protocol layer's receive function. The
  twin misses once per 8-byte line. The marked function makes no XIP access at all. The XIP counters are cleared
  right before each call and read right after it, by a measuring function that is marked as well, so they count
  that call alone.
- **A warm call:** called again at once, the twin finds its lines in the cache, all but a few that `main()` itself took.
- **The second mark:** `crcWarm` lies in SRAM as well, and its cold call makes no XIP access.
- Results checked against `constexpr` values. The example judges itself: `HOT|DONE|ok=10|fail=0`.

## Expected log

`release_log` on a Pico 2 W (150 MHz), 2026-12-26. The `sanitize` image gives the same verdict with 672 cycles for
`crcHot`, and 9042 cycles and 236 misses for the cold `crcFlash` (UB 0):

```
boot: test_examples(0.3.0+... 210_hot_funcs_release_log/size Clang-23.1.7) reset cause: coreReset
board: Raspberry Pi Pico 2 W (RP2350A, 150 MHz, 4 MiB flash)
HOT|START|210_hot_funcs: [[KVASIR_HOT_FUNC]] and [[KVASIR_WARM_FUNC]] in an image built with HOT_FUNCS ram and WARM_FUNCS ram
HOT|PLACE|crcHot at 0x200786ac|crcWarm at 0x20078dac|crcFlash at 0x10002a10
HOT|EVICT|32 KiB of flash read before each cold call (sum 0xac2ed000)
HOT|COLD|crcHot|594 cycles|0 XIP accesses, 0 misses|crc 0x4d28
HOT|COLD|crcWarm|594 cycles|0 XIP accesses, 0 misses|crc 0x39ed
HOT|COLD|crcFlash|7745 cycles|892 XIP accesses, 187 misses|crc 0xa71a
HOT|WARM|crcHot|594 cycles|0 XIP accesses, 0 misses|crc 0x4d28
HOT|WARM|crcFlash|980 cycles|892 XIP accesses, 0 misses|crc 0xa71a
HOT|DONE|ok=10|fail=0
```

Cold, the twin in flash costs 13 times as much as the same code in SRAM: about 38 cycles for each of its 187 missed
lines. Warm, the two are close; this function happens to be faster from SRAM, but code and data share SRAM's banks,
so that is not a rule.
