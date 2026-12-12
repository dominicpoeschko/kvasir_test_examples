# 207_log_window

A log made to be looked at in the printer's window: once a second a round of every kind of line a window has to
draw, and every 20th round a flood it has to keep up with. Run it with the window:

```
just log 207_log_window_debug
```

The window's tabs: `1` log, `2` build, `3` filter, `4` settings, `5` debugger, `6` metrics, `7` messages, `8` health,
`9` inspect, `0` help; a tab takes the whole window, `z` (or a drag on its title) puts it under the log. A click on a
tab, a badge, a button or a hint does what its key does, a right click on a line opens its menu. Every tab, the log
too, has the same head - what it shows, then its actions as buttons (the log's search, filter, copy, export, follow)
and Split and ✕ - over framed boxes; a switch shows ✔ or ✘, the one that is on filled. Whatever the window
asks for comes in a dialog over it: the search (`/`), a target time (`T`, the filter's from / to), a filter file, the
settings' directory, address and ports, the debugger's probe, host and timeout, the symbol to watch - each with what
it can be to pick (the searches before, this machine's addresses, the probes on USB, a directory's entries, the
symbols that match), Tab takes the marked one into the field, Enter or ✓ uses it, a wrong value is said in the dialog.
The filter's modules and locations are combo boxes in the same dialog; a click beside a dialog, or its ✕, closes it.

## What it shows

- **Levels.** Each round logs `trace` to `crit` once: the level column, and a level filter, have something to act on.
- **Modules.** `Example::sensor` declares `UC_LOG_SCOPE_MODULE("window.sensor")`, `Example::link` `"window.link"`:
  their lines carry the module, the window's `m` key shows the module column.
- **Several lines in one message.** `"several lines:\n  first row ...\n  last row ..."` is one log line; the window
  draws three rows, the location on the last.
- **Styled values.** `fmt::styled` (remote_fmt's `REMOTE_FMT_USE_STYLED`): a green and a bold yellow word, a number in
  an RGB orange, underlined, black on cyan. The style travels with the value (a flag byte, the colours, the emphasis);
  the printer prints the colour escapes, the window draws them as the message's own colours. The styles are
  `constexpr`: fmt's `text_style` `operator|` has a run-time error path (`fmt::report_error`) no firmware links, which
  the LTO builds at `-Oz` keep when the `|` runs at run time (`release_log` and `sanitize` failed to link).
- **A metric.** `uc_log::metric<"supply", "mV", "window">`: "3293 mV" in the line, a series for the window's metrics
  tab (`6`, `n` or a click on it): latest, min, mean, max and rate, and a plot over all of it or the last 10 s, 60 s
  or 10 min (`←` / `→` or the range buttons in the panel's title).
- **A cut line.** The long line ends past any terminal: the window cuts it with `…`; `→` / `l` shift the message, `←`
  / `h` back.
- **Markup as text.** `{braces}`, `<b>not bold</b>`, `&amp;` arrive as `std::string_view` arguments and are shown as
  they are.
- **A flood.** Every 20th round, 3 s of `floodPerMs` (10) lines a millisecond, then `flood of round N: M lines in 3s`.
  The window draws at most 30 frames a second however many lines arrive and answers keys at once; lines the link
  could not carry are the printer's lost count (`📉`), not the window's.

## Wiring

None.

## Expected log

```
board: ...
207_log_window: a round every 1s, a flood of 10 lines a ms for 3s every 20 rounds
round 1: trace
round 1: debug
round 1: info 1
round 1: warn
round 1: error
round 1: crit
sensor: supply 3293 mV
link: round 1 sent, 13 bytes
styled: ok warn 1  inverse
several lines:
  first row of round 1
  last row, the location after it
a long line: alpha beta gamma ... (end of round 1)
markup as text: {braces} <b>not bold</b> &amp;
...
round 20: ...
flood 0 in round 20
flood 1 in round 20
...
flood of round 20: 30000 lines in 3s
```

(`styled:` shows its colours in the window; the plain text above is what a copy of the line holds.)

Ran on the Pico 2 W (`build_pico2w`, Base Black, `207_log_window_sanitize`, 2026-11-05) with the RTXUI window: every
kind of line above as described, the styled line in its colours, 30000 flood lines in 3 s with none lost, 0
sanitizer reports. Its first run found a decoder bug: a terminal colour beside a background (the black on cyan) was
"malformed" to remote_fmt's parser, and the whole frame went ("channel 0 corrupted data removed 46 bytes" once a
round) - fixed in remote_fmt's parser, round-trip test `fmtParityStyled`. Built warning-free in `build_pico2`,
`build_pico`, `build_pico2_gcc` and `build_pico2w`, every variant.
