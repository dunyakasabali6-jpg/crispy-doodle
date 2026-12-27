// lite-main.js testleri (sahte tarayici ortami).   node tests/lite-main.test.js
'use strict';
const vm = require('vm');
const fs = require('fs');
const path = require('path');
const assert = require('assert');

const SRC = fs.readFileSync(path.join(__dirname, '..', 'extension', 'lite-main.js'), 'utf8');

function makeEnv({ host = 'trade.padre.gg', isTop = true } = {}) {
  const state = { queue: [], rafId: 1, now: 1000, docListeners: {}, fetchCalls: [], xhrSent: [], beacons: [] };
  const win = {};
  class XHR {
    constructor() { this.events = []; }
    open(method, url) { this.url = url; }
    send() { state.xhrSent.push(this.url); }
    dispatchEvent(e) { this.events.push(e.type); return true; }
  }
  const canvasProto = { getContext(type, attrs) { return { type, attrs }; } };
  const Canvas = function () {};
  Canvas.prototype = canvasProto;
  Object.assign(win, {
    window: win, self: win,
    location: { hostname: host },
    document: {
      adoptedStyleSheets: [],
      addEventListener: (t, fn) => { (state.docListeners[t] = state.docListeners[t] || []).push(fn); }
    },
    navigator: { userActivation: { isActive: false }, sendBeacon: (u) => { state.beacons.push(u); return 'real'; } },
    CSSStyleSheet: class { replaceSync(t) { this.text = t; } },
    HTMLCanvasElement: Canvas,
    XMLHttpRequest: XHR,
    Event: class { constructor(type) { this.type = type; } },
    Response: class { constructor(b, init) { this.status = init.status; } },
    fetch: (u) => { state.fetchCalls.push(String(u)); return Promise.resolve({ real: true }); },
    requestAnimationFrame: (cb) => { const id = state.rafId++; state.queue.push({ id, cb }); return id; },
    cancelAnimationFrame: (id) => { state.queue = state.queue.filter((q) => q.id !== id); },
    matchMedia: (q) => ({ matches: false, media: q, orig: true }),
    setTimeout: (fn) => { fn(); return 1; }
  });
  win.top = isTop ? win : {};
  vm.createContext(win);
  const orig = { raf: win.requestAnimationFrame, fetch: win.fetch, mm: win.matchMedia, send: XHR.prototype.send };
  return {
    win, state, orig, XHR,
    run: () => vm.runInContext(SRC, win),
    vsync(n, dt) {
      for (let i = 0; i < n; i++) {
        state.now += dt;
        const batch = state.queue;
        state.queue = [];
        for (const q of batch) q.cb(state.now);
      }
    }
  };
}

const tests = [];
const test = (name, fn) => tests.push({ name, fn });

test('kapi: diger host\'lara ve alt cercevelere dokunmaz', () => {
  const cases = [
    { host: 'accounts.google.com' }, { host: 'challenges.cloudflare.com' }, { host: 'auth.turnkey.com' },
    { host: 'oauth.telegram.org' }, { host: 's.tradingview.com' }, { host: 'trade.padre.gg.evil.com' },
    { host: 'trade.padre.gg', isTop: false }
  ];
  for (const c of cases) {
    const e = makeEnv(c);
    e.run();
    const tag = c.host + (c.isTop === false ? ' (alt cerceve)' : '');
    assert.strictEqual(e.win.requestAnimationFrame, e.orig.raf, tag);
    assert.strictEqual(e.win.fetch, e.orig.fetch, tag);
    assert.strictEqual(e.win.matchMedia, e.orig.mm, tag);
    assert.strictEqual(e.XHR.prototype.send, e.orig.send, tag);
    assert.strictEqual(e.win.document.adoptedStyleSheets.length, 0, tag);
  }
});

test('CSS, matchMedia, WebGL, cift enjeksiyon', () => {
  const e = makeEnv({ host: 'terminal.pump.fun' });
  e.run();
  e.run();
  assert.strictEqual(e.win.document.adoptedStyleSheets.length, 1);
  const css = e.win.document.adoptedStyleSheets[0].text;
  for (const part of ['animation-duration:0.001ms', 'animate-spin', 'backdrop-filter:none', 'box-shadow:none']) {
    assert.ok(css.includes(part), part);
  }
  assert.strictEqual(e.win.matchMedia('(prefers-reduced-motion: reduce)').matches, true);
  assert.strictEqual(e.win.matchMedia('(prefers-reduced-motion: no-preference)').matches, false);
  assert.strictEqual(e.win.matchMedia('(min-width: 1px)').orig, true);
  const ctx = new e.win.HTMLCanvasElement().getContext('webgl2', { alpha: false });
  assert.strictEqual(ctx.attrs.antialias, false);
  assert.strictEqual(ctx.attrs.alpha, false);
});

test('rAF ~30 FPS; ayni kare birlikte; cancel', () => {
  const e = makeEnv();
  e.run();
  const times = [];
  const loop = (ts) => { times.push(ts); e.win.requestAnimationFrame(loop); };
  e.win.requestAnimationFrame(loop);
  e.vsync(60, 16.67);
  assert.ok(times.length >= 25 && times.length <= 32, 'kare ' + times.length);
  for (let i = 1; i < times.length; i++) assert.ok(times[i] - times[i - 1] >= 32 - 1e-6);

  const f = makeEnv();
  f.run();
  const seen = [];
  f.win.requestAnimationFrame(() => seen.push('a'));
  f.win.requestAnimationFrame(() => seen.push('b'));
  f.win.cancelAnimationFrame(f.win.requestAnimationFrame(() => seen.push('c')));
  f.vsync(1, 16.67);
  assert.strictEqual(seen.join(), 'a,b');
});

test('telemetri: fetch / sendBeacon / XHR sahte 204, digerleri gercek', async () => {
  const e = makeEnv();
  e.run();
  assert.strictEqual((await e.win.fetch('https://trade.padre.gg/frontend-logs/a')).status, 204);
  assert.strictEqual((await e.win.fetch({ url: '/token-interactions/hover?x=1', toString: () => 'r' })).status, 204);
  assert.strictEqual((await e.win.fetch('/api/quote')).real, true);
  assert.strictEqual(e.state.fetchCalls.join(), '/api/quote');
  assert.strictEqual(e.win.navigator.sendBeacon('/frontend-logs/z'), true);
  assert.strictEqual(e.win.navigator.sendBeacon('/other'), 'real');

  const x = new e.win.XMLHttpRequest();
  x.open('POST', '/frontend-logs/q');
  x.send();
  assert.strictEqual(x.status, 204);
  assert.strictEqual(x.readyState, 4);
  assert.strictEqual(x.events.join(), 'readystatechange,load,loadend');
  x.open('GET', '/api/quote');          // ayni nesne yeniden kullanilirsa sahte alanlar silinir
  x.send();
  assert.strictEqual(x.status, undefined);
  assert.strictEqual(e.state.xhrSent.join(), '/api/quote');
});

test('autoplay: etkilesim yokken durdurur', () => {
  const e = makeEnv();
  e.run();
  let paused = 0;
  const video = { tagName: 'VIDEO', hasAttribute: (n) => n === 'autoplay', pause() { paused++; } };
  for (const fn of e.state.docListeners.play) fn({ target: video });
  e.win.navigator.userActivation.isActive = true;
  for (const fn of e.state.docListeners.play) fn({ target: video });
  assert.strictEqual(paused, 1);
});

(async () => {
  let fail = 0;
  for (const t of tests) {
    try { await t.fn(); console.log('  ok   ' + t.name); }
    catch (err) { fail++; console.log('  FAIL ' + t.name + '\n       ' + err.message); }
  }
  console.log('\nlite-main.test: ' + (tests.length - fail) + ' gecti, ' + fail + ' kaldi');
  process.exit(fail ? 1 : 0);
})();
