# OpenBikeSensor Classic on your phone

Use the Classic’s built-in web interface to set up your bike, inspect a close pass or download a ride. You can do all three without internet access.

[Connect](#connect-to-the-classic) · [First setup](#set-up-your-bike) · [Privacy](#protect-locations) · [Tracks](#manage-tracks) · [Analyze a pass](#inspect-a-close-pass) · [Upload](#share-a-ride) · [Update](#update-the-classic) · [Troubleshooting](#check-the-hardware)

These English screenshots show the v0.24 development interface at 375 × 812 pixels. The [example ride](#try-the-example), GPS fix and bike setup use sample data. The self-test and memory readings come from a Classic on the test bench. The example portal, network and certificate are placeholders.

## Connect to the Classic

1. Hold the handlebar button while switching on the Classic. Release it when **Start Server** appears. A newly configured device may enter server mode automatically.
2. Read the OLED. Join the Wi-Fi network named next to the wireless symbol. If you see **AP pass**, join the Classic’s own network with that password. Long names wrap onto a second line. Stay connected even if your phone reports no internet.
3. Enter `https://` followed by the displayed IP address in your browser. Use one tab. The Classic handles one HTTPS connection at a time.
4. If the browser warns about the certificate, briefly press the device button to display the SHA-256 fingerprint. Compare all four lines with the certificate details in your browser before trusting it. If they differ, stop. Press again to return to the network details.
5. Sign in as **obs** with the PIN shown on the OLED when the browser asks. The PIN is separate from the Wi-Fi password.

**Tracks** opens first. Use the bottom bar to switch sections. Tap the arrow beside a page title to go up one level. The language button shows the language you can switch **to**. Tap **EN** if the interface opens in German.

<img src="settings.png" width="275" alt="Settings menu with Portal, Wi-Fi, Bike, Maps and Privacy zones">
<img src="more.png" width="275" alt="More menu with Device details, Self-test, SD card, GPS and GPS serial">

### Choose the next start mode

Save any edits, then tap the power icon beside the language button. Choose a mode and confirm, or tap **Cancel** to keep working.

- **Restart in road mode** disconnects the web interface and prepares the Classic to record your ride. You can also switch it off and back on without holding the handlebar button.
- **Restart in server mode** brings the web interface back for this restart only. Reconnect to Wi-Fi and refresh the page. If the address changed, use the IP shown on the OLED.

<img src="power.png" width="275" alt="Power options for restarting the Classic in server or road mode">

## Set up your bike

A red dot marks a required field that is still empty. Tap **Save** within the form you edited. On pages with several forms, save or cancel your changes before editing another entry.

### Wi-Fi and offsets

<img src="wifi.png" width="275" alt="Add a network with Scan for networks and an empty required network name">
<img src="bike.png" width="275" alt="Live left and right readings above example offsets of 32 and 30 centimetres">

- **Settings → Wi-Fi** — Tap **Scan for networks** or type the network name. Enter the password and save. If disconnected, check the OLED for a new address. Leave **Trusted network** off to keep access encrypted. Enabling it permits plain HTTP.
- **Settings → Bike** — Measure from each sensor face to the end of the handlebar on the same side. Enter both distances in centimetres. The live readings above the drawing are **before** correction. A left echo at 114 cm minus a 32 cm offset gives 82 cm of clearance.
- Move a flat object towards each sensor. If the opposite side responds, check the wiring and **Swap sensors**. Use **Save offsets as preset** if you move the Classic between bikes. The confirmation window controls how far back a button press can confirm a measurement.

### Display and Bluetooth

<img src="display.png" width="275" alt="Nerd mode preview with hDOP, measurement rate and horizontal accuracy">
<img src="bluetooth.png" width="275" alt="Bluetooth setting with an explanation of the exposed services">

**Settings → Display** previews the selected layout with sample readings. **Minimal** uses the full height for distance. **Standard** adds a status bar. **Nerd** also shows three live values. Choose each field separately, including raw sensor distances, measurement rate, speed, satellite count, voltage, confirmations and two GPS readings. **hDOP** shows satellite geometry (for example `D0.95`). **hAcc** shows the receiver’s estimated horizontal accuracy in metres (for example `2.4m`). Both fields show dashes without a fresh fix.

In Standard and Nerd, you can hide the status bar after 10 seconds without issues. The distance grows to fill the extra space. The three Nerd fields keep their positions. The preview shows the settled layout. A change between good and excellent GPS reception keeps the bar hidden. A weaker signal, a BLE connection change or a new battery level brings it back. The bar stays visible during GPS loss, privacy zones, recording problems, warnings and stops.

**MIN** marks the distance you can confirm. Press the button to record a pass. A check mark shows the result for one second. You can confirm another pass immediately. Dashes mean there is no distance reading.

| Standard without status | Nerd without status | Stationary |
| --- | --- | --- |
| ![Full-height distance](display-standard.png) | ![Larger distance above the live row](display-nerd.png) | ![Elapsed time, confirmations and charge](display-stand.png) |

Select **Preview stationary display** to see a sample stop without changing the saved ride mode. After 30 seconds at rest with a valid GPS speed, the display shows elapsed time, confirmations and battery level. It returns to the ride view when you move or press the button. Optional OLED settings reduce brightness between local sunset and sunrise (19:00–06:00 UTC until the first GPS fix, provided the clock is set) or while stopped and shift the readout by one pixel every minute. Check orientation and legibility on the actual OLED.

Enable **Settings → Bluetooth** and restart in recording mode before looking for the sensor on another device. Bluetooth is off in server mode to free memory. A sports device showing the heart rate service is displaying the minimum left distance in centimetres. See [Bluetooth services](../bluetooth_services.md).

**Settings → Bluetooth** also pairs a **wireless button** that confirms a pass like the wired button. Choose the type, tap **Pair button**, put the button into pairing mode and hold it close to the OpenBikeSensor. The OpenBikeSensor restarts, and its Wi-Fi is off for up to a minute. Then reconnect and refresh the page to see the result. Supported are camera shutter buttons that use Bluetooth Low Energy, and buttons that implement the [OBS Remote service](../bluetooth_services.md#obs-remote-service). Shutter buttons that only use Bluetooth Classic do not work. To pair another button, remove the first one. The paired button connects in recording mode even if the Bluetooth setting is off. While the OpenBikeSensor waits for GPS, a short press skips waiting and holding the button for two seconds restarts it in server mode. While recording, every press confirms a pass, no matter how long it is.

If you only use a wireless button, clear **Wired button connected** below **Settings → Bluetooth**. The recording then only starts once the wireless button is connected, or once you ride faster than 10 km/h for five seconds. Both need a GPS fix. A short press of either button starts the recording right away. If no wired button is connected and no wireless button is paired, the OpenBikeSensor always starts in server mode, so that you can pair one or select the wired button again.

#### Display icons

Open **Settings → Display → Display icons** below the preview. The key works offline. When several icons appear together, read their meanings from left to right.

<img src="display-icons.png" width="488" alt="Display icon key for GPS, SD card, recording, privacy, Bluetooth, warnings, battery, distance, confirmation and Wi-Fi">

- **GPS.** The satellite means the receiver is waiting for its first fix. A cross means the fix was lost. An exclamation mark beside the bars means no receiver data. Two to four bars indicate increasing horizontal accuracy. Two bars also cover unknown accuracy. Choose **Satellites** in Nerd mode for the actual satellite count.
- **Recording and privacy.** The filled circle means recording is active. A slash means it is off. The padlock means you are inside a privacy zone. Your [privacy settings](#protect-locations) determine whether recording continues there.
- **Warnings.** A crossed-out SD card means storage is unavailable. An exclamation mark on the card means a write failed. The battery warning appears at 5% or less. If you see the warning triangle, also check GPS and Bluetooth startup.
- **Connections.** Dots on either side of the Bluetooth symbol indicate a connected device. On the network screen, **AP** means the OBS is providing its own Wi-Fi hotspot.

## Protect locations

<img src="privacy.png" width="275" alt="Adding a 500 metre privacy zone centred on the example GPS position">
<img src="maps.png" width="275" alt="Map tile permission, automatic loading and separate road data permission">

1. Under **Settings → Privacy zones**, choose what happens inside a zone and save that form. **Do not record** skips recording there. **Omit position** keeps measurements without coordinates. **Record even in privacy zones** retains positions.
2. Under **Add zone**, enter coordinates, tap **Use OBS position** with a GPS fix, or tap **Choose on map**. Set a radius in metres and save this zone separately. The example uses the association’s address in Stuttgart.
3. Leave **Override privacy on button press** off if confirmed events should remain subject to the zone rules. These settings apply to future recordings. Review older files separately.

**Settings → Maps** controls this browser’s permissions. Loading map tiles reveals your IP address and the displayed area to the tile provider. **Forget map permission** restores the prompt. **Fetch roads** separately sends the route outside privacy zones to Overpass when requested. You can inspect distances and echoes offline with both permissions off.

## Manage tracks

<img src="tracks.png" width="275" alt="Two new tracks, one uploaded track and an empty trash folder">
<img src="sd.png" width="275" alt="SD card browser with uploaded and trash folders and individual files">

The badge on **Tracks** counts new files. **Refresh** reloads the directory. With **Estimate track lengths** enabled, the browser reads visible tracks up to 128 KiB in the background. **Length pending** means a file is waiting its turn. **Estimating…** marks the file being read. Open larger files with **Analyze** to calculate their distance.

| Goal | What to tap |
| --- | --- |
| Keep a local copy | Select a track and tap **Download**. Multiple files download together as a TAR archive. |
| Select everything | Tap **Select all** in the current folder. Tap **Deselect all** to clear the selection. |
| Remove empty recordings | Tap **Select empty tracks**, review the selected files, then **Move to trash**. Only complete headers with no data rows qualify. **No GPS segment** can still mean there are measurements. |
| Recover a file | Open **Trash** or **Uploaded**, select the file and tap **Restore to root**. It returns to **New**. |
| Free SD space | Back up the files first. Select them in **Trash** and choose **Delete permanently**. This affects the card only. |

Use **More → SD card** for other files and subfolders. **Show hidden files** reveals names beginning with a dot. Keep GPS assistance files unless you intend to troubleshoot the receiver. They can contain the last position and time.

## Inspect a close pass

<img src="analysis.png" width="275" alt="Overview of 30 minutes, 7.41 km and four confirmed events">
<img src="events.png" width="275" alt="Expanded analyzer listing the four confirmed passing events">

1. Tap **Analyze** beside a ride. Wait for the browser to read and parse the CSV. **Overview** summarizes the selected interval. In the example the median clearance is 139.5 cm.
2. On a phone the analyzer opens in the expanded view. Tap **Events**. **Stored cm** is the clearance saved by the Classic. **Calculated cm** uses the sensor distance minus the left offset in the file. Select the first pass, five minutes into the example.
3. Read the clearance at the top of the detail map. Use the arrows to compare adjacent events or return to the event list.

<img src="event.png" width="300" alt="First event with direction, left and right echoes, and 82 cm of left clearance">

The pink line is the recorded path. The short bar represents the handlebar. Blue and orange marks show the left and right echoes around the event. The direction comes from GPS movement. It can be unreliable at low speed. The map uses the virtual handlebar offsets. In the example, **Sensor distance** is 114 cm on the left. Subtracting the 32 cm offset gives **82 cm** of **Handlebar clearance**.

Tap **Exit expanded view** and open **File actions** to download, upload or move the ride to the trash.

## Share a ride

<img src="portal.png" width="275" alt="Portal URL and API key fields with Check connection and Find a portal">

1. Connect the Classic to a Wi-Fi network that can reach your portal. Internet access on your phone alone is insufficient for uploading.
2. Open **Settings → Portal**. Use **Find a portal** if needed. Enter the portal’s HTTPS base URL and your account’s API key. Replace the example address shown here. Tap **Save**.
3. Tap **Check connection**. A version number confirms that the portal responds. It does **not** verify the API key. If an upload is rejected, check the key and account permissions.
4. In **Tracks → New**, select one ride and tap **Upload**. Use **Open portal** if offered to check the result. Successfully transferred files normally move to **Uploaded**.
5. Use **Upload all tracks** for the whole New folder. For a deliberate repeat, select the file in **Uploaded** and choose **Upload again**.

If the connection drops or moving the local file fails, check the portal before retrying. Deleting a file on the Classic does not delete the portal copy.

## Back up and secure the Classic

<img src="backup.png" width="275" alt="Backup and reset with Download, restore from JSON and restart">
<img src="security.png" width="275" alt="New PIN field and a synthetic four-line certificate fingerprint">

- **Settings → Backup & reset → Download** saves configuration as JSON. It contains Wi-Fi passwords and API credentials. Keep it private. Download tracks separately.
- To restore, choose the saved JSON, tap **Restore configuration from JSON**, then restart to apply all settings. **Restart OpenBikeSensor** is also available here.
- Review every selected reset option before confirming. Formatting flash removes configuration and certificates. Deleting the SD content removes tracks **including trash**.
- Under **Settings → Security**, save a new PIN of 3–8 digits or download the certificate. After certificate renewal, remove the old trust entry and compare the new fingerprint with the OLED. Never use the example fingerprint above for verification.

## Update the Classic

<img src="update.png" width="275" alt="Offline Update page with the firmware file picker expanded">

Back up your settings, insert an SD card with free space and keep power connected until installation finishes. **Firmware** runs the Classic. The **Flash App** installs staged firmware. If the Flash App is missing, install it first.

- **Online** — Open **Update**, tap **Refresh**, select a release and tap **Install**. Your browser reads the release list. The Classic downloads the binary, so both need internet access. Enable **Include pre-releases** only if you intend to test one.
- **Offline** — While online, download [firmware.bin](https://github.com/openbikesensor/OpenBikeSensorFirmware/releases) or [flash.bin](https://github.com/openbikesensor/OpenBikeSensorFlash/releases) from the appropriate release to your phone. Reconnect to the Classic. Expand **Install from file** under the matching component, choose the file and tap **Install**.
- **During installation** — The web interface goes offline. Follow progress on the Classic’s OLED. Reconnect in server mode and wait for version verification. If the outcome is unknown, check **Currently installed** before starting another installation.

The red dot on **Update** signals an available update. **2** means both components have updates. **β** means only pre-releases were found. The daily check can be disabled at the bottom of the page.

## Check the hardware

<img src="selftest.png" width="275" alt="Classic self-test with sensor readings, button, GPS, SD, battery and OLED status">
<img src="device.png" width="275" alt="Device details with Copy device details, firmware version and memory statistics">

Open **More → Self-test** after assembly or if a reading looks wrong.

1. Move a flat object towards each sensor separately. The reading on the corresponding side should decrease.
2. Briefly press and release the button. Look for **Release detected**.
3. Check that the SD root is readable and that GPS messages arrive. GPS messages can arrive before a position fix.
4. Scroll to **Display**. The Classic checks whether the OLED responded at startup. Inspect the text yourself and review the I²C error code. If necessary, switch off before checking wiring and power.
5. Tick the manual checks as you complete them. For support, open **More → Device details**. Review **Diagnostic report** before using **Copy device details** or downloading it. Avoid sharing raw backups or GPS logs.

### SD card speed

The self-test shows the SPI clock. The Classic tries 20 MHz first, then 10 MHz and 4 MHz if mounting fails. If a lower speed appears, check the wiring and card contacts.

Live checks are read-only. Tap **Test write speed** to create, verify and delete a 10 KiB file. The timing includes creating and closing the file and excludes verification and deletion. The result measures one short write, so it can vary between runs.

### GPS and GPS serial

<img src="gps.png" width="275" alt="GPS fix at the association’s example position in Stuttgart">
<img src="serial.png" width="275" alt="GPS serial with live analyzer, recording duration and file or USB analyzer">

- **More → GPS** shows receiver activity, satellites and the current position. Try an open sky view first. Expand **Recent GPS messages** or tap **Request statistics** for additional receiver information.
- **Receive buffer overflows** counts occasions when the device lost incoming GPS data because the UART buffer filled up. The count starts at zero when the OpenBikeSensor boots. If it keeps rising, include the **Device details** report when asking for help.
- **Restart GPS** keeps saved navigation data. **Cold start** discards it and may lengthen the wait for a fix. **Factory reset GPS** erases receiver settings and requires switching the Classic off and on. Avoid repeated resets while waiting for reception.
- **More → GPS serial** lets you inspect messages with **Live analyzer** or collect them with **Record data**. Keep the page visible. Tap **Stop** before switching apps if you want to download the result. Only the latest 16 MiB are retained. The full analyzer also supports files and USB in compatible browsers.

### Finding help

<img src="about.png" width="275" alt="About page with the project website, documentation, forum and licenses">

**More → About** links to the project, forum and licenses. **More → Original interface** opens the earlier web interface if you need it.

## Try the example

Download the [simulated ride CSV](obs-to-hlrs.obsdata.csv) and the [standalone track analyzer](../../../../tools/obs-track-analyzer.html) using GitHub’s **Download raw file** button. Open the saved HTML in a browser and tap **Open CSV** to load the sample. No device or portal account is required. **Please keep synthetic recordings off public portals.**

The route starts at OpenBikeSensor e. V., Liststraße 43, 70180 Stuttgart, and ends at [HLRS, Nobelstraße 19, 70569 Stuttgart](https://www.uni-stuttgart.de/universitaet/unser-campus/barriere-informationen/Hoechstleistungsrechenzentrum/). The file samples the route every two seconds over 30 minutes. Times, altitude, speed, echoes and four confirmed events are simulated. The example GPS fix is at the association’s address. The privacy zone illustrates a separate setup step after the example ride.

Route geometry from [OSRM bicycle routing](https://routing.openstreetmap.de/) and address coordinates from [Nominatim](https://nominatim.openstreetmap.org/). Map data © [OpenStreetMap contributors](https://www.openstreetmap.org/copyright), [ODbL 1.0](https://opendatacommons.org/licenses/odbl/1-0/). [OpenBikeSensor logo](https://github.com/openbikesensor/OpenBikeSensor-Logo) by Lukas Betzler, [CC BY-SA 4.0](https://creativecommons.org/licenses/by-sa/4.0/).
