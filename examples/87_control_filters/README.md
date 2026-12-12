# 87_control_filters

The SDK's small control toolbox (`Kvasir_SDK/src/kvasir/Control/`) on two kinds of input: the
chip's own temperature sensor, filtered and mapped through a table, and a simulated heater that a
PID drives to a ramped setpoint - once in float, once in fixed point, side by side. The simulation
runs once at compile time, where a `static_assert` proves both loops settle, and once on the
device, where the log shows them and what one update of each costs.

## What it shows

- **`MedianOf<T, N>`** (`Median.hpp`): the median of the last N samples, empty until N have arrived
  - a spike in the raw ADC stream does not get through (a `static_assert` feeds it one).
- **`MovingAverage<T, N>`** and **`Ema<T>`** (`Average.hpp`): the mean of the last N (integral
  samples summed exactly in 64 bits; an empty filter is empty, not zero), and an exponential
  average that works on an mp-units temperature directly (`Ema<HW::Celsius>`).
- **`interpolate<Table>(x)`** and **`UniformTable`** (`Interpolate.hpp`): a piecewise-linear fan
  curve whose x values are checked at compile time to increase, clamped outside its range; the
  same curve on an even grid (an index, no search). Both are `static_assert`ed at a few points.
- **`Ramp<T>`** (`Ramp.hpp`): a slew limiter - the PID's setpoint moves 5 C/s at most and lands on
  its target exactly.
- **`Pid<T>`** (`Pid.hpp`): output limits with anti-windup, the derivative on the measurement
  through a filter, `dt` from the caller as a `std::chrono` duration. No clock inside, so the whole
  closed loop runs in a constant expression as well as on the core.
- **`Pid<std::int32_t, std::milli, std::chrono::milliseconds>`**: the same controller in fixed point
  (`FixedPid`). Temperatures in 0.01 C, the heater in 0.01 % (0..10000), the gains in thousandths
  (kp 8 % per C stays `8000`: the 0.01 of input and output cancel; ki `2000` per second, kd `100` =
  0.1 s), tau and dt in milliseconds (`tau = 50`). Its dt comes as the SysTick clock gives it,
  `now - last` in processor-clock ticks, and the Pid converts it (a shift and a 32-bit division).
  Integer only: rounded to nearest, saturating, every division 32-bit in the common case -
  `wideDivisions()` counts 64-bit ones, and the device checks there were none. Its sensor reads
  the plant in 0.01 C; its setpoint ramps in exact 0.05 C steps (`Ramp<std::int32_t>`).
- **The cost line**: one update with dt in SysTick ticks, the fastest of three runs of 256 over
  measurements around the setpoint, the loop alone taken off (SysTick counts the processor clock,
  so ticks are cycles, as in 108_runtime_cost). On the M33 the FPU makes float the cheap one; on a
  Cortex-M0+ (no FPU, no divide instruction) the integer one is several times cheaper - there every
  float operation is a library call.

The plant is one first-order lag, `dT/dt = (0.8 C/% x u - (T - 25 C)) / 4 s`, invented to give the
PID something to drive, not fitted to anything; each controller drives a copy of its own. The gains
(kp 8, ki 2, kd 0.1) settle it within a tenth of a degree 5 s after the ramp has arrived, in float
and in fixed point; the compile-time run is the proof, the device's run must match it to 0.001 C
(the plant is single precision on both: the M33's FPU, the M0+'s library), and the two controllers
must end within 0.02 C of each other. The compile-time loops take ~2 M clang constexpr steps:
`add_example(... CONSTEXPR_STEPS 4194304)`.

None of these reads a clock: one push per sample, one update per step. The ADC is sampled every
20 ms on `HW::Every`, three reports a second apart.

## Wiring

None.

## Expected log

Pico 2 W (RP2350, 150 MHz), `87_control_filters_sanitize`; the board line and the sensor values
are the board's, the cycle counts the core's and the variant's (`release_log`: float 129.0 cycles,
integer 274.1):

```
boot: test_examples(...) reset cause: ...
board: Raspberry Pi Pico 2 W (RP2350A, 150 MHz, 4 MiB flash)
87_control_filters: the die temperature every 20ms through a median of 5 and an average of 16; a PID on a simulated heater, float and fixed point, 30s in 3000 steps
CONTROL|PID|t=2000ms|setpoint=35.00 C|float 32.01 C, heater 32.7 %|integer 32.01 C, heater 32.70 %
CONTROL|PID|t=4000ms|setpoint=45.00 C|float 41.90 C, heater 46.1 %|integer 41.90 C, heater 46.06 %
...
CONTROL|PID|t=10000ms|setpoint=60.00 C|float 60.00 C, heater 43.9 %|integer 60.01 C, heater 43.98 %
...
CONTROL|PID|t=30000ms|setpoint=60.00 C|float 60.00 C, heater 43.7 %|integer 60.00 C, heater 43.76 %
CONTROL|PID|end 60.000 C for 60.0 C, worst error after the ramp 0.019 C (compile time: 60.000 C, 0.019 C)
CONTROL|PID|integer end 60.005 C, worst error after the ramp 0.016 C (compile time: 60.005 C, 0.016 C)
CONTROL|COST|one update, dt as SysTick ticks: float 270.0 cycles, integer 293.7 cycles, 0 64-bit divisions in 256 integer updates
CONTROL|SENSOR|raw 873..874|median+average 873 = 28.54 C|ema 28.44 C|fan 0 per mille (table), 0 (grid)
CONTROL|SENSOR|...
CONTROL|SENSOR|...
CONTROL|DONE|pid_end=60.000|pid_worst=0.019|int_end=60.005|int_worst=0.016|temp_deci=285|ok=9|fail=0
```

A check that fails is logged as `CONTROL|FAIL|<what>` before the `DONE` line. Warm the chip with a
finger to see the fan columns move (30 C is where the curve starts).

## Run it

From `kvasir_work`, the Feather on its probe (`build_pico` and the Pico's probe for the RP2040,
`build_pico2w` for the Pico 2 W):

```
B=test_examples/build T=87_control_filters_sanitize
JLINK_PROBE="Base Black" python3 Kvasir_SDK/tools/kvasir_bench.py printer start $B $T
python3 Kvasir_SDK/tools/kvasir_bench.py flash $B $T
python3 Kvasir_SDK/tools/kvasir_bench.py wait-for --timeout 30 $B $T 'CONTROL\|DONE'
```
