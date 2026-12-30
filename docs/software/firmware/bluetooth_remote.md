---
layout: default
title: Bluetooth Remote
parent: Firmware
grand_parent: Software
---

# OBS Remote Interface

**Status: draft, protocol version 1.0.** In *OBS State*, the OBS firmware does
not set the night flag and the minimum distance yet.

This document defines the Bluetooth Low Energy (BLE) interface between the
OpenBikeSensor (OBS) and an *OBS Remote*: any device that sends short and long presses
to the OBS. Typically, it is a battery powered button on the handlebar. *OBS Remote* is
the name of this role, not of a certain product. Optionally, the remote displays the
distance of confirmed passes to the rider. How it does so is up to the implementation,
for example with an LCD, an OLED display or just a set of LEDs. The document contains
everything needed to implement the remote.

Version 1.0 does not transmit live distances or other values of the OBS, such as
the number of satellites or error messages. A later version may add them for
remotes that can display them.

The words MUST, SHOULD and MAY are used as defined in RFC 2119.

## Concept

To the user, an OBS Remote is an external device that is added and used in the same way
as an inexpensive Bluetooth camera shutter button:

1. Put the remote into pairing mode.
2. Select it in the OBS configuration menu.
3. From then on, both devices connect automatically.

To the OBS, both kinds of device are a source of short and long presses. How an OBS
Remote creates them is up to its design. For example, it can have

- one button that is held for a short or a long time,
- a separate button for each kind of press, or further controls such as a power switch,
- a sensor or camera that detects passes and sends a short press by itself.

This document speaks of a button and a press in all of these cases. The OBS Remote
additionally reports its state and can tell the rider the result of a press.

| Function                                   | Camera shutter button       | OBS Remote |
| ------------------------------------------ | --------------------------- | ---------- |
| Short press, long press                    | yes, derived from key state | yes        |
| Confirmation that the press was registered | no                          | yes        |
| Distance of the confirmed pass             | no                          | yes        |
| Battery level in percent                   | depends on the device       | optional   |
| Low battery warning                        | no                          | yes        |
| Fault reports                              | no                          | yes        |

Camera shutter buttons use the standard HID over GATT profile, which is not part
of this document.

The work is divided as follows:

- The **remote** reports a press. It does not know what a press means.
- The **OBS** decides what a press does and reports the result.
- The **remote** decides how to display the result, including any distance
  thresholds. The OBS knows nothing about its design.

## Roles

| Layer      | Remote      | OBS     |
| ---------- | ----------- | ------- |
| Connection | Peripheral  | Central |
| Data       | GATT server | GATT client |

The remote advertises and the OBS connects to it. The remote does not need to scan.

## Services

| Service     | UUID                                   | Required |
| ----------- | -------------------------------------- | -------- |
| OBS Remote  | `1FE7FAF9-CE63-4236-0005-000000000000` | yes      |
| Battery     | `0000180F-0000-1000-8000-00805F9B34FB` | no       |
| Device Info | `0000180A-0000-1000-8000-00805F9B34FB` | no       |

*Battery* is only meant for remotes that really know their level, for example with a
rechargeable battery. Other remotes, for example with a coin cell, SHOULD leave it out
instead of guessing, and report a weak battery in *Status*. The service contains the standard
Battery Level characteristic (`0x2A19`, `READ` and `NOTIFY`, 0-100 %). The remote
SHOULD notify when the level changes by at least 5 percentage points, and at most
once per minute.

*Device Info* helps to identify a remote when something does not work. It SHOULD contain
Manufacturer Name (`0x2A29`), Model Number (`0x2A24`) and Firmware Revision (`0x2A26`).

### OBS Remote service

| Characteristic | UUID                                   | Property         | Length  |
| -------------- | -------------------------------------- | ---------------- | ------- |
| Info           | `1FE7FAF9-CE63-4236-0005-000000000001` | `READ`           | 4 bytes |
| Button Event   | `1FE7FAF9-CE63-4236-0005-000000000002` | `NOTIFY`         | 4 bytes |
| Feedback       | `1FE7FAF9-CE63-4236-0005-000000000003` | `WRITE`          | 6 bytes |
| Status         | `1FE7FAF9-CE63-4236-0005-000000000004` | `READ`, `NOTIFY` | 4 bytes |
| OBS State      | `1FE7FAF9-CE63-4236-0005-000000000005` | `WRITE`          | 4 bytes |

*OBS State* is optional. All other characteristics are required.

All multi-byte integers are little-endian. All values fit into the default ATT
MTU of 23 bytes, so no MTU negotiation is needed.

#### Info

| Offset | Type   | Field         | Description                          |
| ------ | ------ | ------------- | ------------------------------------ |
| 0      | uint8  | Major version | `1`                                  |
| 1      | uint8  | Minor version | `0`                                  |
| 2      | uint16 | Capabilities  | Bit 0: can present feedback to the rider in any way. Other bits are reserved and `0`. |

If bit 0 is not set, the OBS MAY omit all feedback.

#### Button Event

| Offset | Type   | Field    | Description                                           |
| ------ | ------ | -------- | ----------------------------------------------------- |
| 0      | uint8  | Type     | `0x01` short press, `0x02` long press                 |
| 1      | uint8  | Sequence | 1-255, identifies the event                           |
| 2      | uint16 | Age      | Milliseconds since the press was recognized           |

- One press of a button MUST cause only one event, so buttons have to be debounced.
- A remote that sends events without an action of the rider MUST only do so while *OBS
  State* has the flag "recording". Before that, a press would skip waiting for GPS or
  restart the OBS. *Age* counts from the moment of the pass.

If one button is used for both kinds of press:

- A **short press** is recognized when the button is released after less than
  2000 ms.
- A **long press** is recognized as soon as the button has been held for
  2000 ms. Releasing it afterwards MUST NOT cause another event.

For all remotes:

- *Sequence* increases by one for each new event. 255 is followed by 1, because
  0 is reserved. It SHOULD start at a random value after a reset.
- *Age* is calculated when the notification is handed to the BLE stack. While
  connected it is normally close to 0.
- `0x03` is reserved for a double press. Recognizing one would delay every short
  press, so version 1.0 does not use it.

#### Feedback

The OBS writes this value with response.

| Offset | Type   | Field    | Description                                                         |
| ------ | ------ | -------- | ------------------------------------------------------------------- |
| 0      | uint8  | Result   | See below                                                           |
| 1      | uint8  | Sequence | Sequence of the button event, or `0` if the remote did not cause it |
| 2      | uint16 | Distance | Distance to the left in cm, or `0xffff` if there is none             |
| 4      | uint16 | Reserved | `0`, ignored by the remote                                          |

| Result | Meaning                                                                   |
| ------ | ------------------------------------------------------------------------- |
| `0x01` | Pass confirmed. *Distance* is `0xffff` if there was no measurement.       |
| `0x02` | Waiting for GPS was skipped, or had just ended by itself                  |
| `0x03` | The OBS restarts in configuration mode and will disconnect                |
| `0x10` | Event received, but it has no function in the current state of the OBS    |
| `0x11` | Event received, but the action failed                                     |

*Distance* already has the configured handlebar offset subtracted. It is
therefore smaller than the raw value in the *Close Pass* characteristic of the
[OBS service](bluetooth_services.md).

`0x01` means that the pass was added to the current recording. It does not
guarantee that the data has already been written to the SD card.

When a pass is confirmed by another button, for example the wired one, the OBS
also sends `0x01`, with *Sequence* set to `0`.

#### Status

| Offset | Type   | Field    | Description                |
| ------ | ------ | -------- | -------------------------- |
| 0      | uint16 | Faults   | Bit field of active faults |
| 2      | uint16 | Reserved | `0`, ignored by the OBS    |

| Bit | Fault                                                    |
| --- | -------------------------------------------------------- |
| 0   | Battery critically low, the remote may switch off soon   |
| 1   | Button stuck: pressed for more than 30 s                 |
| 2   | The remote restarted unexpectedly since it was last connected |
| 3   | Internal hardware fault                                  |
| 4   | Battery low, should be replaced or charged soon          |

The remote decides when its battery is low or critically low, because this depends
on its design. If bit 0 is set, bit 4 is set as well.

A bit is cleared when the fault no longer applies. Bit 2 is cleared when the
connection ends. The remote notifies whenever the value changes. The OBS reads
the value once after connecting. If the battery can no longer supply the radio, the
remote MAY disconnect without a notification.

#### OBS State

A remote contains this characteristic only if it makes use of the values. The OBS
writes it with response once after connecting, before it subscribes to *Button
Event*, and whenever a value changes. If it is missing, the OBS skips it.

| Offset | Type   | Field            | Description                                      |
| ------ | ------ | ---------------- | ------------------------------------------------ |
| 0      | uint16 | Flags            | See below. Other bits are reserved and `0`.      |
| 2      | uint16 | Minimum distance | Legal minimum passing distance in cm that currently applies, or `0` if unknown |

| Bit | Flag                                                                       |
| --- | -------------------------------------------------------------------------- |
| 0   | Night: the display may be dimmed. This is a hint. A remote with its own light sensor MAY ignore it. |
| 1   | The OBS switches off or restarts in configuration mode, and will disconnect. The remote does not need to wait for it. |
| 2   | Recording: a press confirms a pass. If it is not set, the OBS is still starting up, for example waiting for GPS. |

The OBS can only announce that it switches off if it does so by itself. If its power
is cut, the connection is simply lost.

*Minimum distance* only affects the display, not the recorded data.

## Handling a press

1. The remote sends a *Button Event*.
2. The OBS performs the action and writes *Feedback* with the same *Sequence*.
   It SHOULD do so within 300 ms.
3. The remote displays the result, if it can. If there is no matching feedback within
   2000 ms after sending the event, this counts as an error.

A press confirms the pass that could be confirmed **when the button was pressed**.
The OBS MUST use *Age* to find it, because another vehicle may have passed since
then.

The meaning of a press depends on the state of the OBS:

| OBS state       | Short press          | Long press                    |
| --------------- | -------------------- | ----------------------------- |
| Waiting for GPS | Skip waiting         | Restart in configuration mode |
| Recording       | Confirm a pass       | Confirm a pass                |

A press belongs to the state in which the rider **began** to press the button. The
OBS calculates this moment from *Age*, and subtracts another 2000 ms for a long
press. It treats a press that began up to 500 ms after the start of the recording as
if it had begun before, because the rider could not know about the change yet. Such
a press never confirms a pass: a long press still restarts the OBS in configuration
mode, and a short press is answered with `0x02`.

The OBS subtracts these 2000 ms from every long press, because it does not know how the
remote recognized it. With a separate button for long presses, a press up to 2500 ms after
the start of the recording therefore still restarts the OBS in configuration mode.

The OBS looks for paired remotes as early as possible after switching on.

### Holding the button while the connection is established

This section applies to remotes that recognize a long press by its duration.

Holding the button of the remote while the OBS starts MUST have the same effect as
holding the wired button while switching on, even if the connection does not exist yet
when the press begins:

- If the button is still held when the OBS subscribes to *Button Event*, and *OBS State*
  says that the OBS is **not** recording, the remote MUST treat the press as if it had
  begun in this state. This also applies to the press that woke the remote.
- If the button has already been held for 2000 ms at that moment, the long press counts
  as recognized at that moment, so *Age* starts at 0. Otherwise it is recognized after
  2000 ms as usual.
- If the button is released before a long press is recognized, nothing is sent. The
  rider only wanted to wake the remote, not to skip the GPS.
- If the OBS is already recording, or if *OBS State* is missing, nothing is sent.

### Waiting for a button

Riders can tell the OBS that no wired button is connected. The recording then only starts
once a wireless button is connected and the OBS has subscribed to its presses, or once the
rider is clearly riding. The exact rules are up to the OBS and need no support by the
remote. While waiting, *OBS State* does not have the flag "recording".

### Lost connections

- If the remote is not connected when an event occurs, it keeps the event and sends
  it once the OBS has subscribed. It SHOULD be able to keep several events. An event
  older than 5000 ms MUST be discarded and counts as an error.
- The remote MUST NOT send another event before the previous one was answered or
  timed out. The OBS only recognizes a repetition of the previous event.
- Without a connection, events are only kept after the OBS has been recording.
  Presses before that, including the one that woke the remote, only make it ready
  and MUST NOT be sent. Otherwise, preparing the remote for a ride could record a
  pass that never happened. The only exception is a press that is
  [still held](#holding-the-button-while-the-connection-is-established).
- If *OBS State* tells after a reconnection that the OBS is not recording, the
  remote MUST discard a kept event.
- If the connection is lost before the feedback arrives, the remote MAY send the
  event again under the same time limit, with the same *Sequence* and an updated
  *Age*.
- The OBS MUST ignore the action of an event with *Age* above 5000 ms and answer
  with `0x11`.
- If the OBS receives the same *Sequence* and *Type* as in the previous event
  within 10 s, it MUST NOT repeat the action. It answers with the previous result.

## Pairing and security

- The remote MUST support LE Secure Connections with bonding. The pairing method
  is *Just Works*, also for remotes with a display.
- All characteristics of the OBS Remote service, including their notification
  settings (CCCD), MUST require an encrypted connection.
- The remote MUST accept new pairings only in pairing mode.
- The remote stores at least one bond. If there is no room for another one, a new,
  successful pairing replaces an old one. If pairing is cancelled or fails, the old
  bonds remain valid.
- The remote MUST use a public or static random address. It MUST NOT use
  resolvable private addresses, because the OBS cannot resolve them.

*Just Works* does not protect against an active attacker who is nearby during
the pairing itself. This is accepted because pairing happens rarely and has to
be started on both devices.

### Pairing mode

How the rider starts pairing mode is up to the remote. For a remote without any other
controls, this is recommended:

- Without a stored bond, the remote enters pairing mode whenever it wakes up.
- With a stored bond, the rider holds the button for 8 s **while the remote is
  not connected**. In configuration mode the OBS does not connect to remotes for normal
  use, so the gesture is available when it is needed.

These rules apply to all remotes:

- A press that starts pairing mode MUST NOT be sent as an event. A long press that was
  recognized on the way there is discarded.
- Pairing mode ends after successful pairing, and SHOULD end by itself after about 60 s.
- The OBS restarts before it searches for a remote. The rider can start pairing
  mode before or after that, because the OBS searches for 60 s as well.

## Advertising and connection

| Data                | Content                                                       |
| ------------------- | ------------------------------------------------------------- |
| Advertising packet  | Flags, 128-bit UUID of the OBS Remote service                 |
| Scan response       | Complete name, for example `OBS Remote XXXX`                  |

The OBS shows the name in its configuration menu. It SHOULD differ between several
remotes of the same type, for example by the last four hexadecimal digits of the
Bluetooth address as `XXXX`. In pairing mode the remote MUST set the *LE
Limited Discoverable* flag. Otherwise it MUST NOT set a discoverable flag. The OBS
only pairs with a remote that sets it, and picks the one with the strongest signal.

These intervals and durations are recommended:

| Situation                             | Advertising interval | Duration |
| ------------------------------------- | -------------------- | -------- |
| Pairing mode                          | 30-50 ms             | 60 s     |
| After waking up or losing connection  | 30-50 ms             | 30 s     |
| Afterwards                            | about 1 s            | until 5 min after the last press or connection |

After that, a remote with a small battery should switch off until the button is
pressed. The press that wakes it up is not sent as an event, unless it is
[still held](#holding-the-button-while-the-connection-is-established) when the OBS
connects.

The remote stays connected during the whole ride. The OBS selects the connection
parameters; the following are recommended:

| Parameter           | Until subscribed | Afterwards |
| ------------------- | ---------------- | ---------- |
| Connection interval | 7.5 ms           | 30-50 ms   |
| Peripheral latency  | 0                | 4          |
| Supervision timeout | 4 s              | 4 s        |

Encrypting, reading and subscribing take many round trips. With the parameters for the
ride, they take several seconds.

After sending an event, the remote SHOULD listen at every connection interval
until the feedback arrives, so that it is displayed without delay.

## Display

How a remote presents a result is up to the remote and part of its own
documentation. It can also use sound or vibration. These rules apply to all remotes that
present feedback:

- If the remote reacts to the press itself, this MUST be different from the
  confirmation by the OBS. Otherwise the rider cannot tell whether the press was registered.
- An error, including a missing connection, MUST be recognizable.
- A remote that rates distances SHOULD use the minimum distance from *OBS State*. As long
  as it is unknown, the remote uses a default of its own, for example 150 cm, the minimum
  in German towns.

## Compatibility

- A receiver MUST accept values that are longer than defined here and ignore the
  additional bytes. It MUST ignore values that are too short.
- An unknown *Type* is answered with `0x10`. An unknown *Result* is treated
  like `0x10`.
- Compatible additions increase the minor version. Incompatible changes increase
  the major version. The OBS MUST NOT use a remote with an unknown major version
  and SHOULD tell the user about it.

## Examples

Short press with sequence 7, sent immediately; the OBS confirms a pass at 132 cm:

```
Remote -> OBS  Button Event  01 07 00 00
OBS -> Remote  Feedback      01 07 84 00 00 00
```

OBS state: night, minimum distance 150 cm:

```
OBS -> Remote  OBS State     01 00 96 00
```

Pass confirmed with the wired button, without a measurement:

```
OBS -> Remote  Feedback      01 00 FF FF 00 00
```

Long press with sequence 8 while the OBS waits for GPS:

```
Remote -> OBS  Button Event  02 08 00 00
OBS -> Remote  Feedback      03 08 FF FF 00 00
```
