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


## Discovery

This page describes the services that the OBS offers to other devices, with the
OBS as BLE peripheral. For wireless buttons, the OBS is the central instead. See
the [OBS Remote interface](bluetooth_remote.md).

Scan for the OBS service UUID.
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

