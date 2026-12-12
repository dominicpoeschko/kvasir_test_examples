# 165_variant_policy

What a build variant decides, read back from the running image: one line with the four policy macros that
`target_configure_kvasir(<t> VARIANT <v>)` sets from the variant table (`Kvasir_SDK/cmake/kvasir_variants.cmake`),
and the compile-time log floor the image was built with.

## What it shows

- **The variant table.** Every image is made with `VARIANT debug|release|release_log|sanitize|coverage`, and the row
  decides the log (`USE_UC_LOG`), the sanitizer, the log floor (`MIN_LOG_LEVEL_DEBUG` / `_RELEASE`, else
  `MIN_LOG_LEVEL`), the checks (`KVASIR_CHECK_LEVEL`, `KVASIR_DCHECK_LEVEL`: `CHECK_LEVEL` 2, DCHECK = CHECK in debug
  and sanitize, 0 in release and release_log; `CHECK_LEVEL_RELEASE`, `DCHECK_LEVEL`, `DCHECK_LEVEL_RELEASE` override),
  `KVASIR_SOFT_CHECK_ESCALATE` (1 in sanitize only) and `KVASIR_SELFTEST` (the `SELFTEST_VARIANT`, debug by default).
  A firmware that calls `target_configure_kvasir` itself gets the same policy; `VARIANT` is required.
- **`kvasir_executable_variants(... VARIANTS debug release_log sanitize)`**: only the variants named are made (this
  example has no `release`; a release image has no log to show the line). `DEBUG_OPTIMIZATION <o>` sets debug's
  optimisation (default `debug`; jbc and suntrace_pro build theirs for size), `OUT_TARGETS <var>` returns the targets
  made (test_examples' `add_example` loops over it), every `target_configure_kvasir` keyword is forwarded as given.
- **The effective log floor** is `uc_log::minLevel`: `UC_LOG_MIN_LEVEL` when the row sets one (`MIN_LOG_LEVEL_DEBUG`
  / `_RELEASE`, else `MIN_LOG_LEVEL`), otherwise `uc_log.hpp`'s default `trace` - there is no "no floor". test_examples
  passes none, so every variant prints `floor trace`; a project with `MIN_LOG_LEVEL_RELEASE warn` would print
  `floor warn` in release_log and sanitize. (A `uc_log_filter.txt` `*` rule can raise the floor further; test_examples
  has none.)
- The boot report first: `Kvasir::Boot::Report<>` in the Startup list.

## Expected log

`165_variant_policy_debug`:

    VARPOL|check 2 dcheck 2 escalate 0 selftest 1 floor trace|DONE

`165_variant_policy_release_log`:

    VARPOL|check 2 dcheck 0 escalate 0 selftest 0 floor trace|DONE

`165_variant_policy_sanitize`:

    VARPOL|check 2 dcheck 2 escalate 1 selftest 0 floor trace|DONE

each after the boot report and the board banner (Feather RP2350, 2026-10-20).
