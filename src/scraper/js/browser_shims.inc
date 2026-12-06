R"XSEL_SHIMS(
(function(global) {
  "use strict";

  const B64 = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
  if (typeof global.btoa !== "function") {
    global.btoa = function(str) {
      str = String(str);
      let out = "";
      for (let i = 0; i < str.length; i += 3) {
        const a = str.charCodeAt(i) & 0xff;
        const b = i + 1 < str.length ? str.charCodeAt(i + 1) & 0xff : 0;
        const c = i + 2 < str.length ? str.charCodeAt(i + 2) & 0xff : 0;
        const n = (a << 16) | (b << 8) | c;
        out += B64[(n >> 18) & 63] + B64[(n >> 12) & 63] +
               (i + 1 < str.length ? B64[(n >> 6) & 63] : "=") +
               (i + 2 < str.length ? B64[n & 63] : "=");
      }
      return out;
    };
  }
  if (typeof global.atob !== "function") {
    global.atob = function(str) {
      str = String(str).replace(/[\t\n\f\r =]+/g, "");
      let out = "";
      for (let i = 0; i < str.length; i += 4) {
        const c1 = B64.indexOf(str[i]);
        const c2 = B64.indexOf(str[i + 1]);
        const c3 = i + 2 < str.length ? B64.indexOf(str[i + 2]) : -1;
        const c4 = i + 3 < str.length ? B64.indexOf(str[i + 3]) : -1;
        if (c1 < 0 || c2 < 0) throw new Error("InvalidCharacterError");
        out += String.fromCharCode((c1 << 2) | (c2 >> 4));
        if (c3 >= 0) out += String.fromCharCode(((c2 & 15) << 4) | (c3 >> 2));
        if (c4 >= 0) out += String.fromCharCode(((c3 & 3) << 6) | c4);
      }
      return out;
    };
  }

  function safeDecodeURIComponent(s) {
    try { return decodeURIComponent(s); } catch (_) { return s; }
  }

  class XselURLSearchParams {
    constructor(init) {
      this._entries = [];
      if (typeof init === "string") {
        const q = init.startsWith("?") ? init.slice(1) : init;
        if (q) {
          for (const part of q.split("&")) {
            const idx = part.indexOf("=");
            const k = safeDecodeURIComponent((idx >= 0 ? part.slice(0, idx) : part).replace(/\+/g, " "));
            const v = idx >= 0 ? safeDecodeURIComponent(part.slice(idx + 1).replace(/\+/g, " ")) : "";
            this._entries.push([k, v]);
          }
        }
      } else if (init && typeof init === "object") {
        for (const [k, v] of Object.entries(init)) {
          this._entries.push([String(k), String(v)]);
        }
      }
    }
    get(name) {
      for (const [k, v] of this._entries) if (k === name) return v;
      return null;
    }
    getAll(name) {
      return this._entries.filter(([k]) => k === name).map(([, v]) => v);
    }
    has(name) { return this._entries.some(([k]) => k === name); }
    set(name, value) {
      this.delete(name);
      this._entries.push([String(name), String(value)]);
    }
    append(name, value) { this._entries.push([String(name), String(value)]); }
    delete(name) { this._entries = this._entries.filter(([k]) => k !== name); }
    toString() {
      return this._entries
        .map(([k, v]) => encodeURIComponent(k) + "=" + encodeURIComponent(v))
        .join("&");
    }
    [Symbol.iterator]() { return this._entries[Symbol.iterator](); }
  }

  class XselURL {
    constructor(url, base) {
      let raw = String(url);
      if (base !== undefined && !/^[a-zA-Z][a-zA-Z0-9+.-]*:/.test(raw)) {
        const b = new XselURL(String(base));
        if (raw.startsWith("//")) raw = b.protocol + raw;
        else if (raw.startsWith("/")) raw = b.origin + raw;
        else raw = b.origin + "/" + raw;
      }
      const m = raw.match(/^([a-zA-Z][a-zA-Z0-9+.-]*:)\/\/([^\/?#]*)([^?#]*)(\?[^#]*)?(#.*)?$/);
      if (!m) {
        this.href = raw;
        this.protocol = raw.startsWith("about:") ? "about:" : "";
        this.host = "";
        this.hostname = "";
        this.port = "";
        this.pathname = raw.startsWith("about:") ? raw.slice(6) : raw;
        this.search = "";
        this.hash = "";
        this.origin = "null";
      } else {
        this.protocol = m[1];
        this.host = m[2] || "";
        const colon = this.host.indexOf(":");
        this.hostname = colon >= 0 ? this.host.slice(0, colon) : this.host;
        this.port = colon >= 0 ? this.host.slice(colon + 1) : "";
        this.pathname = m[3] || "/";
        this.search = m[4] || "";
        this.hash = m[5] || "";
        this.origin = this.protocol + "//" + this.host;
        this.href = this.origin + this.pathname + this.search + this.hash;
      }
      this.searchParams = new XselURLSearchParams(this.search);
    }
    toString() { return this.href; }
  }

  if (typeof global.URL !== "function") global.URL = XselURL;
  if (typeof global.URLSearchParams !== "function") global.URLSearchParams = XselURLSearchParams;

  function makeStorage() {
    const map = new Map();
    return {
      get length() { return map.size; },
      getItem(k) { return map.has(String(k)) ? map.get(String(k)) : null; },
      setItem(k, v) { map.set(String(k), String(v)); },
      removeItem(k) { map.delete(String(k)); },
      clear() { map.clear(); },
      key(i) { return Array.from(map.keys())[i] ?? null; }
    };
  }
  if (!global.localStorage) global.localStorage = makeStorage();
  if (!global.sessionStorage) global.sessionStorage = makeStorage();

  const initialUrl = typeof global.__XSEL_URL__ === "string" ? global.__XSEL_URL__ : "about:blank";
  global.location = new XselURL(initialUrl);

  if (!global.navigator) {
    global.navigator = {
      userAgent: "Mozilla/5.0 (X11; Linux x86_64) xsel2/0.7",
      language: "en-US",
      languages: ["en-US", "en"],
      platform: "Linux x86_64",
      cookieEnabled: true
    };
  }

  if (!global.console) {
    const noop = function() {};
    global.console = { log: noop, warn: noop, error: noop, info: noop, debug: noop };
  }

  function defineInternalHook(name, fn) {
    Object.defineProperty(global, name, {
      value: fn,
      writable: false,
      configurable: false,
      enumerable: false
    });
  }

  const mediaMocks = new Map();
  defineInternalHook("__xsel_add_media_mock", function(query, matches) {
    mediaMocks.set(String(query), !!matches);
  });
  if (typeof global.matchMedia !== "function") {
    global.matchMedia = function(query) {
      const q = String(query);
      const matched = mediaMocks.has(q) ? mediaMocks.get(q) : false;
      return {
        matches: matched,
        media: q,
        onchange: null,
        addListener: function() {},
        removeListener: function() {},
        addEventListener: function() {},
        removeEventListener: function() {},
        dispatchEvent: function() { return false; }
      };
    };
  }
  if (typeof global.getComputedStyle !== "function") {
    global.getComputedStyle = function() {
      return { getPropertyValue: function() { return ""; } };
    };
  }

  class NoopObserver {
    observe() {}
    unobserve() {}
    disconnect() {}
    takeRecords() { return []; }
  }
  if (typeof global.ResizeObserver !== "function") global.ResizeObserver = NoopObserver;
  if (typeof global.IntersectionObserver !== "function") global.IntersectionObserver = NoopObserver;

  const mutationObservers = [];
  class XselMutationObserver {
    constructor(cb) {
      this._cb = typeof cb === "function" ? cb : function() {};
      this._records = [];
      this._opts = {};
      this._active = false;
    }
    observe(target, opts) {
      this._target = target || null;
      this._opts = opts && typeof opts === "object" ? opts : {};
      if (!this._active) {
        this._active = true;
        mutationObservers.push(this);
      }
    }
    disconnect() {
      this._active = false;
      this._records.length = 0;
      const idx = mutationObservers.indexOf(this);
      if (idx >= 0) mutationObservers.splice(idx, 1);
    }
    takeRecords() {
      return this._records.splice(0, this._records.length);
    }
  }
  if (typeof global.MutationObserver !== "function") {
    global.MutationObserver = XselMutationObserver;
  }
  defineInternalHook("__xsel_notify_mutation", function(rec) {
    if (mutationObservers.length === 0 || !rec) return;
    const type = rec.op === "setAttribute" || rec.op === "removeAttribute"
      ? "attributes"
      : (rec.op === "textContent" ? "characterData" : "childList");
    const domRec = {
      type: type,
      op: rec.op,
      target: rec.target,
      attributeName: rec.name || null,
      oldValue: rec.old_value || null,
      newValue: rec.new_value || null,
      addedNodes: [],
      removedNodes: []
    };
    for (const obs of mutationObservers) {
      const o = obs._opts;
      const want = (type === "attributes" && o.attributes) ||
                   (type === "characterData" && o.characterData) ||
                   (type === "childList" && o.childList) ||
                   (!o.attributes && !o.characterData && !o.childList);
      if (want) {
        obs._records.push(domRec);
        if (obs._records.length === 1 && typeof global.queueMicrotask === "function") {
          global.queueMicrotask(() => {
            const batch = obs.takeRecords();
            if (batch.length > 0) obs._cb(batch, obs);
          });
        }
      }
    }
  });

  const fetchRoutes = [];
  defineInternalHook("__xsel_add_fetch_mock", function(pattern, status, body, headers) {
    fetchRoutes.push({
      pattern: String(pattern),
      status: Number(status) || 200,
      body: String(body ?? ""),
      headers: headers && typeof headers === "object" ? headers : {}
    });
  });
  if (typeof global.fetch !== "function") {
    global.fetch = function(input) {
      const url = typeof input === "string" ? input : (input && input.url ? String(input.url) : String(input));
      for (let i = fetchRoutes.length - 1; i >= 0; --i) {
        const route = fetchRoutes[i];
        if (url.includes(route.pattern)) {
          const hdrs = route.headers;
          return Promise.resolve({
            ok: route.status >= 200 && route.status < 300,
            status: route.status,
            statusText: "",
            url: url,
            headers: {
              get(name) {
                const lower = String(name).toLowerCase();
                for (const k of Object.keys(hdrs)) {
                  if (k.toLowerCase() === lower) return String(hdrs[k]);
                }
                return null;
              }
            },
            text() { return Promise.resolve(route.body); },
            json() {
              try { return Promise.resolve(JSON.parse(route.body)); }
              catch (e) { return Promise.reject(e); }
            }
          });
        }
      }
      return Promise.reject(new Error("fetch is disabled in xsel2 sandbox"));
    };
  }

  const origDateNow = Date.now.bind(Date);
  Date.now = function() {
    return typeof global.__xsel_mock_now === "number" ? global.__xsel_mock_now : origDateNow();
  };

  const listeners = new Map();
  const timers = [];
  const microtasks = [];
  let nextTimerId = 1;

  function addListener(type, fn) {
    if (typeof fn !== "function") return;
    if (!listeners.has(type)) listeners.set(type, []);
    listeners.get(type).push(fn);
  }
  function removeListener(type, fn) {
    const list = listeners.get(type);
    if (!list) return;
    const idx = list.indexOf(fn);
    if (idx >= 0) list.splice(idx, 1);
  }

  global.addEventListener = addListener;
  global.removeEventListener = removeListener;
  if (global.document) {
    global.document.addEventListener = addListener;
    global.document.removeEventListener = removeListener;
    global.document.URL = initialUrl;
    global.document.readyState = "interactive";
    if (global.document.cookie === undefined) global.document.cookie = "";
  }

  global.setTimeout = function(fn) {
    const id = nextTimerId++;
    if (typeof fn === "function") timers.push({ id, fn });
    return id;
  };
  global.clearTimeout = function(id) {
    const idx = timers.findIndex((t) => t.id === id);
    if (idx >= 0) timers.splice(idx, 1);
  };
  global.setInterval = function() { return nextTimerId++; };
  global.clearInterval = function() {};
  global.requestAnimationFrame = function(fn) { return global.setTimeout(fn, 0); };
  global.cancelAnimationFrame = function(id) { global.clearTimeout(id); };
  global.queueMicrotask = function(fn) {
    if (typeof fn === "function") microtasks.push(fn);
  };

  defineInternalHook("__xsel_flush_events", function() {
    if (global.document) global.document.readyState = "complete";
    for (const ev of ["DOMContentLoaded", "load"]) {
      const list = listeners.get(ev);
      if (list) {
        const copy = list.splice(0, list.length);
        for (const fn of copy) fn({ type: ev, target: global.document });
      }
    }
    let ticks = 0;
    while ((microtasks.length > 0 || timers.length > 0) && ticks < 256) {
      ticks++;
      while (microtasks.length > 0) {
        const fn = microtasks.shift();
        fn();
      }
      if (timers.length > 0) {
        const t = timers.shift();
        t.fn();
      }
    }
  });
})(globalThis);
)XSEL_SHIMS"
