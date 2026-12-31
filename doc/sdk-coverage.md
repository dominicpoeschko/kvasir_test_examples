# SDK and chip coverage: which example shows what

The facilities of the Kvasir SDK (`Kvasir_SDK/src/kvasir`), the chip package
(`chip_rp2350/src/chip/rp_common`, shared with `chip_rp2040`) and kvasir_devices, and the
example that shows each. "Shows" means the example exists for it or uses it visibly; a
facility every example touches (`Startup`, `apply()`, the RTT backend, `SystickClock`,
`StackProtector`, `FaultHandler`) is listed once. The last table is what no example uses.
Kept by hand; `grep -l <name> examples/*/main.cpp` is the check.

## Kvasir_SDK

| Facility | Header | Example |
|---|---|---|
| `Startup::Startup`, the Startup list, `Startup::Start` | `StartUp/StartUp.hpp` | every one; 01 is the smallest |
| `Register::apply(set / clear / toggle / read)` | `Register/Apply.hpp` | 01, 03 |
| `Io::GpioPinEdges` / `GpioPinIrq` | chip `GpioIrq.hpp` (on SDK `StartUp/SharedIsr.hpp`) | 04, 20 |
| `StackProtector`, `FaultHandler` | `Runtime/StackProtector.hpp`, `Runtime/FaultHandler.hpp` | every one; 14's `Core1FaultHandler` |
| `StackUsage`, `StackHighWater<>` | `Runtime/StackUsage.hpp` | 122 |
| the static stack bound: `<target>_stack.{txt,json}` (every image's post-link), `STACK_BOUND_NOTES` / `STACK_BOUND_CHECK` / `STACK_BOUND_EXACT`, the level table `.kvasir.isr_levels`, the boot ROM budgets (`rom <fn> <bytes>`, chip_rp2350 `tools/rom_stack.py`), `size_report.py stack`, `kvasir_bench.py stack`'s bound line | `cmake/tools/stack_bound.py`, `StartUp/StartUp.hpp`, `linker/common.ld`, chip_rp2350 `stack_bound.txt` | 193, 203 |
| on-device tests: `KVASIR_TEST` / `_WITH` / `KVASIR_PERF_TEST` / `KVASIR_TEST_SUITE` / `KVASIR_AFTER_RESET`, `KVASIR_EXPECT_*` / `KVASIR_REQUIRE_*` / `KVASIR_SKIP`, `Kvasir::Test::Runner` (a run across a panic, a fault, a watchdog reset), `ChipWatchdog`, `CoreCycles`; `kvasir_test.py`, `add_example(... DEVICE_TEST / DEVICE_DONE)` with `KVASIR_DEVICE_TESTS` | `Test/{Test,RunState,Engine,Runner,Perf}.hpp`, `tools/kvasir_test.py`, `cmake/kvasir_device_test.cmake` | 194 (82-94 as DONE-line ctests) |
| an application's self-test on a host's request: `Kvasir::Test::OnRequest` | `Test/OnRequest.hpp` | 195 |
| `Startup::RamVectorTable` | `StartUp/RamVectorTable.hpp` | 43 |
| `Kvasir::isFlashBinary()` (from the linked vector table, not VTOR: true with `RamVectorTable`) | chip `rp_common/SerialNumber.hpp`, `Port/LinkerSymbols.hpp` (`Startup::linkerAddress`) | 43 |
| `Startup::IsrProfiling<Policy>` (list entry), `ProfileIndicesPolicy`, `ProfileAllExceptPolicy`, `isrProfiles<Startup>()`, the entry in a SecondaryCore's list | `StartUp/IsrProfiler.hpp` | 78, 143, 169 (RP2350 only: DWT cycle counter) |
| `ProfileAllExceptPolicy` | `StartUp/IsrProfiler.hpp` | 143 (RP2350 only) |
| `Startup::SecondaryCore`, `Multicore::TaskQueue`, doorbells / SIO FIFO | `StartUp/SecondaryCore.hpp`, `Multicore/TaskQueue.hpp`, chip `Sio.hpp` | 14 |
| `Multicore::ClockSync` (core 1's SysTick on core 0's epoch) | `Multicore/ClockSync.hpp` | 239 |
| `Atomic::Seqlock` (the newest value from one core to the other, never torn; `reset()` from `primaryPrepare()`) | `Atomic/Seqlock.hpp` | 239 |
| `Atomic::Queue`; `Atomic::Fifo<T, Capacity>`, `capacity()`, `peek()`, `Queue<T, 255>` | `Atomic/Queue.hpp` | 16, 37; 137 |
| `StaticVector`, `StaticString`, `StaticFunction` | `Util/Static*.hpp` | 16 |
| `StaticMap`, `StaticSet` | `Util/StaticMap.hpp`, `Util/StaticSet.hpp` | 16 (a map of tick kinds, a set of distinct values, a `constinit` map at namespace scope), 116 and 219 (both as aglio wire types) |
| `SaturatingValue` | `Util/SaturatingValue.hpp` | 16 |
| `StaticFunction::publish` (a slot an interrupt calls, replaced from thread code) | `Util/StaticFunction.hpp` | 118 |
| `RateLimiter` | `Log/RateLimiter.hpp` | 02, 16 |
| `KVASIR_CONFIG_OR`, `Config::TypeOr` (the one config idiom, lowerCamel members) | `Util/Config.hpp` | 151 |
| `Result<T, E>` + `discard()` (an outcome with its reason) | `Util/Result.hpp` | 154 |
| `Backoff<Clock, Cfg>`, `doubledUpTo` (a doubling pause up to a ceiling; `RetryDefaults`) | `Util/Backoff.hpp` | 154 |
| `Link`, `FailureStreak<N>`, `LinkTracker<N>` (a part's link from failures in a row) | `Util/Link.hpp` | 154 |
| `FaultLog<Clock, Fault, Cfg, CountedKinds>` (fault enum + log limiter + counts per kind) | `Log/FaultLog.hpp` | 154 |
| `KVASIR_LOG_LIMITED`, `Suppressed` (a limited log line with its dropped count) | `Log/LogLimited.hpp` | 02, 16, 154 |
| `Bus::Outcome` (`failed`/`nack`/`ok`) | kvasir_devices `BusTypes.hpp` | 105, 154 |
| `Core::IrqGuard` | `core/InterruptMask.hpp` | 16, 72, 152 |
| `using_literals` (`_b`, ...; opt-in per file, no library header brings them) | `Util/using_literals.hpp` | 21 |
| `Kvasir::Bootrom::reboot()`, `Bootrom::resetToUsbBoot()`, `PM::resetCause()`, `PM::resetSources()` | chip `chip_reset.hpp` | 11, 20, 25, 89; 02 logs the cause |
| `serialNumberString()` | chip `rp_common/SerialNumber.hpp` | 25 |
| `RAM_ONLY` (`cmake/util.cmake`), the RAM-only linker file | Kvasir_SDK cmake, chip linker | 72 |
| `UC_LOG_*` levels, the string catalogue, a rate-limited log | uc_log | 02 |
| what the printer's window draws: `UC_LOG_SCOPE_MODULE` modules, a message of several lines, `fmt::styled` values (`REMOTE_FMT_USE_STYLED`: terminal and RGB colours, emphasis; constexpr styles), a metric, a cut long line, markup as an argument, a flood; the window (uc_log `printer/rtx/`) | uc_log `LogEnv.hpp`, `metric.hpp`, remote_fmt `formatter_styled.hpp` | 207 |
| metrics of mp-units quantities (`uc_log::metric<"name", "scope">(q)`: c℃, mA s, a scaled unit's `(10⁻⁶ s) mA` and `(10⁻³ 1/℃)`, µs) and a unit by hand; the printer's reading of them (°C, A·s, 1/°C in the window, the metrics stream's `display_value`/`display_unit`, `kvasir_bench.py metrics --until 'tip >= 300 °C'`) | uc_log `metric.hpp`, `detail/MetricFormat.hpp`, `host/uc_log/printer/MetricUnit.hpp` | 217 |
| aglio (through uc_log): `Serializer`, `serialized_size_v`, `max_serialized_size_v`, `Packager` (`max_packed_size`, `require_always_fits`) with `Crc::Calc` into a `StaticVector`; every serialized type kind; a reflected struct as a log argument; `pack`/`unpack` in constant evaluation (a `constexpr` frame in flash) | `aglio/serializer.hpp`, `aglio/packager.hpp`, `aglio/remote_fmt.hpp` | 116 |
| aglio across machines: every type kind board <-> PC over the USB serial port, both container families (static / std::), hostile bools, noise; the host tool `aglio_usb_host` and its loopback ctest | `aglio/packager.hpp`, `kvasir/Devices/USB/CdcAcm.hpp` | 219 |
| a log backend of the firmware's own (`ComBackend<Tag>`, `LogClock<Tag>`, `UC_LOG_SCOPE_BACKEND`), a level-aware backend, `kLevelFloor` | uc_log `detail/LevelBoundBackend.hpp` | 119 |
| `LossPolicy::Counted<>` on the RTT backends (records dropped whole, counted per ring, "⚠ N log records lost" in-band, `::lossLedger`), `uc_log::panicMode()` / `drain()`, `Kvasir::Panic::beginFatal()`; rtt `stage`/`publish`/`unread`; the printer's `📉`, ledger read and `status.target_lost` | uc_log `LossPolicy.hpp`, `Runtime.hpp`, `detail/LossLedger.hpp`, `detail/CountedRings.hpp`, `printer/TargetLoss.hpp`, rtt `rtt.hpp`, `Runtime/Panic.hpp` | 123 |
| `Panic::PanicReaction<Tag::User>` (the late hook naming the handler), `Panic::record()` / `lastPanic`, every fatal path; `Panic::FatalStartReaction<Tag::User>` (what `beginFatal()` does first, and the dispatch again: outputs off before the log line and the handler) | `Runtime/Panic.hpp` | 80, 102 (not on a non-fatal path) |
| `fmt::assert_fail`: a failed `FMT_ASSERT` (the cross build's definition) ends as `assert()` does - its line, the assertion panic at the caller's site | `StartUp/Runtime/PanicEntry.hpp`, remote_fmt `CMakeLists.txt` | 80 (step 10) |
| the default fatal end: `OnPanic::Default` = record, `uc_log::drain()`, the chip's `Port::Reboot` (with or without a debugger); `Fault::HandlerFor<>`'s default reaction `Fault::OnFault::Panic` (the hook `Fault::FaultReaction`; detail = the exception number); the stock handlers `OnPanic::Reset<R>`, `OnPanic::Wait`, `OnPanic::Halt` (81, 99, 123) | `Runtime/Panic.hpp`, `Runtime/FaultHandler.hpp`, `Runtime/FaultReaction.hpp`, `Port/Hooks.hpp` | 158 |
| `StackProtector`'s overwritten sentinel = `Panic::Cause::stackOverflow` (pc 0, detail = words overwritten); a deep intact stack | `Runtime/StackProtector.hpp` | 159 |
| the hooks' one form (`Port/Hooks.hpp`'s table) and the reactions `Count` (`Health::OnStarvation::Count`, `Check::OnSoftFailure::Count`, `ImageCheck::OnMismatch::Count`) and `Call<&fn>` (`Register::OnTimeout::Call`, `Check::OnSoftFailure::Call`, `Health::OnStarvation::Call<&fn, keepFeeding>`, `BootGuard::OnLimit::Call`), each through its component's hook | `Port/Hooks.hpp`, `Register/Wait.hpp`, `Runtime/Check.hpp`, `Health/Policies.hpp`, `Runtime/ImageCheck.hpp`, `Runtime/BootGuardRules.hpp` | 160, 161 |
| the rest of the vocabulary: `Ignore` (wait, image check, supervisor, soft check, boot guard), the wait's `OnTimeout::Log` + `Register::TimeoutReport` (`Register/WaitLog.hpp`), `OnLimit::Count`, `PanicAfter<N>` (wait, supervisor, soft check, boot guard), `OnPanic::Call<&fn>`, `OnFault::Call<&fn>` | `Register/Wait.hpp`, `Register/WaitLog.hpp`, `Health/Policies.hpp`, `Runtime/Check.hpp`, `Runtime/ImageCheck.hpp`, `Runtime/BootGuardRules.hpp`, `Runtime/Panic.hpp`, `Runtime/FaultReaction.hpp` | 162, 163 |
| `Fault::HandlerFor<Fault::Options{.reserveBytes, .cleanUp}, StackTop>`, the hook `Fault::FaultReaction` (`OnFault::Panic` / `OnFault::Halt` / the image's own) | `Runtime/FaultHandler.hpp`, `Runtime/FaultReaction.hpp` | 81, 96, 136, 158 |
| `Fault::Options::stackBytes`: the handler on a stack of its own (`HandlerFor<...>::ownStackTop()`), checked by the stack bound | `Runtime/FaultHandler.hpp` | 203 |
| `Hook::SafeState` as the image's safe state: `Startup::SafeStateOf<S>` (both cores' entries) as the `Panic::FatalStartReaction`, `Fault::Options::cleanUp` (the fault handler's default clean-up), `Start<S>`'s wiring check; chip_rp_common PWM `safeDuty`; `Port::StopOtherCore` (a core-0 panic resets core 1 after the safe state) | `StartUp/SafeState.hpp`, `Port/Extends.hpp`, `Port/Hooks.hpp`, chip_rp_common `pwm.hpp`, `StopOtherCore.hpp` | 157, 144 |
| llvm-libc's internal exit (`__llvm_libc_exit`: cause abort, the status as detail, the asserting code as site) | `StartUp/StartUp.hpp`, `tools/llvm_port` patch | 135 |
| `FanOutBackend` with a level-aware sink (`levelAware`, `write<Level>` / `finalizeTransfer<Level>`, per-level `lossMark<Level>`), the Startup ISR contract handed on (`singleIsrPriorityLevel` / `isrPriorityLevels`), an `RttLog` with a `LevelSplitRouter` layout as primary; the primary's duplex channels handed on (`numDuplexChannels`, `DuplexChannel<I>::read/write`, `DuplexChannels<DuplexChannelConfig<...>>`) | uc_log `FanOutBackend.hpp`, `ChannelRouter.hpp`, `IsrPolicy.hpp`, `DuplexChannel.hpp` | 132 |
| remote_fmt formatters of an application's own types: `descriptor()` with `subFormatDescriptor<Args...>` + `formatArguments`, a type entry (`typeDescriptor<Text>`), `descriptorOf<U>` + `value()`, `*` through `format_to(printer.out(), ...)` | remote_fmt `remote_fmt.hpp` (README "Writing a formatter") | 181 |
| `FanOutBackendMulticore` over a two-core `RttLog` (`RingLayout<TwoCores<CpuId>>`), `perCoreIsrContexts` handed on to Startup (one level per core), losses per core in the primary | uc_log `FanOutBackend.hpp`, `RttComBackend.hpp`, `CortexM.hpp`; SDK `StartUp/ListRules.hpp` | 166 |
| the log path under stress: six producers (both cores, nested ISRs) with self-checking records of every remote_fmt type, the frame check (`REMOTE_FMT_FRAME_CHECK`, CRC-8 frames 0x57), the RTT epoch (`uc_log_rtt_epoch`, the backends' `preMemoryInit()` Startup hook), MultiChannel / per-level / single-core backends, a compile-time level floor | uc_log `stress/Records.hpp`, `detail/RttEpoch.hpp`, remote_fmt `remote_fmt.hpp` / `parser.hpp`, StartUp `preMemoryInit` | 128 |
| `target_configure_kvasir(... JLINK_PROBE / JLINK_IP)`: a J-Link per target | `cmake/util.cmake`, `cmake/jlink.cmake` | 121 |
| `Startup::run<Hook>()`, `Hook::MainLoop`, `Startup::Extend` (a driver's `Extends`) | `Port/Extends.hpp` | 82 |
| `Startup::Turned<object>` (an object of static storage as a Startup entry: its `turn()` on Hook::MainLoop) | `Port/Extends.hpp` | 242 |
| `Kvasir::Every`, `Kvasir::Deadline` | `Util/Periodic.hpp` (`common/Periodic.hpp`'s `HW::Every`) | every loop; 82 (`Deadline` as a driver's timeout), 83, 84 |
| `Kvasir::Every32`, `Kvasir::Deadline32`, `Every::setPeriod`, `Every32::setPeriod` | `Util/Periodic.hpp` | 141 |
| `Nvic::SubIsr` (`Status`, `ClearFirst`/`ClearLast`, `Enable`, priority), the generated shared dispatcher | `StartUp/SharedIsr.hpp` | 83 (a hand-written child next to `GpioPinEdges`); 04, 14, 20, 37 through the chip drivers |
| `criticalSection<Tag>`, the hook `Atomic::CriticalSectionPolicy<Tag::User>`, `Policy::IrqMask` / `IrqMaskAndLock` | `Atomic/CriticalSection.hpp` | 84 |
| `Register::atomic()`, `toggle()`, `reset()` of a write-one-to-clear flag, `Register::Semantics` keys | `Register/AtomicFactories.hpp`, `Register/Factories.hpp`, `Register/Types.hpp` | 85 |
| `Register::SharedState` (one hardware state written through several registers: two of them on the same bits in one step are refused, `MergeError::oneStateTwoRegisters` / `Diagnostic::OneStateTwoRegisters`, must-fail ctests), `Register::sequencePoint` between a pin's configuration and its level | `Register/Exec.hpp`, `Register/Apply.hpp`, `Register/Diagnostic.hpp` | 216 |
| `__stack_chk_guard` per boot, `StackGuardEntropy` | `StartUp/StartUp.hpp`, `Port/Hooks.hpp` (chip `StartUp.hpp`) | 86 |
| `Control::MedianOf` / `median`, `MovingAverage`, `Ema`, `interpolate` / `UniformTable`, `Ramp`, `Pid` (float and fixed point: `Pid<std::int32_t, GainUnit, TimeUnit>`, `wideDivisions()`) | `Control/*.hpp` | 87 |
| `Prescaler::fromFixedPoint`, `search`, `Pick`, `assertInTolerance`, `Rational` / `Tolerance` | `Util/Prescaler.hpp` | 88 (the UART and SPI drivers use it for every config) |
| `Prescaler::fromList`, `fromPowerOfTwo` / `Pow2`, `Result::errorPpb` | `Util/Prescaler.hpp` | 142 |
| `KVASIR_SELFTEST`, `SELFTEST_VARIANT` (compile-time self-tests in one variant) | `Util/SelfTest.hpp`, `cmake/util.cmake` | 94 |
| `Crc::Engine<Params, TableSize>`, `Crc::Presets`, `Crc32`, `Crc::Calc`, `resume`; `Crc::ImageEngine<Params>` and its hook `Crc::ImageEngines<Tag::User>` | `Util/Crc.hpp`, `Runtime/CrcImageEngine.hpp` | 95 (15: CellStore on the sniffer) |
| `CrashRecord::Full` (the only crash-record format: `Fault::lastFault`, `lastStack<N>`, `Panic::lastPanic`; the hook `CrashRecord::RecordFormat<Tag::User>` chooses the options), `Persistent<T, Tag>`, `Boot::takePrevious` / `logBoot(cause, previous)` | `Runtime/CrashRecord.hpp`, `Util/Persistent.hpp`, `Runtime/BootLog.hpp` | 96 |
| the fault record (`HandlerFor::record`, `lastFault`) with an unreadable frame or a stacking error (`Detail::frameReadable`: `ram` or the handler's own stack; `frameValid` clear, the frame's registers 0, no line); a bad PSP (96 step 4) | `Runtime/FaultHandler.hpp` | 136, 96 |
| `KVASIR_CHECK*`, `KVASIR_DCHECK*`, `KVASIR_SOFT_CHECK` (the hook `Check::SoftFailureReaction<Tag::User>`, `OnSoftFailure::Log/Panic`), `KVASIR_CHECK_UNREACHABLE`, `Panic::Cause::checkFailed`; `CHECK_LEVEL` / `DCHECK_LEVEL` of `kvasir_executable_variants` | `Runtime/Check.hpp`, `cmake/util.cmake` | 99 |
| `Register::waitUntil`, `Bound::Polls/Microseconds/Until`, `OnTimeout::Report/Count/Panic`, the hook `Register::WaitPolicy<Tag::User>`, `Panic::Cause::timeout`; `MicrosecondsBound` + the hook `Register::CpuHzCeiling<Tag::User>` (each chip's `chip/WaitBounds.hpp` specialises it) | `Register/Wait.hpp`, chip `WaitBounds.hpp` | 101 |
| `Register::RegisterTraits` (a register's address, `RegType` and masks from its Addr, a field or an action; a register picked at run time read with one load), `Register::Mmio` (the layer's one raw access), `Register::Identity` / `identityOfAccess` / `masksMatchFields`; `Kvasir::Memory::load` / `store` / `loadWords` (memory that is not a register: the boot ROM), `loadBytes` / `storeBytes`, `loadBytesAligned` / `storeBytesAligned` / `fillBytes` (device memory that takes aligned word accesses: the USB buffer RAM) | `Register/Utility.hpp`, `Register/Mmio.hpp`, `Register/Memory.hpp` | 150, 189 |
| the naked reset entry (`KVASIR_RESET_ENTRY_ASM`), `Detail::cleanCore()`, `check_reset_entry.py`; RP `CLK_*_SELECTED` polls, `ClkSelectedBound`; RP2040 core 1 park + `PROC0_NMI_MASK`; RP watchdog stopped in FirstInitStep; `Fault` CFSR/HFSR write-back | `StartUp/StartUp.hpp`, `Runtime/FaultHandler.hpp`, chip `clock_config.hpp` / `StartUp.hpp` | 127 (SAM `parkMainClock()`: samd21_bench `clean_start`) |
| `Retry` (a pending write with a doubling pause), `CellEeprom<Store, Clock>` (retries a refused store: `pending()`, `retry()`, `turn()` on Hook::MainLoop); SAM `Nvm::Result` / `Nvm::Error` from every NVMCTRL command, `Nvm::Region` (CellStore on SAM flash), the stores' `pending()`/`retry()`/`Extends`, `Fuses::setFuseBits` -> `Result<FuseWrite>` | `Util/Retry.hpp`, `Runtime/CellStore.hpp`, chip_atsam_common `NVMCTRL.hpp` / `NvmResult.hpp` / `Fuses.hpp` | samd21_bench `nvm_errors` (SAM has no test_examples board); `CellEeprom` retry: 107 (RP), host test `kvasir_test_cell_store` |
| `BitField` (a bit range of a byte image: the SAM D21 user-row fields of `Fuse_Traits.hpp`); SAM `Nvm::calibration()` (the NVM software calibration area, a per-chip layout trait) | `Register/BitField.hpp`, chip_atsam_common `NvmCalibration.hpp` | samd21_bench `calibration` (SAM has no test_examples board); host tests `kvasir_test_util_bitfield`, chip_atsamd21 `fuse_traits` / `calibration` |
| `ImageCheck::Checker`, `Software`, `EveryTurn`/`Paced`, the hook `ImageCheck::MismatchReaction<Tag::User>` (`OnMismatch::Log/Panic/Call`), `Test::corruptNextPass`, `Panic::Cause::imageCorrupt`; `IMAGE_CRC` + `patch_image_crc.py`; RP `RpStream`, `Flash::uncached`/`UncachedRead`; SAM `SamDsu` (psu_hmi, samd21_bench `image`) | `Runtime/ImageCheck.hpp`, `Util/ImageDescriptor.hpp`, chip `ImageCheck.hpp` | 102 |
| `IMAGE_CRC` on a `RAM_ONLY` image (the descriptor covers the read-only part in SRAM, `.data` left out), `OnMismatch::PanicAfter<N>`, `ImageCheck::CoreDebug`, `Checker::consecutiveCorrupt()`, the `.ramfunc` input section of `KVASIR_RAM_FUNC_ATTRIBUTES` in a RAM-only image's `.text`, `kvasir_chip(IMAGE_CRC_EXCLUDE)` (the RP2350's picobin block) | `Runtime/ImageCheck.hpp`, `Util/attributes.hpp`, `cmake/tools/patch_image_crc.py`, `linker/common_ram_only.ld` | 111 (102 for the exclusion in a flash image) |
| `[[KVASIR_HOT_FUNC]]` and `HOT_FUNCS` off, flash or ram (a speed placement: the marked functions copied to SRAM with `.data` at boot, or grouped at the start of `.text`; input sections `.hotfunc` / `.text.hotfunc`); `[[KVASIR_WARM_FUNC]]` and `WARM_FUNCS` off or ram (the small functions the hot ones call, beside them in SRAM, input section `.hotfunc.warm`; report `<target>_warm.txt`) | `Util/attributes.hpp`, `cmake/util.cmake` (`target_configure_kvasir`), `linker/common_{text,data}_body.inc.ld`, `linker/common_ram_only.ld` | 210 |
| `Flash::CellStore` (`load`, `store` -> `Written`/`CellError`, `stats`, `CellEeprom`, `EraseAhead`), RP `FlashRegion::outsideImage()`; `Hal::NorRegion` + `Hal::FlashRegionBase` (bounds, page split, image check: every chip's region derives from it), `Flash::RetryingStore` / `CachedValue` (the stores' one retry surface) | `Runtime/CellStore.hpp`, `Hal/Flash.hpp`, `Runtime/Store.hpp`, chip `FlashRegion.hpp`, `flash.hpp` | 15, 107; host tests `kvasir_test_flash_region`, `kvasir_test_store`; psu302 `12_flash` (STM32 `Nvm::Region`), samd21_bench `nvm_errors` case 8 |
| `Executor` (`Timer`, `Deferred`, `in`/`every`/`cancel`/`post`, `Repeat`, `turn`, `sleep`, `adopt`), `Hook::Periodic<Period>`, `Turn` + `Startup::runTurn`, `ExecutorReport`; RP `TimerClockBase::runsAsleep`, `Alarm::maxAhead` | `Runtime/Executor.hpp`, `Port/Extends.hpp`, chip `Timer.hpp` | 104 |
| the hook `Startup::HookProfiler<Tag::User>`, `Profile::HookProfiler` (`EntryStats`, `LoopStats`, `entryName`), `DwtCyclesAt`, `SystickCycles`, `TimerMicros`, `LoopReport` | `Port/Extends.hpp`, `Runtime/LoopProfiler.hpp` | 103 |
| `Bus::Ticket`/`Cancel`, `submitTracked`, `cancel`, `Request::deadline`/`abortable`, `Bus::QueueFeatures{.cancel,.deadlines}` (`queueFeatures` on both buses), `Atomic::Queue::forEachQueued`; engine: bus deadline replaces the in-flight net | kvasir_devices `BusTypes.hpp`, `SPI/QueueCore.hpp`, chip `I2CQueued.hpp`/`Sercom_I2CQueued.hpp`, `I2C/Engine.hpp` | 105 |
| `BootGuard::Guard`, the hook `BootGuard::LimitReaction<Tag::User>` (`OnLimit::Log/SafeMode/Panic`), `Panic::Cause::bootLoop`; chip `PM::resetKind()` | `Runtime/BootGuard.hpp`, `Runtime/BootGuardRules.hpp`, `Port/ResetKind.hpp` | 97 |
| `Boot::Report<>` (the boot report as a Startup entry; `Boot::Report<Boot::ParsedLine>`, `Boot::ReportInMain`), `Runtime::Standard<Clock, Options>` (fault handler, stack protector, boot guard, report), group entries (`StartupEntries`, `Startup::Entries`), the list rule GuardBeforeReport | `Runtime/BootReport.hpp`, `Runtime/Standard.hpp`, `StartUp/Entry.hpp`, `StartUp/ListRules.hpp` | 164 |
| `BootGuard::OnLimit::Halt<Startup, Stop>` with a gated watchdog (`Stop` = the `Health::Supervisor`), the `halted` flag | `Runtime/BootGuardRules.hpp` | 144 |
| BootGuard `countExternal` (`Failure::external`), the Config pair `restore(ResetKind)` / `mirror(State const&)` (`BootGuard::MirroredConfig`), `Guard::quietBoot` | `Runtime/BootGuard.hpp`, `Runtime/BootGuardRules.hpp` | 177 |
| `Health::Check`, `checkIn`, `Health::Supervisor` (the hook `Health::StarvationReaction`: `OnStarvation::StopFeeding` / `Log` / `Panic`), `Startup::ExtendsOn<Hook>`, `Hook::HealthCheck` / `AllChecksReported`, the RP watchdog's `gatedFeed` | `Health/Health.hpp` (umbrella: `Health/Check.hpp`, `Health/Policies.hpp`, `Health/Supervisor.hpp`), `Health/HealthKey.hpp`, `Port/Extends.hpp`, chip `watchdog.hpp` | 98 |
| a check's `onStarved` (`Recovery`, `Attempt`, `recoveryAttempts` / `recoveryWindow`, Supervisor `recoveryBudget`), the "KHRV" record (`lastRecovery`, `takeLastRecoveries`), `worstToEscalationMs`, `recoveredCount` / `recoveryOverruns`; BootGuard's `Failure::starvation` (`Health::starvedCheck()`) | `Health/Health.hpp`, `Health/Ladder.hpp`, `Health/HealthRecords.hpp`, `Runtime/BootGuardRules.hpp` | 126 |
| the Supervisor Config's `deferRecoveries`: `service()` from an interrupt requests, `runRecoveries()` / `pendingRecoveries()` from the main loop; a hung loop as a named starvation | `Health/Health.hpp`, `Health/Ladder.hpp` | 131 |
| `Health::Service<>` (the supervisor as a Startup entry) + the late hook `Health::SupervisorFor<Tag::User>`, `Supervisor::turn()` (service() and the next tick for a sleeping loop); `Startup::DrivenByHand<Ts...>` (a hand-driven component, refused by run/runTurn when the hook also drives it); the `turn()` verb table | `Health/Supervisor.hpp`, `Port/Extends.hpp` | 167 |
| `Health::LinkCheck<Part, C>` / `Health::Of<obj>` / `Health::PolledCheck<&pred, C>` / `Health::checkInIf<C>(Link)` (a check fed from a part's `link()`: answering and offline beat, `offlineBeats` opt-out); `Kvasir::linkOf(Retry)` + `RetryDefaults::absentAfter` (a store's link) | `Health/LinkCheck.hpp`, `Util/Retry.hpp`, `Util/Backoff.hpp` | 170 (`checkInIf` on a local of main, `Check<C>` in an entry's `Extends`, `offlineBeats = false`) |
| `Atomic::Queue::wipeFree()` (zero the slots no element is in) | `Atomic/Queue.hpp` | 219 (through `Usb::wipeReceived()`, after every chunk read) |

## Chip package (rp_common)

| Facility | Header | Example |
|---|---|---|
| `PWM::PWM` | `pwm.hpp` | 05, 32 |
| `PWM::PWM` by `frequency` + `minTop` (DIV/TOP searched, run-time `isValidFrequency()` refusal) | `pwm.hpp`, `PwmMath.hpp` | 05 |
| `PWM::Counter` (counter mode) | `pwm.hpp` | 32 |
| `ADC::ADCBase`, `readOnce`, the temperature channel | `ADC.hpp` | 06 (18, 25, 29, 31 read it too) |
| `ADC::ADCDmaBehavior`; its channel-attribution check (`channelAt`, `misalignments`, `overruns`) | `ADC.hpp`, `AdcMath.hpp` | 24, 176 |
| `ADC::ADCIsrBehavior`; the same check per drained batch, delivered only after it passed | `ADC.hpp`, `AdcMath.hpp` | 178 |
| `UART::UartBehavior`, `receive()` | `UART.hpp` | 07 (35, 36, 37 as the far end) |
| UART FIFOs, `FifoLevel`, `rxInterrupts` | `UART.hpp` | 33 |
| `UartConfig::startDetached`, `UartBehavior::setAttached` / `attached` (pins floating for an unpowered peer) | `UART.hpp` | 117 |
| `UartStream`'s TX watch: `txStallTimeout`, `txTimeouts`, `txFailed`, CTS stall vs lost completion; `DmaBase::completionPending` | `UARTStream.hpp`, `DMA.hpp` | 187 (+ `_nocts`) |
| `I2C::I2CBehaviorQueued` | `I2CQueued.hpp` | 08; every I2C device example on top |
| `SPI::SPIQueued` raw requests (no device, no CS) | `SPIQueued.hpp` | 09 |
| `Timer::TimerClockBase` (TIMER0 as a clock, `HW::TimerClock`) | `Timer.hpp` | 10, 14, 23, 92 |
| `Timer::Alarm` | `Timer.hpp` | 23 |
| `Watchdog` (`arm`, `disarm`, `feed`, `trigger`, `remainingTicks`, `causedReset`, `pauseOnDebug`) | `watchdog.hpp` | 11; 89 checks it across resets |
| `DMA::DmaBase`, a memory-to-memory transfer | `DMA.hpp` | 12 |
| `DMA::ChannelConfig`, `configure`, `trigger`, `controlWord`, `ControlBlock`, `startControlBlocks` | `DMA.hpp` | 35 |
| `Kvasir::BusAddress` / `busAddress` (a DMA side as a pointer or a register's address, no cast) | `kvasir/Util/BusAddress.hpp`, `DMA.hpp` | 218 |
| `DmaCrc::sniff<>`, `Sniff` presets, `SnifferCalc<Params>` / `SnifferEngine<Params>` / `sniffFor<Params>()`, the image's engine set `DmaCrc::Sniffer<Dma, ch>` (claims its channel and the sniffer) | `DmaCrc.hpp` | 34 (15's checksum), 95 (15's cells) |
| `Pio::WS2812` | `pio/ws2812.hpp` | 13, 76 |
| `Display::PioQspi` (DCS panel QSPI transport: `writeCommand`, `writePixels`, `fillPixels`, `readRegister`, `turn`, `failed` / `link` / `clearError`) | `pio/PioQspi.hpp` | 184 (sampled by a PIO on the other block, the read answered by a machine on its own) |
| `Pio::ClockOut` (`AchievedHz`, `ErrorPpm`, `setEnabled`) | `pio/ClockOut.hpp` | 185 (measured by a PIO edge counter) |
| `Pio::I2sOut` master and slave (`Fill`, `start` / `stop`, `frames`, `underrunCount`, `AchievedSampleRate`) | `pio/I2sOut.hpp` | 185 (both streams sampled and decoded, LRCK counted) |
| `SPI::PioSpiQueued` (queued SPI master on a PIO machine: mode 3, clk_sys / 4, MISO sampled in the next bit from `misoRoundTripMin`/`Max`; `rateHz`, `sampleLag`, polled + DMA) | `PioSpiQueued.hpp` | 209 (the W5500; 208 measured the round trip) |
| `Pio::StateMachine` (your own `.pio`) | `PioStateMachine.hpp` | 22; 36, 37, 39, 40 |
| shared PIO programs, four machines on one | `PIO.hpp` | 40 |
| `jmpPin`, `inPullUp`, `pinsInitialHigh`, `outSticky`, `rxLevel()` | `PioStateMachine.hpp` | 36, 37, 39 |
| `foreignPads` (read a pad another peripheral owns: claimed, not configured), `execWait()` out of band | `PioStateMachine.hpp` | 92 |
| `Pio::RxNotEmptyIrq` / `TxNotFullIrq` / `FlagIrq` | `PioIrq.hpp` (on SDK `StartUp/SharedIsr.hpp`) | 37 |
| the PIO GPIO window (`GPIOBASE`) | `PIO.hpp` | 76 |
| `txDmaTrigger<Dma>()` / `rxDmaTrigger<Dma>()` on PIO0, PIO1 and PIO2, a pinless state machine | `PioStateMachine.hpp`, `PIO.hpp` | 138; 13 (PIO0) |
| `execWait()` bounded (`Chip::PioExecBound`, image wait policy or a bound + `OnTimeout::Report`), the NOP that clears a stall, `execStalled()` | `PioStateMachine.hpp`, `WaitBounds.hpp` | 175 |
| `Pio::startInSync<Sms...>()` (lockstep start), `inputSyncBypass` (two cycles less input latency), `drainTxFifo()`, RP2350 `rxEntry<I>()` / `setRxEntry<I>()` (`.fifo txput` / `txget`) | `PioStateMachine.hpp` | 182 |
| `eraseAndWrite`, `untranslated()`, `XipBase / SectorSize / PageSize` | `flash.hpp` | 15; 56, 72 use `PageSize` |
| `Xip::counters`, `Xip::stream` | `Xip.hpp` | 69 |
| `Qmi::direct` | `Qmi.hpp` | 70 |
| `Picobin::firstSector()`, `get_partition_table_info` | `picobin.hpp`, `rp_common/BootInfo.hpp` (`Rom.hpp`) | 70 |
| `otp_access` | `rp_common/BootInfo.hpp` (`Rom.hpp`) | 71 |
| boot locks (`Bootrom::BootLockGuard`, `bootLockCheckingOn()`), `load_partition_table` under XIP off, `explicit_buy` under XIP off | `rp_common/BootLock.hpp`, `rp_common/BootInfo.hpp` | 198, 199 |
| `Bootrom::rebootFlashUpdate` (FLASH_UPDATE reboot), a TBYB trial, an A/B upgrade and downgrade | `rp_common/BootromReboot.hpp`, `rp_common/BootInfo.hpp` | 199 |
| `Bootrom::rebootFlashUpdate(windowBase, diagnosticPartition)`, `BootInfo::diagnosticPartition` / `diagnosticA()` / `diagnosticB()`, `Bootrom::Diagnostic`, `Bootrom::DiagnosticPartition` (BOOT_DIAGNOSTIC) | `rp_common/BootromReboot.hpp`, `rp_common/BootInfo.hpp` | 199 |
| `Picobin::sealOf()` / `seal()` (an image sealed as an A/B update), `Picobin::Seal` | `PicobinSeal.hpp` | 199 (`seal()`: chip_rp2350 tests/picobin) |
| a seal's and a walk's hash engine as a type (`Picobin::HashEngine`: `Picobin::Sha256` in software, `Sha256<>::Engine` on the SHA-256 block), the hook between their pieces, once more in software when the block has no digest (`sealOrSoftware()`, `walkOrSoftware()`) | `PicobinReader.hpp`, `PicobinSeal.hpp`, `rp_common/Sha256.hpp` | 65, 199 |
| the boot ROM reboots with interrupts masked: `Bootrom::reboot()` / `rebootFlashUpdate()` under a supervisor that feeds the watchdog from a timer alarm, the boot type kept | `rp_common/BootromReboot.hpp` | 201 |
| the boot ROM reboots stop the other core (`Rp::stopForRomReboot`, `Port::StopOtherCore`): a reboot from either core with the supervisor on the other | `rp_common/BootromReboot.hpp`, `rp_common/StopOtherCore.hpp` | 202 |
| the boot ROM's block walk read back: `Picobin::walk`, `Walker`, `launchedImageDef`, `partitionTable`, `asBytes` | `PicobinReader.hpp` | 198, 199 |
| the boot ROM's slot search, hash check and A/B choice: `Picobin::FlashWalker` / `walkFlash`, `ParsedBlock::hash`, `chooseAb`, `Sha256`; the walk without the hash (`Walker`'s `hashImageDef`, `FlashWalker`'s `hashImageDefs`) | `PicobinReader.hpp` | 199 |
| `Trng::Trng` | `Trng.hpp` | 41; every net example seeds from it |
| `Sha256::Sha256`, its `Engine` (CPU, DMA, a DMA given up), one user at a time: boot lock 0, `Bootrom::lockRequired` | `Sha256.hpp`, `Sha256Engine.hpp`, `BootLock.hpp` | 65 |
| `Clocks::Output` (GPOUT) | `ClockOutput.hpp` | 42 |
| `Clocks::Resus` (with `panicOnFailure`) | `ClockOutput.hpp` | 43 |
| `Mpu::ImageProtection`, `Mpu::imageLayout()`, `.ramExec` | `chip/Mpu.hpp` (RP2350), SDK `linker/common_ram*.ld` | 122 |
| `Fpu::ExceptionMonitor` | `core/Fpu.hpp` (core_cortex_m33) | 122 |
| `Clocks::FrequencyCounter` | `ClockOutput.hpp` | 44 (43 verifies with it) |
| `Clocks::PllSys`, the clock tree (`ClockSettings`, `hzOf<>`) | `clock_config.hpp`, `Clocks.hpp` | HWConfigCommon.hpp; 43 |
| the clock init bounded: `Clocks::initResult()` / `initFinished()`, `Panic::Cause::clockInit` from `peripheryClockInit`, `Chip::XoscStableBoundFor<StartupMs>` / `PllLockBound<Hz>` | `clock_config.hpp`, `WaitBounds.hpp` | 186 (run time and boot), 43 (a resus repair whose PLL does not lock) |
| when the crystal counts as started: `Clocks::XoscStartupConfig` (hook), `Clocks::XoscMeasured` (FC0 counts after STARTUP.DELAY, the default) / `Clocks::XoscDelay` (a long delay alone), `Chip::XoscStableBoundFor<StartupMs>`, `Chip::xoscStartupMs` | `clock_config.hpp`, `WaitBounds.hpp` | 191 (a stricter XoscMeasured through the hook, RUN-pin boots); XoscDelay: none |
| the crystal check explained and flash writes held to the clock: `Clocks::CrystalCheck` (`lastInitCrystalCheck()`, `lastTryCrystalCheck()`, `DegradedBoot::Report::bootCrystal` / `lastTryCrystal` / `slowFlash`, the degraded boot's crystal-check note, its worst step split at the settled run and `countsDiscarded`), `Clocks::roscRandomisationOff()`, the clk_ref divisor raised for the ROSC as found, `Clocks::clkSysKhz()` / `clkSysAt()`, `Clocks::xipTimingTrusted()` (`Flash::Region` refuses writes without it), `Clocks::onVerifiedFullClock()`, both on a caller's count (`xipTimingTrustedAt()`, `onVerifiedFullClockAt()`), `flashAfterSwitchUp()` only at the counted clock; `XoscStartupConfig`'s `roscRandomisationOff` / `recordCheck` / `verifyClkSys` | `clock_config.hpp`, `CrystalCounts.hpp`, `XipTiming.hpp`, `XoscStartupConfig.hpp`, `DegradedBoot.hpp`, `FlashRegion.hpp` | 204 (RAM image: the record and its split, the `...At()` queries counting nothing, the decryption stage's ROSC, Region refused at 12 MHz, the one-bit shifted read, XipGuard's ROM timing), 205 (both switches off), 191 (the record and its split on cold boots), 186 (the degraded boot's note) |
| a flash operation recorded while it runs and timed: `Flash::OpInFlight` in .noInit (erase, program, `Bootrom::explicitBuy`), `Flash::opInFlightAtBoot()` (taken once a boot), the boot report's chip line (`Port::StartNotes`), `Flash::opTimes()` (last, longest, its kind and offset) | `FlashOps.hpp`, `BootInfo.hpp`, `clock_config.hpp` | 206 (a watchdog bite in a program, named by the next boot), 199 (`explicitBuy` recorded, its tour unchanged) |
| a reset in the middle of a flash erase / program / buy boots the image again, not BOOTSEL: `Flash::BusyBoot::Guard` arms the watchdog boot vector for each operation, its routine waits for the busy flash and resets once more, `Flash::BusyBoot::atBoot()` and the boot report's line; the reset's REASON carried across (`PM::carryReasonAcrossReset`, `takeCarriedReason`, `ResetSource::reasonCarried`); `Bootrom::explicitBuy` keeps the watchdog on | `FlashBusyBoot.hpp`, `FlashOps.hpp`, `BootInfo.hpp`, `chip_reset.hpp`, `ResetCauseRules.hpp`, `BootSequence.hpp`, `clock_config.hpp` | 211 (a bite in a sector erase, the buy with the watchdog on), 206 (a bite in a program: the carried REASON), 199 (real buys with the guard) |
| `Picobin::Walker::footprint()` (the bytes an image takes up: block loop and load map sources), `ParsedBlock::signerKeyHash` (SHA-256 of a SIGNATURE item's key, as OTP BOOTKEYn holds it) | chip_rp2350 `PicobinReader.hpp` | 211 (the image's own flash), chip_rp2350 `tests/picobin` (picotool's sealed and signed images) |
| the degraded boot in every RP image: `Clocks::DegradedBoot<ClockSettings>` added by the chip (`Startup::ChipEntries`; listed by hand: ChipEntryNotListed), count of failed boots, `degradedClockInit` as far down as needed (`Clocks::DegradedTree`: ROSC / crystal / PLL_SYS without PLL_USB; clk_ref on the ROSC at most the crystal's frequency), `turn()`'s live switch-up (`flashAfterSwitchUp`: CLKDIV alone), `Clocks::AfterSwitchUp` (the USB re-attach, `USB::Rp::Reattach`), `Startup::runChipEntries`, `DefaultClockSettings::DegradableClockSettings`, `Clocks::degradedTree()`, `InitResult::degraded`, the boot report's `Port::StartNotes` line; `Clocks::onRingOscillator()` (clk_ref divided from ROSC.DIV); a try's waits with interrupts on (`crystalStarted`, `startSources`, `switchToSources`) | `DegradedBoot.hpp`, `clock_config.hpp`, `usb/Reattach.hpp`, `ClockOutput.hpp`, SDK `StartUp/Entry.hpp`, `Port/Hooks.hpp`, `Runtime/BootLog.hpp` | 186 (three panic boots, the degraded one on the ROSC, failed tries, switch-up, USB re-attach; then a PLL_SYS-only boot degraded at once on the crystal), 43 (the resus retry's interrupt gap), 164 (`Startup::Entries` starts with the chip's entry) |
| `Powman::AonTimer`, `Powman::Alarm` | `Powman.hpp` | 67, 68 |
| `Rtc` (RP2040 only) | `Rtc.hpp` | 67, 68 on the `pico` / `pico_w` trees; 50 sets the external one |
| `USB::Rp::Backend` (under kvasir_devices' `USB::CdcAcm`) | `usb.hpp`, `usb/` | 25 |
| `USB::Rp::ResetInterface`, `ResetInterfaceWith` (picotool's reset interface: BOOTSEL or a restart over USB, a callback before each) | `usb/resetInterface.hpp`; kvasir_devices `USB/VendorReset.hpp` | 238 |
| `Sio::Fifo` / doorbells | `Sio.hpp`, `Multicore.hpp` | 14 |
| `Multicore::Core1Lockout` (core 1 parked in RAM by its NMI for every XIP-off stretch: FlashOps, `Flash::Region`, BootInfo ROM calls, Qmi), `SecondaryCoreInit::SecondaryIsr` (core 1's chip vectors) | `Multicore.hpp`, `XipControl.hpp`, `BootSequence.hpp`; SDK `StartUp/SecondaryCore.hpp` | 200 |
| the atomic SET / CLR / XOR register aliases (`Register::atomic` on RP) | `RegisterAlias.hpp` | 85 |
| the SIO's shared states (`Rp::SioSeam`: GPIO_OUT, GPIO_OE and their GPIO_HI_* twins written through _SET / _CLR / _XOR; a pin's level once per list and per Startup phase), the pin actions' levels read back through GPIO_OUT / GPIO_OE / GPIO_IN and IO_BANK0's raw edge latches (INTR) | `RegisterAlias.hpp`, `Io.hpp` | 216 |
| `IO_BANK0 GPIOn_CTRL.IRQOVER` (an edge interrupt forced from software) | generated `IO_BANK0` | 83 |
| POWMAN's password (`PASSWORD` key field, `BADPASSWD`) | generated `POWMAN` (RP2350) | 85 |
| `I2C::LineRecovery` (the queued RP bus's `Recovery`) | kvasir_devices `Devices/I2C/Controller/LineRecovery.hpp` | none directly; the queued bus's `turn()` (08) runs it |
| RP2040 `Kvasir::CoreResetGuard` (the boot ROM's watchdog boot made a clean boot after a core-0-only reset), `PM::ResetCause::core_reset`, the XIP flush after `resetCore1()` in FirstInitStep, `RP2040_ONLY` in add_example | chip_rp2040 `chip/CoreResetGuard.hpp`, `linker/chip.ld`, chip `chip_reset.hpp`, `StartUp.hpp` | 129 |
| RP2350 `Kvasir::CoreResetGuard` (the boot ROM's watchdog boot vector parks core 1 and stops DMA before the ROM sets the QMI up after a core-0-only reset, and returns), `KVASIR_RAM_FUNC_ATTRIBUTES` on a naked routine | chip_rp2350 `chip/CoreResetGuard.hpp`, `cmake/chip.cmake` (SCRATCH4 cleared before probe resets) | 130 |
| `Flash::Chip` (erase, program, read by flash offset through the uncached window, `timingTrusted()`) | `FlashChip.hpp` | 221 |
| `Otp::readRaw` / `readEcc` / `readRawWindow` / `readLockRowsByWindow`, `softLockSecure` / `tightenSoftLock` (writes not run) | `OtpAccess.hpp` | 221 |
| `Bootrom::chainImageOrReboot` (chain_image as an image's last act), `Picobin::Walker::loadTargets()` | `ChainImage.hpp`, chip_rp2350 `PicobinReader.hpp` | 222 (BOOT_INFO CHAINED; loadTargets none for a flash image); `RebootFlags::rebootTypeRamImage`: none (needs an image placed in RAM) |
| UART `rxBreaks()` (a break counted, pushed as an empty optional) | `UART.hpp` | 117 (UARTLCR_H.BRK over the loopback; needs the TX-RX jumper) |
| USB OUT `wipeBuffers()` (the endpoint's DPRAM buffers zeroed) | `usb/endpointOps.hpp` | 219 (through `Usb::wipeReceived()`) |
| `AnnouncedReset::WatchdogFor<Tag::User>` (the image's watchdog fed at every poll of `announce()` and `waitForPrinter()`), `announceVia()` on an own block | Kvasir_SDK `Runtime/AnnouncedReset.hpp`, `Health/WatchdogFront.hpp` | 225 (and bound in every example with one chip watchdog) |
| `Otp::burnBySbpi` / `SbpiDpcr` (a raw burn through the SBPI bridge; the caller's locks, word and read-back) | `OtpAccess.hpp`, `OtpSbpi.hpp` | 226 (dry as built: nothing burnt) |

## kvasir_devices, gfx, net

| Facility | Example |
|---|---|
| `I2C::Device` + a chip description (the engine, presence policy) | 19 (smallest), 47..53, 17/18/20/30 (the OLED) |
| the engine's fault backoff: `EngineDefaults::faultBackoff`, `faultBackoffLongest`, `faultBackoffResetOn` (`BackoffReset::scriptCompleted` / `anyAck`) per device Config; an `I2C::Device` on a bus of the application's own (`I2C::Queue::I2CRequest`, `submit()`, `Bus::Outcome`) | 183 |
| the engine's read-back of every write group: `EngineDefaults::readBackInterval` / `readBackDelay` per device Config, a group's `readBack`, `verify()` (TMP1075 Config), what a lost register does (`configureAgain`: rewritten, or brought up again when the Init writes; `bringUps()` / `broughtUp()`) | 212 |
| the engine's limit for a part that answers without a new sample: a read group's `staleAfter` (not valid, `Link::starting`, brought up again after 1, 2, 4, 8 limits) | kvasir_devices `Engine/DeviceCore.hpp`, `Engine/Engine.hpp`, `I2C/chips/` and `SPI/chips/` (accelerometers, gyroscopes, SCD4x) | 241 |
| `Mcp9808::Limits` (a write group with items) | 49 |
| `Ktd2026` flash and ramp timing (`Ktd2026::Flash`: period, on, rise, fall; `periodCode()`, `onCode()`, `rampCode()`) | 247 (build only; host test `light_test`) |
| `I2C::Device` through its chip's table (default) vs `WithFeatures<Port, F>` with `EngineFeatures::directOps`; `Tca9548a` (Initial + read-back), `restart()`, `request<G>()` | 120 |
| `Pa1010d` + `Nmea` (a byte-stream chip) | 53 |
| `SPI::Device`, `SPI::Chips::Bme280`, `SPI::Chips::Mpu9250`, `SPIQueued` | 54 |
| `SPIQueued` polled path (`QueueCore` `pollUpTo`, `Hw::transferPolled`), one request per register access (`command` + `between`) | 196 |
| `SPI::Max7219` | 55 |
| `SPI::NorFlash` | 56 |
| `SPI::SdCard` | 240 |
| `SPI::ChipSelect<Cs[, false]>` (`lines`, `release()`), `SPI::OneFrame<Master>` (`start`/`take`/`refuse`/`complete`), `Kvasir::Detail::IfFeature`/`Absent`/`StatCount` (`Devices/Features.hpp`) | 148; 105 takes its `Lines` from `ChipSelect` |
| `St7789::Panel`, `Display::SpiDcsBus` | 79 |
| `Display::Ssd1680` (self-recovery, `retryAfter`, `failures()`), `Display::SpiDcsBus` as the e-paper's `DataBus`, `Kvasir::Retry` on a driver | 139 |
| `OneWire` + `Max31820` | 21 |
| `OneWire` slot timing: `OneWireSlotTiming::masked` / `checked`, `Config::SlotGate::open(length)`, the SlotTimer (the Clock's `ShortInterval`), `timingFaults()` / `lastTimingFault()`; `Max31820Defaults::retryDelay` | 215 |
| `Eeprom11AA02E48` (UNI/O, EUI-48) | 140 |
| `RotaryEncoder`, `PushButton` | 20 |
| `Debounce` (one bool against a clock: `{rise, fall, initial}`, `update(raw, now)`, `value()`) | 213 |
| `Kvasir::Units` (integral sensor quantities) | 47, 48, 49, 54 |
| gfx `MonoFrame`, `Text::draw`, a checked literal, `MonoCrispTraits` | 17; 18 (`widgets::hBar`), 20, 30 |
| `net::Node`, `ServiceGroup`, DHCP, mDNS, SNTP | 26 |
| `UdpPort`, `TcpStream` and the pool, `HttpText`, `TcpClient` | 27, 28, 29, 31 |
| `net::iperf` | 59 |
| `Kvasir::Ch390::Ch390Raw` (net's CH390 link driver on the queued SPI master: polled, software reset, `Health` walked by `net::forEachCounter`) | 220 |
| `ServiceSizing::mdnsQueries`, `HostServices::mdnsResolver()` (`MdnsQuerier`), `mdns::inLocal`, `DnsLookup` beside `dns()` | 236 |
| `Ch390::DefaultTraits` overridden (`pauseFrames`), `ServiceSizing::txStagingReserve`, `tcpSendBackpressure` | 237 |
| `TcpSizing::arenaBlocks` / `arenaReservingConnections` / `arenaFloorBlocks` / `linkRxBytes`, `PortClass::service`, `Tcp::arenaUsage()`, `tcpOpenedShort`, `tcpArenaRefused` | 243 |
| `Cyw43Raw` / `PioSpi`, `start_scan`, `start_ap` + `DhcpServer` | 73, 74, 75 |
| compiler-rt soft-float (`__aeabi_d*`, compares, conversions) checked against constant evaluation (on the RP2350 the DCP, subnormals flushed) | 93 |
| the RP2350's double-precision coprocessor behind the runtime's double functions (chip_rp2350 `dcp_double.S`, `--wrap`, `KVASIR_RP2350_DCP`): against the soft-float ones, cycles, under interrupts, on core 1 | 133 |
| `wipeReceived()` (SimpleBulk, CdcAcm: what was read zeroed in queue, staging and controller) | 219 (CdcAcm) |
| `Chips::Ina238Or228`, the engine's `count(State, step)`, `Ina2xxDetail::adcConfig` (ADC_CONFIG from the Timing) | 223 (build + a run without the part; host test `power_io_test` `ina238Or228()`) |

## Used by no example

| Facility | Header | Note |
|---|---|---|
| `Atomic::Spinlock` | `Atomic/Spinlock.hpp` | 14 hands data across cores through `std::atomic` and the TaskQueue |
| `PWM_Timer` (the wrap interrupt) | chip `pwm.hpp` | 05 fades from the loop |
| I2C target mode, SPI slave mode, HSTX, SIO interpolators | not in the chip package | the gap analysis' unchosen items 1.8, 3.1, 3.3 |
