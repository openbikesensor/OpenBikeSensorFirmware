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
  "Receive buffer overflows",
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
      if (!pending && !document.hidden) {
        await read();
        // A button or a different page may have replaced our error in the meantime.
        if (!signal.aborted && noticeSource === read) notice();
      }
    } catch (e) {
      if (!signal.aborted) report(e, read);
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
function displayFacts(info) {
  return pick(info, [
    "variant", "panel", "displayAck", "i2cClock", "i2cTimeout", "i2cError",
    "displayPending", "displayFailures", "displayRecoveries", "displayLastError",
    "displayErrorAgeMs", "displayFullUs", "displayFullAgeMs", "displayMaxUs",
  ]);
}
function technicalGroup(key, values) {
  const group = stack(title(key));
  if (key === "spiffsFiles") {
    if (!values?.length) group.append(hint(values ? "empty" : "storage"));
    for (const file of values ?? [])
      group.append(
        stack(
          el("strong", {}, file.name),
          facts({ "Size (B)": file.size, modified: file.modified }),
        ),
      );
    return group;
  }
  if (key === "httpsCertificate") {
    for (const field of ["Status", "Validity by device clock"])
      if (values[field]) values[field] = t(values[field]);
    group.append(facts(values));
    if (values["Certificate SHA-256"]) group.append(row(link("certificate", "/cert")));
    return group;
  }
  if (key === "hardware" && values.clock === "Clock not set") values.clock = t(values.clock);
  group.append(facts(values));
  return group;
}
function advancedDetails(signal) {
  const box = details("technical", hint("localDetails"));
  const body = box.lastChild;
  async function load() {
    body.replaceChildren(hint("localDetails"));
    try {
      const data = await api("device?details=1");
      if (signal.aborted) return;
      body.replaceChildren(
        el(
          "div",
          { className: "grid" },
          ...Object.entries(data).map(([key, values]) => technicalGroup(key, values)),
        ),
      );
    } catch (error) {
      if (!signal.aborted) body.replaceChildren(hint(error.message), button("retry", load));
    }
  }
  box.ontoggle = () => {
    if (!box.open || signal.aborted) return;
    box.ontoggle = null;
    load().catch(report);
  };
  return box;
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
    display: displayFacts(info),
    sensors: {
      ...sensorFacts(info),
      ...pick(info, ["Left errors", "Right errors"]),
    },
    gps: pick(gps, [...gpsKeys, "UART readback"]),
  };
  const text = [
    "OpenBikeSensor diagnostics",
    ...Object.values(groups).map((g) =>
      Object.entries(g)
        .map(([k, v]) => k + ": " + v)
        .join("\n"),
    ),
  ].join("\n\n");
  const box = el("textarea", {
    readOnly: true,
    value: text,
    ariaLabel: t("report"),
  });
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
    ),
    preview,
    el(
      "div",
      { className: "grid" },
      ...Object.entries(groups).map(([k, g]) => card(title(k), facts(g))),
    ),
    details("connection", facts(pick(info, ["IP", "Fingerprint"]))),
    advancedDetails(signal),
  );
}
function selfTest(signal) {
  const values = card();
  const info = stack();
  const frame = displayFrame("displayPreview", signal);
  const preview = details("displayPreview", frame.node, hint("displayPreviewNote"));
  async function refreshPreview() {
    if (preview.open && !document.hidden) return frame.load("selftest/frame");
  }
  preview.ontoggle = () => {
    if (preview.open) refreshPreview().catch(report);
    else {
      frame.invalidate();
      frame.node.replaceChildren(hint("loading"));
    }
  };
  const timing = el("div", { ariaLive: "polite" });
  const resend = button("displayResend", async () => {
    notice();
    timing.replaceChildren();
    const { transferUs } = await api("selftest/display", {});
    if (!signal.aborted) timing.append(facts({ displayTestUs: transferUs }));
  });
  const screen = card(title("display"), preview, row(resend), timing, info);
  const checks = ["checkLeft", "checkRight", "checkDisplay"].map((key) => check(key));
  const tests = card(title("handsOn"), hint("checkGuide"), ...checks);
  const sdInfo = stack();
  const result = el("div", { role: "status" });
  const run = button("sdWriteTest", async () => {
    notice();
    result.replaceChildren(hint("loading"));
    try {
      const { bytes, writeUs } = await api("selftest/sd", {});
      result.replaceChildren(
        hint("sdVerified"),
        facts({
          sdWriteTime: Math.round(writeUs / 1000),
          sdWriteSpeed: Math.round((bytes * 1e6) / 1024 / writeUs),
        }),
      );
    } catch (e) {
      result.replaceChildren();
      throw e;
    }
  });
  run.disabled = true;
  const storage = card(title("sd"), sdInfo, hint("sdWriteNote"), row(run), result);
  const retry = button("retry", () => navigate(true));
  view.append(
    hint("checkIntro"),
    el("div", { className: "grid" }, values, screen, tests, storage),
    row(retry),
  );
  let initial,
    released = false;
  live(signal, async () => {
    const data = await api("selftest");
    if (signal.aborted) return;
    initial ??= data;
    if (!data.buttonDown && data.buttonChanged !== initial.buttonChanged) released = true;
    const warning = data.displayPending ?? (data.displayAck === false || data.i2cError > 0);
    info.replaceChildren(
      facts(displayFacts(data)),
      hint(warning ? "checkWiring" : "checkScreen"),
    );
    info.lastChild.className = warning ? "danger" : "";
    run.disabled = !data.sd;
    sdInfo.replaceChildren(
      facts({ sdTest: data.sd, sdClock: data.sdMHz ? data.sdMHz + " MHz" : null }),
      data.sdMHz && data.sdMHz < 20 ? hint("sdFallback") : "",
    );
    const readings = sensorFacts(data);
    const received = data.messages > initial.messages;
    values.replaceChildren(
      title("live"),
      facts({
        ...pick(readings, ["Left raw", "Right raw"]),
        buttonTest: t(released ? "buttonSeen" : "tapButton"),
        gpsTest: t(received ? "receiving" : "waitingData"),
        Fix: data.fix,
        "Battery (V)": data.voltage,
      }),
      hint("sensorHelp"),
      hint("checkNote"),
    );
    if (!pending) await refreshPreview();
  });
}
function requestStatistics(messages) {
  return button("statistics", async () => {
    await api("gps/statistics", {});
    if (messages) messages.open = true;
    notice(t("requested"));
  });
}
function captureControls(signal) {
  const output = stack();
  let stop = false;
  function endCapture() {
    stop = true;
  }
  const cancel = button("stop", endCapture);
  cancel.hidden = true;
  const monitor = stack();
  const duration = el(
    "select",
    {},
    new Option(t("whileVisible"), "visible"),
    ...[15, 30, 60, 120, 300].map((s) => new Option(s + " s", s)),
  );
  duration.value = prefs.get("captureSeconds") || "visible";
  if (!duration.value) duration.value = "visible";
  duration.onchange = () => prefs.set("captureSeconds", duration.value);
  const stats = requestStatistics();
  stats.hidden = true;
  const start = button("capture", () => record(false));
  const stream = button("stream", () => record(true));
  async function record(liveDecode) {
    if (!confirm(t("rawWarning"))) return;
    start.disabled = stream.disabled = duration.disabled = true;
    monitor.replaceChildren();
    output.replaceChildren(hint("loading"));
    let decoder,
      started = false,
      offset = 0;
    stop = false;
    cancel.hidden = false;
    // Bound the downloadable log, including long sessions. The ESP retains only 8 KiB.
    const chunks = [];
    let retained = 0;
    document.addEventListener("visibilitychange", endCapture);
    window.addEventListener("pagehide", endCapture);
    let total = 0,
      lost = 0;
    try {
      if (liveDecode) {
        decoder = await analyzer("gps", null, monitor);
        if (signal.aborted || stop) return;
        decoder.startObsStream();
        cancel.scrollIntoView({ block: "start" });
      }
      const seconds = duration.value;
      await api("gps/capture/start", { seconds });
      started = true;
      stats.hidden = false;
      const begin = Date.now();
      const end = seconds === "visible" ? Infinity : begin + Number(seconds) * 1000;
      while (!stop && !signal.aborted && !document.hidden && Date.now() < end) {
        await new Promise((resolve) => setTimeout(resolve, 500));
        if (signal.aborted || stop || document.hidden || Date.now() >= end) break;
        const blob = await request("/api/v1/gps/capture", null, "blob", signal);
        const data = await blob.arrayBuffer();
        if (data.byteLength < 8) throw Error("incomplete");
        const header = new DataView(data);
        lost = Math.max(header.getUint32(4, true), header.getUint32(0, true) - total);
        const chunk = data.slice(8);
        if (chunk.byteLength) chunks.push(chunk);
        retained += chunk.byteLength;
        while (retained > 16 * 1024 * 1024) retained -= chunks.shift().byteLength;
        decoder?.appendObsStream(new Uint8Array(chunk), header.getUint32(0, true) !== offset);
        offset = (header.getUint32(0, true) + chunk.byteLength) >>> 0;
        total += data.byteLength - 8;
        const clock =
          seconds === "visible"
            ? Math.floor((Date.now() - begin) / 1000)
            : Math.max(0, Math.ceil((end - Date.now()) / 1000));
        output.replaceChildren(clock + " s · " + bytes(total) + " · " + t("dropped") + " " + lost);
      }
    } catch (e) {
      // The ESP may finish the timed capture during the last TLS handshake.
      if (e.message !== "stopped" || !total) throw e;
    } finally {
      document.removeEventListener("visibilitychange", endCapture);
      window.removeEventListener("pagehide", endCapture);
      stats.hidden = true;
      if (started) await api("gps/capture/stop", {}).catch(() => {});
      start.disabled = stream.disabled = duration.disabled = false;
      if (!signal.aborted) decoder?.finishObsStream();
      if (!total) output.replaceChildren();
      cancel.hidden = true;
      if (total && !signal.aborted) {
        const log = new Blob(chunks);
        output.replaceChildren(
          bytes(total) + " · " + t("dropped") + " " + lost,
          retained < total ? hint("logTail") : "",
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
  return stack(
    card(
      hint("rawWarning"),
      el("label", {}, t("captureTime"), duration),
      row(stream, start, cancel, stats),
      output,
    ),
    monitor,
    externalAnalyzer(),
  );
}
function externalAnalyzer() {
  return el(
    "a",
    {
      className: "button",
      href: analyzers.gps,
      target: "_blank",
      rel: "noopener",
    },
    t("fullAnalyzer"),
  );
}
async function gpsView(signal) {
  const summary = card(),
    position = stack(),
    map = stack(),
    log = el("ul", { className: "gps-log" }),
    messages = details("messages", log);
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
    if (reset || !confirm(t(kind + "Warning"))) return;
    reset = true;
    try {
      await api("gps/" + kind, {});
      notice(t(kind === "factory" ? "powerCycle" : "restarted"));
    } finally {
      reset = false;
    }
  }
  view.append(
    columns(
      stack(
        summary,
        card(title("position"), position, showMap, map),
        row(link("serial", "#serial"), requestStatistics(messages)),
        messages,
      ),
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
    ),
  );
  live(signal, async () => {
    if (reset) return;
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
    position.replaceChildren(fix ? facts(pick(data, ["lat", "lon", "altitude"])) : t("noFix"));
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
