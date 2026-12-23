let device = {},
  current = new AbortController(),
  dirty = false,
  lastHash = "";
const menus = {
  settings: sections,
  more: ["device", "selftest", "sd", "gps", "serial", "bluetooth", "about"],
};
const nav = document.querySelector("nav");
function rideAcross(signal) {
  $("header").after($("#cyclist").content.cloneNode(true));
  const lane = $("#ride"),
    bike = lane.querySelector(".rider"),
    pause = lane.querySelector(".pause");
  const wheels = lane.querySelectorAll(".wheel"),
    frame = lane.querySelector(".frame"),
    leg = lane.querySelector(".leg");
  let x = 0,
    direction = 1,
    angle = 0,
    previous = 0,
    animation;
  let paused = matchMedia("(prefers-reduced-motion: reduce)").matches;
  function turn() {
    direction *= -1;
    frame.style.transform = "scaleX(" + direction + ")";
  }
  function draw(now) {
    const limit = Math.max(0, lane.clientWidth - bike.offsetWidth);
    const step = previous && !paused ? Math.min(50, now - previous) * 0.095 : 0;
    previous = now;
    const next = Math.min(limit, Math.max(0, x + direction * step));
    angle += (next - x) / 22;
    x = next;
    bike.style.transform = "translateX(" + x + "px)";
    for (const wheel of wheels)
      wheel.style.transform = "rotate(" + angle + "rad)";
    const crank = (angle * direction) / 2;
    leg.setAttribute(
      "d",
      "M46 32 L" +
        (65 + 4 * Math.cos(crank)) +
        " 46 L" +
        (58 + 8 * Math.cos(crank)) +
        " " +
        (65 + 8 * Math.sin(crank)),
    );
    if (limit && (direction > 0 ? x >= limit : x <= 0)) turn();
    if (!paused) animation = requestAnimationFrame(draw);
  }
  function play() {
    cancelAnimationFrame(animation);
    pause.ariaLabel = pause.title = t(paused ? "resumeRide" : "pauseRide");
    pause.textContent = paused ? "▶" : "Ⅱ";
    previous = 0;
    draw(performance.now());
  }
  bike.ariaLabel = bike.title = t("turnBike");
  bike.onclick = turn;
  pause.onclick = () => {
    paused = !paused;
    play();
  };
  signal.addEventListener(
    "abort",
    () => {
      cancelAnimationFrame(animation);
      lane.remove();
    },
    { once: true },
  );
  play();
}
function about() {
  rideAcross(current.signal);
  view.append(
    card(
      title("project"),
      t("thanks"),
      hint("OpenBikeSensor " + device.firmware),
      row(
        external("Website", "https://www.openbikesensor.org/"),
        external("docs", "https://www.openbikesensor.org/docs/"),
        external("forum", "https://forum.openbikesensor.org/"),
        external(
          "GitHub",
          "https://github.com/openbikesensor/OpenBikeSensorFirmware/issues",
        ),
      ),
    ),
    card(
      title("licenses"),
      "© OpenBikeSensor Contributors",
      external(
        "LGPL-3.0-or-later",
        "https://github.com/openbikesensor/OpenBikeSensorFirmware/blob/main/LICENSE",
      ),
      external(
        "Logo · Lukas Betzler",
        "https://github.com/turbo-distortion/OpenBikeSensor-Logo",
      ),
      hint("favicon"),
      external(
        "CC BY-SA 4.0",
        "https://creativecommons.org/licenses/by-sa/4.0/",
      ),
    ),
  );
}
const menuPaths = {
  tracks:
    "M6 17 Q22 17 12 12 T18 7 M6 20a3 3 0 1 0 0-6a3 3 0 1 0 0 6 M18 10a3 3 0 1 0 0-6a3 3 0 1 0 0 6",
  update: "M12 3v13m-5-5 5 5 5-5M4 16v5h16v-5",
  settings:
    "M3 7h3m4 0h11M3 17h11m4 0h3M8 5a2 2 0 1 0 0 4a2 2 0 1 0 0-4M16 15a2 2 0 1 0 0 4a2 2 0 1 0 0-4",
  more: "M4 12h1m6 0h1m6 0h1",

  selftest: "M5 4h14v17H5zM9 3h6v3H9zM8 13l3 3 5-6",
  serial: "M3 4h18v16H3zM6 9l3 3-3 3m6 0h5",
  device:
    "M6 6h12v12H6zM9 9h6v6H9zM9 3v3m6-3v3M9 18v3m6-3v3M3 9h3m-3 6h3m12-6h3m-3 6h3",
  sd: "M4 21V9l6-6h10v18zM12 6v3m4-3v3M8 16h8v5H8z",
  gps: "M12 4a8 8 0 1 0 0 16a8 8 0 1 0 0-16M12 2v4m0 12v4M2 12h4m12 0h4M12 10a2 2 0 1 0 0 4a2 2 0 1 0 0-4",
  bluetooth: "M6 6l12 12-6 4V2l6 4L6 18",
  about: "M12 2a10 10 0 1 0 0 20a10 10 0 1 0 0-20M12 11v6m0-10v.4",
  portal:
    "M7 18H6a4 4 0 0 1-1-8a7 7 0 0 1 14 1a3.5 3.5 0 0 1-1 7h-1M12 21V11m-4 4 4-4 4 4",
  wifi: "M2 8q10-9 20 0M5.5 12q6.5-6 13 0M9 16q3-3 6 0M12 19v.5",
  bike: "M5 13a4 4 0 1 0 0 8a4 4 0 1 0 0-8M19 13a4 4 0 1 0 0 8a4 4 0 1 0 0-8M5 17l4-9 3 9H5m7 0 5-9H9L8 5m-2 0h4m9 12L16 4h3",
  maps: "M2 6l7-3 6 3 7-3v15l-7 3-6-3-7 3zM9 3v15m6-12v15",
  privacy:
    "M12 22S4 14 4 10a8 8 0 0 1 16 0c0 4-8 12-8 12zM12 7a3 3 0 1 0 0 6a3 3 0 1 0 0-6",
  display: "M2 4h20v13H2zM12 17v3m-5 0h10M6 13V9m4 4V7m4 6v-2m4 2V8",
  backup: "M4 10a9 9 0 1 1 1 7M4 4v6h6M13 8v5l3 2",
  security: "M12 2l8 3v6q0 7-8 11-8-4-8-11V5zM8 12l3 3 5-6",
  original: "M13 5H3v16h16V11M10 14 21 3m-7 0h7v7",
  reboot: "M12 2v10M6 5a9 9 0 1 0 12 0",
};
function menuIcon(key) {
  const svg = document.createElementNS("http://www.w3.org/2000/svg", "svg");
  svg.setAttribute("viewBox", "0 0 24 24");
  svg.setAttribute("aria-hidden", "true");
  const path = document.createElementNS(svg.namespaceURI, "path");
  path.setAttribute("d", menuPaths[key]);
  svg.append(path);
  return el("span", { className: "nav-icon" }, svg);
}
function menu(key) {
  const tiles = menus[key].map((k) => {
    const origin = k === "bluetooth" && key === "settings" ? "/settings" : "";
    const a = link(k, "#" + k + origin, "tile");
    a.prepend(menuIcon(k));
    return a;
  });
  view.append(el("div", { className: "grid" }, ...tiles));
  if (key === "more") view.append(deviceActions());
}
function deviceActions() {
  const original = link("original", "/legacy/");
  original.prepend(menuIcon("original"));
  return row(original);
}
const powerButton = $("#power");
powerButton.append(menuIcon("reboot"));
powerButton.onclick = openPower;
function openPower() {
  if (dirty) return notice(t("saveFirst"), true);
  if (view.querySelector("[inert]")) return notice(t("powerBusy"), true);
  const dialog = el("dialog", { onclose: () => dialog.remove() });
  dialog.setAttribute("aria-labelledby", "powerTitle");
  const options = stack(el("h2", { id: "powerTitle" }, t("powerOptions")));
  for (const mode of ["server", "road", "off"]) {
    if (mode === "off" && device.variant !== "OBS Pro v2.1") continue;
    const label = mode + "Power";
    const action = button(
      label,
      async () => {
        if (!confirm(t(label) + "?")) return;
        options.inert = true;
        dialog.oncancel = (event) => event.preventDefault();
        try {
          await api("power", { mode });
          current.abort();
          powerButton.disabled = true;
          view.replaceChildren(el("p", {}, t(label + "Hint")));
          if (mode === "server")
            view.append(button("refresh", () => location.reload()));
          $("h1").textContent = t(label);
          notice();
          window.scrollTo(0, 0);
        } finally {
          dialog.close();
        }
      },
      mode === "off" ? "danger" : "",
    );
    options.append(stack(action, hint(label + "Hint")));
  }
  const cancel = button("cancel", () => dialog.close());
  cancel.autofocus = true;
  options.append(cancel);
  dialog.append(options);
  document.body.append(dialog);
  dialog.showModal();
}
function rebootButton() {
  const reboot = button("reboot", openPower);
  reboot.prepend(menuIcon("reboot"));
  return reboot;
}
function parentLink(page, arg, source) {
  const back = $(".parent-link");
  back.hidden = true;
  let key = sections.includes(page)
    ? "settings"
    : menus.more.includes(page)
      ? "more"
      : null;
  if (page === "bluetooth" && arg !== "settings") key = "more";
  let dir = "/";
  if (page === "track" || (page === "sd" && arg && arg !== "%2F")) {
    const path = decodeURIComponent(arg || "/");
    key = page === "sd" || source === "sd" ? "sd" : "tracks";
    dir = path.slice(0, path.lastIndexOf("/")) || "/";
  }
  if (!key) return;
  back.href = "#" + key + (dir === "/" ? "" : "/" + encodeURIComponent(dir));
  back.ariaLabel = back.title = t(key) + (dir === "/" ? "" : " · " + dir);
  back.hidden = false;
}
async function navigate(force = false) {
  if (dirty && !force && !confirm(t("discard"))) {
    history.replaceState(null, "", lastHash || "#tracks");
    return;
  }
  dirty = false;
  lastHash = location.hash;
  current.abort();
  current = new AbortController();
  const signal = current.signal;
  const [key, arg, source] = lastHash.slice(1).split("/");
  const page = key || "tracks";
  document.documentElement.lang = lang;
  powerButton.title = powerButton.ariaLabel = t("powerOptions");
  $("#language").textContent = lang === "en" ? "DE" : "EN";
  nav.replaceChildren();
  const active =
    page === "track"
      ? "tracks"
      : sections.includes(page) && (page !== "bluetooth" || arg === "settings")
        ? "settings"
        : page;
  for (const k of ["tracks", "update", "settings", "more", ...menus.more]) {
    const a = link(k, "#" + k, menus.more.includes(k) ? "desktop" : "");
    if (k === active) a.setAttribute("aria-current", "page");
    const icon = menuIcon(k);
    if (k === "update" || k === "tracks")
      icon.append(
        el("span", {
          id: k === "update" ? "badge" : "track-count",
          className: "counter",
          hidden: true,
          role: "img",
        }),
      );
    if (k === "settings" && t("settingsShort") !== t(k)) {
      a.replaceChildren(
        el("span", { className: "mobile" }, t("settingsShort")),
        el("span", { className: "desktop" }, t(k)),
      );
    }
    a.prepend(icon);
    nav.append(a);
  }
  nav.append(el("div", { className: "desktop" }, deviceActions()));
  $("#version").textContent = device.firmware
    ? device.hardware + " · " + device.firmware
    : "";
  $("#name").textContent = device.name || "OpenBikeSensor";
  $("h1").textContent = t(page);
  document.title = t(page) + " · OpenBikeSensor";
  $("h1").focus();
  window.scrollTo(0, 0);
  view.replaceChildren();
  updateBadge();
  showTrackCount();
  notice(t("loading"));
  try {
    parentLink(page, arg, source);
    if (!device.firmware || force) {
      const data = await api("status");
      if (signal.aborted) return;
      device = data;
      powerButton.disabled = false;
      $("#version").textContent = device.hardware + " · " + device.firmware;
      $("#name").textContent = device.name;
    }
    notice();
    if (Object.hasOwn(menus, page)) menu(page);
    else if (sections.includes(page)) await settings(page, signal);
    else if (page === "tracks" || page === "sd")
      await fileBrowser(
        page === "tracks",
        decodeURIComponent(arg || "/"),
        signal,
      );
    else if (page === "track") await track(decodeURIComponent(arg), signal);
    else if (page === "selftest") selfTest(signal);
    else if (page === "serial") view.append(captureControls(signal));
    else if (page === "gps") await gpsView(signal);
    else if (page === "device") await diagnostics(signal);
    else if (page === "about") about();
    else if (page === "update") await updates(signal);
    else location.hash = "tracks";
  } catch (e) {
    if (!signal.aborted) {
      report(e);
      view.append(button("retry", () => navigate(true)));
    }
  }
  if (!signal.aborted && device.firmware) dailyCheck();
}
$("#language").onclick = () => {
  if (dirty && !confirm(t("discard"))) return;
  lang = lang === "de" ? "en" : "de";
  prefs.set("language", lang);
  dirty = false;
  navigate().catch(report);
};
window.onhashchange = () => navigate();
window.onbeforeunload = (e) => {
  if (dirty) {
    e.preventDefault();
    e.returnValue = true;
  }
};
navigate().catch(report);
