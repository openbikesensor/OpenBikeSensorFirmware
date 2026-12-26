# OpenBikeSensor firmware — Display abstraction

**Riding layout update · feature/oled**

The renderer now implements Minimal, Standard and Nerd. The original abstraction handover, hardware timings and initial scope below describe the preceding firmware. Repeat the bench measurements before using them to estimate the new layouts.

- [Mode selection](src/displayOptions.h) reads the existing integer without rewriting flash. Detail wins over Simple (528 → Nerd), Simple alone selects Minimal (16), and other masks select Standard (saved as 12). Swap, inversion and rotation retain their bits.
- Each Nerd position uses three low bits starting at bit 10, 13 or 16 and one high bit at 22, 23 or 24 respectively. Zero selects the positional default. Codes 1–7 select raw left, Hz, raw right, satellites, km/h, volts or confirmation count. Codes 8 and 9 show hDOP and the UBX NAV-POSLLH horizontal accuracy estimate. Bits 19–21 enable solar night contrast, stationary dimming and minute-by-minute pixel shift on OLED. Bit 25 hides the status bar after ten healthy seconds. Changes between good and excellent GPS reception do not restart the timer. The web settings and preview use the same mask.
- Hiding the bar enlarges Standard from Logisoso 42 to 58 and Nerd from 30 to 42. The bottom Nerd row is preserved. The stationary view uses Logisoso 18 with a smaller fallback for long strings. Add `&stand=1` to a preview request to render it independently of the selected ride layout.
- [Ride state](src/displayRide.h) assigns four GPS bars up to 2.5 m hAcc, three up to 5 m and two for weaker or unknown accuracy with a valid fix. A drop in level requires crossing the corresponding threshold by more than 0.5 m. No valid fix means no quality bars. The existing measurement loop owns expiry and confirmation. A second confirmation replaces the one-second feedback immediately. Missing measurements show dashes. A fresh GPS speed below 1 km/h for 30 seconds opens the summary. Motion, invalid speed or a confirmation restores the riding view.
- Startup uses the centered logo and side icons. GPS diagnostics open after seven seconds of acquisition. Network details leave the bottom rows available for the PIN and progress. The explicit SD test uses the same progress bar as uploads, updates and shutdown. Passive self-test polling remains read-only.
- [Night mode](src/displayNight.h) uses the [NOAA solar equations](https://gml.noaa.gov/grad/solcalc/solareqns.PDF) once per UTC minute. Until the first position is available, a valid clock enables the 19:00–06:00 UTC fallback. A temporary loss of reception retains the last valid coordinates in RAM for this ride.
- Native tests exercise the legacy masks, 1,000 Nerd field combinations with both status settings, solar dimming, changed tile spans, wide digits, repeated confirmation and timer wraparound. Hardware checks for contrast, readability, SPI shutdown, I²C recovery and sampling gaps remain open.

### Where to start

| To change | Entry point | Keep intact |
| --- | --- | --- |
| Values supplied to the screen | [measurementDisplayData](src/OpenBikeSensorFirmware.cpp) and [MeasurementData](src/displayMeasurement.h) | The application selects the confirmation candidate and rounds visible values. The renderer never reads sensors. |
| Riding layout, fonts and icons | [drawMeasurement](src/displayMeasurement.cpp) | Compare visible values before formatting. Clear and clip each field within its bounds. A null previous snapshot means a fresh render. |
| Preview examples | [previewData and writePreview](src/displayPreview.h) | The settings preview runs the riding renderer once per 8-pixel row using a 128-byte scratch page. Keep drawing deterministic and independent of transfers. |
| Transfers and recovery | [DisplayDevice](src/displays.cpp), [tiles](src/displayTiles.h), [transfer](src/displayUpdate.h), [recovery](src/displayRecovery.h) | A view rebuild invalidates cached values. A resend preserves the framebuffer. Only a complete successful transfer ends recovery. |
| Self-test | [firmware API](src/configApi.inc), [web diagnostics](web/js/diagnostics.js), [smoke tests](tools/obs_smoke.md) | Polling is passive. Only the explicit resend action writes a frame. Live pixels can contain credentials and must stay out of reports and logs. |

### Lessons from the Classic

- The largest saving came from skipping transfers. Previously even a static screen consumed about 179 ms of bus time per second. With the new code all 50 static updates skipped transmission. See section 7 for the workload and limits of the measurements.
- U8g2 continues issuing blocks after an error. Latch the first error at the callback and suppress subsequent writes. On this OLED the reset pin is unconnected. Skipping its three reset waits **only on warm recovery** reduced reinitialization plus resend from about 338 to 38 ms.
- Compare three separate things during debugging. Display settings show a sample ride, the self-test shows the current logical framebuffer, and the panel shows what the controller actually displayed. An ACK cannot detect every blank or corrupted screen.

For the next team's first changes, see [section 8](#8-next-steps).

## 1. Objective and scope

Refactor the existing display code so that every operating mode can compose a 128 × 64 monochrome screen from reusable elements. Preserve the existing benefit of caching displayed content. An unchanged value should cost a comparison and require no formatting, drawing or framebuffer transfer.

The first delivery covers the shared abstraction, migration of existing display paths, tests and performance measurements. Preserve existing behavior during migration, including combinations and precedence of existing display flags. For example, the default combines `DisplaySimple` with `DisplayDistanceDetail`. Minimal, Standard and Nerd are target layouts. Introduce their selection and any settings migration separately. Section 6 describes the target designs that the abstraction must accommodate. Their visual redesign, new settings and new operating features can ship separately.

## 2. Hardware and library constraints

Use Classic with the dedicated OLED bus as the reference for performance and design decisions. Maintain Pro 2.1 compatibility and check its SPI and shutdown paths separately. Its timing does not define the OLED budget.

Keep U8g2 in full-buffer mode, the existing display initialization and the current transport paths. The reviewed firmware uses U8g2 2.36.18.

| Target | Controller | Transport |
| --- | --- | --- |
| Classic and Pro 2.2/2.3 | SSD1306 OLED | Dedicated ESP-IDF I²C via `oledTransfer()`, 400 kHz |
| Optional BMP280 build on OLED hardware | SSD1306 OLED | Shared Arduino Wire bus, fixed 400 kHz |
| Pro 2.1 | ST7567 LCD | Existing hardware SPI |

- Use U8g2 directly for fonts, bitmaps, primitives, clipping and framebuffer access. Keep controller differences inside the existing hardware layer.
- Retain rotation, inversion, contrast and power-saving controls. Keep the existing per-controller defaults.
- Use the existing 1,024-byte framebuffer. No second framebuffer or full-frame comparison is required. Avoid recurring heap allocations in the update path.
- Keep the BMP280 build simple. Preserve shared bus ownership and fixed timing. Do not introduce adaptive clocking or independent bus resets on this path.

## 3. Responsibilities and update lifecycle

The following names describe responsibilities. They do not prescribe a class hierarchy.

| Owner | Responsibility |
| --- | --- |
| Application | Select the active view, provide data and decide when to update it. Own measurement timing and confirmation logic. |
| View | Arrange elements, derive visible values and request one flush after a logical update. |
| Display element | Cache its visible state, redraw only when necessary and mark affected pixels. |
| Display updater | Accumulate dirty tiles and transfer the requested areas through U8g2. |
| Display device | Own initialization, controller settings, transport diagnostics and recovery. |

The shared rendering and transfer code must work without knowing the active operating mode. Widgets must never query sensors or initiate transfers. Serialize access to the framebuffer, dirty map and display bus.

Pass a consistent, read-only snapshot to each view. The application resolves configuration, samples sensors and supplies the actual confirmation candidate, held state and confirmed result. Include the live distances, validity, trigger rate and relevant status values. Views and elements must work with synthetic input without reading global configuration, counters, GPS or voltage sources. Keep formatting inside the cached elements.

Prefer concrete elements held by value and small helpers for geometry and drawing. Start without dynamic widget lists, a mandatory base class or a layout engine.

### Update policy

Keep the existing 200 ms measurement-view cycle as the initial baseline. Other views can update when initialization advances, GPS data arrives, a connection changes, progress advances or the application reports an error. Reuse existing application timing for elapsed-time displays and transient feedback.

Do not add per-field refresh intervals, a display scheduler or a dedicated task. A value that changes slowly will naturally redraw less often. Decide rounding, smoothing and thresholds before passing values to the element. Keep raw measurement data intact.

Illustrative use from two independent views:

```cpp
void MeasurementView::update(const MeasurementData& data) {
    if (mode != DisplayMode::Minimal) {
        statusBar.update(data.status);
    }
    distance.update(data.displayedDistance, data.confirmationState);
    if (mode == DisplayMode::Nerd) {
        dataRow.update(data);
    }
    display.flush();
}

void UpdateView::update(const UpdateData& data) {
    phase.setText(data.phase);
    progress.setValue(data.completed, data.total);
    display.flush();
}
```

A mode change must first follow the view transition rules below. The example assumes that the correct layout is already active.

## 4. Layout and rendering contract

### Geometry

Use pixel rectangles with signed coordinates, width and height. Treat right and bottom edges as exclusive. Clip to the screen before converting to tiles. Ignore empty or fully clipped rectangles. Simple helpers for alignment, padding and splitting a rectangle are sufficient.

No header, status bar or footer is permanently reserved. Prefer exclusive rectangular ownership for each element. A composite element owns any overlapping graphics inside its bounds. Restore U8g2 clipping, font and drawing state between elements or establish that state explicitly before drawing.

Align frequently updated bounds to tile edges when practical. Temporary overlays such as the Pro 2.1 shutdown prompt must invalidate every underlying element they overwrite. On dismissal redraw those elements even when their values are unchanged. A full rebuild is sufficient for rare transitions. If fields exchange positions, clear all old bounds before drawing either field or rebuild the view.

### Cache visible state

Replace the fixed `String gridText[4][6]` incrementally. Provide reusable text, numeric, icon/bitmap and progress elements. Compose specialized fields from these as needed.

| Element | Compare before drawing |
| --- | --- |
| Number | Displayed numeric value, precision and validity before string conversion |
| Text | Stable content, with explicit storage lifetime and bounds |
| Icon | Visible icon ID, such as a battery level or GPS quality category |
| Progress | Filled pixel width and any separately displayed label |
| Distance | Displayed distance, validity and confirmation marker, each independently where practical |

Cache keys must account for visibility, geometry, font, alignment and style, or invalidate the cache when those properties change. A change from 83% to 82% can leave a battery icon unchanged while updating a numeric percentage elsewhere.

When content changes, clear the affected area, draw the new content once and mark the affected bounds. Avoid drawing the previous text a second time to erase it. When moving or hiding an element, clear and invalidate its old bounds too. A shorter value must leave no stale pixels.

### Distinguish two kinds of invalidation

| Operation | Required behavior |
| --- | --- |
| Rebuild the view | Clear the framebuffer, invalidate element caches, draw all visible elements and mark the entire screen dirty. Use for layout or view changes, including returning to a previously cached view. |
| Resend the frame | Mark the current framebuffer for a full transfer without reformatting or rerendering unchanged content. Use after transport failure or controller recovery when the framebuffer is intact. |

Use `clearBuffer()` for local clearing. U8g2's `clear()` also writes to the controller. Its `begin()` calls `clearDisplay()`, which clears the full buffer. Audit implicit transfers as well as explicit updates during migration.

Element caches describe framebuffer contents. Dirty state describes what still needs to reach the physical display. A failed transfer must never be treated as a successful synchronization.

## 5. Partial transfers and recovery

### Dirty tiles

Use U8g2's native 8 × 8 pixel tiles. The screen contains 16 columns and 8 rows. A 16-byte map, for example `uint16_t dirtyRows[8]`, is sufficient.

1. For a clipped, nonempty rectangle, mark every tile from `x / 8` through `(x + width - 1) / 8` and likewise for y. Use framebuffer coordinates consistent with U8g2's tile orientation.
2. Combine all marks until `flush()`. Return immediately if the map is empty.
3. For each dirty row, transfer the span from its first to its last dirty tile using `updateDisplayArea(first, row, last - first + 1, 1)`. Allow unchanged tiles between them. This requires at most eight area calls per logical flush.
4. Use a single full update for a forced refresh. Clear pending marks only after successful transmission where the transport reports success.

One logical flush may involve multiple U8g2 calls and bus transactions. Keep all framebuffer transfers behind this boundary, including legacy helpers during migration.

### Error handling

For the dedicated Classic/Pro OLED path, start with the following policy. The threshold and delays are initial values to validate on Classic.

1. Latch the first error for the whole attempt, including any probe, initialization, settings and transfer. Suppress further bus transactions in the callback after failure, even if U8g2 continues issuing blocks. Allow at most one transport timeout (currently 50 ms) per attempt. Measure total elapsed time separately, including controller delays.
2. Count one failure per failed attempt, regardless of block count. Keep a full resend pending. Continue rendering the latest values locally and measuring. Retry from the application loop after 1 s, then 2 s, 4 s and at most every 8 s. Use wrap-safe elapsed time. Service pending recovery even for static views. No catch-up bursts or immediate retries.
3. After three consecutive failures, reinitialize the display controller on the next due attempt. Probe first and skip initialization while absent. If the device handle was never created, retry dedicated bus setup without duplicating an existing bus. Use a buffer-preserving controller initialization path (check `initDisplay()` with the selected driver). Restore flip, contrast, effective inversion including active feedback, and power state. Defer recovery during intentional sleep. Resend the latest full frame, rebuilding first only if initialization destroyed its contents.
4. Reset the failure count and backoff only after a complete successful synchronization. A successful probe alone cannot clear the failure. If recovery fails, remain in delayed recovery.

This follows the error-triggered suggestion in [issue #219](https://github.com/openbikesensor/OpenBikeSensorFirmware/issues/219). Avoid periodic resets of healthy displays. A controller glitch that still acknowledges all writes can escape detection. A manual refresh or periodic mitigation for such faults is separate work.

- Document error visibility for each transport. Do not assume that a U8g2 call proves physical delivery or that SPI provides an acknowledgement.
- Adaptive fallback from 400 to 200 to 100 kHz on the dedicated OLED bus is a possible follow-up only.

## 6. Target views and adjacent work

These examples guide the API and layout tests. Pixel allocations are starting points. Future features in this section are outside the first delivery.

### Display self-test and development previews

The [authenticated API](src/configApi.inc) and USB `OBS SELFTEST` share a passive snapshot. Reading it never probes the bus, refreshes the screen, resets counters or triggers recovery.

- `displayBus` distinguishes dedicated I²C, shared Wire and SPI. Dedicated I²C reports failed attempts, successful recoveries, pending recovery and the last failure code and age. Count one failure per attempt. Retain the error history after recovery. On Classic, `displayAck` describes startup only.
- Timing covers successful transfers, excluding drawing, initialization and retry delays. Report the maximum duration and the latest full frame duration and age when available. Partial transfers do not replace the full frame sample. The 36 ms Classic baseline is a reference, not a pass threshold.
- `POST /api/v1/selftest/display` requests one full resend. It returns `transferUs` on success or HTTP 503 during sleep, pending recovery or transfer failure. SPI and shared Wire cannot confirm physical delivery through U8g2.
- The [web preview](web/developers.md#preview-the-firmware-layout-locally) shows either the current logical framebuffer or an unsaved riding layout with sample data. The latter uses a separate 128-byte page and the production renderer. Neither preview writes to the controller. Check the physical image separately.

### Riding modes

Make **Minimal**, **Standard** and **Nerd** independently selectable. Share the same distance element and use stable positions. Avoid blinking, automatic page cycling and unnecessary visual changes while riding.

| Mode | Status bar | Main distance | Configurable live row |
| --- | ---: | ---: | ---: |
| Minimal | — | 64 px | — |
| Standard | 16 px | 48 px | — |
| Nerd | 16 px | 32 px | 16 px |

The main value is the current candidate for confirmation. It may show a held minimum while the live values continue changing. Read the existing confirmation window from the application. Five seconds is an example, not a new display timer.

Reserve a stable position for a small `MIN` marker while a minimum is held. A question mark is an alternative to test with new riders. On successful confirmation, show a check mark beside the actual confirmed distance. Feedback must allow immediate confirmation of a subsequent pass. Keep the marker and distance independently updatable.

The Nerd row contains three independently selectable fields. An example is **← 128 | 19 Hz | 72 →** with live distances in centimetres. Other candidates include satellites, HDOP, speed, voltage and confirmation count. Account for units, maximum widths and unavailable values. The row can use different field widths.

### Shared status bar

Keep symbols in stable positions. Candidate states include GPS fix and quality, SD activity or failure, privacy zone, recording, BLE, Wi-Fi and battery. Allow BLE connection and stored bonding state to vary independently. Higher-level code selects icon states and quality thresholds.

### Other operating modes

| View | Composition and behavior to accommodate |
| --- | --- |
| Startup | Logo, version and emerging status icons. Show diagnostic details on failure. Allow GPS details after 5–10 seconds without a fix. |
| Stationary | Trip summary, confirmed passes and device health. The application owns standstill detection and return to riding. |
| Server | Network, IP address, access PIN, upload state and optional QR code. Allow full-screen content. |
| Progress | Reusable determinate and indeterminate indicators for uploads, firmware updates, self-test and Pro 2.1 shutdown. |
| Errors and diagnostics | Clear messages, optional actions and sensor test values. |

Keep common typography, icons and branding reusable. Allow future automatic contrast, dimming and OLED pixel shifting through centralized device or layout controls.

## 7. Acceptance and verification

### Automated tests

- [ ] Identical input after the first render causes no numeric formatting, drawing or framebuffer transfer.
- [ ] A changed raw value with the same visible representation leaves its element untouched.
- [ ] A changed marker with an unchanged distance updates correctly. Live values can change while the minimum stays fixed.
- [ ] Shorter text, hidden and moved fields, changed styles and view transitions leave no stale pixels.
- [x] Empty, negative, edge-clipped and tile-crossing rectangles yield the expected masks. A 2 × 2 rectangle at (7, 7) touches four tiles.
- [x] Multiple updates accumulate before one flush. Unchanged rows are skipped. A second flush with no changes sends nothing.
- [ ] An injected early transfer failure remains visible after a later successful block. The next recovery flush resends the full frame without requiring new values.
- [ ] Exercise full-screen startup, server, stationary and all three riding layouts using simple test views where the final design is pending.
- [ ] Compare the final incremental framebuffer byte for byte with a fresh render of the same state in tests only. Include removal of an overlay over unchanged content, field swaps and legacy flag combinations.
- [ ] Simulate a missing device, repeated block errors, a failed reinitialization and reconnection. Verify one timeout per attempt, retry deadlines, preserved settings, newest frame delivery and reset of backoff only on success. A healthy display must run past 60 s without reinitialization.

Prefer native tests for geometry, caching and transfer planning. Framebuffer snapshots are useful for visual regressions.

### Integration and performance

- [ ] Build the standard and BMP280 configurations. Preserve the Pro 2.1 SPI path and the fixed-clock shared Wire path.
- [ ] Verify normal and flipped orientation, contrast, inversion and wake-up on available hardware. Record any untested variants explicitly.
- [ ] Verify that a missing or disconnected OLED does not stall measurement. Record observed retry delays and recovery behavior.
- [ ] Compare the baseline and new implementation under the same static, changing and Nerd-mode workloads. Record rendering time, transfer time, bytes, transaction count, skipped updates, maximum sensor-trigger gap, measurements per second and RAM impact.
- [ ] Demonstrate reduced average transfer volume without a measurable regression in sensor throughput. Report any trade-offs and distinguish estimates from hardware measurements.

### Classic baseline before refactoring (2026-12-26)

Measured on a Classic with SSD1306 at 400 kHz using a temporary instrumented build of `f53a44e` (PlatformIO `obs`). Each phase ran once for 10 s with 50 scheduled slots, after one unmeasured draw for each visible workload. Real alternating ultrasonic polling ran alongside synthetic display inputs. The harness reset sensor statistics every second, paused 30 µs per poll and yielded for 1 ms near each 100 ms boundary. It bypassed GPS processing, BLE, SD logging and the normal application loop.

| Workload | Render ms/update | Transfer ms/update | Primary triggers/s | Max primary gap ms |
| --- | ---: | ---: | ---: | ---: |
| No display calls during polling | — | — | 15.7 | 65.63 |
| Static simple distance | 0.20 | 35.72 | 15.0 | 70.42 |
| Changing simple distance | 0.94 | 35.72 | 15.0 | 69.53 |
| Changing distance and detail row | 2.25 | 35.82 | 13.0 | 102.66 |

For replay, use `DisplaySimple`, battery 82%, temperature unavailable and no held minimum. Start at 110 cm. For changing workloads use 110 + (i mod 50) cm for slots i = 1…50. The final phase adds `DisplayDistanceDetail` with that left value, 18 + (i mod 3) and 80 + i on the right. This is the legacy equivalent for comparing the proposed Nerd layout.

Render time is elapsed `showValues()` time minus the final `updateDisplay()` call. The stable battery percentage avoids an extra transfer after warm-up. Every measured draw sent 1,024 framebuffer bytes in 64 transactions totaling 1,120 bytes passed to `i2c_master_transmit()` including commands and control bytes, excluding bus addressing. No transfers failed or were skipped. Even a static image occupied about 179 ms/s in synchronous transfers.

These short runs establish transfer cost. Trigger counts and maxima are sensitive to sensor timing and phase alignment. Repeat with the full application and longer runs before drawing throughput conclusions. RAM impact, disconnect recovery, shared Wire and Pro 2.1 were not measured here.

### First incremental implementation · native verification

Run `bash tests/display/run.sh` after installing the PlatformIO `obs` dependencies. The host test uses U8g2's SSD1306 driver and the firmware fonts. It counts bytes and transactions at the byte callback, including command and control bytes.

| Update in the simple layout with detail row | Bytes | Transactions |
| --- | ---: | ---: |
| Full resend | 1,120 | 64 |
| No visible change | 0 | 0 |
| Main distance only | 450 | 30 |
| Main distance and detail row | 843 | 51 |
| Battery from 83% to 82% | 31 | 3 |

The measurement view uses a value snapshot. Startup, GPS and server text still use the legacy grid behind the same transfer boundary. Keep the hardware checks above open until those paths and recovery have been exercised on devices.

### Classic incremental measurements (2026-12-26)

The final instrumented build repeated the four 10 s phases above on the same Classic. Transfer time covers the complete dirty-tile transfer. The remaining update time includes snapshot construction and rendering. Values are means per scheduled slot except for trigger rate and maximum gap.

| Workload | Other update time (ms) | Transfer (ms) | Bytes | Transactions | Primary triggers/s | Max primary gap (ms) |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| No display calls during polling | — | — | 0 | 0 | 15.7 | 65.83 |
| Static simple distance | 0.003 | 0 | 0 | 0 | 15.7 | 65.72 |
| Changing simple distance | 0.82 | 14.12 | 450 | 30 | 15.1 | 70.15 |
| Changing distance and detail row | 1.67 | 25.80 | 843 | 51 | 15.1 | 70.18 |

All 50 static slots skipped transmission. The 100 changing slots each transferred data. No transport errors occurred during polling. Across these equally weighted display workloads, volume fell from 168,000 to 64,650 bytes (61.5%). The simple distance maximum gap rose by 0.62 ms while the detail row maximum fell by 32.48 ms. These are short bench observations with the same exclusions as the baseline.

After polling, the test injected three immediate timeout results at the dedicated transmit call. Each failure stopped further bus attempts. Retries followed after 1, 2 and 4 s. The first run exposed three 100 ms U8g2 reset waits on the unconnected reset pin. Skipping those GPIO waits during recovery reduced the final reinitialization and full resend from about 338 ms to 38 ms, measured from the retry deadline. The controller initialized once and the error cleared without new data. Physical disconnection and actual timeout duration remain untested.

PlatformIO reported 74,264 bytes of static RAM (+176) and 2,213,465 bytes of flash (−1,892) for the uninstrumented `obs` build compared with a rebuild of `f53a44e`. Runtime heap use was not measured.

### Handover verification

The Classic passed the USB and authenticated HTTPS portions of [obs_smoke.py](tools/obs_smoke.py), including the route checks. The manual full resend took 34,095 µs with zero reported failures. Four settings previews (flags 15, 16, 268 and 528) matched the native frames byte for byte. Chromium also reproduced all 8,192 pixels for each of those fixtures. The regular build with diagnostics used 74,416 bytes of static RAM and 2,216,513 bytes of flash.

The existing CI jobs run the native display tests, Python smoke-tool tests and web tests. Local checks passed for all 128 layout combinations, 54 Python tests, web lint and 24 focused Playwright cases across Chromium and Firefox. WebKit could not launch locally because runtime libraries were missing. The hardware checks run separately from CI.

From the repository root, with the [web](web/developers.md) and [smoke-test dependencies](tools/obs_smoke.md#install-dependencies) installed:

```sh
pio run -e obs
bash tests/display/run.sh .pio/display-frames
python3 tests/test_obs_smoke.py
python3 web/dev/server.py --display-frames .pio/display-frames
```

Open [local display settings](https://127.0.0.1:8080/#display). Regenerate the fixtures after renderer changes. The device smoke command below resets the connected Classic and also checks normal boot. Use a bench unit with saved Wi-Fi and close other serial monitors first.

```sh
python3 tools/obs_smoke.py /dev/ttyUSB0 --expect 'OBS Classic' --no-csv --no-ble --https-burst 0 --https-routes
```

## 8. Original handover checklist (historical)

1. Extend the snapshot and preview fixtures together when adding held and confirmed distances. Test marker-only changes, a second immediate confirmation, and live readings changing under a held minimum. Decide how existing flag combinations map to the new layouts before changing saved settings.
2. Split the detail row into independent fields when redesigning it. It currently redraws as one area. Measure the effect on Classic before adding scheduling or bus complexity.
3. Migrate remaining grid text and scrolling in startup, GPS, server, upload and shutdown flows. Keep the existing grid until the last caller moves. Test restoring unchanged content after temporary overlays.
4. Test physical OLED disconnect and brief power loss. A controller may ACK a resend before the three-failure threshold yet still need initialization. Check the visible panel and sensor gaps during recovery. Repeat throughput measurements during a real ride with GPS, BLE and SD active.
5. Keep Classic as the performance reference. Check Pro 2.1 SPI and shutdown compatibility separately. Shared Wire/BMP280 is lower priority. Neither variant was hardware-tested during this handover.

## References

- [Display implementation](https://github.com/openbikesensor/OpenBikeSensorFirmware/blob/main/src/displays.cpp) and [header](https://github.com/openbikesensor/OpenBikeSensorFirmware/blob/main/src/displays.h)
- [Measurement loop](https://github.com/openbikesensor/OpenBikeSensorFirmware/blob/main/src/OpenBikeSensorFirmware.cpp) and [build configuration](https://github.com/openbikesensor/OpenBikeSensorFirmware/blob/main/platformio.ini)
- [U8g2 reference](https://github.com/olikraus/u8g2/wiki/u8g2reference#updatedisplayarea)
- Related discussions on [confirmation feedback #272](https://github.com/openbikesensor/OpenBikeSensorFirmware/issues/272), [privacy #137](https://github.com/openbikesensor/OpenBikeSensorFirmware/issues/137), [statistics #110](https://github.com/openbikesensor/OpenBikeSensorFirmware/issues/110) and [firmware update feedback #297](https://github.com/openbikesensor/OpenBikeSensorFirmware/issues/297).
