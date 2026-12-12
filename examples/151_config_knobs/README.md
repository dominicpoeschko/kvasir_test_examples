# 151_config_knobs

The one config idiom of the SDK, kvasir_devices and the chip packages (`Kvasir_SDK/src/kvasir/Util/Config.hpp`):
"the config's member if it has one, else a default" in one line, the same way for a value knob and a type knob. A small component is built twice, once with an
empty config and once with a config that sets every knob, and each logs what it resolved to. The tuned config also sets
`Kvasir::Executor`'s `maxPerTurn` and `stats`, which the SDK reads the same way. The example judges itself:
`CONFIG|DONE|ok=..|fail=..`.

## What it shows

- **`KVASIR_CONFIG_OR(Config, member, fallback)`** gives the member if the config has one, else the fallback. The
  fallback may contain commas. The macro is `consteval`, so a member that is not a constant expression is a compile
  error at the site. It works only inside a template: outside one, `requires { A::x; }` is a hard error, not `false`.
- **Durations** are probed as they are and converted at the use (`std::chrono::duration_cast`; kvasir_devices uses
  `Kvasir::asDuration`, which refuses a bare integer).
- **`::Kvasir::Config::TypeOr<Config, Default, MemberAlias>`** handles a type knob. Always write it fully qualified:
  inside `template<class Config>`, `Config::` names the parameter.
- **Every value member is lowerCamel** (`period`, `repeats`, `maxPerTurn`). Type members stay PascalCase (`Style`,
  `Clock`). A renamed member is renamed in every config in the same change; no guard keeps the name it had, so a
  config that still sets it (or derives from a defaults struct) silently keeps the default.

## Wiring

None.

## Expected log

Feather RP2350 and Pico, `151_config_knobs_sanitize` (2026-10-19; `kvasir_bench.py ub` = 0 on both):

```
151_config_knobs: KVASIR_CONFIG_OR, Config::TypeOr
CONFIG|empty config: period 500 ms, repeats 3, style plain
CONFIG|tuned config: period 2000 ms, repeats 7, style fancy
CONFIG|executor: maxPerTurn 3, stats false
CONFIG|CHECK|an empty config takes every default|ok
CONFIG|CHECK|a config that sets them wins|ok
CONFIG|CHECK|the SDK's own knobs, the same way|ok
CONFIG|DONE|ok=3|fail=0
```

## Run it

```
B=test_examples/build T=151_config_knobs_sanitize
JLINK_PROBE="Base Black" python3 Kvasir_SDK/tools/kvasir_bench.py printer start $B $T
python3 Kvasir_SDK/tools/kvasir_bench.py flash $B $T
python3 Kvasir_SDK/tools/kvasir_bench.py wait-for --timeout 20 $B $T 'CONFIG\|DONE'
python3 Kvasir_SDK/tools/kvasir_bench.py ub $B $T
```
