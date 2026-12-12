# 217_metric_units

Metrics whose units come from their mp-units types, as an integer firmware sends them, and the printer showing each
in the unit a person reads. Every 100 ms one line carries five quantities of a simulated heat-up (25 °C to 350 °C,
3 °C a step at 2 A, then cooled at once and the next one):

| metric | type | sent as | shown as |
|---|---|---|---|
| `heater::tip` | `quantity<centi<degree_Celsius>, int32_t>` | `31250 c℃` | `312.50 °C` |
| `heater::owed` | `quantity<milli<ampere> * second, int64_t>` | `160000 mA s` | `160.000 A·s` |
| `heater::charge` | the same charge in mA x one count of a 1 MHz timer | `160000000000 (10⁻⁶ s) mA` | `160.000000 A·s` |
| `heater::gain` | `quantity<mag_ratio<1, 1000> * (one / degree_Celsius), uint16_t>` | `2500 (10⁻³ 1/℃)` | `2.500 1/°C` |
| `heater::line` | `quantity<micro<second>, int32_t>` (the line's own logging time) | `24 µs` | `24 µs` |

and at the end of each heat-up `heater::reached` (c℃) and `heater::halfCycles`, a unit by hand the printer does not
read (`"half-cycles"`).

## What it shows

- **A quantity brings its unit.** `uc_log::metric<"tip"_sc, "heater"_sc>(tip)` of an mp-units quantity puts the
  number in the quantity's own unit into the line, named by mp-units' `unit_symbol` at compile time (`c℃`, `mA s`,
  `(10⁻⁶ s) mA`, `(10⁻³ 1/℃)`, `µs`). A scaled unit - one count of a timer, a thousandth of a gain - is mp-units'
  magnitude in parentheses. The `static_assert`s in main.cpp pin each symbol.
- **The printer reads the unit** (uc_log `host/uc_log/printer/MetricUnit.hpp`) and shows every value of a metric in
  one unit, chosen from the unit alone: a temperature in degrees, a product or quotient without prefixes (A·s, 1/°C),
  a single unit with an engineering prefix as it is (µs); the digits after the point keep the integer's resolution
  (c℃: two, mA s: three). The window's Metrics tab (`6`), the metrics stream of its control socket (`display_value`,
  `display_unit`, `decimals` next to the `value` and `unit` as sent) and `kvasir_bench.py metrics` all show it so.
- **A unit by hand.** `metric<"halfCycles"_sc, "half-cycles"_sc, "heater"_sc>(n)`: a text the printer does not read
  passes through as it came.
- **A threshold with a unit.** `kvasir_bench.py metrics ... --until 'tip >= 300 °C'`; in another unit of the same
  quantity the printer converts (`'owed >= 21000 mA·s'` is 21 A·s, `'line < 1 ms'` 1000 µs); a unit of another
  quantity is refused; without a unit the number is in the shown unit, and the tool says which.
- **Time stays std::chrono** until it becomes a metric's unit: the line's logging time is measured as a duration and
  turned into a `quantity<micro<second>>` at that one place; the charge's arithmetic takes the 100 ms period as a
  quantity of ms once (`periodQuantity`, `static_assert` 2 A x 100 ms = 200 mA s).

## Wiring

None.

## Run it

```
python3 Kvasir_SDK/tools/kvasir_bench.py flash build_pico2w 217_metric_units_sanitize
python3 Kvasir_SDK/tools/kvasir_bench.py metrics build_pico2w 217_metric_units_sanitize --seconds 3
python3 Kvasir_SDK/tools/kvasir_bench.py metrics build_pico2w 217_metric_units_sanitize --until 'tip < 30 °C' --seconds 15
python3 Kvasir_SDK/tools/kvasir_bench.py metrics build_pico2w 217_metric_units_sanitize --until 'owed >= 21000 mA·s' --seconds 15
just log 217_metric_units_sanitize                      # the window, then 6
```

## Expected log

```
boot: test_examples(...) reset cause: ...
board: ...
217_metric_units: a heat-up from 2500 c℃ to 35000 c℃ every 100ms, metrics in c℃, mA s, timer counts, 1/°C, µs
heater: tip 2800 c℃ owed 200 mA s (200000000 (10⁻⁶ s) mA counted) gain 2500 (10⁻³ 1/℃) line 0 µs
heater: tip 3100 c℃ owed 400 mA s (400000000 (10⁻⁶ s) mA counted) gain 2500 (10⁻³ 1/℃) line 24 µs
...
heater: heat-up 1 reached 35200 c℃, after 1090 half-cycles
heater: tip 2500 c℃ owed 0 mA s (0 (10⁻⁶ s) mA counted) gain 2500 (10⁻³ 1/℃) line 24 µs
...
```

(The log line carries the numbers as sent; the shown units are the metrics'.)

## Expected metrics

```
$ kvasir_bench.py metrics build_pico2w 217_metric_units_sanitize --seconds 3
heater::charge               [A·s] n=30    rate=10.0/s  min=14.000000 mean=16.900000 max=19.800000 last=19.800000  (sent in (10⁻⁶ s) mA)
heater::gain                 [1/°C] n=30    rate=10.0/s  min=2.500 mean=2.500 max=2.500 last=2.500  (sent in (10⁻³ 1/℃))
heater::line                 [ µs] n=30    rate=10.0/s  min=24 mean=24 max=24 last=24
heater::owed                 [A·s] n=30    rate=10.0/s  min=14.000 mean=16.900 max=19.800 last=19.800  (sent in mA s)
heater::tip                  [ °C] n=30    rate=10.0/s  min=235.00 mean=278.50 max=322.00 last=322.00  (sent in c℃)

$ ... --until 'tip < 30 °C' --seconds 15
heater::tip = 25.00 °C (sent 2500 c℃) at 21.900289 s (uc_time)

$ ... --until 'owed >= 21000 mA·s' --seconds 15
kvasir_bench: --until: 21000 mA·s is 21 A·s, the unit heater::owed is shown in, sent in mA s
heater::owed = 21.000 A·s (sent 21000 mA s) at 32.400275 s (uc_time)

$ ... --until 'owed >= 5 mV'            # exit 1
kvasir_bench: --until: 'mV' is no unit of heater::owed (shown in A·s, sent in mA s): kg·m²·s⁻³·A⁻¹ against s·A

$ ... --until 'gain > 2'
kvasir_bench: --until: heater::gain compared in 1/°C, the unit it is shown in, sent in (10⁻³ 1/℃)
heater::gain = 2.500 1/°C (sent 2500 (10⁻³ 1/℃)) at 32.700275 s (uc_time)
```

The window's Metrics tab (RTXUI, `6`): a table with a unit column, the marked metric's plot in its unit.

```
╭─ 📉 heater::owed [A·s] ──────────────────────────────────────────────────────────────────────────────╮
│     21.800 ┤⡇⠀⠀⠀⠀⠀⠀⠀⠀⠀⠀⠀⠀⠀⠀⠀⠀⠀⠀⠀⠀⠀⠀⠀⠀⠀⢀⣀⡠⠤⠔⠒⠊⢹ ...                                                   │
│      0.000 ┤⡇⠀⠀⠀⠀⠀⠀⠀⠀⠀⠀⠀⠀⠀⠀⠀⠀⠀⠀⠀⠀⠀⠀⠀⠀⠀⠀⠀⠀⠀⠀⠀⠀⠀⠀⢸⡠⠤⠔⠒⠊⠉⠉ ...                                         │
│ 185 values · min 0.000 A·s · mean 10.541 A·s · max 21.800 A·s · 29.1/s · sent in mA s              │
╰──────────────────────────────────────────────────────────────────────────────────────────────────────╯
╭─ 📈 7 metrics ───────────────────────────────────────────────────────────────────────────────────────╮
│   name             latest          min          max  unit             rate  trend                    │
│ ▾ heater · 7                                                                                         │
│   charge         9.200000     0.000000    21.800000  A·s            29.1/s  ⡏⠉⢣⣀⡠⠤⠤⠤                 │
│   gain              2.500        2.500        2.500  1/°C           29.1/s  ⠤⠤⠤⠤⠤⠤⠤⠤                 │
│   halfCycles         1090         1090         1090  half-cycl…    0.582/s  ⠤⠤⠤⠤⠤⠤⠤⠤                 │
│   line                 24           24           24  µs             29.1/s  ⠤⠤⠤⠤⠤⠤⠤⠤                 │
│   owed              9.200        0.000       21.800  A·s            29.1/s  ⡏⠉⢣⣀⡠⠤⠤⠤                 │
│   reached          352.00       352.00       352.00  °C            0.582/s  ⠤⠤⠤⠤⠤⠤⠤⠤                 │
│   tip              163.00        25.00       352.00  °C             29.1/s  ⡏⠉⢣⣀⡠⠤⠤⠤                 │
╰──────────────────────────────────────────────────────────────────────────────────────────────────────╯
```

(Rates over the host's receive times: the window's printer started with the firmware's backlog in its ring, read
in one burst.)

Ran on the Pico 2 W (`build_pico2w`, Base Black, `217_metric_units_sanitize`, 2026-11-07): the outputs above, 0
sanitizer reports, no printer error; built warning-free on build_pico2w and build_pico (RP2040).
