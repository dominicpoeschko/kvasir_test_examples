# 121_own_probe

An image whose flash and log targets reach a J-Link of their own instead of the one the build tree names - for a
desk with one probe per board, where one tree-wide `JLINK_PROBE` would point every product at the same probe.
The feature is the build's; the firmware only reports its boot and a heartbeat.

## What it shows

- **`target_configure_kvasir(<target> JLINK_PROBE <nickname or serial> | JLINK_IP <address>)`** (Kvasir_SDK
  `cmake/util.cmake`): stored on the target (`KVASIR_JLINK_PROBE` / `KVASIR_JLINK_IP`), it wins over the
  `JLINK_PROBE` / `JLINK_IP` cache variables in the target's `flash_<target>` script, its `log_<target>` printer
  command, and `kvasir_bench.py` (which reads the log command). Either one names the whole connection:
  `JLINK_PROBE` alone is a USB probe even in a tree whose `JLINK_IP` names a network J-Link.
- Here through `add_example(121_own_probe JLINK_PROBE ... [JLINK_IP ...])` (the pass-through of test_examples'
  `add_example`) and two cache variables, `EXAMPLES_OWN_JLINK` (a nickname or serial number) and
  `EXAMPLES_OWN_JLINK_IP`. Both empty, the default: the tree's probe as it is now - no copy of it. (Until 2026-12-06
  the default was the tree's `JLINK_PROBE` at its FIRST configure, a cache entry that stayed: a tree whose probe
  changed kept this example on the old J-Link.)
- **`target_configure_kvasir(<target> KVASIR_DEBUG_PROBE <where>)`**: the image on a Kvasir debug probe of its own -
  `usb`, `usb:<serial>`, `net`, `net:<name or serial>`, `host:<address>[:<port>]`, the forms of the tree-wide
  `KVASIR_DEBUG_PROBE` cache variable (Kvasir_SDK `cmake/probe.cmake`). Its `flash_<target>` then goes through the probe
  (the target's running printer, else `uc_log_probe_tool`) and its printer gets `--backend probe`. What an image
  names goes before the tree's: its Kvasir probe, its J-Link, the tree's Kvasir probe, the tree's J-Link. Here:
  `EXAMPLES_OWN_DEBUG_PROBE` (default: empty). With none of the three the example names the tree's probe, Kvasir
  probe or J-Link, and follows it through `just set-probe` and a changed `JLINK_PROBE`.
- **A configure-time check** in CMakeLists.txt: every variant carries the example's probe, `01_blink` the tree's.
- **What an image names is where its printer starts.** The printer's window (`just log`, the Debugger tab) lists the
  J-Links and the Kvasir probes together and changes to any of them while it runs; the log goes on in the same window,
  and `kvasir_bench.py` asks the printer which probe it is on now. The next printer starts with the image's probe again.
- A probe named by **serial number** goes into the J-Link script unquoted (`USB 53002821`): JLinkExe takes a
  quoted value for a nickname and fails to connect (fixed in Kvasir_SDK `cmake/jlink.cmake` with this example).

## Run it

```sh
cmake build -DEXAMPLES_OWN_JLINK=53002821                 # the Feather's probe by serial; the tree says "Base Black"
grep '^USB' build/121_own_probe_sanitize_flash.jlink      # USB 53002821 - and 116_aglio_wire's: USB "Base Black"
python3 ../Kvasir_SDK/tools/kvasir_bench.py flash build 121_own_probe_sanitize
python3 ../Kvasir_SDK/tools/kvasir_bench.py printer start build 121_own_probe_sanitize   # on probe '53002821'
cmake -U EXAMPLES_OWN_JLINK build                         # back to the tree's probe

cmake build -DEXAMPLES_OWN_DEBUG_PROBE=usb               # this image alone on the Kvasir probe on USB
grep -A1 -x -e --backend build/121_own_probe_sanitize.printer_args     # --backend / probe; 116_aglio_wire's has none
python3 ../Kvasir_SDK/tools/kvasir_bench.py cycle build 121_own_probe_sanitize   # built, flashed through the probe,
                                                          # its printer stays: "on the Kvasir probe on USB"
cmake -U EXAMPLES_OWN_DEBUG_PROBE build
```

## Wiring

None.

## Expected log

Through a Kvasir probe the same lines: Pico 2 W, sanitize, `EXAMPLES_OWN_DEBUG_PROBE=host:<address>` in a tree that names
no probe, `kvasir_bench.py cycle` without one either (2026-12-25), 0 UB reports. The generated commands are also checked
in a tree of their own (Kvasir_SDK `tests/probe_targets`).

Feather RP2350, 2026-10-08, sanitize, flashed with no printer running (JLinkExe through `USB 53002821`), then
logged through a printer on `--probe 53002821`, 0 UB reports:

```
boot: test_examples(... 121_own_probe_sanitize ...) reset cause: por
121_own_probe: flashed and logged through the J-Link this target names
OWNPROBE|BEAT|1
OWNPROBE|BEAT|2
...
```
