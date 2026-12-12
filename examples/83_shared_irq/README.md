# 83_shared_irq

One interrupt vector, four sources, three drivers - and no ISR written by hand. Two pins' edges
come from the chip package's `Kvasir::Io::GpioPinEdges`, a third pin's from a sub-interrupt
declared in the example; Startup groups all of them on the `io_bank0` vector into one generated
ISR. The edges are made in software, so nothing has to be wired.

## What it shows

- **`kvasir/StartUp/SharedIsr.hpp`**: a peripheral declares

  ```cpp
  using SubIsrs = brigand::list<Kvasir::Nvic::SubIsr<IoIrq, &onEdge,
      Kvasir::Nvic::Status<IoBank::PROC0_INTS1::gpio15_edge_high>,     // pending? (masked status)
      Kvasir::Nvic::ClearLast<IoBank::INTR1::gpio15_edge_high>,        // write-one-to-clear, after
      Kvasir::Nvic::Enable<IoBank::PROC0_INTE1::gpio15_edge_high>,     // set at init
      3>>;                                                             // NVIC priority
  ```

  instead of an `Isr`. Startup collects every `SubIsr` of its list by vector and generates one
  dispatcher per vector: it reads the status registers once, then clears and calls each pending
  child in list order; the children's enable bits are written at init, merged per register. The
  children of one vector must agree on the priority (a build error otherwise), and
  `ClearFirst`/`ClearLast` must name a field the generated header marks write-one-to-clear.
- **`ClearFirst` vs `ClearLast`**: `GpioPinEdges` clears before the handler, so an edge during the
  handler fires the line again; the hand-written child clears after it, so such an edge is merged
  into the one being handled - right for a "something happened" flag, wrong for an edge counter.
- **Why `io_bank0`**: it is a vector both chips share between many sources (both edges of every
  GPIO in the bank), whereas each TIMER alarm has its own line. `GpioPinEdges` is the chip
  package's driver on it; GPIO15's child shows the same contract with the generated field names.
- **An interrupt forced from software**: `IO_BANK0 GPIOn_CTRL.IRQOVER` (bits 29:28; RP2350 data
  sheet Table 683, RP2040 data sheet Table 286: 2 drives the pin's interrupt low, 3 high, 0
  normal). On a pulled-up pin LOW then HIGH is one falling and one rising edge in `INTR`.
  `INOVER` does not do it: the edge detector sits before it.
- **One entry, several children**: with interrupts masked (`Core::IrqGuard`) all three pins
  are pulsed - GPIO15 first - and on unmask the one ISR entry serves all four pending children in
  list order (A falling, A rising, B rising, GPIO15), not in the order the edges came.

## Wiring

None. The pins are the encoder's A and B (`Pin::enc_a`, `Pin::enc_b`: D9 and D10 on the Feather,
GPIO6 and 7 on the Pico boards) and GPIO15, all inputs with pull-ups. An encoder attached to A/B
adds its own edges to the counts - leave them open.

## Expected log

```
board: Adafruit Feather RP2350 HSTX (RP2350A, 150 MHz, 8 MiB flash)
83_shared_irq: GPIO9 (both edges) and GPIO10 (rising) through GpioPinEdges, GPIO15 (rising) through a hand-written SubIsr, all on io_bank0; 20 rounds
one at a time: A falling 20 rising 20, B rising 20, custom 20 (expected 20 each), 0 waits ran out
all at once: 4 calls in the order 1 2 3 4 (1 = A falling, 2 = A rising, 3 = B rising, 4 = custom)
SHIRQ|DONE|rounds=20|a_falling=21|a_rising=21|b_rising=21|custom=21|ok=5|fail=0
```

A check that fails is logged as `SHIRQ|FAIL|<what>` before the `DONE` line. The RP2040 data sheet
does not say where the override sits relative to the edge detector; this example is the test.

## Run it

From `kvasir_work`, the Feather on its probe (`build_pico` and the Pico's probe for the RP2040):

```
B=test_examples/build T=83_shared_irq_sanitize
JLINK_PROBE="Base Black" python3 Kvasir_SDK/tools/kvasir_bench.py printer start $B $T
python3 Kvasir_SDK/tools/kvasir_bench.py flash $B $T
python3 Kvasir_SDK/tools/kvasir_bench.py wait-for --timeout 30 $B $T 'SHIRQ\|DONE'
```
