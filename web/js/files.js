const sdPath = (path) => "/sd?" + new URLSearchParams({ path });
const bytes = (n) =>
  new Intl.NumberFormat(lang, { maximumFractionDigits: 1 }).format(n / 1024) + " KiB";
const isTrack = (path) => path.endsWith(".obsdata.csv");
function trackTime(name) {
  const match = /^(\d{4}-\d{2}-\d{2})T(\d{2})\.(\d{2})\.(\d{2})-/.exec(name);
  if (!match) return name;
  const date = new Date(match[1] + "T" + match.slice(2).join(":") + "Z");
  return isNaN(date)
    ? name
    : new Intl.DateTimeFormat(lang, { dateStyle: "medium", timeStyle: "short" }).format(date);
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
async function archive(files, signal) {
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
  for (const file of files) {
    signal.throwIfAborted();
    if (total + file.size + 2048 > 64 * 1024 * 1024) flush();
    if (file.size > 64 * 1024 * 1024 - 2048 || new TextEncoder().encode(file.name).length > 100) {
      view.prepend(link(file.name, sdPath(file.path)));
      continue;
    }
    const blob = await request(sdPath(file.path), null, "blob", signal);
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
        const r = await api(action === "upload" ? "tracks/upload" : "files/action", {
          path: file.path,
          action,
        });
        line.append(t(r.moved === false ? "moveFailed" : "success"));
        if (r.location) {
          const a = external("openPortal", r.location);
          if (a) line.append(a);
        }
      } catch (e) {
        line.append(t(e.message));
        if (e.message === "unknown") break;
      }
    }
    if (!signal.aborted) await refresh();
  } finally {
    cancel.remove();

    if (!signal.aborted) for (const node of view.children) node.inert = false;
  }
}
function fileActions(files, signal, refresh) {
  const actions = el("div", { className: "actions" });
  const first = files[0];
  if (!first) return actions;
  const trash = first.path.startsWith("/trash/");
  const run = (action) => runFiles(action, files, signal, refresh);
  if (files.length === 1) {
    if (isTrack(first.name) && !location.hash.startsWith("#track/"))
      actions.append(link("analyze", "#track/" + encodeURIComponent(first.path)));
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
  view.append(
    row(
      link(
        "back",
        path.startsWith("/uploaded/")
          ? "#tracks/%2Fuploaded"
          : path.startsWith("/trash/")
            ? "#tracks/%2Ftrash"
            : "#tracks",
      ),
      hint(file.name),
    ),
  );
  view.append(
    fileActions([file], signal, () => {
      location.hash = "tracks";
    }),
  );
  const text = await request(sdPath(path));
  if (!signal.aborted) await analyzer("track", { text, name: file.name });
}
async function fileBrowser(tracks, path, signal) {
  const content = stack();
  view.append(content);
  let hidden = false;
  const selected = new Set();
  const route = (dir) => "#" + (tracks ? "tracks" : "sd") + "/" + encodeURIComponent(dir);
  async function load() {
    const files = [];
    for (let offset = 0; ; offset += 64) {
      const page = await api(
        (tracks ? "tracks" : "files") + "?" + new URLSearchParams({ path, offset }),
      );
      if (signal.aborted) return;
      for (const f of page.files)
        files.push({ ...f, path: (path === "/" ? "" : path) + "/" + f.name });
      if (!page.more) break;
    }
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
      const all = check("selectAll");
      const controls = row();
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
        const tabs = row();
        for (const [dir, key] of [
          ["/", "new"],
          ["/uploaded", "uploaded"],
          ["/trash", "trash"],
        ])
          tabs.append(link(key, route(dir), dir === path ? "button active" : "button"));
        content.replaceChildren(controls, tabs);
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
      function choose() {
        const items = [...selected];
        all.firstChild.checked = !!items.length && items.length === regular.length;
        all.firstChild.indeterminate = !!items.length && !all.firstChild.checked;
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
              isTrack(latest.name)
                ? link("analyze", "#track/" + encodeURIComponent(latest.path))
                : null,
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
      all.onchange = () => {
        for (const f of regular)
          if (all.firstChild.checked) selected.add(f);
          else selected.delete(f);
        render();
      };
      if (regular.length) list.append(all);
      if (!visible.length) list.append(hint("empty"));
      for (const f of visible) {
        if (f.dir) {
          list.append(link(f.name, route(f.path), "tile"));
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
        const label = el(
          "label",
          {},
          input,
          stack(el("strong", {}, trackTime(f.name)), hint(bytes(f.size))),
        );
        list.append(
          el(
            "div",
            { className: "row file" },
            label,
            isTrack(f.name)
              ? link("analyze", "#track/" + encodeURIComponent(f.path))
              : link("download", sdPath(f.path)),
          ),
        );
      }
      choices.style.display = "contents";
      content.append(el("div", { className: "split" }, list, side), choices);
      choose();
    }
    render();
  }
  await load();
}
