# 181_custom_formatter

An application's own types with remote_fmt formatters of their own: the formatter-author API (remote_fmt README
"Writing a formatter", `Kvasir_SDK/uc_log/remote_fmt/src/remote_fmt/remote_fmt.hpp`). Four types, one way each, logged
once a second with changing values. What each formatter declares is checked at compile time (`static_assert`s on the
descriptors); the text is what the printer renders from the image's catalog. Both RP chips.

## What it shows

- **A declared sub format** (`App::Point`): `static consteval auto descriptor()` returns
  `remote_fmt::subFormatDescriptor<std::int16_t, std::int16_t>("({} mm, {} mm)"_sc)`, and `format` writes exactly those
  arguments, in that order, with `printer.formatArguments(p.x, p.y)`. The format string lives in the call site's
  catalog string (`F14:({} mm, {} mm)2:i2i2`); only the two numbers travel.
- **A type entry** (`App::Pose`, which nests a `Point`): `descriptor()` returns `remote_fmt::typeDescriptor<Text>()`
  (which also puts the entry's tag into every image whose call sites name it). The call site names the entry's 64-bit key
  (`#c31894e15743d8d7`); the text - a sub format whose first argument is the Point's own - travels once per image, in
  the catalog's `"Types"`. This is how aglio's reflected structs, enums and registers are sent.
- **"The same as U"** (`App::Label`): `remote_fmt::descriptorOf<std::string_view>()` and `printer.value(l.text)`: a
  wrapper that is a string on the wire (`s`).
- **`*`, self-described** (`App::Reading`): no `descriptor()`; `format` writes through `format_to(printer.out(),
  fmt, args...)` and picks the sub format by the value - `"{} mV"` or `"no reading"`, each a cataloged string with an
  id of its own, sent with its values.
- The descriptor and the bytes `format` writes are two statements of one truth that the frame's CRC does not
  cross-check: they sit next to each other, and the `static_assert`s pin the descriptors.
- The release variant parses no formatter (no `USE_UC_LOG`): the specialisations are written under `#ifdef
  USE_UC_LOG`; the types exist in every variant, as a log argument must (the no-log `UC_LOG_*` still names it).
  `"..."_sc` needs `using namespace sc::literals;`.

## Wiring

None.

## Expected log

`181_custom_formatter_sanitize` on the Feather RP2350 and on the Pico (2026-10-21, `kvasir_bench.py ub` = 0 on both),
the same lines on both:

```
181_custom_formatter: four types with formatters of their own, logged every 1s
FMT|1|point (10 mm, -5 mm)
FMT|1|pose (10 mm, -5 mm) heading 45 deg at 7 %
FMT|1|label odd
FMT|1|reading 3200 mV
FMT|2|point (20 mm, -10 mm)
FMT|2|pose (20 mm, -10 mm) heading 90 deg at 14 %
FMT|2|label even
FMT|2|reading 3100 mV
FMT|3|point (30 mm, -15 mm)
FMT|3|pose (30 mm, -15 mm) heading 135 deg at 21 %
FMT|3|label odd
FMT|3|reading no reading
...
```

What the image's catalog holds (`build/181_custom_formatter_sanitize_string_constants.json`; read it with
`python3 -c "import json;d=json.load(open('<json>'));print(d['Types'])"`):

```
Types: c31894e15743d8d7 -> F30:pose {} heading {} deg at {} %3:F14:({} mm, {} mm)2:i2i2u2u1
FMT|{}|point {}    args ['i8', 'u4', 'F14:({} mm, {} mm)2:i2i2']
FMT|{}|{}          args ['i8', 'u4', '#c31894e15743d8d7']
FMT|{}|label {}    args ['i8', 'u4', 's']
FMT|{}|reading {}  args ['i8', 'u4', '*']
{} mV              args ['i4']
no reading         args []
```

(`i8` is the time stamp, `u4` the round.) The key is the FNV-1a 64 of the text: it changes with the text only.
