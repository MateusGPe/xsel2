R"XSEL_SHIMS(
function installFetchAndObservers(ctx) {
  const { global, cfg } = ctx;

  if (cfg.enable_observers !== false) {
    class NoopObserver {
      observe() {}
      unobserve() {}
      disconnect() {}
      takeRecords() { return []; }
    }
    ctx.installFnIfMissing(global, "ResizeObserver", NoopObserver);
    ctx.installFnIfMissing(global, "IntersectionObserver", NoopObserver);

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
    ctx.installFnIfMissing(global, "MutationObserver", XselMutationObserver);

    ctx.defineHook("__xsel_notify_mutation", function(rec) {
      if (mutationObservers.length === 0 || !rec) return;
      const type = rec.op === "setAttribute" || rec.op === "removeAttribute"
        ? "attributes"
        : (rec.op === "textContent" ? "characterData" : "childList");
      const domRec = {
        type,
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
              if (batch.length > 0) ctx.safeCall(obs._cb, obs, [batch, obs]);
            });
          }
        }
      }
    });
  }

  class XselHeaders {
    constructor(init) {
      this._map = new Map();
      if (init instanceof XselHeaders) {
        for (const [k, v] of init.entries()) this._map.set(k, v);
      } else if (Array.isArray(init)) {
        for (const pair of init) {
          if (pair && pair.length >= 2) this.append(pair[0], pair[1]);
        }
      } else if (init && typeof init === "object") {
        for (const [k, v] of Object.entries(init)) this.set(k, v);
      }
    }
    get(name) { return this._map.get(String(name).toLowerCase()) ?? null; }
    set(name, value) { this._map.set(String(name).toLowerCase(), String(value)); }
    has(name) { return this._map.has(String(name).toLowerCase()); }
    delete(name) { this._map.delete(String(name).toLowerCase()); }
    append(name, value) {
      const k = String(name).toLowerCase();
      const prev = this._map.get(k);
      this._map.set(k, prev !== undefined ? prev + ", " + String(value) : String(value));
    }
    forEach(cb, thisArg) {
      for (const [k, v] of this._map.entries()) cb.call(thisArg, v, k, this);
    }
    entries() { return this._map.entries(); }
    [Symbol.iterator]() { return this._map.entries(); }
  }
  ctx.installFnIfMissing(global, "Headers", XselHeaders);

  const fetchRoutes = [];
  ctx.defineHook("__xsel_add_fetch_mock", function(pattern, status, body, headers) {
    fetchRoutes.push({
      pattern: String(pattern),
      status: Number(status) || 200,
      body: String(body ?? ""),
      headers: headers && typeof headers === "object" ? headers : {}
    });
  });

  const fetchRequests = [];
  ctx.registerStateProvider("fetch_requests", () => fetchRequests.slice());

  if (cfg.enable_fetch_stub !== false) {
    function makeResponse(url, route) {
      const hdrs = new XselHeaders(route.headers);
      const makeObj = () => ({
        ok: route.status >= 200 && route.status < 300,
        status: route.status,
        statusText: "",
        url,
        headers: hdrs,
        text() { return Promise.resolve(route.body); },
        json() {
          try { return Promise.resolve(JSON.parse(route.body)); }
          catch (e) { return Promise.reject(e); }
        },
        arrayBuffer() {
          if (typeof global.TextEncoder === "function") {
            return Promise.resolve(new global.TextEncoder().encode(route.body).buffer);
          }
          return Promise.resolve(new ArrayBuffer(0));
        },
        blob() {
          return Promise.resolve({ size: route.body.length, type: hdrs.get("content-type") || "", text: () => Promise.resolve(route.body) });
        },
        clone() { return makeObj(); }
      });
      return makeObj();
    }

    ctx.installFnIfMissing(global, "fetch", function(input, init) {
      if (init && init.signal && init.signal.aborted) {
        const err = new Error("The operation was aborted.");
        err.name = "AbortError";
        return Promise.reject(err);
      }
      const url = typeof input === "string" ? input : (input && input.url ? String(input.url) : String(input));
      const method = init && init.method ? String(init.method).toUpperCase() : "GET";
      const reqHeaders = {};
      if (init && init.headers) {
        for (const [hk, hv] of new XselHeaders(init.headers).entries()) {
          reqHeaders[hk] = hv;
        }
      }
      const reqBody = init && init.body !== undefined && init.body !== null ? String(init.body) : "";
      for (let i = fetchRoutes.length - 1; i >= 0; --i) {
        const route = fetchRoutes[i];
        if (url.includes(route.pattern)) {
          fetchRequests.push({ url, method, headers: reqHeaders, body: reqBody, matched: true });
          return Promise.resolve(makeResponse(url, route));
        }
      }
      fetchRequests.push({ url, method, headers: reqHeaders, body: reqBody, matched: false });
      ctx.reportNeededMock("fetch", "fetch", url, url, []);
      return Promise.reject(new Error("fetch is disabled in xsel2 sandbox"));
    });
  }
}
)XSEL_SHIMS"