# 123_log_loss

Log lines the target drops become visible. A burst far larger than the RTT ring, from the thread and from a timer
interrupt, with every tenth line long enough to be written in pieces; the log backend counts what it drops and says
so in the log. Then a panic through a full ring, whose own line still arrives. A tour across boots in `.noInit`: each
boot (`kvasir_bench.py reset`) runs the next step: burst, then four fatal paths through a full ring - `KVASIR_PANIC`,
a failed `KVASIR_CHECK_EQ`, a bus fault (the fault dump), an unhandled interrupt - each of whose own crit line must
arrive.

## What it shows

- **`uc_log::LossPolicy::Counted<>`**, the last template parameter of the RTT backend in
  `common/HWConfigCommon.hpp` (every example has it). With the default, `LossPolicy::Silent`, a line that does not
  fit is gone without a trace; this example does not build with it (it reads the ledger).
- **"⚠ N log records lost on this channel"**: a warn line of module `uc_log`, written in front of the next line that
  fits on the ring that lost them, with that line's time ("lost before this"). A printer that knows it counts it too:
  a Status-tab error `channel N: the target dropped ...`, `📉 N` in the header bar and `target_lost` in the control
  socket's `status`.
- **A record is dropped whole**: each piece is staged past the ring's published write offset and the record is
  published at its end, or not at all, so a later piece can never land after an earlier one was dropped. So no
  `resync` and no `corrupted data` from the printer, however long the lines (uc_log's `uc_log_test_loss_ledger`).
- **The accounting identity**: per ring, the BURST lines that arrive plus the N of the lost lines equal what was
  written (3000 on the thread ring, 2000 on the ISR ring).
- **The ledger** (`::lossLedger`, 16 bytes a ring: lost, reported) read back by the firmware itself in the `LEDGER`
  line. The printer reads it every 2 s too: a ring that dropped records and has written nothing since gets a
  message `ring N: K log records dropped, not yet reported in-band`.
- **`Kvasir::Panic::beginFatal()`** (`KVASIR_PANIC` calls it, and every fatal path of the SDK before its log line):
  from there on a line that does not fit waits while the printer reads (at most 250 ms without progress), so the
  panic's own line arrives through a full ring. Without it the line would be dropped like the fill lines before it.
- **The other fatal paths** (steps 2-4): a failed `KVASIR_CHECK_EQ`, a read of 0xF0000000 (a precise BusFault on
  the M33, a HardFault on the M0+: Kvasir's fault dump) through `Kvasir::Fault::Inject::busFaultLoad()`
  (`kvasir/Runtime/FaultInject.hpp`: one word load from the chip package's `Port::UnmappedAddress`, an address its
  memory map gives to nothing), and a forced NVIC line without a handler (RP2350 IRQ 46
  SPAREIRQ_IRQ_0; RP2040 IRQ 26, one of the six lines that are not connected but can be forced through ISPR,
  datasheet 2.3.2; chip_rp2040's vector table has entries for 26..31). The fault dump and the unhandled-interrupt line
  come from handler mode, on the ISR ring: the thread ring's last drops are then announced by the ring's next line
  (none) or by the printer's ledger read. `tools/check_fatal_sites.py` (Kvasir_SDK ctest `kvasir_test_fatal_sites`)
  checks that every SDK site that logs before a raise calls `beginFatal()` first.
- What a log line costs with the counting backend (`CYCLES`, core cycles on a drained ring).

## Wiring

None.

## Run it

```
K=Kvasir_SDK/tools/kvasir_bench.py
python3 $K flash test_examples/build 123_log_loss_sanitize          # the next step of the tour
python3 $K wait-for test_examples/build 123_log_loss_sanitize 'LOSS\|DONE|LOSS\|PANIC'
python3 $K reset test_examples/build 123_log_loss_sanitize          # the other step
python3 $K messages test_examples/build 123_log_loss_sanitize --errors
```

The panic step halts on `bkpt 5` (`wait-for` exits 3, `crash` names KVASIR_PANIC): the image names
`Panic::OnPanic::Halt` as its `Panic::PanicReaction` (the default would reboot); it waits 300 ms first, because
right after the printer's own reset the RP2350 has halting debug off for a few tens of ms (112_late_boot_lines) and
the breakpoint would become a HardFault.

## Expected log

Feather RP2350, `123_log_loss_sanitize` (`kvasir_bench.py ub` = 0 afterwards). The counts vary from run to run (when
the printer reads), the sums do not.

Burst step:

```
       0.202 ms LOSS|STEP|0|burst
       ...                              (893 LOSS|BURST lines on channel 0, 1279 LOSS|ISRBURST lines on channel 1)
      16.642 ms [uc_log] ⚠ 1 log records lost on this channel (ring full, or no debugger)
     110.745 ms [uc_log] ⚠ 1 log records lost on this channel (ring full, or no debugger)
    1634.419 ms [uc_log] ⚠ 720 log records lost on this channel (ring full, or no debugger)
    1634.419 ms LOSS|ISRAFTER|2000 lines
    2086.536 ms [uc_log] ⚠ 2106 log records lost on this channel (ring full, or no debugger)
    2086.536 ms LOSS|AFTER|thread burst 3000 lines, isr burst 2000 lines
    2086.579 ms LOSS|LEDGER|thread lost=2107 reported=2107|isr lost=721 reported=721|no ring lost=0
    2090.104 ms LOSS|CYCLES|200 lines|2618 cycles a line
    2090.126 ms LOSS|DONE|burst=3000|isr=2000
```

893 + 1 + 2106 = 3000 and 1279 + 1 + 720 = 2000. Status tab: `channel 0: the target dropped 2106 log records before
2.087 s ...`, `📉 2828`.

Panic step:

```
       0.211 ms LOSS|STEP|1|panic
       ...                              (1112 LOSS|FILL lines, and lost-lines whose N add up to 1888)
     396.687 ms [uc_log] ⚠ 496 log records lost on this channel (ring full, or no debugger)
     399.340 ms LOSS|PANIC|the last line, after 3000 fill lines
```

then `core halted ... bkpt`. The Pico (RP2040) gives the same sums.

Steps 2-4 (FILL lines + announced lost = 3000 in every step):

```
LOSS|STEP|2|KVASIR_CHECK   ... CHECK(checkedValue == 8U) failed: 7 vs 8: LOSS|CHECKFAIL|after 3000 fill lines
LOSS|STEP|3|fault          ... COREFAULT type(BusFault) forced(false) info(PreciseDataAccessError) ... address(optional(0xf0000000))
                               (Pico: COREFAULT type(HardFault) info(EscalatedFault) ...)
LOSS|STEP|4|unhandled interrupt ... unhandled interrupt fired, IRQ=46   (Pico: IRQ=26)
```

