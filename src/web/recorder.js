// recorder.js - added only while recording; the app drains it every 2 s.
(() => {
  "use strict";
  if (window !== window.top || window.__PR) return;
  window.__PADRE_REC__ = true;  // lite-main.js starts listing the requests it stubs

  let on = true;
  let frames = 0, jank = 0, longTasks = 0, longMs = 0;
  let mutations = 0, sampledMs = 0;
  let scripts = {};
  let lastFrame = performance.now();
  let since = lastFrame;
  const observers = [];

  const frame = (time) => {
    if (!on) return;
    frames++;
    if (time - lastFrame > 50 && !document.hidden) jank++;
    lastFrame = time;
    requestAnimationFrame(frame);
  };
  requestAnimationFrame(frame);

  const observe = (type, handle) => {
    try {
      const observer = new PerformanceObserver((list) => list.getEntries().forEach(handle));
      observer.observe({ type, buffered: true });
      observers.push(observer);
    } catch {}
  };
  observe("longtask", (entry) => { longTasks++; longMs += entry.duration; });
  observe("long-animation-frame", (entry) => {
    for (const script of entry.scripts || []) {
      const url = String(script.sourceURL || "") || "(inline)";  // masked by the app before saving
      scripts[url] = (scripts[url] || 0) + script.duration;
    }
  });

  // Watching every DOM change is costly, so only 200 ms of each drain period is sampled.
  const counter = new MutationObserver((records) => { mutations += records.length; });
  const sample = () => {
    counter.observe(document, { subtree: true, childList: true, attributes: true, characterData: true });
    setTimeout(() => {
      mutations += counter.takeRecords().length;
      counter.disconnect();
      sampledMs += 200;
    }, 200);
  };
  sample();

  window.__PR = {
    drain() {
      const now = performance.now();
      const seconds = Math.max(0.001, (now - since) / 1000);
      const result = {
        seconds,
        hidden: document.hidden,
        fps: Math.round(frames / seconds),
        jank,
        longTasks,
        longMs: Math.round(longMs),
        mutationsPerSec: sampledMs ? Math.round((mutations * 1000) / sampledMs) : 0,
        nodes: document.getElementsByTagName("*").length,
        path: location.pathname,
        scripts,
        blocked: window.__PADRE_BLOCKED__ ? window.__PADRE_BLOCKED__() : []
      };
      frames = jank = longTasks = longMs = mutations = sampledMs = 0;
      scripts = {};
      since = now;
      sample();
      return result;
    },
    stop() {
      on = false;
      observers.forEach((observer) => observer.disconnect());
      counter.disconnect();
      window.__PADRE_REC__ = false;
      delete window.__PR;
    }
  };
})();
