R"XSEL_SHIMS(
function installCore(global) {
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

  if (!global.console) {
    const noop = function() {};
    global.console = { log: noop, warn: noop, error: noop, info: noop, debug: noop };
  }

  const origDateNow = Date.now.bind(Date);
  Date.now = function() {
    return typeof global.__xsel_mock_now === "number" ? global.__xsel_mock_now : origDateNow();
  };

  const cfg = (global.__XSEL_SHIM_CONFIG__ && typeof global.__XSEL_SHIM_CONFIG__ === "object")
    ? global.__XSEL_SHIM_CONFIG__
    : {};
  const initialUrl = typeof global.__XSEL_URL__ === "string" ? global.__XSEL_URL__ : "about:blank";
  delete global.__XSEL_SHIM_CONFIG__;
  delete global.__XSEL_URL__;

  const stateProviders = new Map();

  return {
    global,
    cfg,
    initialUrl,
    registerStateProvider(key, fn) {
      if (typeof key === "string" && typeof fn === "function") {
        stateProviders.set(key, fn);
      }
    },
    getStateSnapshot() {
      const out = {};
      for (const [k, fn] of stateProviders.entries()) {
        try {
          out[k] = fn();
        } catch (_) {}
      }
      return out;
    },
    reportNeededMock(kind, target, key, path, args) {
      const rec = global.__xsel_native_record_needed_mock;
      if (typeof rec === "function") {
        rec(String(kind), String(target || ""), String(key || ""),
            String(path || ""), Array.isArray(args) ? args : []);
      }
    },
    defineHook(name, fn) {
      Object.defineProperty(global, name, {
        value: fn,
        writable: false,
        configurable: false,
        enumerable: false
      });
    },
    installIfMissing(target, name, val) {
      if (target && target[name] === undefined) {
        target[name] = val;
      }
    },
    installFnIfMissing(target, name, fn) {
      if (target && typeof target[name] !== "function") {
        target[name] = fn;
      }
    },
    safeCall(fn, thisArg, args) {
      try {
        return fn.apply(thisArg, args);
      } catch (err) {
        if (global.console && typeof global.console.error === "function") {
          global.console.error(err);
        }
        return undefined;
      }
    }
  };
}
)XSEL_SHIMS"