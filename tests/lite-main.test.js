// lite-main.js tests (fake browser environment).
'use strict';

const vm = require('vm');
const fs = require('fs');
const path = require('path');
const assert = require('assert');

const SRC = fs.readFileSync(path.join(__dirname, '..', 'src', 'web', 'lite-main.js'), 'utf8');

// The rules are read from logic.h, the single place they are defined.
const RULES = [...fs.readFileSync(path.join(__dirname, '..', 'src', 'logic.h'), 'utf8')
  .matchAll(/\{ L"([^"]+)", (true|false), L"([^"]*)", PathMatch::(\w+), BlockCategory::(\w+) \}/g)]
  .map(([, h, s, p, m, c]) => ({
    h, s: s === 'true', p, m: ['Any', 'Exact', 'Segment', 'Prefix'].indexOf(m), c,
    status: c === 'Datadog' ? 202 : c === 'Mixpanel' ? 200 : 204,
    body: c === 'Mixpanel' ? '1' : '',
    ct: c === 'Datadog' || c === 'Mixpanel' ? 'text/plain' : ''
  }));

function makeEnv({ host = 'trade.padre.gg', pathname = '/', isTop = true, opt = {} } = {}) {
  const state = {
    fetchCalls: [],
    xhrSent: [],
    beacons: [],
    docListeners: {},
    styles: []
  };

  const win = {};
  const root = {
    attrs: {},
    toggleAttribute(name, enabled) {
      if (enabled) this.attrs[name] = true;
      else delete this.attrs[name];
    }
  };
  const head = {
    appendChild(el) {
      state.styles.push(el);
    }
  };
  class Element {
    constructor(tagName = 'DIV') {
      this.tagName = tagName;
      this.attrs = {};
    }
    setAttribute(name, value) {
      this.attrs[name] = String(value);
    }
  }
  class HTMLImageElement extends Element {
    constructor() {
      super('IMG');
      this._src = '';
    }
    get src() { return this._src; }
    set src(value) { this._src = String(value); }
  }
  class XHR {
    constructor() {
      this.events = [];
      this.responseType = '';
    }
    open(method, url) {
      this.method = method;
      this.url = url;
      this.status = undefined;
      this.readyState = 1;
      this.response = undefined;
      this.responseText = undefined;
    }
    send() { state.xhrSent.push(this.url); }
    dispatchEvent(e) {
      this.events.push(e.type);
      return true;
    }
  }

  Object.assign(win, {
    window: win,
    self: win,
    location: {
      hostname: host,
      pathname,
      href: `https://${host}${pathname}`,
      reload() {}
    },
    history: {
      replaceState() {},
      pushState() {}
    },
    document: {
      documentElement: root,
      head,
      addEventListener(type, fn) {
        (state.docListeners[type] = state.docListeners[type] || []).push(fn);
      },
      createElement(tagName) {
        return { tagName: tagName.toUpperCase(), textContent: '', remove() {} };
      },
      getElementById() { return null; },
      querySelector() { return null; },
      querySelectorAll() { return []; }
    },
    navigator: {
      userActivation: { isActive: false },
      sendBeacon(url) {
        state.beacons.push(String(url));
        return url.includes('frontend-logs') ? true : 'real';
      }
    },
    CSSStyleSheet: class {
      replaceSync(text) { this.text = text; }
    },
    Element,
    HTMLImageElement,
    XMLHttpRequest: XHR,
    Event: class {
      constructor(type) { this.type = type; }
    },
    Response: class {
      constructor(body, init = {}) {
        this.status = init.status;
        this.body = body;
        this.headers = { get() { return null; } };
      }
    },
    URL,
    performance: { now: () => 1000 },
    queueMicrotask: (fn) => fn(),
    fetch: (input) => {
      state.fetchCalls.push(String(input));
      return Promise.resolve({ real: true, status: 200, headers: { get() { return null; } } });
    },
    requestAnimationFrame: () => 1,
    cancelAnimationFrame() {},
    setTimeout: (fn) => { fn(); return 1; },
    clearTimeout() {},
    setInterval: () => 1,
    clearInterval() {},
    addEventListener() {},
    removeEventListener() {},
    __PADRE_OPT__: Object.assign({ blockRules: RULES }, opt)
  });
  win.top = isTop ? win : {};
  vm.createContext(win);

  const orig = {
    fetch: win.fetch,
    raf: win.requestAnimationFrame,
    send: XHR.prototype.send
  };

  return {
    win,
    state,
    orig,
    XHR,
    Element,
    HTMLImageElement,
    run: () => vm.runInContext(SRC, win)
  };
}

const tests = [];
const test = (name, fn) => tests.push({ name, fn });

test('gate: other hosts and subframes are untouched', () => {
  const cases = [
    { host: 'accounts.google.com' },
    { host: 'trade.padre.gg.evil.com' },
    { host: 'trade.padre.gg', isTop: false }
  ];
  for (const c of cases) {
    const e = makeEnv(c);
    e.run();
    assert.strictEqual(e.win.fetch, e.orig.fetch);
    assert.strictEqual(e.win.requestAnimationFrame, e.orig.raf);
    assert.strictEqual(e.XHR.prototype.send, e.orig.send);
    assert.strictEqual(e.state.styles.length, 0);
  }
});

test('perf-css is optional and guarded against double injection', () => {
  const e = makeEnv({
    host: 'terminal.pump.fun',
    pathname: '/trenches',
    opt: { perfCss: true }
  });
  e.run();
  e.run();
  assert.strictEqual(e.state.styles.length, 1);
  const css = e.state.styles[0].textContent;
  assert.ok(css.includes('html[data-po-perf]'));
  assert.ok(css.includes('animation-duration'));
  assert.ok(css.includes('0.001ms'));
  assert.ok(css.includes('backdrop-filter'));
  assert.strictEqual(e.win.document.documentElement.attrs['data-po-perf'], true);
});

test('telemetry fetch / sendBeacon / XHR return mock responses', async () => {
  const e = makeEnv();
  e.run();
  assert.strictEqual((await e.win.fetch('https://trade.padre.gg/frontend-logs/a')).status, 204);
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
  x.open('GET', '/api/quote');
  x.send();
  assert.strictEqual(x.status, undefined);
  assert.strictEqual(e.state.xhrSent.join(), '/api/quote');
});

test('static thumbs are rewritten on /trenches only', () => {
  const e = makeEnv({ pathname: '/trenches', opt: { staticThumbs: true } });
  e.run();
  const img = new e.win.HTMLImageElement();
  const original = 'https://trade.padre.gg/cdn-cgi/image/width=120,height=120,anim=true/foo.png';
  img.setAttribute('src', original);
  assert.strictEqual(
    img.attrs.src,
    'https://trade.padre.gg/cdn-cgi/image/width=64,height=64,anim=false/foo.png'
  );

  const outside = makeEnv({ pathname: '/trade', opt: { staticThumbs: true } });
  outside.run();
  const outsideImg = new outside.win.HTMLImageElement();
  outsideImg.setAttribute('src', original);
  assert.strictEqual(outsideImg.attrs.src, original);
});

test('the page WebSocket is never wrapped', () => {
  const e = makeEnv({ pathname: '/trenches', opt: { perfCss: true, hideBars: true } });
  class FakeWS {}
  e.win.WebSocket = FakeWS;
  e.run();
  assert.strictEqual(e.win.WebSocket, FakeWS);
});

test('blocked requests are listed only while recording, without query strings', async () => {
  const e = makeEnv();
  e.run();
  await e.win.fetch('https://dd.padre.gg/api/v2/rum?token=abc');
  assert.strictEqual(e.win.__PADRE_BLOCKED__().length, 0);
  e.win.__PADRE_REC__ = true;
  await e.win.fetch('https://dd.padre.gg/api/v2/rum?token=abc');
  const log = e.win.__PADRE_BLOCKED__();
  assert.strictEqual(log.length, 1);
  assert.strictEqual(log[0].url, 'https://dd.padre.gg/api/v2/rum');
  assert.strictEqual(e.win.__PADRE_BLOCKED__().length, 0);
});

// recorder.js run against a fake page: drain returns the counted numbers, stop cleans up.
test('recorder.js drains numbers and removes itself', () => {
  const observers = {};
  const win = {
    location: { pathname: '/trenches' },
    document: { hidden: false, getElementsByTagName: () => ({ length: 42 }) },
    performance: { now: () => 1000 },
    requestAnimationFrame: () => 1,
    setTimeout: () => 1,
    PerformanceObserver: class {
      constructor(fn) { this.fn = fn; }
      observe({ type }) { observers[type] = this.fn; }
      disconnect() {}
    },
    MutationObserver: class { observe() {} takeRecords() { return []; } disconnect() {} }
  };
  win.window = win;
  win.top = win;
  vm.createContext(win);
  vm.runInContext(fs.readFileSync(path.join(__dirname, '..', 'src', 'web', 'recorder.js'), 'utf8'), win);
  assert.strictEqual(win.__PADRE_REC__, true);
  observers.longtask({ getEntries: () => [{ duration: 70 }] });
  observers['long-animation-frame']({ getEntries: () => [{ scripts: [{ sourceURL: 'https://a/b.js?x=1', duration: 60 }] }] });
  const n = win.__PR.drain();
  assert.strictEqual(n.longTasks, 1);
  assert.strictEqual(n.nodes, 42);
  assert.strictEqual(n.path, '/trenches');
  assert.strictEqual(n.scripts['https://a/b.js?x=1'], 60);
  assert.strictEqual(win.__PR.drain().longTasks, 0);
  win.__PR.stop();
  assert.strictEqual(win.__PR, undefined);
  assert.strictEqual(win.__PADRE_REC__, false);
});

(async () => {
  let fail = 0;
  for (const t of tests) {
    try {
      await t.fn();
      console.log('  ok   ' + t.name);
    } catch (err) {
      fail++;
      console.log('  FAIL ' + t.name + '\n       ' + err.message);
    }
  }
  console.log('\nlite-main.test: ' + (tests.length - fail) + ' passed, ' + fail + ' failed');
  process.exit(fail ? 1 : 0);
})();
