/* Padre Lite + Optimizer
 * - A plain launch keeps the original web experience; only telemetry is silenced.
 * - window.__PADRE_OPT__ (from the C++ switches) carries the block rules and the
 *   /trenches options.
 * - Recording and performance numbers live in recorder.js, added only while recording.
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
    hideBars: false
  }, window.__PADRE_OPT__ || {});

  const onTrenches = () => {
    const p = location.pathname.toLowerCase();
    return p === "/trenches" || p.startsWith("/trenches/");
  };

  // --- Exact optimizer.css (added only when its feature is on) ---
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
`;

  // --- Telemetry matching (rules come from logic.h) ---
  // Stubbed requests are listed only while the app is recording.
  const blockedLog = [];
  function noteBlocked(stub, method) {
    if (!window.__PADRE_REC__) return;
    if (blockedLog.length >= 500) blockedLog.shift();
    blockedLog.push({ category: stub.category, method, url: stub.url });
  }
  window.__PADRE_BLOCKED__ = () => blockedLog.splice(0);

  function matchTelemetryStub(rawUrl) {
    if (!opt.blockTelemetry || !rawUrl) return null;
    try {
      const u = new URL(String(rawUrl), location.href);
      const h = u.hostname.toLowerCase();
      const p = u.pathname.toLowerCase();
      // m: 0 any, 1 exact, 2 path segment, 3 prefix (PathMatch in logic.h)
      const r = (opt.blockRules || []).find((x) =>
        (h === x.h || (x.s && h.endsWith("." + x.h))) &&
        (x.m === 0 || (x.m === 1 && p === x.p) ||
         (x.m === 2 && (p === x.p || p.startsWith(x.p + "/"))) ||
         (x.m === 3 && p.startsWith(x.p))));
      if (r) {
        return { status: r.status, body: r.status === 204 ? null : r.body, ct: r.ct,
                 category: r.c, url: u.origin + u.pathname };
      }
    } catch {}
    return null;
  }

  // --- 1) Static thumbs rewrite ---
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

  // --- 2) fetch / XHR / sendBeacon (telemetry) ---
  if (navigator && typeof navigator.sendBeacon === "function") {
    const origBeacon = navigator.sendBeacon.bind(navigator);
    navigator.sendBeacon = function (url, data) {
      const stub = matchTelemetryStub(url);
      if (stub) { noteBlocked(stub, "POST"); return true; }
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
        noteBlocked(stub, method);
        const respInit = { status: stub.status };
        if (stub.ct) respInit.headers = { "content-type": stub.ct };
        return Promise.resolve(new Response(stub.body, respInit));
      }
      return origFetch.apply(this, arguments);
    };
  }

  const xhrStubMap = new WeakMap();
  const origXhrOpen = XMLHttpRequest.prototype.open;
  const origXhrSend = XMLHttpRequest.prototype.send;

  XMLHttpRequest.prototype.open = function (method, url) {
    try {
      const stub = matchTelemetryStub(url);
      if (stub) xhrStubMap.set(this, Object.assign(stub, { method: String(method || "GET").toUpperCase() }));
      else xhrStubMap.delete(this);
    } catch {}
    return origXhrOpen.apply(this, arguments);
  };

  XMLHttpRequest.prototype.send = function () {
    const stub = xhrStubMap.get(this);
    if (stub && opt.blockTelemetry) {
      noteBlocked(stub, stub.method);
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
    return origXhrSend.apply(this, arguments);
  };

  // --- 3) DOM marking & CSS ---
  const needStyle = opt.perfCss || opt.hideBars;
  function applyDomFlags() {
    const root = document.documentElement;
    if (!root) return;
    const on = onTrenches();
    root.toggleAttribute("data-po-bars", on && opt.hideBars);
    root.toggleAttribute("data-po-perf", on && opt.perfCss);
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

  // SPA route hook
  function onRoute() {
    applyDomFlags();
    mark();
  }
  if (needStyle) {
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
})();
