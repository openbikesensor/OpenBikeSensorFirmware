const sections = [
  "portal",
  "wifi",
  "bike",
  "maps",
  "privacy",
  "bluetooth",
  "display",
  "backup",
  "security",
];
// One active editor per page. Saving or cancelling rebuilds the list and its indices.
function markEdited(form) {
  if (!form.isConnected || form.inert) return;
  dirty = true;
  if (form.classList.contains("editing")) return;
  const siblings = view.querySelectorAll("form");
  if (siblings.length < 2) return;
  form.classList.add("editing");
  for (const other of siblings) {
    if (other !== form) other.inert = true;
  }
  form.querySelector(".form-buttons").before(hint("finishEdit"));
}
function settingsForm(section, ...items) {
  const form = el("form", {}, ...items);
  const save = el("button", { type: "submit", className: "primary" }, t("save"));
  form.append(
    row(
      save,
      button("cancel", () => navigate(true)),
    ),
  );
  form.lastChild.classList.add("form-buttons");
  form.oninput = () => markEdited(form);
  form.onsubmit = async (e) => {
    e.preventDefault();
    if (form.inert) return;
    form.inert = true;
    const data = Object.fromEntries(new FormData(form));
    try {
      if (form.prepare) form.prepare(data);
      await api("settings/" + section, data);
      if (!form.isConnected) return;
      dirty = false;
      await navigate(true);
      notice(t("saved"));
    } catch (error) {
      report(error);
    } finally {
      form.inert = false;
    }
  };
  return form;
}
// A saved secret may only be reused for the original destination.
function requireNewSecret(form, secret, changed) {
  const fields = form.elements;
  form.addEventListener("input", () => {
    fields[secret].required = !fields.clear.checked && changed(fields);
  });
}
function indexed(section, index, existing, ...items) {
  const f = settingsForm(
    section,
    el("input", { type: "hidden", name: "index", value: index }),
    ...items,
  );
  if (existing)
    f.lastChild.append(
      button(
        "remove",
        async () => {
          if (!confirm(t("remove") + "?")) return;
          await api("settings/" + section, { index, remove: "on" });
          await navigate(true);
        },
        "danger",
      ),
    );
  return f;
}
function numeric(key, value, min = 0, max = 500, step = 1) {
  return field(key, value, "number", { min, max, step, required: true });
}
function bikeSettings(s, signal) {
  const presets = Array.isArray(s.presets) ? s.presets : [];
  const names = el("select", { ariaLabel: t("presets") });
  function refresh() {
    names.replaceChildren(
      new Option(t("presets"), ""),
      ...presets.map((p, i) => new Option(p.name, i)),
    );
  }
  refresh();
  const f = settingsForm(
    "bike",
    field("name", s.name, "text", { required: true, maxLength: 31 }),
    names,
    handlebar(s, signal),
    row(
      button("addPreset", () => {
        if (!f.reportValidity()) return;
        const name = prompt(t("name"))?.trim();
        if (!name) return;
        presets.push({
          name,
          left: +f.elements.left.value,
          right: +f.elements.right.value,
        });
        refresh();
        names.value = presets.length - 1;
        dirty = true;
      }),
      button("removePreset", () => {
        if (names.value === "") return;
        presets.splice(+names.value, 1);
        refresh();
        dirty = true;
      }),
    ),
    check("swap", s.display & 32),
    numeric("seconds", s.seconds, 1, 120),
  );
  names.onchange = () => {
    const preset = presets[names.value];
    if (!preset) return;
    f.elements.left.value = preset.left;
    f.elements.right.value = preset.right;
    dirty = true;
  };
  f.prepare = (data) => {
    data.presets = JSON.stringify(presets);
  };
  return f;
}
function wiredButtonSetting(s) {
  const save = async (connected) => {
    await api("accessories/wired", { connected: connected ? "yes" : "no" });
    await navigate(true);
    notice(t("saved"));
  };
  // Not answered yet, so ask instead of showing a default that is easy to miss.
  if (typeof s.wiredButton !== "boolean")
    return [
      el("strong", {}, t("wiredButtonQuestion")),
      hint("wiredButtonHint"),
      row(
        button("wiredButtonYes", () => save(true)),
        button("wiredButtonNo", () => save(false)),
      ),
    ];
  return [
    el("span", {}, t(s.wiredButton ? "wiredButtonConnected" : "wiredButtonMissing")),
    hint("wiredButtonHint"),
    row(button(s.wiredButton ? "wiredButtonNo" : "wiredButtonYes", () => save(!s.wiredButton))),
  ];
}
function accessorySettings(s) {
  const box = card(title("accessories"), hint("accessoriesHint"));
  if (s.pairing) box.append(el("p", { role: "status" }, t("pairing_" + s.pairing)));
  for (const { id, name, kind } of s.accessories) {
    box.append(
      row(
        el("span", {}, (name || id) + " · " + t("accessory_" + kind)),
        button(
          "remove",
          async () => {
            if (!confirm(t("remove") + "?")) return;
            await api("accessories/remove", { id });
            await navigate(true);
          },
          "danger",
        ),
      ),
    );
  }
  if (s.accessories.length) box.append(...wiredButtonSetting(s));
  if (s.accessories.length >= s.accessoryLimit) {
    box.append(hint("accessoryLimit"));
    return box;
  }
  const kinds = el("select", { ariaLabel: t("accessoryKind") });
  for (const kind of ["shutter", "remote"])
    kinds.append(new Option(t("accessory_" + kind), kind));
  box.append(
    row(
      kinds,
      button("pairAccessory", async () => {
        if (dirty) return notice(t("saveFirst"), true);
        if (!confirm(t("pairAccessoryConfirm"))) return;
        await api("accessories/pair", { kind: kinds.value });
        current.abort();
        view.replaceChildren(
          el("p", {}, t("pairAccessoryProgress")),
          button("refresh", () => location.reload()),
        );
        notice();
      }),
    ),
  );
  return box;
}
function displayLegend() {
  const key = details("displayIcons");
  key.className = "display-legend";
  key.ontoggle = () => {
    if (!key.open) return;
    key.ontoggle = null;
    // The packager reads the exact XBM rows from OBS-Icons.h, LSB first.
    function entry(label, encoded) {
      const bytes = atob(encoded);
      const width = (bytes.length / 32) * 18 - 2; // Two blank pixels between icons.
      const canvas = el("canvas", { width, height: 16, ariaHidden: "true" });
      const ctx = canvas.getContext("2d");
      ctx.fillStyle = "#40beff";
      for (let i = 0; i < bytes.length; i++) {
        const x = Math.floor(i / 32) * 18 + (i % 2) * 8;
        const y = Math.floor((i % 32) / 2);
        for (let bit = 0; bit < 8; bit++)
          if (bytes.charCodeAt(i) & (1 << bit)) ctx.fillRect(x + bit, y, 1, 1);
      }
      key.lastChild.append(el("div", {}, canvas, el("span", {}, t(label))));
    }
    entry("iconSearching", "@icons:gpsSearch gpsSatellite@");
    entry("iconAccuracy", "@icons:gps2 gps3 gps4@");
    entry("iconLost", "@icons:gpsNoFix@");
    entry("iconReceiver", "@icons:gpsError@");
    entry("iconStorage", "@icons:sd sdMissing sdError@");
    entry("iconRecording", "@icons:record recordOff@");
    entry("iconPrivacy", "@icons:privacy@");
    entry("iconBluetooth", "@icons:bleAdv bleConnected@");
    entry("iconWarning", "@icons:warn@");
    entry("iconBattery", "@icons:battery0 battery2 battery4@");
    entry("iconLow", "@icons:batteryLow@");
    entry("iconMinimum", "@icons:min@");
    entry("iconConfirmed", "@icons:confirm@");
    entry("iconDistances", "@icons:left right@");
    entry("iconWifi", "@icons:wifiSearch wifi wifiAp@");
    entry("iconWifiError", "@icons:wifiError@");
    entry("iconSetup", "@icons:ok error@");
  };
  return key;
}

function displaySettings(s, signal) {
  const preview = displayFrame("display", signal);
  let stopped = false;
  const toggle = button("previewStand", () => {
    stopped = !stopped;
    toggle.textContent = t(stopped ? "previewRide" : "previewStand");
    clearTimeout(timer);
    return draw();
  });
  // Keep the numeric encoding in sync with displayOptions.h.
  const layout = el("select", { name: "layout" });
  let selected = s.display & 16 ? 16 : 12;
  if (s.display & 512) selected = 528;
  for (const [label, bits] of [
    ["Minimal", 16],
    ["Standard", 12],
    ["Nerd", 528],
  ])
    layout.add(new Option(label, bits, false, selected === bits));
  const values = [
    "showLeft",
    "rateHz",
    "showRight",
    "satellites",
    "speed",
    "volts",
    "passes",
    "hdopField",
    "hAccField",
  ];
  const fields = ["slotLeft", "slotMiddle", "slotRight"].map((key, index) => {
    const select = el("select", { name: key });
    const code = ((s.display >> (10 + 3 * index)) & 7) | (((s.display >> (22 + index)) & 1) << 3);
    values.forEach((v, i) =>
      select.add(new Option(t(v), i + 1, false, (code || index + 1) === i + 1)),
    );
    return select;
  });
  const live = el(
    "div",
    {},
    ...fields.map((field) => el("label", {}, t(field.name), field)),
  );
  const flags = {
    invert: 64,
    flip: 128,
    autoContrast: 1 << 19,
    dimStopped: 1 << 20,
    pixelShift: 1 << 21,
    hideStatus: 1 << 25,
  };
  const f = settingsForm(
    "display",
    preview.node,
    toggle,
    hint("simulated"),
    displayLegend(),
    el("label", {}, t("rideMode"), layout),
    live,
    ...Object.entries(flags).map(([k, v]) => check(k, s.display & v)),
  );
  function bits() {
    let mask = +layout.value;
    fields.forEach((field, i) => {
      const code = +field.value === i + 1 ? 0 : +field.value;
      mask |= (code & 7) << (10 + 3 * i);
      mask |= (code >> 3) << (22 + i);
    });
    for (const [key, bit] of Object.entries(flags))
      if (f.elements[key].checked) mask |= bit;
    return mask;
  }
  function visibility() {
    live.hidden = +layout.value !== 528;
    f.elements.hideStatus.closest("label").hidden = +layout.value === 16;
  }
  visibility();
  function draw() {
    const mask = bits();
    return preview.load("display/preview?bits=" + mask + (stopped ? "&stand=1" : ""), mask);
  }
  let timer;
  f.onchange = (event) => {
    if (stopped && !["invert", "flip", "dimStopped"].includes(event.target.name)) {
      stopped = false;
      toggle.textContent = t("previewStand");
    }
    visibility();
    preview.invalidate();
    clearTimeout(timer);
    timer = setTimeout(() => draw().catch(report), 150);
  };
  signal.addEventListener("abort", () => clearTimeout(timer), { once: true });
  draw().catch(report);
  f.prepare = (data) => {
    data.bits = bits();
  };
  return f;
}
// Browser preferences only. Changing providers always resets tile consent.
const osm = {
  base: "https://tile.openstreetmap.org",
  credit: "© OpenStreetMap contributors",
  link: "https://www.openstreetmap.org/copyright",
};
const cycleMap = {
  base: "https://api.thunderforest.com/cycle",
  credit: "Maps © Thunderforest",
  link: "https://www.thunderforest.com/",
  cycling: true,
};
function cycleKey() {
  try {
    return sessionStorage.getItem("obs.cycleKey") || "";
  } catch {
    return "";
  }
}
function tileSource() {
  if (prefs.get("cycling") === "yes") return cycleMap;
  const base = prefs.get("tileBase");
  return base ? { base, credit: prefs.get("tileCredit"), link: base } : osm;
}
// Never append the provider key to custom URLs or send it to the OBS.
function tileUrl(source, path) {
  const url = source.base + "/" + path + ".png";
  if (!source.cycling) return url;
  const key = cycleKey();
  return key && source.base === cycleMap.base ? url + "?apikey=" + encodeURIComponent(key) : "";
}
function forgetTiles() {
  prefs.set("tiles", "no");
  prefs.set("autoTiles", "no");
}
function allowTiles() {
  if (tileSource().cycling && !cycleKey()) {
    notice(t("keyNeeded"), true);
    return false;
  }
  if (prefs.get("tiles") === "yes") return true;
  if (!confirm(t("tileWarning") + " " + new URL(tileSource().base).host)) return false;
  prefs.set("tiles", "yes");
  return true;
}
function autoTiles() {
  return (
    prefs.get("tiles") === "yes" &&
    prefs.get("autoTiles") === "yes" &&
    (!tileSource().cycling || !!cycleKey())
  );
}
function allowRoads() {
  return prefs.get("roads") === "yes";
}
function mapSettings() {
  const source = tileSource();
  const tiles = check("autoTiles", autoTiles());
  const roads = check("rememberRoads", allowRoads());
  tiles.onchange = () => {
    const input = tiles.firstChild;
    if (input.checked && !allowTiles()) input.checked = false;
    prefs.set("autoTiles", input.checked ? "yes" : "no");
  };
  roads.onchange = () => {
    const input = roads.firstChild;
    if (input.checked && !confirm(t("roadWarning"))) input.checked = false;
    prefs.set("roads", input.checked ? "yes" : "no");
  };
  const provider = el(
    "select",
    { ariaLabel: t("tileSource") },
    new Option("OpenStreetMap", "osm"),
    new Option("OpenCycleMap · Thunderforest", "cycle"),
    new Option(t("customTiles"), "custom"),
  );
  provider.value = source === osm ? "osm" : source.cycling ? "cycle" : "custom";
  const custom = stack(
    hint("tileHelp"),
    field("tileBase", prefs.get("tileBase") || "", "url", {
      placeholder: osm.base,
      required: true,
    }),
    field("tileCredit", prefs.get("tileCredit") || "", "text", {
      maxLength: 100,
      required: true,
    }),
  );
  const key = field("cycleKey", "", "password", {
    autocomplete: "off",
    required: !cycleKey(),
    maxLength: 32,
  });
  const cycle = stack(
    hint("keyHelp"),
    key,
    external("Thunderforest", "https://www.thunderforest.com/docs/apikeys/"),
  );
  const form = el(
    "form",
    {},
    title("tileSource"),
    provider,
    cycle,
    custom,
    el("button", { type: "submit" }, t("save")),
  );
  function fields() {
    cycle.hidden = provider.value !== "cycle";
    custom.hidden = provider.value !== "custom";
    for (const input of custom.querySelectorAll("input")) input.disabled = custom.hidden;
    key.lastChild.disabled = cycle.hidden;
  }
  fields();
  provider.onchange = fields;
  form.oninput = () => {
    dirty = true;
  };
  form.onsubmit = (e) => {
    e.preventDefault();
    let base = "";
    const credit = form.elements.tileCredit.value.trim();
    if (provider.value === "custom") {
      let url;
      try {
        url = new URL(form.elements.tileBase.value.trim());
      } catch {
        return notice(t("invalidTiles"), true);
      }
      if (
        url.protocol !== "https:" ||
        url.username ||
        url.password ||
        url.search ||
        url.hash ||
        url.origin === location.origin ||
        !credit
      )
        return notice(t("invalidTiles"), true);
      base = url.href.replace(/\/+$/, "");
    }
    const cycling = provider.value === "cycle";
    if (cycling) {
      const token = key.lastChild.value.trim() || cycleKey();
      if (!/^[a-zA-Z0-9]{32}$/.test(token)) return notice(t("keyNeeded"), true);
      try {
        sessionStorage.setItem("obs.cycleKey", token);
      } catch {
        return notice(t("keyNeeded"), true);
      }
    } else {
      try {
        sessionStorage.removeItem("obs.cycleKey");
      } catch {
        /* browser storage disabled */
      }
    }
    if (base !== (prefs.get("tileBase") || "") || cycling !== !!source.cycling) forgetTiles();
    prefs.set("cycling", cycling ? "yes" : "no");
    prefs.set("tileBase", base);
    prefs.set("tileCredit", base ? credit : "");
    dirty = false;
    view.replaceChildren();
    mapSettings();
    notice(t("saved"));
  };
  view.append(
    card(
      hint("browserMaps"),
      title("tilesLayer"),
      new URL(source.base).host,
      source.cycling && !cycleKey() ? hint("keyNeeded") : null,
      tiles,
      button("forgetTiles", () => {
        forgetTiles();
        tiles.firstChild.checked = false;
        notice(t("tilesForgotten"));
      }),
    ),
    card(title("roads"), roads, hint("roadWarning")),
    form,
    external("CyclOSM ↗", "https://www.cyclosm.org/"),
  );
}
function zoneMap(f, readonly = false) {
  const canvas = el("canvas", { width: 512, height: 384 });
  const source = tileSource();
  const ctx = canvas.getContext("2d");
  const coords = f.elements;
  // Start with a world view if neither the user nor the receiver supplied a center.
  let zoom = coords.lat.value && coords.lon.value ? 15 : 1,
    center;
  function draw() {
    if (center && !allowTiles()) return;
    const lat = +coords.lat.value,
      lon = +coords.lon.value;
    if (Math.abs(lat) > 85 || Math.abs(lon) > 180 || !coords.radius.checkValidity())
      throw Error("invalid");
    const scale = 256 * 2 ** zoom;
    const rad = (lat * Math.PI) / 180;
    const x = ((lon + 180) / 360) * scale - 256,
      y = ((1 - Math.asinh(Math.tan(rad)) / Math.PI) / 2) * scale - 192;
    center = { x, y, scale };
    const frame = center;
    ctx.clearRect(0, 0, 512, 384);
    for (let i = Math.floor(x / 256); i * 256 < x + 512; i++)
      for (let j = Math.floor(y / 256); j * 256 < y + 384; j++) {
        const img = new Image();
        img.referrerPolicy = "strict-origin";
        img.onload = () => {
          if (frame !== center) return;
          ctx.drawImage(img, i * 256 - x, j * 256 - y);
          if (!coords.lat.value || !coords.lon.value) return;
          ctx.beginPath();
          ctx.arc(
            256,
            192,
            readonly ? 7 : (+coords.radius.value * scale) / (40075017 * Math.cos(rad)),
            0,
            2 * Math.PI,
          );
          if (readonly) {
            ctx.fillStyle = "#0064bd";
            ctx.fill();
          }
          ctx.strokeStyle = readonly ? "#fff" : "#0064bd";
          ctx.lineWidth = 4;
          ctx.stroke();
        };
        img.onerror = () => {
          if (canvas.isConnected && frame === center) notice(t("tileError"));
        };
        const url = tileUrl(source, zoom + "/" + i + "/" + j);
        if (url) img.src = url;
      }
  }
  if (!readonly)
    canvas.onclick = (e) => {
      const { x, y, scale } = center;
      coords.lon.value = (
        ((x + (e.offsetX * 512) / canvas.clientWidth) / scale) * 360 -
        180
      ).toFixed(6);
      coords.lat.value = (
        (Math.atan(
          Math.sinh(Math.PI * (1 - (2 * (y + (e.offsetY * 384) / canvas.clientHeight)) / scale)),
        ) *
          180) /
        Math.PI
      ).toFixed(6);
      markEdited(f);
      draw();
    };
  const zoomBy = (n) => {
    zoom = Math.min(19, Math.max(1, zoom + n));
    draw();
  };
  draw();
  return stack(
    canvas,
    row(
      button("−", () => zoomBy(-1)),
      button("+", () => zoomBy(1)),
      button("refresh", draw),
      external(source.credit, source.link),
      source.cycling ? external(osm.credit, osm.link) : null,
    ),
  );
}
function privacySettings(s) {
  const mode = el("select", { name: "mode" });
  for (const [k, v] of [
    ["private", 1],
    ["noPosition", 2],
    ["always", 4],
  ])
    mode.add(new Option(t(k), v, false, (s.privacy & 7) === v));
  const f = settingsForm(
    "privacy",
    el("label", {}, t("mode"), mode),
    check("override", s.privacy & 8),
  );
  f.prepare = (data) => {
    data.bits = +data.mode | (data.override ? 8 : 0);
  };
  const zones = stack();
  const setup = stack(f);
  view.append(columns(setup, s.zones.length ? zones : null));
  for (let i = s.zones.length; i >= 0; --i) {
    const z = s.zones[i] || {};
    const area = indexed(
      "zone",
      i,
      i < s.zones.length,
      title(i === s.zones.length ? "addZone" : "zone"),
      numeric("lat", z.lat, -90, 90, "any"),
      numeric("lon", z.lon, -180, 180, "any"),
      numeric("radius", z.radius ?? 500, 1, 100000),
    );
    area.insertBefore(
      row(
        button("current", async () => {
          const g = await api("gps?log=0");
          if (!area.isConnected || area.inert) return;
          if (!g.Fix) throw Error("noFix");
          area.elements.lat.value = g.lat;
          area.elements.lon.value = g.lon;
          markEdited(area);
        }),
        button("tiles", (open) => {
          if (allowTiles()) {
            area.querySelector(".form-buttons").before(zoneMap(area));
            open.hidden = true;
          }
        }),
      ),
      area.lastChild,
    );
    if (i === s.zones.length) setup.append(area);
    else zones.prepend(area);
  }
}
function fileUpload(key, path, accept, after) {
  const fieldNode = field(key, "", "file", { accept }),
    progress = el("progress", { max: 1, hidden: true });
  return stack(
    fieldNode,
    button(key === "restore" ? "restore" : "install", async () => {
      const file = fieldNode.lastChild.files[0];
      if (!file) return;
      const warning =
        path === "/updatesd" && device.hardware === "Pro" ? t("proFirmware") + "\n" : "";
      if (!confirm(warning + t(key) + " · " + file.name + "?")) return;
      progress.hidden = false;
      try {
        await upload(path, file, progress);
        await after(file);
      } finally {
        progress.hidden = true;
        progress.value = 0;
      }
    }),
    progress,
  );
}
function backupSettings() {
  const reset = el(
    "form",
    {},
    title("reset"),
    ...["config", "flashConfig", "flashCert", "flash", "sdcard"].map((k) => check(k)),
  );
  reset.append(
    button(
      "reset",
      async () => {
        const data = Object.fromEntries(new FormData(reset));
        if (!Object.keys(data).length || !confirm(Object.keys(data).map(t).join("\n") + "?"))
          return;
        const result = await api("settings/reset", data);
        clearFiles();
        counts.clear();
        showTrackCount();
        reset.reset();
        notice(
          Object.entries(result)
            .map(([key, state]) => t(key) + " · " + t(state))
            .join(" / "),
          Object.values(result).includes("failed"),
        );
      },
      "danger",
    ),
  );
  view.append(
    columns(
      stack(
        card(
          hint("secretBackup"),
          link("download", "/settings/backup.json"),
          fileUpload("restore", "/api/v1/settings/restore", ".json", async () => {
            await navigate(true);
            notice(t("restored"));
          }),
        ),
        rebootButton(),
      ),
      reset,
    ),
  );
}
async function settings(section, signal) {
  if (section === "maps") return mapSettings();
  if (section === "backup") return backupSettings();
  const s = await api("settings");
  if (signal.aborted) return;
  switch (section) {
    case "portal": {
      const form = settingsForm(
        "portal",
        field("url", s.url, "url", { required: true }),
        field("token", "", "password", { autocomplete: "new-password" }),
        hint(s.tokenSet ? "keepToken" : "setup"),
        s.tokenSet ? check("clear") : null,
      );
      if (s.tokenSet)
        requireNewSecret(form, "token", (f) => f.url.value.replace(/\/+$/, "") !== s.url);
      view.append(
        form,
        row(
          button("check", async () => {
            if (dirty) throw Error("saveFirst");
            notice(t("checkingPortal"));
            try {
              const result = await portalRequest("portal/check", {});
              notice(t("reachable") + " " + result.version + " · " + t("notVerified"));
            } catch (e) {
              const key = "portal_" + e.message;
              const reason = t(key) !== key ? t(key) : t(e.message);
              notice(reason + (e.status ? " (HTTP " + e.status + ")" : ""), true);
            }
          }),
          external("openPortal", s.url),
          external(
            "portals",
            "https://forum.openbikesensor.org/t/uebersicht-verfuegbarer-portale/688",
          ),
        ),
      );
      break;
    }
    case "wifi": {
      const network = (w, i) => {
        const existing = i < s.wifi.length;
        const form = indexed(
          "wifi",
          i,
          existing,
          title(w.ssid || "addNetwork"),
          field("ssid", w.ssid, "text", { maxLength: 32, required: true }),
          field("password", "", "password", { autocomplete: "new-password" }),
          existing ? hint("keep") : null,
          existing ? check("clear") : null,
          check("trusted", w.trusted),
        );
        if (existing) requireNewSecret(form, "password", (f) => f.ssid.value !== w.ssid);
        return form;
      };
      const add = network({}, s.wifi.length);
      wifiScan(add, signal);
      view.append(
        hint("wifiWarning"),
        hint(s.ssid ? s.ssid + " · " + s.rssi + " dBm" : "—"),
        columns(add, s.wifi.length ? stack(...s.wifi.map(network)) : null),
      );
      break;
    }
    case "bike":
      view.append(bikeSettings(s, signal));
      break;
    case "display":
      view.append(displaySettings(s, signal));
      break;
    case "bluetooth":
      view.append(
        settingsForm(section, check("bluetooth", s.bluetooth), hint("bleMode")),
        accessorySettings(s),
        card(title("bleServices"), t("bleObs"), t("bleStandard"), t("bleHeart")),
      );
      break;
    case "privacy":
      privacySettings(s);
      break;
    case "security": {
      const fingerprint = (await api("device")).Fingerprint;
      if (signal.aborted) return;
      view.append(
        settingsForm(
          section,
          field("pin", "", "password", {
            required: true,
            pattern: "[0-9]{3,8}",
            inputMode: "numeric",
            autocomplete: "new-password",
          }),
        ),
        card(
          link("certificate", "/cert"),
          hint("fingerprint"),
          el(
            "code",
            { className: "fingerprint" },
            /^[0-9a-f]{64}$/i.test(fingerprint)
              ? fingerprint.match(/.{16}/g).join("\n")
              : fingerprint || "—",
          ),
          button(
            "renew",
            async () => {
              if (confirm(t("renewWarning"))) {
                await api("certificate/renew", {});
                notice(t("restartNeeded"));
              }
            },
            "danger",
          ),
        ),
      );
    }
  }
}

function wifiScan(form, signal) {
  const results = stack();
  const scan = button("scan", async () => {
    results.replaceChildren(hint("scanning"));
    try {
      const { networks } = await api("wifi/scan", {});
      if (signal.aborted) return;
      const select = el(
        "select",
        { ariaLabel: t("scan") },
        new Option(t("pickSSID"), ""),
        ...networks.map(({ ssid, rssi }) => new Option(ssid + " · " + rssi + " dBm", ssid)),
      );
      select.onchange = () => {
        if (!select.value) return;
        form.elements.ssid.value = select.value;
        form.elements.password.value = "";
        form.elements.trusted.checked = false;
        markEdited(form);
        form.elements.password.focus();
      };
      results.replaceChildren(networks.length ? select : hint("noNetworks"));
    } catch (e) {
      results.replaceChildren(hint("scanFailed"));
      report(e);
    }
  });
  form.querySelector("h2").after(scan, results);
}
