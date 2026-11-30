# Door security monitor

Battery-powered ESP32-C3 SuperMini sensors that tell your phone when a door opens, closes, gets locked or unlocked. They sleep almost all the time and wake only when a switch moves, so a small LiPo lasts months.

> **Status: untested on hardware.** The code is written for the ESP32-C3 SuperMini and the GitHub Actions build checks that it compiles, but nobody has flashed it to a board yet. Test it on the bench before trusting your home to it.

## How it works

```
 [Door sensor] --ESP-NOW-->  [Gateway ESP32] --Wi-Fi/HTTPS--> Telegram / ntfy --> your phone
 [Door sensor] --ESP-NOW-->        (plugged in)
 [Window sensor] ...
```

* **Sensor** (`src/sensor/`): one per door, on battery. Deep sleep; wakes when the door switch or lock switch changes, reports it, and goes back to sleep. It sends an ESP-NOW packet to the gateway, which takes tens of milliseconds instead of the 2-4 s needed to join Wi-Fi.
* **Gateway** (`src/gateway/`): one per home, on a USB charger. Stays on Wi-Fi, receives sensor packets, and sends the phone alerts. It also alerts you when a sensor stops checking in, for example from a dead battery, being out of range, or someone pulling it off.
* **No gateway yet?** Set `SENSOR_USE_ESPNOW 0` and the sensor joins Wi-Fi and sends alerts itself. It uses more battery per event, but you only need one board.

### What you get on your phone

| Event | Alert |
|---|---|
| Door opened | 🚨 loud |
| Door unlocked | 🔓 loud |
| Door closed / locked | 🚪 🔒 silent |
| Door still open after 10, 20, 30 min | ⚠️ loud |
| Battery below 3.5 V | 🪫 loud |
| Sensor silent for about 3 hours (gateway mode) | ❗ loud |
| Sensor started / back online | ✅ 📶 silent |

Every alert includes the current door, lock, and battery state. You can change the timings in `config.h`.

## Parts (per door)

* ESP32-C3 SuperMini
* Roller lever micro switch for the door (3 pins: COM, NO, NC)
* Optional second micro switch for the bolt (locked/unlocked)
* 1S LiPo or 18650 cell (any size; 500-2000 mAh is plenty)
* TP4056 charger board, the **protected** version with 6 pads (B+, B-, OUT+, OUT-)
* 2 × 1 MΩ resistors and a 100 nF capacitor (battery voltage reading, optional)

Gateway: any ESP32 (a second C3 SuperMini is fine) and a USB charger.

## Wiring

```
                 ESP32-C3 SuperMini
               ┌───────────────────┐
  TP4056 OUT+ ─┤ 5V            GND ├─ TP4056 OUT-  (and all GNDs below)
               │                   │
 Door switch   │                   │
   NC ─────────┤ GPIO3             │
   COM ────────┤ GND               │
               │                   │
 Lock switch   │                   │
   NC ─────────┤ GPIO4             │
   COM ────────┤ GND               │
               │                   │
 Battery sense │                   │
 OUT+ ─[1M]─┬──┤ GPIO0             │
            ├─[1M]── GND           │
            └─||100nF── GND        │
               └───────────────────┘
 Battery + / - → TP4056 B+ / B-
```

### Why NC (normally closed)?

A closed door presses the lever, so the **NC** contact opens. In the safe state (door shut, bolt thrown) no current flows through the pull-up, so the switches use no battery. Current flows only while the door is open. If you wire NO instead, flip `DOOR_CLOSED_LEVEL` / `LOCKED_LEVEL` to `LOW` in `config.h`.

The firmware uses the chip's internal pull-ups. If you see random wakes on long switch wires, add an external 470 kΩ pull-up from each switch pin to 3V3.

### Pins

Only **GPIO0-5** can wake the ESP32-C3 from deep sleep. GPIO3 and GPIO4 are used for the switches and GPIO0 for the battery ADC. Avoid GPIO2, 8 and 9 because they are boot strapping pins.

### Power: read this before plugging anything in

* Feed the battery (through the TP4056 OUT+) into the SuperMini's **5V** pin, never the 3V3 pin. A full LiPo is 4.2 V, and the C3's limit is 3.6 V. The board's regulator brings it down to 3.3 V, and it keeps working down to about 3.4 V.
* **Do not plug USB into the SuperMini while the battery is connected.** On most SuperMini boards the USB 5 V goes straight to the 5V pin, which would push 5 V back into the battery circuit. Charge through the TP4056's own USB port. To flash, disconnect the battery first.
* **Remove the SuperMini's red power LED** (or cut its trace). It draws about 1-2 mA all the time, which on its own would drain a 1000 mAh battery in about a month.

## Mounting

* **Door switch:** fix it to the door frame on the latch side, with the roller pointing at the door edge so a shut door holds the lever down. Adjust it until the click happens in the last few millimetres of closing.
* **Lock switch:** fit a micro switch in the strike plate pocket (the hole the bolt goes into) so the thrown bolt presses the lever. Alternatively, mount it inside the lock housing where the bolt's tail moves.
* **A reed switch and magnet** is a tidy alternative for the door, if you have one in your parts box. Wire it the same way.
* Keep the sensor within ESP-NOW range of the gateway. That's about the same as normal Wi-Fi range, and usually better because the packets are tiny.

## Setup

1. **Alerts.** Pick one or both:
   * **Telegram:** message @BotFather, send `/newbot`, and copy the token. Send your new bot any message, then open `https://api.telegram.org/bot<TOKEN>/getUpdates` and copy `chat.id`.
   * **ntfy:** install the ntfy app and subscribe to a long, random topic name.
2. `cp include/config.example.h include/config.h` and fill in Wi-Fi, alerts and `DEVICE_NAME`.
3. Flash the **gateway**: `pio run -e gateway -t upload`, then `pio device monitor`. It prints its MAC address and sends "gateway online" to your phone.
4. Put that MAC in `GATEWAY_MAC` in `config.h`.
5. For each door, set `DEVICE_NAME` and flash a **sensor**: `pio run -e sensor -t upload`. It sends "monitor started" with the current door state.
6. Open and close the door, then lock and unlock it, and check that the alerts arrive.

The sensor finds the gateway's Wi-Fi channel by itself, and finds it again if your router changes channel.

## Battery life (estimate, please measure)

Sleep current is dominated by the SuperMini's regulator and the TP4056 protection chip. Expect roughly 50-80 µA with the power LED removed, which is about 1.5 mAh a day.

* **ESP-NOW mode:** each event costs almost nothing, so a 1000 mAh cell should last **around a year**.
* **Wi-Fi mode:** each event costs about 0.07 mAh (2-4 s at about 80 mA). With 20 door events a day, that's about **8-10 months** on 1000 mAh.

To go further, swap the SuperMini's regulator for a low-quiescent one (e.g. HT7333, about 4 µA), or power the C3 from a LiFePO4 cell straight into 3V3.

## Limits, so you know what this does not cover

* If the **gateway** loses power or Wi-Fi, nothing alerts you. Put it on a power bank or UPS, and watch for the "gateway online" message after power cuts.
* ESP-NOW packets are not encrypted or signed. Someone nearby with an ESP32 and know-how could spoof a "door closed" packet. This is fine for awareness but not bank-vault grade.
* A sensor's RTC state (pending alerts, reminder timers) resets if its battery is unplugged. It just sends a fresh "monitor started".

## Files

```
include/config.example.h  settings template (copy to config.h)
include/protocol.h        packet the sensor sends
include/alerts.h          alert text + Telegram/ntfy senders
src/sensor/main.cpp       battery door sensor
src/gateway/main.cpp      plugged-in gateway
```
