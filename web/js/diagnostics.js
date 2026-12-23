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
async function diagnostics(signal) {
  const info = await api("device"),
    gps = await api("gps");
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
    sensors: pick(info, ["Left (cm)", "Right (cm)", "Left errors", "Right errors"]),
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
  const start = button("capture", async () => {
    if (!confirm(t("rawWarning"))) return;
    running = true;
    stop = false;
    cancel.hidden = false;
    const chunks = [];
    let total = 0,
      lost = 0;
    try {
      await api("gps/capture/start", {});
      const end = Date.now() + 59000;
      while (!stop && !signal.aborted && !document.hidden && Date.now() < end) {
        await new Promise((resolve) => setTimeout(resolve, 500));
        if (signal.aborted) break;
        const blob = await request("/api/v1/gps/capture", null, "blob", signal);
        const data = await blob.arrayBuffer();
        if (data.byteLength < 8) throw Error("incomplete");
        const header = new DataView(data);
        lost = Math.max(header.getUint32(4, true), header.getUint32(0, true) - total);
        chunks.push(data.slice(8));
        total += data.byteLength - 8;
        output.replaceChildren(bytes(total) + " · " + t("dropped") + " " + lost);
      }
    } finally {
      running = false;
      cancel.hidden = true;
      await api("gps/capture/stop", {}).catch(() => {});
      if (total && !signal.aborted) {
        const log = new Blob(chunks);
        output.append(
          row(
            button("download", () => download(log, "OBS.ubx")),
            button("analyze", async () => analyzer("gps", new Uint8Array(await log.arrayBuffer()))),
          ),
        );
      }
    }
  });
  return {
    node: details("serial", hint("rawWarning"), row(start, cancel), output),
    busy: () => running,
  };
}
async function gpsView(signal) {
  const summary = card(),
    position = stack(),
    log = stack(),
    capture = captureControls(signal);
  let reset = false;
  async function recover(kind) {
    if (reset || capture.busy() || !confirm(t(kind + "Warning"))) return;
    reset = true;
    try {
      if (kind === "factory") await request("/gps/factory", {});
      else await api("gps/" + kind, {});
      notice(t(kind === "factory" ? "powerCycle" : "restarted"));
    } finally {
      reset = false;
    }
  }
  view.append(
    summary,
    details("position", position),
    details("messages", log),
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
  async function tick() {
    if (signal.aborted) return;
    try {
      if (!pending && !document.hidden && !reset && !capture.busy()) {
        const data = await api("gps");
        summary.replaceChildren(
          title(
            !data.Alive ? "receiver" : data.Fix ? "fixed" : data.Satellites ? "acquiring" : "noFix",
          ),
          facts(pick(data, gpsKeys)),
        );
        position.replaceChildren(data.Fix ? facts(pick(data, ["lat", "lon"])) : t("noFix"));
        log.textContent = data.log || "—";
      }
    } catch (e) {
      report(e);
    }
    if (!signal.aborted) setTimeout(tick, 2000);
  }
  await tick();
}
