# 241_stale_sensor

A motion sensor whose supply dips for a moment. It is on the bus afterwards, acknowledges every transaction, and is
asleep: it never has a new sample. Without a limit its driver would show the last sample as valid for ever.
`staleAfter`, in the description of the read group, is that limit (kvasir_devices `Engine/Device.hpp`). The bus and two
MPU-6050 on it are simulated: one wakes with its first bring-up, one stays asleep for ten seconds whatever it is told.
The example judges itself in one `STALE|` line per sensor. Both RP chips.

## What it shows

- **The limit.** `Chips::Mpu6050` states `staleAfter = 5s`. After that long without a new sample `valid()` is false,
  `link()` is `starting`, one warning says so, and the part is brought up again. Its bring-up ends the sleep mode, so it
  measures again. The application does nothing for it.
- **A part the bring-up does not cure** is brought up again after 1, 2, 4, 8, 8, ... limits. The warning comes once and
  not again until the part has had a sample.
- **`bringUps()`** counts every one of them.
- **Another limit for a product**: a description of its own derived from the chip's (`struct Impatient` in main.cpp: 1 s).
- **Which groups have one.** It is stated per read group, by the chip's description, because only that knows whether
  "nothing new" is a fault. The accelerometers and gyroscopes (with the magnetometers in their packages) and the SCD4x
  state one. A GNSS or a touch part does not: nothing new is normal there. The other sensors do not state one yet.
- **When it is noticed.** The time counts from the end of the first read that brought nothing, and it is looked at when a
  read ends. One empty read is never enough.

## Wiring

None.

## Expected log

Pico 2 W, `241_stale_sensor_sanitize`, no sanitizer report (the lines of the bring-ups themselves are left out):

```
241_stale_sensor: two MPU-6050 models; a dip of their supply puts them to sleep
the supply dips: both are asleep, and acknowledge whatever they are asked
MPU6050 at 0x69: no new sample for more than 1000ms -- bringing it up again, not said again until there is one
MPU6050 at 0x68: no new sample for more than 5000ms -- bringing it up again, not said again until there is one
STALE|5 s, woken by the first bring-up|not valid after 5039ms, valid again after 5140ms, 1 bring-up(s)|ok
STALE|1 s, not to be woken for 10 s|not valid after 1020ms, valid again after 15482ms, 4 bring-up(s)|ok
STALE|DONE|ok=2|fail=0
```
