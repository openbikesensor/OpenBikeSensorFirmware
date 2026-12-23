const gpsFiles = new Map([
  ["/current_14d.alp", "alpFile"],
  ["/current_14d.hdr", "alpHeader"],
  ["/current_14d.new", "alpTemp"],
  ["/aid_ini.ubx", "aidFile"],
]);
// The cache is tab-local. A refresh or file mutation discards both listings and estimates.
const trackFolders = new Map([
  ["/", "new"],
  ["/uploaded", "uploaded"],
  ["/trash", "trash"],
]);
const counts = new Map();
function showTrackCount() {
  const count = counts.get("/");
  const badge = $("#track-count");
  badge.hidden = !count;
  badge.textContent = count > 99 ? ":)" : String(count || 0);
  badge.title = badge.ariaLabel = t("pendingTracks") + " " + (count || 0);
  for (const chip of view.querySelectorAll(".folder-count")) {
    const n = counts.get(chip.dataset.path);
    chip.hidden = n == null;
    chip.textContent = n > 99 ? ":)" : String(n ?? "");
    chip.title = chip.ariaLabel = String(n ?? "");
  }
}
function movedTrack(file, action) {
  if (!isTrack(file.name) || file.name.startsWith(".")) return;
  const from = file.path.slice(0, file.path.lastIndexOf("/")) || "/";
  const to = { restore: "/", trash: "/trash", upload: "/uploaded" }[action];
  if (from === to) return;
  if (counts.has(from)) counts.set(from, Math.max(0, counts.get(from) - 1));
  if (counts.has(to)) counts.set(to, counts.get(to) + 1);
  showTrackCount();
}
const directories = new Map();
const distances = new Map();
function clearFiles() {
  directories.clear();
  distances.clear();
}
function distanceLabel(file) {
  const d = distances.get(file.path);
  if (!d || d.size !== file.size) return bytes(file.size);
  if (d.headerOnly) return bytes(file.size) + " · " + t("headerOnly");
  const metres = d.metres;
  const length =
    metres == null
      ? t("noDistance")
      : new Intl.NumberFormat(lang, {
          style: "unit",
          unit: metres < 1000 ? "meter" : "kilometer",
          maximumFractionDigits: metres < 1000 ? 0 : 1,
        }).format(metres < 1000 ? metres : metres / 1000);
  return bytes(file.size) + " · " + length;
}
// Fast estimate for small CSVs only. Like the analyzer, skip private points,
// gaps over 2.5 seconds and impossible jumps above 100 km/h.
function estimateDistance(text) {
  let header,
    prev,
    total = null;
  const rad = Math.PI / 180;
  for (const line of text.split(/\r?\n/)) {
    const row = line.split(";");
    if (row[0] === "Date") {
      header = ["Millis", "Latitude", "Longitude", "Invalid", "InsidePrivacyArea"].map((k) =>
        row.indexOf(k),
      );
      if (header.includes(-1)) return null;
      prev = null;
      continue;
    }
    if (!header) continue;
    const [ms, lat, lon, invalid, privateArea] = header.map((i) =>
      row[i]?.trim() ? Number(row[i]) : NaN,
    );
    if (
      ![ms, lat, lon].every(Number.isFinite) ||
      Math.abs(lat) > 90 ||
      Math.abs(lon) > 180 ||
      invalid !== 0 ||
      privateArea !== 0 ||
      (!lat && !lon)
    ) {
      prev = null;
      continue;
    }
    if (prev && ms > prev.ms && ms - prev.ms <= 2500) {
      const m =
        6371008.8 * rad * Math.hypot(lat - prev.lat, (lon - prev.lon) * Math.cos(lat * rad));
      if (m * 3600 <= 100 * (ms - prev.ms)) total = (total ?? 0) + m;
    }
    prev = { ms, lat, lon };
  }
  return total;
}
const sdPath = (path) => "/sd?" + new URLSearchParams({ path });
const bytes = (n) =>
  new Intl.NumberFormat(lang, { maximumFractionDigits: 1 }).format(n / 1024) + " KiB";
const isTrack = (path) => path.endsWith(".obsdata.csv");
// OBS writes one metadata line and a column line. No GPS fix is not evidence
// of an empty ride. Reject even a partial data row or an incomplete header.
function headerOnly(text) {
  if (text.length > 4096) return false;
  const lines = text.split(/\r?\n/);
  if (lines.at(-1) === "") lines.pop();
  if (lines.length !== 2 || !/^OBSDataFormat=\d+&/.test(lines[0])) return false;
  const count = Number(new URLSearchParams(lines[0]).get("MaximumMeasurementsPerLine"));
  if (!Number.isInteger(count) || count < 1 || count > 100) return false;
  // Match the complete column line written by src/writer.cpp.
  const columns =
    "Date;Time;Millis;Comment;Latitude;Longitude;Altitude;Course;Speed;HDOP;Satellites;" +
    "BatteryLevel;Left;Right;Confirmed;Marked;Invalid;InsidePrivacyArea;Factor;Measurements;";
  if (!lines[1].startsWith(columns)) return false;
  const fields = lines[1].slice(columns.length).split(";");
  if (fields.length !== count * 3) return false;
  for (let i = 1; i <= count; i++) {
    const j = (i - 1) * 3;
    if (fields[j] !== "Tms" + i || fields[j + 1] !== "Lus" + i || fields[j + 2] !== "Rus" + i)
      return false;
  }
  return true;
}
async function findEmptyTracks(files, content, signal) {
  // Current OBS headers are about 1 KiB. Always verify the full candidate on SD.
  const candidates = files.filter((f) => f.size > 0 && f.size <= 4096);
  const matches = [];
  const progress = fileProgress("checkingTracks");
  let cancelled = false;
  progress.node.append(
    button("cancel", () => {
      cancelled = true;
    }),
  );
  view.prepend(progress.node);
  content.inert = true;
  progress.node.scrollIntoView({ block: "nearest" });
  try {
    for (const [i, file] of candidates.entries()) {
      progress.show("checkingTracks", i, candidates.length, i + 1 + "/" + candidates.length);
      const blob = await request(sdPath(file.path), null, "blob", signal);
      if (blob.size !== file.size) throw Error("incomplete");
      const text = await blob.text();
      if (cancelled || signal.aborted) return;
      if (headerOnly(text)) matches.push(file);
    }
    return matches;
  } finally {
    content.inert = false;
    progress.node.remove();
  }
}
function trackTime(name) {
  const match = /^(\d{4}-\d{2}-\d{2})T(\d{2})\.(\d{2})\.(\d{2})-/.exec(name);
  if (!match) return name;
  const date = new Date(match[1] + "T" + match.slice(2).join(":") + "Z");
  return isNaN(date)
    ? name
    : new Intl.DateTimeFormat(lang, {
        dateStyle: "medium",
        timeStyle: "short",
      }).format(date);
}
function tarHeader(name, size) {
  const header = new Uint8Array(512);
  const put = (offset, value) => header.set(new TextEncoder().encode(value), offset);
  const oct = (n, len) => n.toString(8).padStart(len - 1, "0") + "\0";
  put(0, name);
  put(100, oct(420, 8));
  put(108, oct(0, 8));
  put(116, oct(0, 8));
  put(124, oct(size, 12));
  put(136, oct(Math.floor(Date.now() / 1000), 12));
  put(148, "        0");
  put(257, "ustar\0" + "00");
  put(
    148,
    oct(
      header.reduce((sum, n) => sum + n, 0),
      7,
    ) + " ",
  );
  return header;
}
function fileProgress(key) {
  const label = el("span", { role: "status" }, t(key));
  const bar = el("progress", { ariaLabel: t(key) });
  const node = stack(label, bar);
  return {
    node,
    show(stage, done, total, detail = "") {
      label.textContent = t(stage) + (detail ? " · " + detail : "");
      bar.ariaLabel = t(stage);
      if (total) {
        bar.max = total;
        bar.value = done;
      } else bar.removeAttribute("value");
    },
  };
}
async function archive(files, signal) {
  const progress = fileProgress("archive");
  view.prepend(progress.node);
  progress.node.scrollIntoView({ block: "nearest" });
  try {
    await pack(files, signal, progress);
  } finally {
    progress.node.remove();
  }
}
async function pack(files, signal, progress) {
  let parts = [],
    total = 0,
    index = 1;
  function flush() {
    if (!parts.length) return;
    download(
      new Blob([...parts, new Uint8Array(1024)], { type: "application/x-tar" }),
      "OBS-" + index++ + ".tar",
    );
    parts = [];
    total = 0;
  }
  for (const [i, file] of files.entries()) {
    signal.throwIfAborted();
    progress.show("archive", i, files.length, i + 1 + "/" + files.length);
    if (total + file.size + 2048 > 64 * 1024 * 1024) flush();
    if (file.size > 64 * 1024 * 1024 - 2048 || new TextEncoder().encode(file.name).length > 100) {
      view.prepend(link(file.name, sdPath(file.path)));
      continue;
    }
    const blob = await request(sdPath(file.path), null, "blob", signal, (done) =>
      progress.show(
        "archive",
        i + done / (file.size || 1),
        files.length,
        i + 1 + "/" + files.length + " · " + bytes(done),
      ),
    );
    if (blob.size !== file.size) throw Error("incomplete");
    const padding = new Uint8Array((512 - (blob.size % 512)) % 512);
    parts.push(tarHeader(file.name, blob.size), blob, padding);
    total += 512 + blob.size + padding.length;
  }
  flush();
}
async function runFiles(action, files, signal, refresh) {
  if (
    ["trash", "delete", "restore"].includes(action) &&
    !confirm(
      t(action === "trash" ? "moveTrash" : action === "restore" ? "restoreRoot" : action) +
        " (" +
        files.length +
        ")?",
    )
  )
    return;
  clearFiles();
  const results = card(
    title(action === "restore" ? "restoreRoot" : action === "trash" ? "moveTrash" : action),
  );
  let cancelled = false;
  const cancel = button("cancel", () => {
    cancelled = true;
  });
  results.append(cancel);
  view.prepend(results);
  for (const node of view.children) if (node !== results) node.inert = true;
  results.scrollIntoView();

  try {
    for (const [i, file] of files.entries()) {
      if (cancelled || signal.aborted) break;
      const line = stack(i + 1 + "/" + files.length + " · " + file.name);
      results.append(line);
      try {
        const data = { path: file.path, action };
        const r =
          action === "upload"
            ? await portalRequest("tracks/upload", data)
            : await api("files/action", data);
        line.append(t(r.moved === false ? "moveFailed" : "success"));
        if (r.moved !== false) movedTrack(file, action);
        if (r.location) {
          const a = external("openPortal", r.location);
          if (a) line.append(a);
        }
      } catch (e) {
        if (action === "upload" && ["HTTP 401", "HTTP 403"].includes(e.message)) {
          line.append(t("portalDenied") + " (" + e.message + ")");
          break;
        }
        line.append(t(e.message));
        if (e.message === "unknown") {
          counts.clear();
          showTrackCount();
          break;
        }
      }
    }
    if (!signal.aborted) await refresh();
  } finally {
    cancel.remove();

    if (!signal.aborted) for (const node of view.children) node.inert = false;
  }
}
function analyzeLink(path) {
  const source = location.hash.startsWith("#sd") ? "/sd" : "";
  return link("analyze", "#track/" + encodeURIComponent(path) + source);
}
function fileActions(files, signal, refresh) {
  const actions = el("div", { className: "actions" });
  const first = files[0];
  if (!first) return actions;
  const trash = first.path.startsWith("/trash/");
  const run = (action) => runFiles(action, files, signal, refresh);
  if (files.length === 1) {
    if (isTrack(first.name) && !location.hash.startsWith("#track/"))
      actions.append(analyzeLink(first.path));
    actions.append(link("download", sdPath(first.path)));
  } else actions.append(button("download", () => archive(files, signal)));
  if (
    device.portal &&
    !trash &&
    files.every((f) => isTrack(f.name) && /^\/[^/]+$|^\/uploaded\/[^/]+$/.test(f.path))
  )
    actions.append(
      button(
        first.path.startsWith("/uploaded/") ? "reupload" : "upload",
        () => run("upload"),
        "primary",
      ),
    );
  if (trash || first.path.startsWith("/uploaded/"))
    actions.append(button("restoreRoot", () => run("restore")));
  actions.append(
    button(trash ? "delete" : "moveTrash", () => run(trash ? "delete" : "trash"), "danger"),
  );
  return actions;
}
async function track(path, signal) {
  const file = { path, name: path.split("/").pop() };
  if (!isTrack(path) || !path.startsWith("/")) throw Error("invalid");
  const actions = fileActions([file], signal, () => {
    location.hash = "tracks";
  });
  const tools = details("trackActions", actions);
  tools.querySelector("summary").append(el("br"), hint(file.name));
  tools.open = matchMedia("(min-width: 900px)").matches;
  view.append(tools);
  const progress = fileProgress("readingTrack");
  view.append(progress.node);
  try {
    const blob = await request(sdPath(path), null, "blob", signal, (done, total) =>
      progress.show("readingTrack", done, total, bytes(done) + (total ? " / " + bytes(total) : "")),
    );
    const text = await blob.text();
    signal.throwIfAborted();
    progress.show("openingAnalyzer");
    await analyzer("track", { text, size: blob.size, name: file.name, path }, view, () =>
      progress.show("parsingTrack"),
    );
  } finally {
    progress.node.remove();
  }
}
async function fileBrowser(tracks, path, signal) {
  const content = stack();
  view.append(content);
  let hidden = false;
  const selected = new Set();
  const route = (dir) => "#" + (tracks ? "tracks" : "sd") + "/" + encodeURIComponent(dir);
  async function listing(dir) {
    const key = route(dir);
    const cached = directories.get(key);
    if (cached && Date.now() - cached.time < 60000) return cached.files;
    const files = [];
    const loading = el("div", { role: "status" }, t("loading"));
    content.replaceChildren(loading);
    for (let offset = 0; ; offset += 64) {
      signal.throwIfAborted();
      const page = await api(
        (tracks ? "tracks" : "files") + "?" + new URLSearchParams({ path: dir, offset }),
      );
      signal.throwIfAborted();
      if (page.error) {
        content.replaceChildren();
        throw Error(page.error);
      }
      for (const f of page.files)
        files.push({ ...f, path: (dir === "/" ? "" : dir) + "/" + f.name });
      if (!page.more) break;
      loading.textContent = t("loading") + " · " + files.length;
      // Keep the first page readable while the device scans the rest.
      if (!offset) {
        const preview = card();
        preview.className = "file-list";
        for (const file of files) {
          if (!hidden && file.name.startsWith(".")) continue;
          preview.append(
            el(
              "div",
              { className: "row file" },
              el("strong", {}, trackTime(file.name)),
              hint(bytes(file.size)),
              isTrack(file.name) ? analyzeLink(file.path) : null,
            ),
          );
        }
        content.replaceChildren(loading, preview);
      }
    }
    if (directories.size >= 12) directories.delete(directories.keys().next().value);
    directories.set(key, { time: Date.now(), files });
    if (trackFolders.has(dir)) {
      counts.set(
        dir,
        files.filter((f) => !f.dir && !f.name.startsWith(".") && isTrack(f.name)).length,
      );
      showTrackCount();
    }
    return files;
  }
  const lengths = check("lengths", tracks && prefs.get("lengths") !== "no");
  let timer, countTimer;
  // The visible folder already has an exact count. Avoid downloading other listings.
  async function fillCounts() {
    if (signal.aborted || document.hidden || pending || selected.size || content.inert) return;
    if (Array.from(trackFolders.keys()).every((dir) => counts.has(dir))) return;
    try {
      const totals = await api("tracks/counts?" + new URLSearchParams({ exclude: path }));
      if (signal.aborted || content.inert) return;
      for (const dir of trackFolders.keys())
        if (Number.isInteger(totals[dir])) counts.set(dir, totals[dir]);
      showTrackCount();
    } catch {
      /* Missing chips must not block track operations. */
    }
  }
  signal.addEventListener("abort", () => clearTimeout(countTimer));
  signal.addEventListener("abort", () => clearTimeout(timer));
  function showPending(label) {
    const status = label.dataset.estimate === "reading" ? "estimating" : "estimatePending";
    label.textContent =
      bytes(label.file.size) + (lengths.firstChild.checked ? " · " + t(status) : "");
  }
  async function estimate() {
    if (signal.aborted || !lengths.firstChild.checked) return;
    if (!pending && !document.hidden && !selected.size && !content.inert) {
      for (const label of content.querySelectorAll("[data-estimate=waiting]")) {
        const rect = label.getBoundingClientRect();
        if (rect.bottom < 0 || rect.top > innerHeight) continue;
        const file = label.file;
        label.dataset.estimate = "reading";
        showPending(label);
        try {
          const blob = await request(sdPath(file.path), null, "blob", signal);
          if (blob.size !== file.size) throw Error("incomplete");
          if (signal.aborted) return;
          const text = await blob.text();
          const metres = estimateDistance(text);
          if (!label.isConnected || signal.aborted) return;
          distances.set(file.path, { size: file.size, metres, headerOnly: headerOnly(text) });
        } catch {
          // A failed read must not leave the rest of the list waiting.
        } finally {
          delete label.dataset.estimate;
          label.textContent = distanceLabel(file);
        }
        break;
      }
    }
    schedule();
  }
  function schedule() {
    clearTimeout(timer);
    if (!signal.aborted && lengths.firstChild.checked && content.querySelector("[data-estimate]"))
      timer = setTimeout(estimate, 1500);
  }
  lengths.onchange = () => {
    prefs.set("lengths", lengths.firstChild.checked ? "yes" : "no");
    for (const label of content.querySelectorAll("[data-estimate]")) showPending(label);
    schedule();
  };
  async function load() {
    clearTimeout(timer);
    clearTimeout(countTimer);
    const files = await listing(path);
    if (signal.aborted) return;
    selected.clear();
    files.sort(
      (a, b) =>
        Number(b.dir) - Number(a.dir) || b.name.localeCompare(a.name, lang, { numeric: true }),
    );
    function render() {
      const visible = files.filter((f) => hidden || !f.name.startsWith("."));
      const regular = visible.filter((f) => !f.dir);
      const list = card(),
        side = el("aside"),
        choices = stack();
      list.className = "file-list";
      const all = button("selectAll", () => {
        const select = selected.size !== regular.length;
        selected.clear();
        if (select) for (const file of regular) selected.add(file);
        for (const input of list.querySelectorAll(".file input")) input.checked = select;
        choose();
      });
      const controls = row(
        button("refresh", async () => {
          clearFiles();
          counts.clear();
          showTrackCount();
          await load();
        }),
      );
      if (tracks) {
        if (!device.portal) controls.append(link("setup", "#portal"));
        if (path === "/" && regular.length && device.portal) {
          const uploadAll = button(
            t("uploadAll") + " (" + regular.length + ")",
            () => runFiles("upload", regular, signal, load),
            "primary",
          );
          controls.append(uploadAll);
        }
        const tabs = el("div", { className: "folders" });
        for (const [dir, key] of trackFolders) {
          const tab = link(key, route(dir), dir === path ? "button active" : "button");
          const chip = el("span", {
            className: "folder-count",
            hidden: true,
            role: "img",
          });
          chip.dataset.path = dir;
          tab.replaceChildren(el("span", {}, t(key)), chip);
          tabs.append(tab);
        }
        content.replaceChildren(controls, tabs);
        showTrackCount();
      } else {
        let dir = "";
        controls.append(link("SD", route("/")));
        for (const part of path.split("/").filter(Boolean)) {
          dir += "/" + part;
          controls.append(link(part, route(dir)));
        }
        const show = check("hidden", hidden);
        show.onchange = () => {
          hidden = !hidden;
          selected.clear();
          render();
        };
        content.replaceChildren(controls, show);
      }
      let empty;
      function choose() {
        if (empty) empty.disabled = selected.size > 0;
        const items = [...selected];
        all.textContent = t(items.length === regular.length ? "deselectAll" : "selectAll");
        choices.replaceChildren();
        side.replaceChildren();
        if (!items.length && regular.length) {
          const latest = regular[0];
          side.append(
            card(
              title(tracks ? "tracks" : "sd"),
              regular.length + " · " + bytes(regular.reduce((sum, f) => sum + f.size, 0)),
              hint("selectHelp"),
              latest.name,
              isTrack(latest.name) ? analyzeLink(latest.path) : null,
            ),
          );
        }
        if (items.length) {
          choices.append(fileActions(items, signal, load));
          side.append(
            card(
              title("selection"),
              items.length + " · " + bytes(items.reduce((sum, f) => sum + f.size, 0)),
              items[0].name,
            ),
          );
        }
      }
      if (regular.length) {
        const tools = row(all);
        if (tracks && path !== "/trash") {
          empty = button("selectEmpty", async () => {
            const matches = await findEmptyTracks(regular, content, signal);
            if (!matches) return;
            for (const file of matches) {
              selected.add(file);
              distances.set(file.path, { size: file.size, headerOnly: true });
            }
            render();
            notice(t("emptySelected") + " " + matches.length);
          });
          tools.append(empty);
        }
        list.append(tools);
      }
      if (!visible.length) list.append(hint("empty"));
      for (const f of visible) {
        if (f.dir) {
          list.append(link(f.name, route(f.path), "tile folder"));
          continue;
        }
        const input = el("input", {
          type: "checkbox",
          checked: selected.has(f),
          onchange() {
            if (this.checked) selected.add(f);
            else selected.delete(f);
            choose();
          },
        });
        const size = hint(distanceLabel(f));
        if (tracks && f.size <= 128 * 1024 && distances.get(f.path)?.size !== f.size) {
          size.dataset.estimate = "waiting";
          size.file = f;
          showPending(size);
        }
        const info = stack(el("strong", {}, trackTime(f.name)), size);
        const gpsFile = gpsFiles.get(f.path.toLowerCase());
        if (gpsFile) info.append(hint(gpsFile));
        const label = el("label", {}, input, info);
        list.append(
          el(
            "div",
            { className: "row file" },
            label,
            isTrack(f.name) ? analyzeLink(f.path) : link("download", sdPath(f.path)),
          ),
        );
      }
      choices.style.display = "contents";
      content.append(el("div", { className: "split" }, list, side), choices);
      if (tracks && regular.length) content.append(stack(lengths, hint("lengthHelp")));
      choose();
      schedule();
    }
    render();
    if (tracks) countTimer = setTimeout(fillCounts, 900);
  }
  await load();
}
