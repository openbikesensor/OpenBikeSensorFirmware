function pick(data, keys) {
  return Object.fromEntries(keys.filter((k) => Object.hasOwn(data, k)).map((k) => [k, data[k]]));
}
const gpsKeys = [
  "Receiver",
  "Version",
  "Baud",
  "Alive",
  "Fix",
  "Uptime (ms)",
  "First fix (ms)",
  "Satellites",
  "HDOP",
  "Messages",
  "Checksum failures",
  "Unexpected characters",
  "Noise",
  "Antenna gain",
  "Jamming",
];
function sensorFacts(data) {
  const values = pick(data, ["Left (cm)", "Right (cm)", "Left raw", "Right raw"]);
  for (const key of Object.keys(values)) if (values[key] === 999 || !values[key]) values[key] = "—";
  return values;
}
// One timer per visible page. Never line up behind a user-initiated transfer.
function live(signal, read) {
  async function tick() {
    if (signal.aborted) return;
    try {
      if (!pending && !document.hidden) await read();
    } catch (e) {
      if (!signal.aborted) report(e);
    }
    if (!signal.aborted) setTimeout(tick, 2000);
  }
  tick().catch(report);
}
function handlebar(s, signal) {
  const values = {};
  const graphic = el("div", { className: "handlebar" });
  for (const key of ["Left", "Right"]) {
    const median = el("strong", {}, "—");
    const raw = hint("—");
    values[key] = { median, raw };
    graphic.append(el("div", { className: "grip" }, median, raw));
  }
  graphic.append(
    el("span", { className: "stem", ariaHidden: "true" }),
    numeric("left", s.left),
    numeric("right", s.right),
  );
  live(signal, async () => {
    const data = sensorFacts(await api("sensors"));
    const cm = (value) => (typeof value === "number" ? value + " cm" : "—");
    for (const [key, elements] of Object.entries(values)) {
      elements.median.textContent = cm(data[key + " (cm)"]);
      elements.raw.textContent = t("latest") + " " + cm(data[key + " raw"]);
    }
  });
  return stack(title("liveSensors"), graphic, hint("sensorHelp"), hint("offsetHelp"));
}
async function diagnostics(signal) {
  const info = await api("device"),
    gps = await api("gps?log=0");
  if (signal.aborted) return;
  const groups = {
    hardware: {
      Hardware: device.hardware,
      Firmware: device.firmware,
      ...pick(info, ["Flash App", "ESP-IDF", "Uptime (s)", "Battery (V)"]),
    },
    memoryGroup: pick(info, [
      "Free heap",
      "Minimum heap",
      "Largest block",
      "Internal free",
      "Internal minimum",
      "Server stack minimum",
      "SD (MiB)",
      "SD used (MiB)",
    ]),
    sensors: { ...sensorFacts(info), ...pick(info, ["Left errors", "Right errors"]) },
    gps: pick(gps, gpsKeys),
  };
  const text = [
    "OpenBikeSensor diagnostics",
    ...Object.values(groups).map((g) =>
      Object.entries(g)
        .map(([k, v]) => k + ": " + v)
        .join("\n"),
    ),
  ].join("\n\n");
  const box = el("textarea", { readOnly: true, value: text, ariaLabel: t("report") });
  const preview = details(
    "report",
    box,
    button("download", () => download(new Blob([text]), "OBS.txt")),
  );
  view.append(
    row(
      button(
        "copy",
        async () => {
          try {
            await navigator.clipboard.writeText(text);
            notice(t("copied"));
          } catch {
            preview.open = true;
            box.focus();
            box.select();
            notice(t("manualCopy"));
          }
        },
        "primary",
      ),
      link("legacyDetails", "/about"),
    ),
    preview,
    el(
      "div",
      { className: "grid" },
      ...Object.entries(groups).map(([k, g]) => card(title(k), facts(g))),
    ),
    details("connection", facts(pick(info, ["IP", "Fingerprint"]))),
  );
}
function captureControls(signal) {
  const output = stack();
  let stop = false,
    running = false;
  const cancel = button("stop", () => {
    stop = true;
  });
  cancel.hidden = true;
  const monitor = stack();
  const start = button("capture", () => record(false));
  const stream = button("stream", () => record(true));
  async function record(liveDecode) {
    if (!confirm(t("rawWarning"))) return;
    start.disabled = stream.disabled = running = true;
    monitor.replaceChildren();
    output.replaceChildren(hint("loading"));
    let decoder,
      started = false,
      offset = 0;
    stop = false;
    cancel.hidden = false;
    const chunks = [];
    let total = 0,
      lost = 0;
    try {
      if (liveDecode) {
        decoder = await analyzer("gps", null, monitor);
        if (signal.aborted || stop) return;
        decoder.startObsStream();
        cancel.scrollIntoView({ block: "start" });
      }
      await api("gps/capture/start", {});
      started = true;
      const end = Date.now() + 59000;
      while (!stop && !signal.aborted && !document.hidden && Date.now() < end) {
        await new Promise((resolve) => setTimeout(resolve, 500));
        if (signal.aborted || stop || document.hidden) break;
        const blob = await request("/api/v1/gps/capture", null, "blob", signal);
        const data = await blob.arrayBuffer();
        if (data.byteLength < 8) throw Error("incomplete");
        const header = new DataView(data);
        lost = Math.max(header.getUint32(4, true), header.getUint32(0, true) - total);
        const chunk = data.slice(8);
        chunks.push(chunk);
        decoder?.appendObsStream(new Uint8Array(chunk), header.getUint32(0, true) !== offset);
        offset = header.getUint32(0, true) + chunk.byteLength;
        total += data.byteLength - 8;
        output.replaceChildren(bytes(total) + " · " + t("dropped") + " " + lost);
      }
    } finally {
      if (started) await api("gps/capture/stop", {}).catch(() => {});
      start.disabled = stream.disabled = running = false;
      if (!signal.aborted) decoder?.finishObsStream();
      if (!total) output.replaceChildren();
      cancel.hidden = true;
      if (total && !signal.aborted) {
        const log = new Blob(chunks);
        output.append(
          row(
            button("download", () => download(log, "OBS.ubx")),
            decoder
              ? null
              : button("analyze", async () => {
                  monitor.replaceChildren();
                  await analyzer("gps", new Uint8Array(await log.arrayBuffer()), monitor);
                }),
          ),
        );
      }
    }
  }
  return {
    node: details("serial", hint("rawWarning"), row(stream, start, cancel), output, monitor),
    busy: () => running,
  };
}
async function gpsView(signal) {
  const summary = card(),
    position = stack(),
    map = stack(),
    log = el("ul", { className: "gps-log" }),
    messages = details("messages", log),
    capture = captureControls(signal);
  let reset = false,
    fix,
    lastLog;
  const showMap = button("showMap", () => {
    if (!fix || !allowTiles()) return;
    const point = el("form", {}, field("lat", fix.lat), field("lon", fix.lon), field("radius", 10));
    map.replaceChildren(zoneMap(point, true));
    showMap.textContent = t("recenter");
  });
  showMap.hidden = true;
  async function recover(kind) {
    if (reset || capture.busy() || !confirm(t(kind + "Warning"))) return;
    reset = true;
    try {
      await api("gps/" + kind, {});
      notice(t(kind === "factory" ? "powerCycle" : "restarted"));
    } finally {
      reset = false;
    }
  }
  view.append(
    summary,
    card(title("position"), position, showMap, map),
    messages,
    card(
      title("recovery"),
      hint("acquire"),
      ...["restart", "cold", "factory"].map((kind) =>
        stack(
          button(kind, () => recover(kind), kind === "factory" ? "danger" : ""),
          hint(kind + "Warning"),
        ),
      ),
    ),
    capture.node,
  );
  live(signal, async () => {
    if (reset || capture.busy()) return;
    const data = await api(messages.open ? "gps" : "gps?log=0");
    if (signal.aborted) return;
    summary.replaceChildren(
      title(
        !data.Alive ? "receiver" : data.Fix ? "fixed" : data.Satellites ? "acquiring" : "noFix",
      ),
      hint(t("live") + " · " + new Date().toLocaleTimeString(lang)),
      facts(pick(data, gpsKeys)),
    );
    fix = data.Fix ? data : null;
    showMap.hidden = !fix;
    if (!fix) map.replaceChildren();
    position.replaceChildren(fix ? facts(pick(data, ["lat", "lon"])) : t("noFix"));
    if (messages.open && data.log !== lastLog) {
      lastLog = data.log || "";
      const entries = lastLog
        .split(/ \/\/ |\n/)
        .filter(Boolean)
        .reverse();
      log.replaceChildren(...(entries.length ? entries : ["—"]).map((text) => el("li", {}, text)));
    }
  });
}
