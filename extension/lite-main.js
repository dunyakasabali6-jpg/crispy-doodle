/*
 * Padre Lite - sayfa script'i (1.0.0)
 * Ayni dosya iki yerde calisir: PadreTerminal.exe (yanindaki lite-main.js) ve Edge eklentisi (extension\).
 * YALNIZCA trade.padre.gg / terminal.pump.fun UST cercevesine dokunur;
 * Google, Turnstile, Turnkey, Telegram, TradingView vb. hicbir cerceveye dokunmaz.
 */
(() => {
  'use strict';
  let host = '';
  try { host = String(location.hostname || '').toLowerCase(); } catch (_) { return; }
  if (host !== 'trade.padre.gg' && host !== 'terminal.pump.fun') return;
  if (window.top !== window.self) return;

  const FLAG = '__padreLiteLoaded';
  try {
    if (window[FLAG]) return;   // uygulama + eklenti cift enjeksiyon korumasi
    Object.defineProperty(window, FLAG, { value: true });
  } catch (_) { return; }

  // 1. requestAnimationFrame ~30 FPS. Ayni karedeki callback'ler birlikte calisir.
  const FRAME_MS = 32;
  const rawRAF = window.requestAnimationFrame.bind(window);
  const rawCAF = window.cancelAnimationFrame.bind(window);
  const pending = new Map();
  let nextId = 1000000000;   // yerel id'lerle cakismaz
  let lastFrame = 0;
  window.requestAnimationFrame = function (cb) {
    const id = nextId++;
    const tick = (ts) => {
      if (!pending.has(id)) return;
      if (ts !== lastFrame && ts - lastFrame < FRAME_MS) { pending.set(id, rawRAF(tick)); return; }
      pending.delete(id);
      lastFrame = ts;
      cb(ts);
    };
    pending.set(id, rawRAF(tick));
    return id;
  };
  window.cancelAnimationFrame = function (id) {
    const real = pending.get(id);
    if (real !== undefined) { pending.delete(id); rawCAF(real); } else { rawCAF(id); }
  };

  // 2. CSS diyeti. Spinner korunur (islem beklerken geri bildirim).
  // 0.001ms (0 degil): animationend/transitionend olaylari yine tetiklenir.
  const css = [
    '*,*::before,*::after{backdrop-filter:none!important;-webkit-backdrop-filter:none!important;' +
      'animation-duration:0.001ms!important;animation-iteration-count:1!important;' +
      'transition-duration:0.001ms!important;scroll-behavior:auto!important}',
    '[class*="animate-spin"]{animation-duration:1s!important;animation-iteration-count:infinite!important}',
    '[class*="backdrop-blur"],[class*="shadow-"]{box-shadow:none!important}'
  ].join('\n');
  try {
    const sheet = new CSSStyleSheet();
    sheet.replaceSync(css);
    document.adoptedStyleSheets = [...document.adoptedStyleSheets, sheet];
  } catch (_) {
    const put = () => {
      const target = document.head || document.documentElement;
      if (!target || document.getElementById('__padre_lite_css')) return;
      const style = document.createElement('style');
      style.id = '__padre_lite_css';
      style.textContent = css;
      target.appendChild(style);
    };
    put();
    document.addEventListener('DOMContentLoaded', put, { once: true });
  }

  // 3. prefers-reduced-motion (number-flow-react, framer-motion ... JS tarafi)
  const origMatchMedia = window.matchMedia.bind(window);
  window.matchMedia = function (query) {
    if (typeof query === 'string' && query.toLowerCase().includes('prefers-reduced-motion')) {
      return {
        matches: !query.toLowerCase().includes('no-preference'), media: query, onchange: null,
        addListener() {}, removeListener() {}, addEventListener() {}, removeEventListener() {},
        dispatchEvent() { return false; }
      };
    }
    return origMatchMedia(query);
  };

  // 4. Etkilesimsiz otomatik videoyu durdur.
  const userActive = () => !!(navigator.userActivation && navigator.userActivation.isActive);
  document.addEventListener('play', (e) => {
    const v = e.target;
    if (v && v.tagName === 'VIDEO' && v.hasAttribute('autoplay') && !userActive()) {
      try { v.pause(); } catch (_) {}
    }
  }, true);

  // 5. WebGL: antialias kapali, dusuk guc.
  const origGetContext = HTMLCanvasElement.prototype.getContext;
  HTMLCanvasElement.prototype.getContext = function (type, attrs) {
    if (type === 'webgl' || type === 'webgl2' || type === 'experimental-webgl') {
      attrs = Object.assign({}, attrs || {}, { antialias: false, powerPreference: 'low-power' });
    }
    return origGetContext.call(this, type, attrs);
  };

  // 6. Telemetri: sahte 204 (fetch, XHR, sendBeacon). Hata firlatmaz, sayfa yeniden denemez.
  const TELEMETRY = /\/(?:frontend-logs\/|token-interactions\/hover)/;
  const urlOf = (x) => { try { return String(x && x.url ? x.url : x); } catch (_) { return ''; } };

  const origFetch = window.fetch;
  window.fetch = function (input) {
    if (TELEMETRY.test(urlOf(input))) return Promise.resolve(new Response(null, { status: 204 }));
    return origFetch.apply(this, arguments);
  };

  if (window.XMLHttpRequest) {
    const proto = window.XMLHttpRequest.prototype;
    const origOpen = proto.open;
    const origSend = proto.send;
    const stubbed = new WeakSet();
    const FAKE = { readyState: 4, status: 204, statusText: 'No Content', response: '', responseText: '' };
    proto.open = function (method, url) {
      if (stubbed.delete(this)) for (const k of Object.keys(FAKE)) delete this[k];
      const result = origOpen.apply(this, arguments);
      if (TELEMETRY.test(urlOf(url))) stubbed.add(this);
      return result;
    };
    proto.send = function () {
      if (!stubbed.has(this)) return origSend.apply(this, arguments);
      for (const [k, v] of Object.entries(FAKE)) Object.defineProperty(this, k, { configurable: true, get: () => v });
      setTimeout(() => {
        for (const type of ['readystatechange', 'load', 'loadend']) this.dispatchEvent(new Event(type));
      }, 0);
    };
  }

  if (navigator.sendBeacon) {
    const origBeacon = navigator.sendBeacon.bind(navigator);
    navigator.sendBeacon = (url, data) => (TELEMETRY.test(urlOf(url)) ? true : origBeacon(url, data));
  }
})();
