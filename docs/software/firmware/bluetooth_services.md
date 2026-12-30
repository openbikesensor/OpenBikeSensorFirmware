---
layout: default
title: Bluetooth Services
parent: Firmware
grand_parent: Software
---

# Overview

| Service     | UUID                                   | Description                                                        |
| ----------- | -------------------------------------- | ------------------------------------------------------------------ |
| Device Info | `0000180A-0000-1000-8000-00805F9B34FB` | General information about the bluetooth device                     |
| Battery     | `0000180F-0000-1000-8000-00805F9B34FB` | Read Battery Level (`0x2A19`) as a one-byte percentage |
| OBS         | `1FE7FAF9-CE63-4236-0004-000000000000` | Reports distance sensor readings and confirmed close passes        |
| Heart Rate  | `0000180D-0000-1000-8000-00805F9B34FB` | Transmits the current distance by acting like a heart rate monitor |

The OBS offers these services to other devices such as phones. The other way round, it
uses the services of a paired [wireless button](#wireless-buttons).


## Discovery

The ESP32 uses NimBLE in peripheral mode. Scan for the OBS service UUID.
The 31-byte legacy advertisement carries flags, the OBS UUID, a partial list
of 16-bit services (Heart Rate) and a preferred connection interval of 15–30 ms.
The central chooses the actual connection interval.

Use active scanning to receive the name. For SimRa Android discovery the BLE
name starts with `OpenBikeSensor-`. The firmware adds this prefix if needed
and limits the complete BLE name to 29 UTF-8 bytes without splitting a character.
The saved device name stays unchanged.

Advertising starts at 20 ms after startup or disconnection. After 60 seconds
without a connection, the firmware switches to 760 ms.

## Device Info Service
- *Description:* General information about the bluetooth device
- *UUID:* `0000180A-0000-1000-8000-00805F9B34FB`

| Characteristic    | UUID                                   | Property | Value              |
| ----------------- | -------------------------------------- | -------- | ------------------ |
| Firmware Revision | `00002a26-0000-1000-8000-00805f9b34fb` | `READ`   | `vX.Y.ZZZZ`        |
| Manufacturer Name | `00002a29-0000-1000-8000-00805f9b34fb` | `READ`   | `openbikesensor.org` |


## OBS Service
- *Description:* Transmits current sensor readings
- *UUID:* `1FE7FAF9-CE63-4236-0004-000000000000`

| Characteristic      | UUID                                   | Property        | Value                                                                               |
| ------------------- | -------------------------------------- | --------------- | ----------------------------------------------------------------------------------- |
| Time                | `1FE7FAF9-CE63-4236-0004-000000000001` | `READ`          | reports the value of the ms timer of the OBS unit, can be used to synchronize time  |
| Sensor Distance     | `1FE7FAF9-CE63-4236-0004-000000000002` | `NOTIFY`        | Gives sensor reading of the left and right sensor.                                  |
| Close Pass          | `1FE7FAF9-CE63-4236-0004-000000000003` | `NOTIFY`        | Notifies of button confirmed close pass events.                                     |
| Offset              | `1FE7FAF9-CE63-4236-0004-000000000004` | `READ`          | Configured handle bar offset values in cm.                                          |
| Track Id            | `1FE7FAF9-CE63-4236-0004-000000000005` | `READ`          | UUID as text to uniquely identify the current recorded track.                       |

All integers are little-endian. Sensor Distance and Close Pass use the same
eight-byte packet. Bytes 0–3 contain milliseconds (`uint32`), bytes 4–5 the
left distance and bytes 6–7 the right distance (both `uint16` in cm).

*Time* is sent as uint32. The time counts linear milliseconds from the start
of the obs. The value returned is the timer value at the time of the read.

*Sensor Distance* reports raw median distances approximately every 100 ms.
A value of `0xffff` on either side means no measurement.

*Close Pass* reports the measurement time, which can precede the button
confirmation. Use this timestamp to match the event to a location. The left
measurement sets the pace. If the right echo is missing or still in flight,
the firmware uses the latest valid right echo at or before that measurement
in the same recording interval. If none exists, it sends `0xffff` for the right side.

*Offset* reports the configured handle bar offsets in cm on the OBS side. This
is purely to ease the user configuration. The offset is not considered in any
of the other reported values. The service uses 2 uint16 values to report the
left and right offset in cm in that order.

*Track Id* holds a UUID as String representation that can be used to uniquely
identify the recorded track. If the value changes, a new track is recorded, and
the millisecond counter on the OBS likely is restarted. 

## Heart Rate Service
- *Description:* Transmits the current distance by acting like a heart rate monitor
- *UUID:* `0000180D-0000-1000-8000-00805F9B34FB`

| Characteristic  | UUID                                   | Property         | Value                                     |
| --------------- | -------------------------------------- | ---------------- | ----------------------------------------- |
| Heart Rate      | `00002a37-0000-1000-8000-00805f9b34fb` | `NOTIFY`         | Minimum distance measured over 1/2 second |

## Wireless buttons

For wireless buttons, the roles are swapped: the button is the peripheral, and the
OBS connects to it as central. One button can be paired, of either kind:

- **Camera shutter button:** uses the standard HID over GATT profile. Any key or
  button in an input report counts. It gives no feedback to the rider.
- **OBS Remote:** any device that offers the service below. *OBS Remote* is the name of
  this role, not of a product. It can have one button or several, LEDs, a display or no
  feedback at all, or detect passes by itself, for example with a camera.

| OBS state       | Short press  | Long press (2 s)         |
| --------------- | ------------ | ------------------------ |
| Waiting for GPS | Skip waiting | Restart in server mode   |
| Recording       | Confirm pass | Confirm pass             |

While recording, a press has the same effect as the wired button at the moment it
arrives.

### OBS Remote Service
- *Description:* Reports presses to the OBS and receives the result
- *UUID:* `1FE7FAF9-CE63-4236-0005-000000000000`
- *Status:* draft, version 1.0

| Characteristic | UUID                                   | Property         | Value                                  |
| -------------- | -------------------------------------- | ---------------- | -------------------------------------- |
| Info           | `1FE7FAF9-CE63-4236-0005-000000000001` | `READ`           | `uint8` major version `1`, `uint8` minor version `0`, `uint16` capabilities (bit 0: can present feedback) |
| Button Event   | `1FE7FAF9-CE63-4236-0005-000000000002` | `NOTIFY`         | `uint8` type, `uint8` sequence, `uint16` age in ms |
| Feedback       | `1FE7FAF9-CE63-4236-0005-000000000003` | `WRITE`          | `uint8` result, `uint8` sequence, `uint16` distance in cm, `uint16` reserved |
| Status         | `1FE7FAF9-CE63-4236-0005-000000000004` | `READ`, `NOTIFY` | `uint16` faults, `uint16` reserved     |
| OBS State      | `1FE7FAF9-CE63-4236-0005-000000000005` | `WRITE`          | `uint16` flags, `uint16` legal minimum distance in cm, `0` if unknown. Optional |

Reserved fields and bits are `0`. Receivers ignore them, as well as additional bytes
at the end. The OBS does not use a remote with another major version.

*Button Event* types are `1` for a short press and `2` for a long press. If one button
is used for both, a long press is sent as soon as it has been held for 2 s, a short one
when it is released before that. The sequence is increased for each event and runs from
1 to 255. The age tells how long ago the press was recognized. A press that is older than
5 s is not sent anymore, and the OBS does not execute it.

*Feedback* answers each event with its sequence. If the pass was confirmed with the
wired button, the sequence is `0`. The distance is to the left, without the handlebar
offset, or `0xffff` if there is none.

| Result | Meaning                                                  |
| ------ | -------------------------------------------------------- |
| `0x01` | Pass confirmed                                           |
| `0x02` | Waiting for GPS was skipped, or had just ended by itself |
| `0x03` | The OBS restarts in server mode                          |
| `0x10` | No function in the current state                         |
| `0x11` | Failed, for example because the press was too old        |

*Status* reports faults of the remote. The OBS shows a low battery on the start screen
and writes all faults to the log.

| Bit | Fault                                         |
| --- | --------------------------------------------- |
| 0   | Battery critically low, bit 4 is set as well  |
| 1   | Button stuck                                  |
| 2   | Unexpected restart since the last connection  |
| 3   | Hardware fault                                |
| 4   | Battery low                                   |

*OBS State* is written after connecting, before the OBS subscribes to *Button Event*,
and after every change. The OBS does not set the night flag and the minimum distance yet.

| Bit | Flag                                                          |
| --- | ------------------------------------------------------------- |
| 0   | Night, a display may be dimmed                                |
| 1   | The OBS switches off or restarts in server mode               |
| 2   | Recording. If not set, the OBS is starting or waiting for GPS |

### Rules for an OBS Remote

- **Lost connection:** the remote may send an event again with the same sequence if there
  was no answer. The OBS executes it only once. The next event has to wait for the
  answer, or for 2 s without one.
- **Before recording:** a press confirms a pass only if it began after the start of the
  recording. A press that only wakes the remote is not sent. A remote that detects passes
  by itself sends nothing until the recording flag is set, otherwise it would skip
  waiting for GPS.
- **Holding the button** while the OBS connects opens server mode, like holding the wired
  button while switching on. If the button is still held and the OBS is not recording, the
  remote sends the long press after the OBS has subscribed.
- **Feedback:** if the remote reacts to the press itself, this has to differ from the
  confirmation by the OBS.

### Pairing and connection of an OBS Remote

- LE Secure Connections with bonding and *Just Works*, also for remotes with a display.
  All characteristics require encryption.
- The remote uses a public or static random address and advertises the UUID of the
  service. Its name, for example `OBS Remote XXXX`, is shown in the settings.
- New bonds are only accepted in pairing mode. In this mode, and only then, the remote
  sets the *LE Limited Discoverable* flag. The OBS searches for 60 s and takes the
  remote with the strongest signal.
- The OBS connects with an interval of 7.5 ms. After subscribing it changes to 30–50 ms
  with a peripheral latency of 4. The supervision timeout is 4 s.
- To be found quickly, the remote should advertise every 30–50 ms after waking up or
  losing the connection.

Example: the remote sends a short press with sequence 7, the OBS confirms 132 cm.

```
Button Event  01 07 00 00
Feedback      01 07 84 00 00 00
```
