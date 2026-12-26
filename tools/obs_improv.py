"""OBS USB bench checks. Never print raw frames, credentials or serial logs."""
import json
import re
import time

HEADER = b"IMPROV\x01"


def frame(kind, payload):
    data = HEADER + bytes([kind, len(payload)]) + payload
    return data + bytes([sum(data) & 255, 10])


def request(port, command, *fields):
    data = b"".join(bytes([len(field)]) + field for field in fields)
    port.write(frame(3, bytes([command, len(data)]) + data))


def read_event(port):
    """Return one log line or (type, state/command, strings). LF is legal inside frames."""
    line = bytearray()
    while len(line) < 8192:
        c = port.read(1)
        if not c or c == b"\n":
            break
        line.extend(c)
        if not line.endswith(HEADER):
            continue
        header = port.read(2)
        if len(header) != 2:
            raise ValueError("Truncated Improv header")
        kind, size = header
        body = port.read(size + 1)
        if len(body) != size + 1 or sum(HEADER + header + body[:-1]) % 256 != body[-1]:
            raise ValueError("Truncated Improv frame or invalid checksum")
        if kind in (1, 2) and size == 1:
            return kind, body[0], []
        if kind != 4 or size < 2 or body[1] != size - 2:
            raise ValueError("Invalid Improv result")
        values = []
        pos = 2
        while pos < size:
            end = pos + 1 + body[pos]
            if end > size:
                raise ValueError("Invalid Improv string length")
            values.append(body[pos + 1:end].decode("utf8"))
            pos = end
        return kind, body[0], values
    if re.search(rb"Guru Meditation|Brownout detector|panic'ed|abort\(\)|watchdog got triggered", line):
        raise ValueError("Crash or brownout during USB test")
    return bytes(line)


def expect(port, kind, code, timeout=3):
    deadline = time.monotonic() + timeout
    while time.monotonic() < deadline:
        event = read_event(port)
        if isinstance(event, bytes) or event == (2, 0, []):
            continue
        if event[:2] != (kind, code):
            raise ValueError(f"Expected Improv {kind}/{code}, received {event[0]}/{event[1]}")
        return event[2]
    raise ValueError(f"Timeout waiting for Improv {kind}/{code}")


def device_info(port):
    request(port, 3)
    info = expect(port, 4, 3)
    if len(info) < 4 or info[0] != "OpenBikeSensor" or not re.fullmatch("OpenBikeSensor-[0-9A-F]{1,12}", info[3]):
        raise ValueError("Invalid OBS device information")
    return info


def hostname(port, value=""):
    # The hostname is raw RPC data, without the per-field length used by Wi-Fi settings.
    data = value.encode("ascii")
    port.write(frame(3, bytes([5, len(data)]) + data))
    fields = expect(port, 4, 5)
    if len(fields) != 1 or not re.fullmatch(r"[a-zA-Z0-9](?:[a-zA-Z0-9-]{0,29}[a-zA-Z0-9])?", fields[0]):
        raise ValueError("Invalid Improv hostname")
    if value and fields[0] != value:
        raise ValueError("Hostname change not acknowledged")
    return fields[0]


def check_names(port, device_id):
    request(port, 6)
    if expect(port, 4, 6) != [device_id]:
        raise ValueError("Improv device name differs from device information")
    return hostname(port)


def poll(port, url, count=10):
    for _ in range(count):
        request(port, 2)
        expect(port, 1, 4 if url else 2)
        if url and expect(port, 4, 2) != [url]:
            raise ValueError("Incorrect GET_CURRENT_STATE URL")
        request(port, 7)
        if expect(port, 4, 7) != (["3", url] if url else ["2"]):
            raise ValueError("Incorrect GET_NETWORK_STATE flags or URL")
    request(port, 0x7f)
    expect(port, 2, 2)
    print(f"Improv status and network x{count}, unknown RPC OK")


CAPABILITIES = b"OBS CAPABILITIES "
SELFTEST = b"OBS SELFTEST "


def capabilities(line):
    data = json.loads(line[len(CAPABILITIES):])
    if (not isinstance(data, dict) or set(data) != {"selftest", "ready"}
            or type(data["selftest"]) is not int or data["selftest"] != 1
            or type(data["ready"]) is not bool):
        raise ValueError("Invalid USB capabilities")
    return data["ready"]


def parse_self_test(line, hardware):
    data = json.loads(line[len(SELFTEST):])
    required = {"panel", "Left (cm)", "Right (cm)", "Left raw", "Right raw", "buttonDown",
                "buttonChanged", "messages", "fix", "sd", "sdMHz"}
    if not isinstance(data, dict) or data.get("variant") != hardware or not required.issubset(data):
        raise ValueError("Incomplete serial self-test")
    return data


def self_test(port, hardware, starting=False):
    port.write(b"OBS SELFTEST\n")
    deadline = time.monotonic() + (60 if starting else 5)
    while time.monotonic() < deadline:
        line = read_event(port)
        if not isinstance(line, bytes):
            continue
        if line.startswith(SELFTEST):
            return parse_self_test(line, hardware)
        if starting and b"Native HTTPS ready" in line:
            # Older builds discard text commands until the server starts.
            return self_test(port, hardware)
    raise ValueError("No serial self-test JSON")


def check_guest_visible(port, ssid):
    request(port, 4)
    seen = False
    while True:
        fields = expect(port, 4, 4, 15)
        if not fields:
            break
        if len(fields) != 3 or not re.fullmatch(r"-?\d+", fields[1]) or fields[2] not in ("YES", "NO"):
            raise ValueError("Invalid Improv Wi-Fi scan result")
        if fields[0] == ssid and fields[2] == "YES":
            seen = True
    if not seen:
        raise ValueError("Protected guest network missing from Improv scan")
    print("Improv scan found protected guest network")


def failed_setup(port, ssid, password):
    request(port, 1, ssid, password)
    expect(port, 1, 3)
    expect(port, 2, 3, 25)
    poll(port, None, 1)


def negative_tests(port, url):
    request(port, 1, b"x" * 33, b"")
    expect(port, 1, 3)
    expect(port, 2, 3)
    poll(port, url, 1)
    for _ in range(2):
        failed_setup(port, b"OBS-unavailable-77a7042e", b"unavailable")
    hardware = device_info(port)[2]
    port.write(b"OBS CAPABILITIES\n")
    deadline = time.monotonic() + 3
    while time.monotonic() < deadline:
        line = read_event(port)
        if isinstance(line, bytes) and line.startswith(CAPABILITIES) and capabilities(line):
            break
    else:
        raise ValueError("USB diagnostics unavailable in AP mode")
    self_test(port, hardware)
    print("Invalid SSID, two failed setups, AP fallback and offline USB diagnostics OK")


def main():
    """Request a self-test snapshot without needing a network route to the OBS."""
    import argparse
    import serial

    parser = argparse.ArgumentParser(description="Reset an OBS into server mode and print its USB self-test JSON.")
    parser.add_argument("port")
    args = parser.parse_args()
    with serial.Serial(args.port, 115200, timeout=0.5, exclusive=True) as port:
        port.dtr = False
        port.rts = True
        time.sleep(0.12)
        port.reset_input_buffer()
        port.rts = False
        time.sleep(0.12)
        request(port, 2)
        expect(port, 1, 2, 10)
        hardware = device_info(port)[2]
        print(json.dumps(self_test(port, hardware, starting=True), ensure_ascii=False))


if __name__ == "__main__":
    try:
        main()
    except (OSError, ValueError) as error:
        raise SystemExit(str(error))
