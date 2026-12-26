# Developing the OpenBikeSensor web interface

The Classic and Pro serve the same single-page application. The ESP32 owns device state, authentication, SD access and firmware installation. The browser handles rendering, track analysis, maps and TAR downloads. The core interface works offline. See the [phone guide](../docs/software/firmware/classic/README.md) for the user-facing flows.

## Run locally

Run the commands below from `web/`. The preview needs Python 3.14 for `ThreadingHTTPSServer` and an `openssl` executable to create a temporary certificate.

```sh
python3 dev/server.py --scenario guide --strict --delay 100
```

Open [the local preview](https://127.0.0.1:8080/) and check that the address is loopback before accepting the temporary certificate. Reload after editing the HTML, CSS, JS or translations. Restart the server to reset fixture data or change scenarios. Opening `index.html` directly skips the packaging step.

- `guide` includes the synthetic Stuttgart ride, a header-only file and an uploaded ride. Try `large` for pagination, `fresh` for initial setup or `no-sd`, `no-fix` and `interrupted` for failure paths. Run `python3 dev/server.py --help` for the full list.
- `--strict` returns HTTP 429 for overlapping simulated requests. `--delay` adds latency in milliseconds to make timing problems easier to reproduce.
- The server uses in-memory fixtures. The browser can still contact GitHub for release checks and external map services after consent. Use synthetic data. The preview does not exercise the ESP’s TLS stack, flash writes or SD performance.

## Preview the firmware layout locally

With the PlatformIO `obs` dependencies installed, run from the repository root:

```sh
bash tests/display/run.sh .pio/display-frames
python3 web/dev/server.py --display-frames .pio/display-frames
```

Open [Display settings](https://127.0.0.1:8080/#display) and switch modes and live fields without saving. Rerun the first command after changing fonts or rendering code, then reload. The native test compares each preview with a full firmware render before exporting the 128 legacy masks and 1,000 Nerd field encodings (including defaults) with and without the status bar. Without the directory the fixture server uses a simple test pattern. The local self-test always uses a synthetic live image.

On the device, `GET /api/v1/display/preview?bits=528` renders sample measurements off-screen with the same code as the riding view. Append `&stand=1` for the stationary summary. The toggle is local to the preview and never changes the saved ride mode. `GET /api/v1/selftest/frame` reads the current logical image only while its preview is open. The browser decodes both as 1,024 bytes with pixel (x, y) in bit `y % 8` of byte `128 * floor(y / 8) + x`. Live images can contain private information. Keep them out of logs and support reports.

The collapsible display key in [settings.js](js/settings.js) uses the 16 × 16 XBM bitmaps in [OBS-Icons.h](../src/fonts/OBS-Icons.h). The UI packager replaces tokens such as `@icons:record recordOff@` with the named bitmaps in order. Update the matching English and German descriptions when a symbol changes meaning. The [guide capture](#test-and-update-screenshots) also exports the expanded key.

## Find the code

| File | Responsibility |
| --- | --- |
| [index.html](index.html), [css/base.css](css/base.css), [assets/](assets/) | Page shell, mobile navigation, responsive layout, logos and favicon |
| [js/components.js](js/components.js), [locales/](locales/) | DOM helpers, notices, browser preferences and English/German text |
| [js/app.js](js/app.js) | Hash routing, menus, navigation history, language switch and page lifetime |
| [js/api.js](js/api.js) | Device request queue, timeouts, uploads, portal results and analyzer frames |
| [js/files.js](js/files.js) | Tracks, SD browser, directory cache, length estimates, bulk actions and archives |
| [js/settings.js](js/settings.js) | Settings forms, bike presets, privacy zones, map consent, backup and reset |
| [js/diagnostics.js](js/diagnostics.js) | Live sensors, self-test, support report, GPS recovery and capture |
| [js/update.js](js/update.js) | Release discovery, hardware compatibility, installation and verification |
| [Track analyzer](../tools/obs-track-analyzer.html), [GPS analyzer](../tools/ublox-analyzer.html) | Standalone HTML tools also loaded on demand in an iframe |
| [configServer.cpp](../src/configServer.cpp), [configApi.inc](../src/configApi.inc) | Firmware route registration, authentication, legacy pages and API handlers |

## How a page loads

1. The device serves the same PIN-protected shell at `/` and `/ui/`. Hashes such as `#bike` and `#tracks/%2Fuploaded` stay in the browser. The previous interface remains at `/legacy/`.
2. `navigate()` in `app.js` checks unsaved edits, aborts the previous page, updates navigation and dispatches the new view. After an `await`, check the page’s `signal.aborted` before updating the DOM. Cancel timers and listeners when the page closes.
3. `api("status")` loads shared device information. Individual views fetch only what they need. For example, `device?details=1` loads the technical inventory when opened. Keep identifiers and connection details out of the copyable support report.
4. Opening a ride reads the CSV via `/sd` and loads the track analyzer. Keep progress visible until parsing finishes. Below 900 px, track analysis then expands automatically. Exiting the expanded view preserves the selected event and makes file actions accessible. GPS starts inline.

## Work within one HTTPS connection

The ESP accepts **one HTTPS connection**, reuses it for up to **four requests** and closes it after **300 ms idle**. A second request in parallel can delay the first or cause a timeout.

- Use `api("settings")` for a GET and `api("settings/bike", fields)` for a form-encoded POST. Responses are usually JSON. Use `request()` for file reads and `upload()` for multipart uploads. They share the queue in `api.js`, which holds the connection until the response body has been consumed.
- Use `live(signal, read)` for periodic data. It waits for the previous read, skips hidden or busy pages and clears only its own recovered error. Prefer combined snapshots over multiple polling loops.
- Never repeat a write automatically. Portal jobs and firmware downloads may take the server offline to free TLS memory. Poll the job result or installed version after reconnecting. If the result is unknown, let the user verify it before retrying.
- SD listings arrive in pages of 64. Show the first page early and enable bulk operations only after the listing is complete. Refresh invalidates cached data. Background length estimation reads visible files up to 128 KiB one at a time.
- Keep optional internet access separate. The browser looks up releases, the ESP downloads the selected image, and local file installation remains available offline. Map tiles and road queries have separate permissions. Never send device credentials to external hosts.

## Power controls

The header and Backup page share `openPower()`. The authenticated `POST /api/v1/power` accepts one form field, `mode=server`, `mode=road` or `mode=off`. Both the UI and firmware restrict shutdown to Pro v2.1. A 202 acknowledges the request. The main loop acts after the response, using the physical shutdown routine or an ESP restart. The server request lives in RTC memory for one software restart only. Road mode follows normal startup, including physical button overrides. Keep the existing reboot endpoint for older clients.

## Change a setting

Follow an existing section such as **Bike** through the stack.

1. Add matching keys to [en.json](locales/en.json) and [de.json](locales/de.json). Use `t()` and the shared field helpers. Set `required` according to the save rules. A blank saved credential can mean “keep the current value”.
2. Build the form in `settings.js`. For a new section, add it to `sections`, the route dispatch and menu icons. Reuse `settingsForm()` for save, cancel and unsaved edits. Insert device text through DOM text nodes.
3. Update the settings response and validation in `configApi.inc` and register any new route in `configServer.cpp`. Validate on the device even if the form already checks input. Keep secret values out of the settings response.
4. Mirror the contract in [dev/server.py](dev/server.py). Add a focused [Playwright test](tests/ui.spec.js) for success, failure and navigation. Make its data independent of earlier tests. Check a narrow German layout as well as a desktop view.

## Build and caching

The UI uses plain JavaScript and CSS with no runtime framework or CDN. Node is only needed for development checks and screenshots. [PlatformIO](../tools/platformio_web.py) runs the same [Python packager](../tools/generate_http_assets.py) as the preview. From `web/`, use these commands to check the size and build firmware.

```sh
python3 ../tools/generate_http_assets.py
pio run --project-dir .. -e obs
```

The packager injects CSS and base64 artwork into the shell, adds both translation dictionaries and analyzer URLs, and concatenates the scripts in a fixed order. They share one strict-mode scope. If adding a script, register it in the packager’s `scripts` list before the entry point. Per-file IDE inspections can miss shared declarations such as `lang` and `dirty`.

The generated `httpAssets.inc` is compiled into firmware flash by [httpAssets.cpp](../src/utils/httpAssets.cpp). The four gzip payloads together must fit **700 KiB**. The shell revalidates with an ETag. JavaScript and the two analyzer pages use fingerprinted URLs with private immutable caching. Edit source files and regenerate. Keep generated includes out of Git.

## Test and update screenshots

CI uses Node 24 and Python 3.14 for the browser checks. Run these commands from `web/`.

```sh
npm ci
npm run lint
npx playwright install --with-deps chromium firefox webkit
npm test
OBS_UI_ROOT=0 npm test
```

[check.mjs](tests/check.mjs) checks the combined browser scripts, HTML, CSS and inline analyzer code. Playwright starts its own strict fixture server on port 8183. The second test command exercises the compatibility path. To isolate one flow, try `npm test -- -g "track transfer"`.

For the English guide, run the following in two terminals from `web/`. The capture blocks external requests and uses a 375 × 812 viewport except for the taller display form and expanded icon key. Generate the native frames as described [above](#preview-the-firmware-layout-locally) first. Pass an existing output directory to review images first. Omitting it replaces the guide screenshots, including hardware readings with fixture values.

```sh
# Terminal 1
python3 dev/server.py --scenario guide --port 8184 --strict --display-frames ../.pio/display-frames

# Terminal 2
mkdir -p ../.pio/guide-preview
node dev/guide.cjs ../.pio/guide-preview
```

For device checks, follow the [bench test guide](../tools/obs_smoke.md). The [UI smoke test](../tools/obs_ui_smoke.py) resets the board into server mode, compares embedded assets with the checkout and measures heap across sequential requests. The [update test](../tools/obs_ui_update.py) writes firmware. Verify the board, make a private backup and keep power connected. Use a disposable track for portal tests and plan how to delete the remote copy.
