// The queue owns the connection until the entire body has been consumed.
let queue = Promise.resolve(),
  pending = 0;
const reads = new Map();
function serial(run) {
  pending++;
  const result = queue.then(run).finally(() => pending--);
  queue = result.catch(() => {});
  return result;
}
async function readBlob(response, progress) {
  const size = Number(
    response.headers.get("X-File-Size") || response.headers.get("Content-Length"),
  );
  if (!progress || !response.body) return response.blob();
  const reader = response.body.getReader();
  const parts = [];
  let received = 0,
    lastUpdate = -Infinity;
  while (true) {
    const { done, value } = await reader.read();
    if (done) break;
    parts.push(value);
    received += value.byteLength;
    const now = performance.now();
    if (now - lastUpdate >= 100 || received === size) {
      progress(received, size);
      lastUpdate = now;
    }
  }
  if (size && received !== size) throw Error("incomplete");
  return new Blob(parts);
}
function request(path, body = null, format = "auto", signal = current.signal, progress) {
  const key = path + "|" + format;
  if (!body && reads.get(key)?.signal === signal) return reads.get(key).result;
  const result = serial(async () => {
    for (let attempt = 0; ; attempt++) {
      if (!body) signal.throwIfAborted();
      const controller = new AbortController();
      const abort = () => controller.abort();
      // Cancel queued reads immediately. Drain in-flight API responses before
      // releasing the socket, even when navigation made the result obsolete.
      if (path.startsWith("/sd?")) signal.addEventListener("abort", abort, { once: true });
      const timeout = setTimeout(abort, body ? 180000 : path.startsWith("/sd?") ? 240000 : 20000);
      try {
        const options = {
          signal: controller.signal,
          headers: { Accept: "application/json" },
          redirect: "error",
        };
        if (body) {
          options.method = "POST";
          if (Object.keys(body).length) options.body = new URLSearchParams(body);
        }
        const response = await fetch(path, options);
        const json = response.headers.get("content-type")?.includes("application/json");
        if (!response.ok) {
          const problem = json
            ? await response.json()
            : { error: (await response.text()).slice(0, 120) };
          throw Object.assign(Error(problem.error || "HTTP " + response.status), {
            status: problem.status,
            httpStatus: response.status,
            server: response.headers.get("Server"),
          });
        }
        const result = await (format === "blob"
          ? readBlob(response, progress)
          : json
            ? response.json()
            : response.text());
        if (!body) signal.throwIfAborted();
        return result;
      } catch (e) {
        if (signal.aborted && !body) throw new DOMException("", "AbortError");
        if (body && (e instanceof TypeError || controller.signal.aborted)) throw Error("unknown");
        if (body || attempt || !(e instanceof TypeError))
          throw controller.signal.aborted ? Error("timeout") : e;
        await new Promise((resolve) => setTimeout(resolve, 300));
      } finally {
        clearTimeout(timeout);
        signal.removeEventListener("abort", abort);
      }
    }
  });
  if (!body) {
    reads.set(key, { signal, result });
    result
      .finally(() => {
        if (reads.get(key)?.result === result) reads.delete(key);
      })
      .catch(() => {});
  }
  return result;
}
const api = (path, body) => request("/api/v1/" + path, body);
// A portal operation temporarily closes the device server to free TLS memory.
// Never replay a POST. Only its read-only result may be retried.
async function portalRequest(path, body) {
  const signal = current.signal;
  const response = await api(path, body);
  if (!response.job) return response;
  const deadline = Date.now() + 180000;
  let delay = 1500;
  while (Date.now() < deadline) {
    await new Promise((resolve) => setTimeout(resolve, delay));
    signal.throwIfAborted();
    try {
      return await api("portal/result?" + new URLSearchParams({ job: response.job }));
    } catch (e) {
      if (e.httpStatus || e.name === "AbortError") throw e;
      delay = Math.min(delay * 2, 8000);
    }
  }
  throw Error("unknown");
}
function upload(path, file, progress) {
  return serial(
    () =>
      new Promise((resolve, reject) => {
        const xhr = new XMLHttpRequest(),
          data = new FormData();
        data.append("upload", file);
        xhr.open("POST", path);
        xhr.setRequestHeader("Accept", "application/json");
        xhr.timeout = 240000;
        xhr.upload.onprogress = (e) => {
          if (e.lengthComputable) progress.value = e.loaded / e.total;
        };
        xhr.onload = () => {
          if (xhr.status >= 200 && xhr.status < 300) return resolve();
          let message = xhr.responseText.slice(0, 120);
          if (xhr.getResponseHeader("Content-Type")?.includes("application/json")) {
            try {
              message = JSON.parse(xhr.responseText).error;
            } catch {
              message = "incomplete";
            }
          }
          reject(Error(message || "unknown"));
        };
        xhr.onerror = xhr.ontimeout = () => reject(Error("unknown"));
        xhr.send(data);
      }),
  );
}
const wideScreen = matchMedia("(min-width: 900px)");
function analyzer(kind, data, mount = view, parsing) {
  const frame = el("iframe", { title: t(kind), allowFullscreen: true });
  const signal = current.signal;
  return serial(
    () =>
      new Promise((resolve, reject) => {
        signal.throwIfAborted();
        const timer = setTimeout(() => {
          frame.remove();
          reject(Error("timeout"));
        }, 30000);
        const done = () => {
          clearTimeout(timer);
          resolve();
        };
        signal.addEventListener("abort", done, { once: true });
        frame.onload = async () => {
          clearTimeout(timer);
          try {
            const child = frame.contentWindow;
            if (kind === "track") {
              const tool = child.OBSAnalyzer;
              parsing?.();
              await tool.loadText(data.text, data.name);
              if (signal.aborted) return;
              // Leave the loading and parsing progress visible until the ride is ready.
              if (!wideScreen.matches) setExpanded(true);
              if (tool.state.distance) {
                const metres = tool.state.connected.some(Boolean)
                  ? tool.state.distance.at(-1)
                  : null;
                distances.set(data.path, { size: data.size, metres });
              }
            } else if (data) child.loadObsCapture(data);
            resolve(child);
          } catch {
            reject(Error("incomplete"));
          }
        };
        frame.src = analyzers[kind] + (kind === "gps" ? "#obs-" + lang : "");
        function setExpanded(expanded) {
          pane.classList.toggle("expanded", expanded);
          toggle.textContent = t(expanded ? "collapse" : "expand");
        }
        const toggle = button("expand", () => setExpanded(!pane.classList.contains("expanded")));
        const pane = stack(row(toggle), frame);
        mount.append(pane);
      }),
  );
}
