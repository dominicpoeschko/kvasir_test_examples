# 172_i2c_bridge_switched

Bridges the engine switches itself (kvasir_devices `I2C/Bridge.hpp`): two GPIO bridges of one `ExclusiveGroup` in
`BridgeMode::switched`, a part in front of them with a `BridgeFrontGate`, and a bridge whose enable is an output of
another part of the same Bus. All parts are on channel 0 of the i2c bench's TCA9548A (0x71), which the example
opens by hand before the Bus starts and closes again at the end, so the parts are on the controller's wire as they
would be without a switch. It judges itself: `BRIDGE|<check>|PASS/FAIL`, then `BRIDGE|DONE|ok=..|fail=..`.
171_i2c_bridge shows the bridges the application switches and the sensed one.

## What it shows

- **`mode = BridgeMode::switched`** (`PortA` before the RV-8803, `PortB` before the HTU21D-F): nobody calls
  `on()`; the engine switches each bridge on for the transactions of its part, leaves it on while nobody else wants
  the wire, and the `ExclusiveGroup` keeps the two apart, break before make. The level each enable was last
  driven to is checked every turn of the whole run: never both high. Switched away is a wait, not offline;
  one bring-up each, whatever the switching. `switchOns()` per line shows the switching.
- **`off()` / `on()` of a switched bridge**: disabled, its part is offline and the other one goes on; enabled
  again, the part carries on without a bring-up (`WhileOff::disconnected`, which switched requires).
- **`BridgeFrontGate<PortA, PortB>`** on the BH1750: a part in front of the bridges that talks only while both are
  off (it delivers at its own rate beside the two switched parts).
- **`PartBridge<Expander, Mcp23017::Output, 0x0001>`**: the enable is GPA0 of the MCP23017 (an output by
  `set<Direction>(0xFFFE)`, OLAT's Initial 0 = off). The VEML6030 behind it waits for the expander's write; when
  the expander starts over (`restart()`), the part behind the bridge is brought up again too (`bringUps()` 1 -> 2).
- **Not shown: `BridgeAddresses::separate`** (one address behind two bridges on the application's word): the bench
  has no two parts at one address behind two bridges. It stays host-tested (kvasir_devices `bridge_test`,
  `oneAtATime`); with two real enable buffers on the switch's second upstream port it could be shown here.

## Wiring

The i2c bench's TCA9548A at 0x71 with the RV-8803 (0x32), HTU21D-F (0x40), BH1750 (0x23), MCP23017 (0x20, nothing
on its pins) and VEML6030 (0x48) on channel 0 (i2c_testing `doc/bench-wiring.md`). The two enables are
`Pin::bridge_en` / `Pin::bridge_en2` (Feather D12 / D13, Pico GPIO8 / GPIO15), and GPA0 of the expander.

**The pins drive no buffer on this bench**: the parts stay on the wire; the run shows what the engine does with
the bridges, not a part that is really cut off. The expander's pins are inputs again at the end.

## Expected log

Feather RP2350, 2026-10-19, sanitize (0 UB reports):

```
172_i2c_bridge_switched: RV-8803 and HTU21D-F behind switched bridges (GPIO12, GPIO13), BH1750 in front, VEML6030 behind MCP23017 GPA0; TCA9548A 0x71 channel 0
BRIDGE|channel0_open|PASS
VEML6030 at 0x48: offline, its bridge is not active
BRIDGE|info|samples front 26 behind A 6 behind B 6; switch-ons A 6 B 6
BRIDGE|all_deliver|PASS
BRIDGE|took_turns|PASS
BRIDGE|one_bringup_each|PASS
BRIDGE|front_goes_on|PASS
BRIDGE|switched_is_no_offline|PASS
BRIDGE|never_both_on|PASS
RV-8803 at 0x32: offline, its bridge is not active
BRIDGE|disabled_offline|PASS
BRIDGE|other_goes_on|PASS
RV-8803 at 0x32: the bridge is active again
BRIDGE|enabled_carries_on|PASS
bridge: on
VEML6030 at 0x48: the bridge is active again
BRIDGE|part_bridge_on|PASS
bridge: the part it is switched through started over
VEML6030 at 0x48: offline, its bridge is not active
bridge: on
VEML6030 at 0x48: the bridge is active again
BRIDGE|info|expander restart: ambient bring-ups 1 -> 2
BRIDGE|part_restart_follows|PASS
bridge: off
VEML6030 at 0x48: offline, its bridge is not active
BRIDGE|part_bridge_off|PASS
BRIDGE|never_both_on_whole_run|PASS
BRIDGE|switch_closed|PASS
BRIDGE|DONE|ok=15|fail=0
```

Built for the Pico (RP2040), not run there.
