# Intermittent HTTPS handshake failures on OBS Classic and Pro

**Bench recommendation.** Use a single active host interface on the OBS
subnet. The [controlled comparison](#controlled-ethernet-only-comparison-and-restoration)
reproduced the failures after reconnecting host Wi-Fi. The exact packet
loss mechanism remains open.

## Initial observations

Bench notes from 22 December 2026 on `feature/espressif-upgrade`, through
`c454765`. The open question is why the first HTTPS connection sometimes
stalls or closes after the OBS has joined Wi-Fi and reported HTTPS ready.
The same device can subsequently complete ten authenticated requests and a
track download. We have no controlled comparison with Espressif32 7.1.3 yet.

## Setup

- Both boards ran OBS `v0.24-dev` built with PlatformIO Espressif32 9.0.0,
  Arduino-ESP32 4.0.0 and ESP-IDF 6.1.1. Both had the local WLAN configured.
- The Classic was on `/dev/ttyUSB0` and the Pro v2.1 on `/dev/ttyUSB1`.
  Their observed DHCP addresses were `192.168.188.108` and `192.168.188.135`.
  Use the current address from the boot log.
- The Linux host had Ethernet (`enp6s0`) and Wi-Fi (`wlp0s20f3`) on the
  same subnet. The default route to the Classic used Ethernet. We also
  observed an Ethernet connection to the Pro.

## What failed

Both boards sometimes logged `Native HTTPS ready on port 443` but the client
timed out or raised `[SSL: UNEXPECTED_EOF_WHILE_READING]` during the TLS
handshake. This happened before the expected HTTP 401 challenge on
`GET /about`, including after rebooting into server mode to retrieve a CSV.
We saw no certificate fingerprint mismatch. A 401 on this first request is
the expected success condition.

On the Pro, one serial trace showed `mbedtls_ssl_handshake returned -0x7280`
and `esp_tls_create_server_session failed`. Other failed sessions logged
`ESP_OK (0)` and TLS code 0 alongside an HTTP accept failure. Some log lines
were interleaved. The Pro continued processing GPS messages during a stall.
These observations have not established which peer closed first or why.

An earlier secondary failure, `No Wi-Fi MAC from About`, occurred because
the BLE scan depended on a successful HTTPS request. The USB Improv fallback
now identifies the target independently. We verified BLE on the Pro even
when all three HTTPS startup attempts failed.

## What we tried

| Test | Result |
|---|---|
| Increase the Python client timeout from 10 to 30 seconds and delay the first request | Some runs passed. EOFs still occurred, including after waiting four seconds. |
| Compare Python/urllib3 with curl, bypassing proxies | Both clients reproduced stalls. One plain HTTP request to the Pro also timed out after five seconds. |
| Limit TLS to 1.2, including a curl test with a single ECDSA cipher and P-256 | Stalls persisted. Three consecutive pinned Pro probes using TLS 1.2, default negotiation, then TLS 1.2 ended in EOF after 17.5–20.8 seconds. |
| Retry the challenge on the same server boot | Two further connections could fail after the first EOF. |
| Reboot into server mode before retrying | Sometimes recovered. All three attempts also failed in one Pro run. The script reports retries and fails if exhausted. |
| Inspect the Pro connection with `ss -tino` | On Ethernet, TCP was established but 1,551 bytes remained queued. After about three seconds the host reported 4,423 retransmitted bytes and only one byte acknowledged. That curl request eventually returned 401 with TLS complete at 7.49 s. |
| Bind the client to Wi-Fi | A curl probe returned 401 with TLS complete at 1.70 s. A full Pro run passed, including BLE and a 17-row CSV. These were individual observations, not a controlled comparison. |

The final runs using the OS-selected route passed on **both boards without
TLS retries**. Each completed ten authenticated About requests and a second
server boot for CSV download. The Classic returned 29 rows spanning 28 s,
the Pro 17 rows spanning 16 s. No firmware Wi-Fi or TLS tuning was applied.

## Firmware constraints and open hypotheses

- [HTTPS server configuration](src/configServer.cpp#L2625) allows one active
  secure socket, with LRU purging disabled. A second pair of 16 KiB TLS
  buffers could exhaust internal RAM. [HTTPS responses](src/configServer.cpp#L2419)
  request connection close. A browser opening a competing connection could
  delay the test. We did not record browser activity during failures or
  reproduce this under controlled conditions.
- TCP retransmissions show delayed or missing acknowledgements at the host.
  They do not locate the problem in the OBS radio, access point, LAN path,
  host routing or device scheduling. The dual-interface setup is worth
  isolating before changing the firmware.
- One Classic run showed free internal heap falling from 49,340 to 45,092
  bytes between two requests. That single comparison triggered the former
  4 KiB failure threshold. The [smoke test](tools/obs_smoke.py) now compares
  medians of requests 2–4 and 8–10 and warns on a drop over 4 KiB. Final
  median drops were 536 bytes on Classic and 1,652 bytes on Pro. We have
  no evidence yet linking the handshake failures to a sustained leak.

## Reproduce and narrow down

Start with one board and close OBS browser tabs. The following commands
reset the device. They omit BLE and CSV download to isolate HTTPS.
Normal boot can still create a track. Substitute the current interface names.

```sh
ip -brief address
ip route get 192.168.188.135
python3 -u tools/obs_smoke.py /dev/ttyUSB1 --no-ble --no-csv
python3 -u tools/obs_smoke.py /dev/ttyUSB1 --no-ble --no-csv --interface enp6s0
python3 -u tools/obs_smoke.py /dev/ttyUSB1 --no-ble --no-csv --interface wlp0s20f3
```

The [test documentation](tools/obs_smoke.md) describes the setup. The script
pins the certificate using the USB fingerprint. Only an initial EOF or read
timeout triggers up to two extra server boots. Authenticated requests and
fingerprint mismatches are never retried. **Count first-attempt failures
even when the final result is PASS.** Raw serial logs contain the HTTP PIN.
Redact it and network identifiers before sharing traces.

1. Alternate Ethernet and Wi-Fi runs on each board. Record time from server
   readiness to the first 401, retry count, and whether later requests fail.
   Repeat with a browser actively requesting the OBS page on the same route.
2. During a stall, run `ss -tino dst 192.168.188.135` in another terminal.
   Correlate TCP timing with [device TLS errors](src/configServer.cpp#L860),
   free internal heap and largest block. Capture timestamps for accept,
   handshake completion and close if existing logs are insufficient.
3. If reproducible, compare with 7.1.3 under the same conditions. Use the
   results to decide whether to investigate the network path, Wi-Fi power
   management or HTTPS socket handling. Keep the one-socket RAM constraint
   in mind before increasing concurrency.

## 22 December follow-up with station power saving disabled

Two full smoke runs per board used the OS-selected route with
`esp_wifi_set_ps(WIFI_PS_NONE)` in server mode after joining Wi-Fi.
The final build also corrected the Pro BLE distance getter. Times cover
the entire initial HTTPS request through the expected 401.

| Board and build | Initial server boot | CSV download boot |
| --- | --- | --- |
| Pro v2.1, first | 0.75 s | 9.53 s |
| Classic, first | 1.06 s | 9.46 s |
| Pro v2.1, final | 9.05 s | 9.06 s |
| Classic, final | EOF, then 9.47 s after reboot | 1.08 s |

All four runs completed ten authenticated About requests and a CSV download.
One of eight first attempts failed. Disabling modem sleep alone did not
eliminate the issue. These runs did not control the route or compare against
concurrent baseline runs. The repeated delay near nine seconds warrants
timing TCP connect, TLS handshake and response separately on the same route.

## Interface and protocol timing follow-up

With both host interfaces active on the same subnet, the two boards each
booted four times. Each boot used four independent pinned TLS connections
to request the unauthenticated About challenge. We alternated Ethernet,
Wi-Fi, Wi-Fi, Ethernet and the reverse order, binding each socket to the
specified device. All 16 Wi-Fi requests returned 401. On Ethernet 11 of
16 returned 401, three timed out establishing TCP and two timed out in TLS.
Some successful requests took over seven seconds just to establish TCP.

During a Pro stall, unprivileged ICMP sockets using IP_PKTINFO showed
replies to the host's Ethernet IP arriving on its Wi-Fi interface. Other
probes saw the reverse direction too. During a Classic stall the host
received five of five device-bound pings over Wi-Fi and zero of five over
Ethernet. The host had arp_ignore=0 on both interfaces. This is consistent
with ARP flux. A bound socket can miss a cross-interface reply, so
`--interface` alone does not isolate a path. Some later paired probes ran
alongside ICMP monitoring, which could itself affect neighbor caches.

With both interfaces active and the default route, the extended smoke
test recorded the following initial requests. Times are seconds. TLS
includes certificate fingerprint verification and HTTP includes the body.

| Device | Request | TCP | TLS | HTTP |
| --- | --- | ---: | ---: | ---: |
| Pro | Diagnostics | 0.055 | 8.937 | 0.081 |
| Pro | CSV | 0.107 | 0.564 | 0.078 |
| Classic | Diagnostics 1 | 0.045 | EOF at 20.769 | — |
| Classic | Diagnostics 2 | 0.023 | EOF at 20.776 | — |
| Classic | Diagnostics 3 | 0.022 | 8.945 | 0.500 |
| Classic | CSV | 0.021 | 0.563 | 0.506 |

Both full smoke tests passed after retries. These timings locate the
failing client phase. They do not establish which peer dropped a packet.

### Controlled Ethernet-only comparison and restoration

The same firmware and pinned urllib3 client ran four server boots on each
board, starting the boards three seconds apart. Each boot issued one GET
to /about and repeated it only if the first returned 401. The client used
the default route with a 20 s timeout, without binding a device. No ICMP
monitor ran during this comparison. Ethernet remained the preferred route.

| Host configuration | Classic first 401 | Pro first 401 | Successful follow-ups |
| --- | ---: | ---: | ---: |
| Host Wi-Fi temporarily disconnected | 4/4 | 4/4 | 8/8 |
| Original Wi-Fi profile restored on same LAN | 1/4 | 0/4 | 1/1 |

All 16 Ethernet-only TLS handshakes took 0.556–0.627 s. After restoration,
seven first requests timed out during TLS after TCP completed in 23–113 ms.
The shorter timeout preempts the earlier EOF around 20.77 s. The single
successful boot was the fourth Classic boot.

For this bench, use one active host interface on the OBS subnet. Keep the
OBS itself on Wi-Fi. Binding just the client socket or preferring Ethernet
by route metric does not prevent replies on the other interface. The
comparison strongly implicates the dual-interface setup. Confirming the
exact packet loss mechanism would require simultaneous link-layer traces
on both interfaces during a failed unbound request. No persistent host
settings were changed.
