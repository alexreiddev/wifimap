# Bench-test checklist

Do every step on the desk, with nothing connected to the car. Tick each box before moving on. If anything doesn't match **Expect**, stop and fix it first.

## What you need

- The SuperMini with screen, RFID reader and encoder wired as in the README
- 2 LEDs + 2 × 330 Ω resistors (stage A), then your two relay driver boards + 2 automotive relays + a 12 V bench supply (stage B)
- 2 jumper wires to GND: one for the **pedal** input (GPIO 2), one for **engine sense** (GPIO 8)
- A multimeter (continuity mode) and a phone stopwatch
- USB cable and `pio device monitor` open the whole time

## Stage A: LEDs on the GPIOs

Wire `GPIO 0 → 330 Ω → LED → GND` (**IGN LED**) and `GPIO 3 → 330 Ω → LED → GND` (**START LED**). Keep the 10 kΩ pull-downs on both pins.

1. **Flash the bench build.** `pio run -e bench -t upload`, then `pio device monitor`.
   - [ ] Expect: screen shows **SETUP** with **BENCH** in the top-left. Serial prints `*** BENCH BUILD ...`. Both LEDs off.
2. **Power-up and reset glitches.** Unplug and replug USB 5 times. Then press the board's RESET button 5 times.
   - [ ] Expect: neither LED ever flickers, even briefly.
3. **Enroll and arm.** Tap your master card.
   - [ ] Expect: *Master card saved*, screen goes **READY**, serial shows `mode Setup -> Armed`. Tap an unknown card 5 times after the 60 s window runs out: **LOCKED / Too many bad taps** for 30 s.
4. **Ignition on, no pedal.** Tap card, short-press START.
   - [ ] Expect: IGN LED on, **IGN ON**. START LED stays off. Hold START: nothing cranks. Keep holding 2 s: IGN off, **READY**.
5. **Crank with pedal.** Jumper GPIO 2 to GND (footer shows **PEDAL**). From READY, hold START.
   - [ ] Expect: IGN on, **PRIMING** for 1.5 s, then START LED on (**CRANKING**).
   - [ ] Release START: START LED off immediately.
   - [ ] Hold START again and keep holding: START LED goes off by itself at 4 s. Serial shows `START off after ~4000 ms`.
   - [ ] Pull the pedal jumper mid-crank: START LED off immediately.
   - [ ] Cool-down: right after a crank the screen shows **RUNNING** (no engine sense). Hold START 2 s to switch off, short-press to **IGN ON**, then pedal + START, all within 8 s of the crank. Expect **Starter cooling down** and no crank. After 8 s it cranks again.
6. **Strapping pin check.** Keep the pedal jumper on GPIO 2 to GND and press RESET.
   - [ ] Expect: the board boots normally (screen comes back). If it doesn't, the pedal input must move to another pin before going in the car.
7. **Running lockout.** Crank once so the screen shows **RUNNING**. Press START briefly with the pedal jumper on.
   - [ ] Expect: no crank. Only a 2 s hold switches off.
8. **Crash recovery.** Get to **RUNNING** (IGN LED on). Type `c` in the serial monitor.
   - [ ] Expect: chip resets, IGN LED stays **solidly on** the whole time (watch closely for any blink), screen shows *Recovered after reset*, mode **RUNNING**.
   - [ ] Repeat with `r` (software restart). Same result.
9. **Hang during crank.** Pedal jumper on, hold START so it's **CRANKING**, then type `h`.
   - [ ] Expect: START LED off within ~4.25 s (serial: `crank guard timer fired`), chip resets by ~5 s, IGN LED stays on.
   - [ ] If the chip never resets, the watchdog isn't working. Don't install.
10. **Power loss.** In **RUNNING**, unplug USB, wait 5 s, plug back in.
    - [ ] Expect: both LEDs off, screen **LOCKED** (a real power loss must not restore the ignition).
11. **Idle switch-off.** Short-press to **IGN ON** and leave it. (To save time, temporarily set `IGN_IDLE_OFF_MS` to 30 s and reflash.)
    - [ ] Expect: IGN off with *IGN off: idle* after the set time. Doesn't happen in **RUNNING**. Set it back afterwards.
12. **Engine sense** (only if you'll wire it). Set `ENGINE_SENSE_ENABLED = true`, reflash the bench build.
    - [ ] Jumper GPIO 8 to GND (= engine running) while **IGN ON**: goes **RUNNING**. Pedal + START: no crank.
    - [ ] While **CRANKING**, jumper GPIO 8 to GND: crank stops after ~0.3 s, **RUNNING**.
    - [ ] Remove the GPIO 8 jumper in **RUNNING**: after 1.5 s *Engine stopped*, **IGN ON**, and you can crank again right away.
13. **Menu.** As master, turn the knob in **READY**: add a second card, check it arms (but can't open the menu), then *Remove others* and check it's refused.

## Stage B: real relay drivers on the bench

Replace the LEDs with the MOSFET driver boards and the 40 A relays, coils fed from the 12 V bench supply. Put the multimeter on continuity across each relay's 30 and 87 terminals.

14. - [ ] Repeat steps 2, 4, 5 and 8. Each relay clicks exactly when its LED used to light, and 30–87 continuity matches.
15. - [ ] Turn the bench supply down to 8 V while **RUNNING**: the board keeps running (buck converter holds 5 V) and the IGN relay stays closed.
16. - [ ] Feel the MOSFETs after holding IGN on for 10 minutes: they should be barely warm. Check the flyback diode stripe faces +12 V.

## Before it goes in the car

- [ ] Flash the **normal** build: `pio run -t upload`. Screen must **not** show BENCH.
- [ ] Confirm the START relay goes to the key switch's ST output, upstream of the neutral-safety / clutch switch, never straight to the starter solenoid (see README).
- [ ] First in-car test: gearbox in neutral/park, parking brake on, wheels chocked, someone ready at the battery terminal.
