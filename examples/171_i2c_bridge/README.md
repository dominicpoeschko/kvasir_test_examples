# 171_i2c_bridge

I2C parts behind a **bridge** that is not always on the wire: a buffer or an isolator with an enable pin, or a port
something is plugged into (kvasir_devices `I2C/Bridge.hpp`, `I2C/BridgeGpio.hpp`). Three parts on channel 0 of the
i2c bench's TCA9548A (0x71), each behind a bridge of another kind. It judges itself: one `BRIDGE|<check>|PASS/FAIL`
line per check, then `BRIDGE|DONE|ok=..|fail=..`, and leaves every channel of the switch closed.
172_i2c_bridge_switched shows the bridges the engine switches itself.

## What it shows

- **`Kvasir::I2C::GpioBridge<HW::Pin::bridge_en>` as the base of a bridge description**, with `whileOff`
  (required), `settle` and `start`; the description is in the Startup list, which takes its pin claim (the
  PinConfig's output setup provides the pin).
- **`BehindBridge<Bridge, Device<..., MuxGate<Switch, 0>>>`**: a bridge and a switch channel between one part and
  the controller. A part that is offline never takes the switch.
- **The Bus owns the lines**: `bus.bridge<Ext>().on()`, `off()`, `state()`; `off -> settling -> on` after
  `on()` (the run records the trail, `0x12`), `on -> closing -> off` after `off()`.
- **While a bridge is off its parts are left alone**: `link() == Link::offline`, no transaction (`samples()` does
  not move), no error, not `absent()`, not `valid()`, and the Bus stays `valid()`. A write set meanwhile (the
  VEML6030's ALS_CONF) stays owed (`pending<Config>()`) and is sent when the part is back.
- **Back on**: `WhileOff::unpowered` (the BH1750) brings the part up from the start (`bringUps()` 1 -> 2),
  `WhileOff::disconnected` (the VEML6030) carries on where it was (`bringUps()` stays 1).
- **`SensedBridge<Source>`**: a port the firmware does not switch, only senses; the button stands in for a
  plug-detect pin (pressed = plugged). The HTU21D-F behind it is offline while not plugged, and up a `settle`
  after it is. The pressed half is manual: press the button within the 10 s window, or the line says
  `PLUG|SKIP`.
- **`EngineFeatures::switchable`** on the port (`WithFeatures<I2c, F>`): every bridged device needs it (that one
  without it does not compile is a host test, `i2c_feature_fail_enabled`).

## Wiring

The i2c bench's TCA9548A at 0x71 on the board's I2C bus (Feather: STEMMA QT), with the BH1750 (0x23), the
VEML6030 (0x48) and the HTU21D-F (0x40) on channel 0 (i2c_testing `doc/bench-wiring.md`). The bridge enables are
`Pin::bridge_en` and `Pin::bridge_en2` (Feather D12 / D13, Pico GPIO8 / GPIO15); a push button between
`Pin::button` (Feather D5) and GND is optional.

**The pins drive no buffer on this bench**: the parts stay on the wire, and what the run shows is the engine leaving
them alone - not a part that is really gone. A real enable buffer (TCA4307, PCA9517) on the switch's second
upstream port would change only this section. Wire nothing else to the two enable pins while this runs.

## Expected log

Feather RP2350, 2026-10-19, sanitize (0 UB reports), nobody pressed the button:

```
171_i2c_bridge: BH1750, VEML6030, HTU21D-F on channel 0 of the TCA9548A at 0x71, behind a GPIO bridge (GPIO12, unpowered), a second (GPIO13, disconnected) and the button (GPIO5, sensed)
BRIDGE|parts|switch true|light offline|ambient offline|humid offline
BRIDGE|switch_up|PASS
BRIDGE|start_off|PASS
BRIDGE|offline|PASS
BRIDGE|left_alone|PASS
BRIDGE|bus_valid|PASS
BRIDGE|info|on: trail 0x12, light 1 bring-ups, ambient 1
BRIDGE|on_settling_on|PASS
BRIDGE|up|PASS
BRIDGE|info|off: closing first, light samples 1 -> 1
BRIDGE|closing_off|PASS
BRIDGE|silent_while_off|PASS
BRIDGE|set_owed|PASS
BRIDGE|info|back: light 2 bring-ups, ambient 1, ambient config writes 1 -> 2
BRIDGE|unpowered_brought_up|PASS
BRIDGE|disconnected_carries_on|PASS
BRIDGE|set_sent|PASS
BRIDGE|no_errors|PASS
BRIDGE|unplugged_offline|PASS
PLUG|press the button (Pin::button to GND) within 10 s to plug the HTU21D-F in
PLUG|SKIP|nobody pressed it
BRIDGE|info|line states: ext on, split on, plug off
BRIDGE|info|switch closed: true
BRIDGE|DONE|ok=15|fail=0
```

Built for the Pico (RP2040), not run there.
