/* Padre Lite + Optimizer v3 + Full Profiler (MAIN world, document_start)
 * - Duz acilista orijinal web deneyimi korunur; sadece telemetri susturulur.
 * - window.__PADRE_OPT__ (C++ CLI anahtarlarindan gelir) ile tum padre-optimizer
 *   ve profiler ozellikleri cakismasiz, tek WebSocket Proxy ile devreye girer.
 */
(() => {
  "use strict";
  const host = (location.hostname || "").toLowerCase();
  if (host !== "trade.padre.gg" && !host.endsWith(".padre.gg") && host !== "terminal.pump.fun") {
    return;
  }
  if (window !== window.top) return;
  if (window.__PADRE_LITE_LOADED__) return;
  window.__PADRE_LITE_LOADED__ = true;

  const opt = Object.assign({
    blockTelemetry: true,
    staticThumbs: false,
    perfCss: false,
    blockTwitter: false,
    blockChartPreload: false,
    hideBars: false,
    hideThumbs: false,
    batchMs: 0,
    profiler: false
  }, window.__PADRE_OPT__ || {});

  const onTrenches = () => {
    const p = location.pathname.toLowerCase();
    return p === "/trenches" || p.startsWith("/trenches/");
  };

  // --- Exact optimizer.css (yalnizca ilgili ozellik aktifse eklenir) ---
  const OPTIMIZER_CSS = `
html[data-po-bars] div[data-testid="top-bar"],
html[data-po-bars] [data-po-hide] { display: none !important; }
html[data-po-fit] body { margin: 0 !important; padding: 0 !important; overflow: hidden !important; }
html[data-po-fit] [data-po-shell] {
  position: static !important; margin: 0 !important; padding: 0 !important;
  transform: none !important; filter: none !important; perspective: none !important;
  contain: none !important; container-type: normal !important; will-change: auto !important;
}
html[data-po-fit] [data-po-tables] {
  position: fixed !important; inset: 0 !important; z-index: 1 !important;
  width: auto !important; height: auto !important; max-width: none !important; max-height: none !important;
  margin: 0 !important; padding: 4px !important; gap: 4px !important; box-sizing: border-box !important;
  display: flex !important; flex-direction: row !important; align-items: stretch !important;
}
html[data-po-fit] [data-po-tables] > div[class*="_mainStack_"] {
  flex: 1 1 0% !important; min-width: 0 !important; min-height: 0 !important;
  height: 100% !important; max-height: none !important; margin: 0 !important;
}
html[data-po-fit] [data-po-tables] > div[class*="_mainStack_"] > div[class*="_wrapper_"] {
  flex: 0 0 auto !important;
}
html[data-po-fit] [data-po-tables] > div[class*="_mainStack_"] > div[class*="_col_"]:not([class*="_wrapper_"]) {
  flex: 1 1 0% !important; min-height: 0 !important; height: auto !important;
  max-height: none !important; contain: layout style;
}
html[data-po-fit] [data-po-buy] {
  height: 22px !important; min-height: 0 !important; width: auto !important; min-width: 0 !important;
  padding: 0 6px !important; gap: 2px !important; font-size: 11px !important;
}
html[data-po-perf] *, html[data-po-perf] *::before, html[data-po-perf] *::after {
  animation-duration: 0.001ms !important; animation-delay: 0ms !important;
  animation-iteration-count: 1 !important; transition-duration: 0.001ms !important;
  transition-delay: 0ms !important; scroll-behavior: auto !important;
  backdrop-filter: none !important; -webkit-backdrop-filter: none !important;
}
html[data-po-nothumbs] img[src*="thumbnails.padre.gg"] { display: none !important; }
`;

  // --- Yardimcilar ---
  const round = (n, d = 1) => (Number.isFinite(n) ? Math.round(n * (10 ** d)) / (10 ** d) : 0);

  function normalizeEndpoint(rawUrl) {
    if (!rawUrl || typeof rawUrl !== "string") return { host: "unknown", key: "unknown" };
    if (rawUrl.startsWith("data:")) return { host: "data", key: "data:" + rawUrl.slice(5, 28) };
    if (rawUrl.startsWith("blob:")) return { host: "blob", key: "blob:" };
    try {
      const u = new URL(rawUrl, location.href);
      const cleanedPath = u.pathname.split("/").map((seg) => {
        if (!seg) return seg;
        if (/^[0-9a-f]{8}-[0-9a-f]{4}-[0-9a-f]{4}-[0-9a-f]{4}-[0-9a-f]{12}$/i.test(seg)) return ":uuid";
        if (/^\d{5,}$/.test(seg)) return ":num";
        if (seg.length >= 26 && /^[A-Za-z0-9_-]+$/.test(seg) && !seg.includes(".")) return ":id";
        return seg;
      }).join("/");
      const params = Array.from(new Set(Array.from(u.searchParams.keys()))).sort().slice(0, 10);
      return { host: u.host, key: `${u.protocol}//${u.host}${cleanedPath}${params.length ? "?" + params.join("&") : ""}` };
    } catch {
      return { host: "invalid", key: rawUrl.slice(0, 80) };
    }
  }

  function estimateSize(data) {
    if (data == null) return 0;
    if (typeof data === "string") return data.length;
    if (typeof ArrayBuffer !== "undefined" && data instanceof ArrayBuffer) return data.byteLength;
    if (ArrayBuffer.isView(data)) return data.byteLength;
    if (typeof Blob !== "undefined" && data instanceof Blob) return data.size;
    return 0;
  }

  function classifyWsMessage(data) {
    if (typeof data !== "string") {
      if (typeof Blob !== "undefined" && data instanceof Blob) return "binary:blob";
      if ((typeof ArrayBuffer !== "undefined" && data instanceof ArrayBuffer) || ArrayBuffer.isView(data)) return "binary:buf";
      return "other";
    }
    const head = data.slice(0, 200);
    const trimmed = head.trimStart();
    if (!trimmed) return "text:empty";
    if (trimmed === "ping" || trimmed === "pong" || trimmed === "h" || trimmed.length <= 8) return `text:${trimmed.slice(0, 8)}`;
    if (trimmed[0] === "{") {
      const m = head.match(/"(type|method|channel|event|topic|op|action|kind|subscription|e|t)"\s*:\s*"([^"]{1,36})"/i);
      if (m) return `${m[1].toLowerCase()}:${m[2]}`;
      const numM = head.match(/"(type|op|code|id)"\s*:\s*(\d{1,6})/i);
      if (numM) return `${numM[1].toLowerCase()}:${numM[2]}`;
      const keys = [];
      const keyRe = /"([A-Za-z0-9_-]{1,22})"\s*:/g;
      let km;
      while ((km = keyRe.exec(head)) && keys.length < 3) keys.push(km[1]);
      return keys.length ? `json:{${keys.join(",")}}` : "json:object";
    }
    if (trimmed[0] === "[") return "json:array";
    return "text:other";
  }

  function domSig(node) {
    const el = node && node.nodeType === 1 ? node : node && node.parentElement;
    if (!el || !el.tagName) return "unknown";
    const tag = el.tagName.toLowerCase();
    const tid = el.getAttribute && el.getAttribute("data-testid");
    if (tid) return `${tag}[data-testid="${tid.slice(0, 32)}"]`;
    let cls = "";
    if (typeof el.className === "string" && el.className.trim()) {
      cls = el.className.trim().split(/\s+/).slice(0, 2).map((c) => {
        const m = c.match(/^(_[A-Za-z0-9-]+_)[A-Za-z0-9]{4,}_[0-9]+$/);
        return m ? m[1] : c.slice(0, 24);
      }).join(".");
    }
    return cls ? `${tag}.${cls}` : tag;
  }

  const MAX_MAP_KEYS = 250;
  function bumpMap(map, key, createFn, updateFn, max = MAX_MAP_KEYS) {
    let entry = map.get(key);
    if (!entry) {
      if (map.size >= max) { key = "[other]"; entry = map.get(key); }
      if (!entry) { entry = createFn(key); map.set(key, entry); }
    }
    updateFn(entry);
    return entry;
  }
  const topSorted = (map, field, limit = 25) =>
    Array.from(map.values()).sort((a, b) => (b[field] || 0) - (a[field] || 0)).slice(0, limit);

  // --- Telemetri & Twitter eslesmesi (optimizer.js + ekstra RUM domainleri) ---
  let blockedTelemetryCount = 0;
  let blockedTwitterCount = 0;

  function matchTelemetryStub(rawUrl) {
    if (!opt.blockTelemetry || !rawUrl) return null;
    try {
      const u = new URL(String(rawUrl), location.href);
      const h = u.hostname.toLowerCase();
      const p = u.pathname.toLowerCase();
      if (h === "dd.padre.gg" || h === "datadoghq.com" || h.endsWith(".datadoghq.com") ||
          h.endsWith(".datadoghq.eu") || h.endsWith(".datadoghq-browser-agent.com")) {
        return { status: 202, body: "", ct: "text/plain" };
      }
      if (h === "mixpanel.com" || h.endsWith(".mixpanel.com")) {
        return { status: 200, body: "1", ct: "text/plain" };
      }
      if ((h === "trade.padre.gg" || h === "terminal.pump.fun") &&
          (p === "/cdn-cgi/rum" || p === "/frontend-logs" || p.startsWith("/frontend-logs/") ||
           p.startsWith("/token-interactions/hover"))) {
        return { status: 204, body: null, ct: "" };
      }
      if (h === "static.cloudflareinsights.com" ||
          /(^|\.)(google-analytics\.com|analytics\.google\.com|googletagmanager\.com|amplitude\.com|posthog\.com|sentry\.io|hotjar\.com|segment\.io|segment\.com)$/.test(h)) {
        return { status: 204, body: null, ct: "" };
      }
    } catch {}
    return null;
  }

  function isBlockedTwitter(rawUrl) {
    if (!opt.blockTwitter || !rawUrl || !onTrenches()) return false;
    try {
      const hit = new URL(String(rawUrl), location.href).hostname.toLowerCase() === "twitter-public.padre.gg";
      if (hit) blockedTwitterCount++;
      return hit;
    } catch { return false; }
  }

  // --- Profiler veri yapilari (opt.profiler === false ise SIFIR yuk) ---
  const P = opt.profiler ? {
    startedAt: performance.now(),
    startedIso: new Date().toISOString(),
    paused: false,
    routeHistory: [],
    httpStats: new Map(),
    wsRecords: [],
    esRecords: [],
    workerStats: new Map(),
    resourceStats: new Map(),
    resourceByType: new Map(),
    loafScripts: new Map(),
    mutationTargets: new Map(),
    longTaskAttributions: new Map(),
    wsSeq: 0, esSeq: 0, clsScore: 0, clsCount: 0,
    longTask: { count: 0, totalMs: 0, maxMs: 0 },
    loaf: { count: 0, totalMs: 0, blockingMs: 0, maxMs: 0 },
    mutations: { total: 0, childList: 0, attributes: 0, characterData: 0, batches: 0 },
    frames: { count: 0, over33ms: 0, over50ms: 0, over100ms: 0, maxMs: 0, activeMs: 0 },
    lastFrameTs: 0
  } : null;

  const pOff = () => !P || P.paused;
  const elapsedSecRaw = () => Math.max(0.001, (performance.now() - P.startedAt) / 1000);
  const elapsedSec = () => round(elapsedSecRaw(), 1);

  function recordRoute() {
    if (!P) return;
    const p = location.pathname || "/";
    const last = P.routeHistory[P.routeHistory.length - 1];
    if (last && last.path === p) return;
    P.routeHistory.push({ path: p, atSec: elapsedSec() });
    if (P.routeHistory.length > 30) P.routeHistory.shift();
  }
  recordRoute();

  function recordHttp(api, mapKey, hostName, method, endpoint, status, durMs, bytes, failed) {
    if (pOff()) return;
    bumpMap(
      P.httpStats, `${api}:${mapKey}`,
      (k) => ({ api, host: k === "[other]" ? "other" : hostName, method: k === "[other]" ? "*" : method,
                endpoint: k === "[other]" ? "[other]" : endpoint, count: 0, errors: 0, lastStatus: 0,
                totalMs: 0, maxMs: 0, totalBytes: 0 }),
      (s) => {
        s.count++;
        if (failed || status >= 400) s.errors++;
        s.lastStatus = status;
        s.totalMs += durMs || 0;
        if (durMs > s.maxMs) s.maxMs = durMs;
        s.totalBytes += bytes || 0;
      }
    );
  }

  // --- 1) Chart preload bekletme (optimizer.js ile birebir) ---
  const CHART_RE = /charting_library/i;
  const heldCharts = new Set();

  function holdChart(node) {
    if (!opt.blockChartPreload || !node || node.nodeType !== 1 || !onTrenches()) return;
    const tag = node.tagName;
    if (tag !== "SCRIPT" && tag !== "LINK" && tag !== "IFRAME") return;
    const attr = tag === "LINK" ? "href" : "src";
    const url = node.getAttribute(attr) || "";
    if (!CHART_RE.test(url)) return;
    if (tag === "SCRIPT") {
      heldCharts.add({ node, type: node.getAttribute("type") });
      node.setAttribute("type", "text/po-held");
    } else if (tag === "LINK") {
      heldCharts.add({ node, rel: node.getAttribute("rel") });
      node.setAttribute("rel", "po-held");
    } else {
      heldCharts.add({ node, src: url });
      node.removeAttribute("src");
    }
  }

  function releaseCharts() {
    for (const h of [...heldCharts]) {
      heldCharts.delete(h);
      const node = h.node;
      if (node.tagName === "LINK") node.setAttribute("rel", h.rel || "");
      else if (node.tagName === "IFRAME") node.setAttribute("src", h.src);
      else {
        const s = document.createElement("script");
        for (const a of Array.from(node.attributes)) {
          if (a.name !== "type") s.setAttribute(a.name, a.value);
        }
        if (h.type) s.setAttribute("type", h.type);
        if (node.nonce) s.nonce = node.nonce;
        s.async = node.async;
        s.onload = () => node.dispatchEvent(new Event("load"));
        s.onerror = () => node.dispatchEvent(new Event("error"));
        (document.head || document.documentElement).appendChild(s);
      }
    }
  }

  if (opt.blockChartPreload) {
    for (const [proto, name] of [[Node.prototype, "appendChild"], [Node.prototype, "insertBefore"], [Element.prototype, "append"]]) {
      const orig = proto[name];
      proto[name] = function (...args) {
        if (name === "append") args.forEach(holdChart);
        else holdChart(args[0]);
        return orig.apply(this, args);
      };
    }
  }

  // --- 2) Static thumbs rewrite (background.js Cloudflare regex ile birebir) ---
  const CF_ANIM_RE = /^https:\/\/trade\.padre\.gg\/cdn-cgi\/image\/width=\d+,height=\d+,([^/]*?)anim=true([^/]*)\/(.+)$/i;
  function rewriteStaticThumb(rawUrl) {
    if (!opt.staticThumbs || !onTrenches() || typeof rawUrl !== "string") return rawUrl;
    return rawUrl.replace(CF_ANIM_RE, "https://trade.padre.gg/cdn-cgi/image/width=64,height=64,$1anim=false$2/$3");
  }
  if (opt.staticThumbs) {
    const srcDesc = Object.getOwnPropertyDescriptor(HTMLImageElement.prototype, "src");
    if (srcDesc && srcDesc.set) {
      Object.defineProperty(HTMLImageElement.prototype, "src", {
        get: srcDesc.get,
        set(v) { return srcDesc.set.call(this, rewriteStaticThumb(v)); },
        configurable: true
      });
    }
    const origSetAttr = Element.prototype.setAttribute;
    Element.prototype.setAttribute = function (name, value) {
      if (this.tagName === "IMG" && typeof name === "string" && name.toLowerCase() === "src") {
        value = rewriteStaticThumb(value);
      }
      return origSetAttr.call(this, name, value);
    };
  }

  // --- 3) fetch / XHR / sendBeacon (telemetri + Twitter + Profiler) ---
  if (navigator && typeof navigator.sendBeacon === "function") {
    const origBeacon = navigator.sendBeacon.bind(navigator);
    navigator.sendBeacon = function (url, data) {
      if (matchTelemetryStub(url)) { blockedTelemetryCount++; return true; }
      return origBeacon(url, data);
    };
  }

  const origFetch = window.fetch;
  if (typeof origFetch === "function") {
    window.fetch = function (input, init) {
      let rawUrl = "";
      let method = "GET";
      try {
        if (typeof input === "string" || input instanceof URL) rawUrl = String(input);
        else if (input && typeof input.url === "string") {
          rawUrl = input.url;
          if (input.method) method = input.method;
        }
        if (init && init.method) method = init.method;
        method = String(method).toUpperCase();
      } catch {}

      const stub = matchTelemetryStub(rawUrl);
      if (stub) {
        blockedTelemetryCount++;
        const respInit = { status: stub.status };
        if (stub.ct) respInit.headers = { "content-type": stub.ct };
        return Promise.resolve(new Response(stub.body, respInit));
      }
      if (isBlockedTwitter(rawUrl)) return Promise.reject(new TypeError("Failed to fetch"));
      if (pOff()) return origFetch.apply(this, arguments);

      const start = performance.now();
      const info = normalizeEndpoint(rawUrl);
      const key = `${method} ${info.key}`;
      return origFetch.apply(this, arguments).then(
        (res) => {
          try {
            const cl = Number(res.headers && res.headers.get("content-length")) || 0;
            recordHttp("fetch", key, info.host, method, info.key, res.status, performance.now() - start, cl, false);
          } catch {}
          return res;
        },
        (err) => {
          try { recordHttp("fetch", key, info.host, method, info.key, 0, performance.now() - start, 0, true); } catch {}
          throw err;
        }
      );
    };
  }

  const xhrStubMap = new WeakMap();
  const xhrMetaMap = new WeakMap();
  const origXhrOpen = XMLHttpRequest.prototype.open;
  const origXhrSend = XMLHttpRequest.prototype.send;

  XMLHttpRequest.prototype.open = function (method, url) {
    try {
      const stub = matchTelemetryStub(url) || (isBlockedTwitter(url) ? { fail: true } : null);
      if (stub) xhrStubMap.set(this, stub);
      else xhrStubMap.delete(this);
      if (P) {
        xhrMetaMap.set(this, {
          method: String(method || "GET").toUpperCase(),
          info: normalizeEndpoint(String(url || "")),
          start: 0
        });
      }
    } catch {}
    return origXhrOpen.apply(this, arguments);
  };

  XMLHttpRequest.prototype.send = function () {
    const stub = xhrStubMap.get(this);
    if (stub && stub.fail) {
      queueMicrotask(() => {
        this.dispatchEvent(new Event("error"));
        this.dispatchEvent(new Event("loadend"));
      });
      return;
    }
    if (stub && opt.blockTelemetry) {
      blockedTelemetryCount++;
      const xhr = this;
      queueMicrotask(() => {
        try {
          Object.defineProperty(xhr, "readyState", { value: 4, configurable: true });
          Object.defineProperty(xhr, "status", { value: stub.status, configurable: true });
          Object.defineProperty(xhr, "statusText", { value: "OK", configurable: true });
          if (xhr.responseType === "" || xhr.responseType === "text") {
            const text = stub.body == null ? "" : stub.body;
            Object.defineProperty(xhr, "response", { value: text, configurable: true });
            Object.defineProperty(xhr, "responseText", { value: text, configurable: true });
          } else {
            Object.defineProperty(xhr, "response", { value: null, configurable: true });
          }
          xhr.dispatchEvent(new Event("readystatechange"));
          xhr.dispatchEvent(new Event("load"));
          xhr.dispatchEvent(new Event("loadend"));
        } catch {}
      });
      return;
    }
    const meta = xhrMetaMap.get(this);
    if (meta && !pOff()) {
      meta.start = performance.now();
      const xhr = this;
      xhr.addEventListener("loadend", () => {
        try {
          let bytes = Number(xhr.getResponseHeader("content-length")) || 0;
          if (!bytes) {
            if (typeof xhr.response === "string") bytes = xhr.response.length;
            else if (xhr.response && typeof xhr.response.byteLength === "number") bytes = xhr.response.byteLength;
          }
          recordHttp("xhr", `${meta.method} ${meta.info.key}`, meta.info.host, meta.method,
                     meta.info.key, xhr.status, performance.now() - meta.start, bytes,
                     xhr.status === 0 || xhr.status >= 400);
        } catch {}
      }, { once: true });
    }
    return origXhrSend.apply(this, arguments);
  };

  // --- 4) Tek birlesik WebSocket Proxy (Batching + Profiler) ---
  const batchMs = Number(opt.batchMs) || 0;
  let wsCount = 0;
  let flushCount = 0;
  let wsTimer = 0;
  const wsQueue = [];
  const replayed = new WeakSet();

  function flushWs() {
    clearTimeout(wsTimer);
    wsTimer = 0;
    if (!wsQueue.length) return;
    flushCount++;
    for (const [ws, ev] of wsQueue.splice(0)) {
      try {
        const copy = new MessageEvent("message", {
          data: ev.data,
          origin: ev.origin,
          lastEventId: ev.lastEventId
        });
        replayed.add(copy);
        ws.dispatchEvent(copy);
      } catch {}
    }
  }

  if ((batchMs > 0 || P) && typeof window.WebSocket === "function") {
    const OrigWS = window.WebSocket;
    const wsMetaMap = new WeakMap();
    const origWsSend = OrigWS.prototype.send;

    const addWsType = (meta, dir, data, bytes) => {
      bumpMap(
        meta.msgTypes, `${dir}:${classifyWsMessage(data)}`,
        (k) => ({ tag: k, count: 0, bytes: 0 }),
        (e) => { e.count++; e.bytes += bytes; },
        30
      );
    };

    if (P) {
      OrigWS.prototype.send = function (data) {
        const meta = wsMetaMap.get(this);
        if (meta && !pOff()) {
          try {
            const bytes = estimateSize(data);
            meta.sentCount++;
            meta.sentBytes += bytes;
            addWsType(meta, "out", data, bytes);
          } catch {}
        }
        return origWsSend.apply(this, arguments);
      };
    }

    window.WebSocket = new Proxy(OrigWS, {
      construct(target, args, newTarget) {
        const ws = Reflect.construct(target, args, newTarget);
        let meta = null;
        if (P) {
          try {
            const info = normalizeEndpoint(String(args[0] || ""));
            meta = {
              id: ++P.wsSeq, host: info.host, endpoint: info.key,
              openedAt: elapsedSec(), closedAt: null, closeCode: null,
              state: "connecting", recvCount: 0, recvBytes: 0,
              sentCount: 0, sentBytes: 0, errorCount: 0, maxMsgBytes: 0,
              msgTypes: new Map()
            };
            wsMetaMap.set(ws, meta);
            P.wsRecords.push(meta);
            if (P.wsRecords.length > 60) P.wsRecords.shift();
            ws.addEventListener("open", () => { meta.state = "open"; });
            ws.addEventListener("error", () => { meta.errorCount++; });
            ws.addEventListener("close", (ev) => {
              meta.state = "closed";
              meta.closedAt = elapsedSec();
              meta.closeCode = ev.code;
            });
          } catch {}
        }
        ws.addEventListener("message", (ev) => {
          if (replayed.has(ev)) return;
          wsCount++;
          if (meta && !pOff()) {
            const bytes = estimateSize(ev.data);
            meta.recvCount++;
            meta.recvBytes += bytes;
            if (bytes > meta.maxMsgBytes) meta.maxMsgBytes = bytes;
            addWsType(meta, "in", ev.data, bytes);
          }
          const active = batchMs > 0 && onTrenches();
          if (!active && !wsQueue.length) return;
          ev.stopImmediatePropagation();
          wsQueue.push([ws, ev]);
          if (!wsTimer) wsTimer = setTimeout(flushWs, batchMs);
        });
        if (batchMs > 0) ws.addEventListener("close", flushWs);
        return ws;
      }
    });
  }

  // --- 5) DOM isaretleme & CSS (bridge.js ile birebir) ---
  const needStyle = opt.perfCss || opt.hideBars || opt.hideThumbs;
  function applyDomFlags() {
    const root = document.documentElement;
    if (!root) return;
    const on = onTrenches();
    root.toggleAttribute("data-po-bars", on && opt.hideBars);
    root.toggleAttribute("data-po-perf", on && opt.perfCss);
    root.toggleAttribute("data-po-nothumbs", on && opt.hideThumbs);
  }
  function injectStyle() {
    if (!needStyle || document.getElementById("po-style")) return;
    const style = document.createElement("style");
    style.id = "po-style";
    style.textContent = OPTIMIZER_CSS;
    (document.head || document.documentElement).appendChild(style);
  }
  function mark() {
    if (!opt.hideBars) return;
    const root = document.documentElement;
    if (!root) return;
    const active = onTrenches();
    const stack = active && document.querySelector('div[class*="_mainStack_"]');
    const tables = stack && (stack.closest('div[class*="_tables_"]') || stack.parentElement);
    const fit = Boolean(tables);
    root.toggleAttribute("data-po-fit", fit);

    const shells = new Set();
    if (fit) {
      for (let el = tables.parentElement; el && el !== document.body && el !== root; el = el.parentElement) {
        shells.add(el);
      }
    }
    document.querySelectorAll("[data-po-shell]").forEach((el) => {
      if (!shells.has(el)) el.removeAttribute("data-po-shell");
    });
    shells.forEach((el) => el.setAttribute("data-po-shell", ""));

    if (!active) return;
    document.querySelector('div[class*="_headerContent_"] > div[class*="_controlRow_"]')
      ?.closest('div[class*="_headerContainer_"]')
      ?.setAttribute("data-po-hide", "");
    document.querySelector('#button-footer-wallet-select, button[aria-label="Bottom bar settings"]')
      ?.closest('div[class*="_wFull_"][class*="_py05_"]')
      ?.setAttribute("data-po-hide", "");
    if (!fit) return;
    tables.setAttribute("data-po-tables", "");
    tables.querySelectorAll("button:not([data-po-buy])").forEach((btn) => {
      if (/^\s*[\d.,]+\s*SOL\s*$/i.test(btn.textContent)) btn.setAttribute("data-po-buy", "");
    });
  }

  // SPA route kancasi
  function onRoute() {
    recordRoute();
    if (!onTrenches()) {
      releaseCharts();
      flushWs();
    }
    if (needStyle) { applyDomFlags(); mark(); }
  }
  if (opt.blockChartPreload || batchMs > 0 || needStyle || P) {
    for (const name of ["pushState", "replaceState"]) {
      const orig = history[name];
      if (typeof orig === "function") {
        history[name] = function (...args) {
          const ret = orig.apply(this, args);
          try { onRoute(); } catch {}
          return ret;
        };
      }
    }
    window.addEventListener("popstate", () => { try { onRoute(); } catch {} });
  }
  if (needStyle) {
    applyDomFlags();
    if (document.head || document.documentElement) injectStyle();
    document.addEventListener("DOMContentLoaded", () => { injectStyle(); applyDomFlags(); mark(); }, { once: true });
    if (opt.hideBars) setInterval(mark, 1000);
  }

  // --- 6) Tam Profiler (SSE, Worker, Resource, LongTask, LoAF, CLS, Mutation, FPS) ---
  if (P) {
    if (typeof window.EventSource === "function") {
      const OrigES = window.EventSource;
      window.EventSource = new Proxy(OrigES, {
        construct(target, args) {
          const es = Reflect.construct(target, args, target);
          try {
            const info = normalizeEndpoint(String(args[0] || ""));
            const meta = { id: ++P.esSeq, host: info.host, endpoint: info.key,
                           openedAt: elapsedSec(), msgCount: 0, msgBytes: 0, errorCount: 0 };
            P.esRecords.push(meta);
            if (P.esRecords.length > 30) P.esRecords.shift();
            es.addEventListener("error", () => { meta.errorCount++; });
            es.addEventListener("message", (ev) => {
              if (pOff()) return;
              meta.msgCount++;
              meta.msgBytes += estimateSize(ev.data);
            });
          } catch {}
          return es;
        }
      });
    }

    for (const wName of ["Worker", "SharedWorker"]) {
      const Orig = window[wName];
      if (typeof Orig !== "function") continue;
      window[wName] = new Proxy(Orig, {
        construct(target, args) {
          const inst = Reflect.construct(target, args, target);
          try {
            const raw = args[0] ? String(args[0]) : "";
            const info = raw.startsWith("blob:") ? { host: "blob", key: "blob:worker" } : normalizeEndpoint(raw);
            bumpMap(P.workerStats, `${wName}:${info.key}`,
              (k) => ({ kind: wName, script: k === "[other]" ? "[other]" : info.key, count: 0 }),
              (e) => { e.count++; }, 40);
          } catch {}
          return inst;
        }
      });
    }

    if (typeof PerformanceObserver === "function") {
      const supported = PerformanceObserver.supportedEntryTypes || [];
      const obs = (type, fn) => {
        if (!supported.includes(type)) return;
        try { new PerformanceObserver((list) => { if (!pOff()) fn(list.getEntries()); }).observe({ type, buffered: true }); } catch {}
      };
      obs("resource", (entries) => {
        for (const entry of entries) {
          const type = entry.initiatorType || "other";
          const info = normalizeEndpoint(entry.name || "");
          const transfer = entry.transferSize || 0;
          const decoded = entry.decodedBodySize || 0;
          const dur = entry.duration || 0;
          bumpMap(P.resourceByType, type,
            (k) => ({ type: k, count: 0, transferBytes: 0, decodedBytes: 0, totalMs: 0 }),
            (e) => { e.count++; e.transferBytes += transfer; e.decodedBytes += decoded; e.totalMs += dur; }, 30);
          bumpMap(P.resourceStats, `${type}:${info.key}`,
            (k) => ({ type: k === "[other]" ? "other" : type, endpoint: k === "[other]" ? "[other]" : info.key,
                      count: 0, transferBytes: 0, decodedBytes: 0, totalMs: 0, maxMs: 0 }),
            (e) => { e.count++; e.transferBytes += transfer; e.decodedBytes += decoded; e.totalMs += dur; if (dur > e.maxMs) e.maxMs = dur; });
        }
      });
      obs("longtask", (entries) => {
        for (const entry of entries) {
          const d = entry.duration || 0;
          P.longTask.count++; P.longTask.totalMs += d; if (d > P.longTask.maxMs) P.longTask.maxMs = d;
          const attr = entry.attribution && entry.attribution[0];
          if (attr) {
            const src = attr.containerSrc ? normalizeEndpoint(attr.containerSrc).key : (attr.name || "self");
            bumpMap(P.longTaskAttributions, src, (k) => ({ source: k, count: 0, totalMs: 0 }),
              (e) => { e.count++; e.totalMs += d; }, 30);
          }
        }
      });
      obs("long-animation-frame", (entries) => {
        for (const entry of entries) {
          const d = entry.duration || 0;
          P.loaf.count++; P.loaf.totalMs += d; P.loaf.blockingMs += entry.blockingDuration || 0;
          if (d > P.loaf.maxMs) P.loaf.maxMs = d;
          const scripts = entry.scripts || [];
          for (let i = 0; i < scripts.length; i++) {
            const s = scripts[i];
            const src = s.sourceURL ? normalizeEndpoint(s.sourceURL).key : "(inline/unknown)";
            const fn = s.sourceFunctionName || "(anon)";
            const inv = s.invokerType || "unknown";
            bumpMap(P.loafScripts, `${src}::${fn}::${inv}`,
              (k) => ({ script: k === "[other]" ? "[other]" : src, fn: k === "[other]" ? "" : fn,
                        invoker: k === "[other]" ? "" : inv, count: 0, totalMs: 0, maxMs: 0 }),
              (e) => { const sd = s.duration || 0; e.count++; e.totalMs += sd; if (sd > e.maxMs) e.maxMs = sd; }, 120);
          }
        }
      });
      obs("layout-shift", (entries) => {
        for (const entry of entries) {
          if (!entry.hadRecentInput) { P.clsCount++; P.clsScore += entry.value || 0; }
        }
      });
    }

    let mutAttached = false;
    const mutObs = new MutationObserver((records) => {
      if (pOff()) return;
      P.mutations.batches++;
      P.mutations.total += records.length;
      const sampleLimit = Math.min(records.length, 25);
      for (let i = 0; i < records.length; i++) {
        const t = records[i].type;
        if (t === "childList") P.mutations.childList++;
        else if (t === "attributes") P.mutations.attributes++;
        else if (t === "characterData") P.mutations.characterData++;
        if (i < sampleLimit) {
          bumpMap(P.mutationTargets, domSig(records[i].target),
            (k) => ({ target: k, sampledHits: 0 }), (e) => { e.sampledHits++; }, 150);
        }
      }
    });
    const attachMut = () => {
      if (mutAttached) return;
      if (!document.documentElement) { setTimeout(attachMut, 50); return; }
      mutAttached = true;
      mutObs.observe(document.documentElement, { childList: true, subtree: true, attributes: true, characterData: true });
    };
    attachMut();

    document.addEventListener("visibilitychange", () => { P.lastFrameTs = 0; });
    const rafLoop = (ts) => {
      if (!pOff() && !document.hidden) {
        if (P.lastFrameTs > 0) {
          const dt = ts - P.lastFrameTs;
          if (dt > 0 && dt < 10000) {
            P.frames.count++; P.frames.activeMs += dt;
            if (dt > P.frames.maxMs) P.frames.maxMs = dt;
            if (dt > 33.4) P.frames.over33ms++;
            if (dt > 50) P.frames.over50ms++;
            if (dt > 100) P.frames.over100ms++;
          }
        }
        P.lastFrameTs = ts;
      } else P.lastFrameTs = 0;
      requestAnimationFrame(rafLoop);
    };
    requestAnimationFrame(rafLoop);

    const getWsTotals = () => {
      let active = 0, recvCount = 0, recvBytes = 0, sentCount = 0, sentBytes = 0;
      for (const w of P.wsRecords) {
        if (w.state === "open") active++;
        recvCount += w.recvCount; recvBytes += w.recvBytes;
        sentCount += w.sentCount; sentBytes += w.sentBytes;
      }
      return { total: P.wsRecords.length, active, recvCount, recvBytes, sentCount, sentBytes };
    };

    const summary = () => {
      const sec = elapsedSecRaw();
      const ws = getWsTotals();
      let httpCount = 0;
      for (const h of P.httpStats.values()) httpCount += h.count;
      return {
        ok: true, paused: P.paused, route: location.pathname, elapsedSec: round(sec, 1),
        blockedTelemetryCount, blockedTwitterCount, heldCharts: heldCharts.size,
        wsFramesRaw: wsCount, wsFlushes: flushCount,
        wsTotal: ws.total, wsActive: ws.active,
        wsMsgPerSec: round(ws.recvCount / sec, 1), wsKbPerSec: round(ws.recvBytes / 1024 / sec, 1),
        httpCount, httpPerSec: round(httpCount / sec, 2),
        avgFps: P.frames.activeMs > 500 ? round((P.frames.count / P.frames.activeMs) * 1000, 1) : 0,
        jankOver50ms: P.frames.over50ms, longTaskCount: P.longTask.count,
        longTaskMs: round(P.longTask.totalMs, 0), loafCount: P.loaf.count,
        loafBlockingMs: round(P.loaf.blockingMs, 0), mutPerSec: round(P.mutations.total / sec, 1)
      };
    };

    const report = () => {
      const sec = elapsedSecRaw();
      const wsTotals = getWsTotals();
      const formatHttp = (h) => ({
        api: h.api, method: h.method, endpoint: h.endpoint, count: h.count,
        perMin: round((h.count / sec) * 60, 1), errors: h.errors, lastStatus: h.lastStatus,
        totalMs: round(h.totalMs, 1), avgMs: h.count ? round(h.totalMs / h.count, 1) : 0,
        maxMs: round(h.maxMs, 1), totalKB: round(h.totalBytes / 1024, 1)
      });
      const formatRes = (r) => ({
        type: r.type, endpoint: r.endpoint, count: r.count,
        transferKB: round(r.transferBytes / 1024, 1), decodedKB: round(r.decodedBytes / 1024, 1),
        totalMs: round(r.totalMs, 1), maxMs: round(r.maxMs, 1)
      });
      return {
        ok: true,
        meta: {
          profilerVersion: "1.1.0", generatedAt: new Date().toISOString(), startedAt: P.startedIso,
          elapsedSec: round(sec, 1), paused: P.paused, origin: location.origin, pathname: location.pathname,
          routes: P.routeHistory.slice(),
          viewport: { w: window.innerWidth, h: window.innerHeight, dpr: window.devicePixelRatio || 1 },
          hardwareConcurrency: navigator.hardwareConcurrency || null,
          deviceMemoryGB: navigator.deviceMemory || null, userAgent: navigator.userAgent,
          optimizerStats: { blockedTelemetryCount, blockedTwitterCount, heldCharts: heldCharts.size, wsCount, flushCount }
        },
        health: {
          avgFps: P.frames.activeMs > 500 ? round((P.frames.count / P.frames.activeMs) * 1000, 1) : 0,
          activeFrameSec: round(P.frames.activeMs / 1000, 1), frames: P.frames.count,
          jankOver33ms: P.frames.over33ms, jankOver50ms: P.frames.over50ms,
          freezeOver100ms: P.frames.over100ms, worstFrameMs: round(P.frames.maxMs, 1),
          clsScore: round(P.clsScore, 4), clsCount: P.clsCount,
          memory: performance.memory ? {
            usedMB: round(performance.memory.usedJSHeapSize / 1048576, 1),
            totalMB: round(performance.memory.totalJSHeapSize / 1048576, 1),
            limitMB: round(performance.memory.jsHeapSizeLimit / 1048576, 1)
          } : null,
          domSnapshot: {
            allNodes: document.getElementsByTagName("*").length,
            svg: document.getElementsByTagName("svg").length,
            img: document.getElementsByTagName("img").length,
            canvas: document.getElementsByTagName("canvas").length,
            video: document.getElementsByTagName("video").length,
            iframe: document.getElementsByTagName("iframe").length,
            button: document.getElementsByTagName("button").length,
            styleTags: document.getElementsByTagName("style").length
          }
        },
        cpuBlocking: {
          longTasks: {
            count: P.longTask.count, totalMs: round(P.longTask.totalMs, 1), maxMs: round(P.longTask.maxMs, 1),
            topAttributions: topSorted(P.longTaskAttributions, "totalMs", 15).map((a) => ({
              source: a.source, count: a.count, totalMs: round(a.totalMs, 1)
            }))
          },
          longAnimationFrames: {
            supported: Boolean((PerformanceObserver.supportedEntryTypes || []).includes("long-animation-frame")),
            count: P.loaf.count, totalMs: round(P.loaf.totalMs, 1),
            blockingMs: round(P.loaf.blockingMs, 1), maxMs: round(P.loaf.maxMs, 1),
            topScripts: topSorted(P.loafScripts, "totalMs", 30).map((s) => ({
              script: s.script, fn: s.fn, invoker: s.invoker,
              count: s.count, totalMs: round(s.totalMs, 1), maxMs: round(s.maxMs, 1)
            }))
          }
        },
        domChurn: {
          totalMutations: P.mutations.total, perSec: round(P.mutations.total / sec, 1),
          childList: P.mutations.childList, attributes: P.mutations.attributes,
          characterData: P.mutations.characterData, batches: P.mutations.batches,
          topMutatingTargetsSampled: topSorted(P.mutationTargets, "sampledHits", 30)
        },
        websockets: {
          totals: {
            totalSockets: wsTotals.total, activeSockets: wsTotals.active,
            recvCount: wsTotals.recvCount, recvKB: round(wsTotals.recvBytes / 1024, 1),
            recvMsgPerSec: round(wsTotals.recvCount / sec, 2),
            recvKBPerSec: round(wsTotals.recvBytes / 1024 / sec, 2),
            sentCount: wsTotals.sentCount, sentKB: round(wsTotals.sentBytes / 1024, 1)
          },
          sockets: P.wsRecords.slice().sort((a, b) => b.recvBytes - a.recvBytes).slice(0, 25).map((w) => ({
            id: w.id, host: w.host, endpoint: w.endpoint, state: w.state,
            openedAtSec: w.openedAt, closedAtSec: w.closedAt, closeCode: w.closeCode,
            recvCount: w.recvCount, recvKB: round(w.recvBytes / 1024, 1),
            recvMsgPerSec: round(w.recvCount / sec, 2), recvKBPerSec: round(w.recvBytes / 1024 / sec, 2),
            maxMsgBytes: w.maxMsgBytes, sentCount: w.sentCount, sentKB: round(w.sentBytes / 1024, 1),
            errors: w.errorCount,
            topMsgTypes: topSorted(w.msgTypes, "bytes", 15).map((t) => ({ tag: t.tag, count: t.count, KB: round(t.bytes / 1024, 1) }))
          }))
        },
        eventSources: P.esRecords.map((e) => ({
          id: e.id, host: e.host, endpoint: e.endpoint,
          msgCount: e.msgCount, msgKB: round(e.msgBytes / 1024, 1), errors: e.errorCount
        })),
        workers: Array.from(P.workerStats.values()),
        http: {
          uniqueEndpoints: P.httpStats.size,
          topByCount: topSorted(P.httpStats, "count", 25).map(formatHttp),
          topByTotalMs: topSorted(P.httpStats, "totalMs", 20).map(formatHttp),
          topByBytes: topSorted(P.httpStats, "totalBytes", 20).map(formatHttp)
        },
        resources: {
          byInitiatorType: Array.from(P.resourceByType.values()).sort((a, b) => b.decodedBytes - a.decodedBytes).map((t) => ({
            type: t.type, count: t.count, transferKB: round(t.transferBytes / 1024, 1),
            decodedKB: round(t.decodedBytes / 1024, 1), totalMs: round(t.totalMs, 1)
          })),
          topByDecodedBytes: topSorted(P.resourceStats, "decodedBytes", 25).map(formatRes),
          topByCount: topSorted(P.resourceStats, "count", 20).map(formatRes),
          topByDuration: topSorted(P.resourceStats, "totalMs", 20).map(formatRes)
        }
      };
    };

    const reset = () => {
      P.startedAt = performance.now(); P.startedIso = new Date().toISOString();
      P.routeHistory.length = 0; recordRoute();
      P.httpStats.clear(); P.workerStats.clear(); P.resourceStats.clear();
      P.resourceByType.clear(); P.loafScripts.clear(); P.mutationTargets.clear();
      P.longTaskAttributions.clear();
      for (const w of P.wsRecords) {
        w.recvCount = w.recvBytes = w.sentCount = w.sentBytes = w.errorCount = w.maxMsgBytes = 0;
        w.msgTypes.clear();
      }
      for (const e of P.esRecords) { e.msgCount = e.msgBytes = e.errorCount = 0; }
      P.clsScore = P.clsCount = 0;
      P.longTask = { count: 0, totalMs: 0, maxMs: 0 };
      P.loaf = { count: 0, totalMs: 0, blockingMs: 0, maxMs: 0 };
      P.mutations = { total: 0, childList: 0, attributes: 0, characterData: 0, batches: 0 };
      P.frames = { count: 0, over33ms: 0, over50ms: 0, over100ms: 0, maxMs: 0, activeMs: 0 };
      P.lastFrameTs = 0;
      return summary();
    };

    window.__PADRE_PROF__ = {
      summary, snapshot: summary, report, reset,
      setPaused(v) { P.paused = Boolean(v); return summary(); }
    };
  }
})();
