R"XSEL_SHIMS(
function installStorageAndBom(ctx) {
  const { global, cfg } = ctx;

  if (cfg.enable_storage !== false) {
    function makeStorage(kind, seed) {
      const map = new Map();
      if (seed && typeof seed === "object") {
        for (const [k, v] of Object.entries(seed)) map.set(String(k), String(v));
      }
      ctx.registerStateProvider(
        kind === "sessionStorage" ? "session_storage" : "local_storage",
        () => Object.fromEntries(map.entries())
      );
      return {
        get length() { return map.size; },
        getItem(k) {
          const sk = String(k);
          if (!map.has(sk)) {
            ctx.reportNeededMock("storage", kind, sk, kind + "." + sk, []);
            return null;
          }
          return map.get(sk);
        },
        setItem(k, v) { map.set(String(k), String(v)); },
        removeItem(k) { map.delete(String(k)); },
        clear() { map.clear(); },
        key(i) { return Array.from(map.keys())[i] ?? null; }
      };
    }
    ctx.installIfMissing(global, "localStorage", makeStorage("localStorage", cfg.initial_local_storage));
    ctx.installIfMissing(global, "sessionStorage", makeStorage("sessionStorage", cfg.initial_session_storage));
  }

  global.location = new global.URL(ctx.initialUrl);

  const lang = typeof cfg.language === "string" && cfg.language ? cfg.language : "en-US";
  const langs = Array.isArray(cfg.languages) && cfg.languages.length > 0 ? cfg.languages : [lang, "en"];
  const beaconCalls = [];
  ctx.registerStateProvider("beacons", () => beaconCalls.slice());

  ctx.installIfMissing(global, "navigator", {
    userAgent: cfg.user_agent || "Mozilla/5.0 (X11; Linux x86_64) xsel2/0.7",
    platform: cfg.platform || "Linux x86_64",
    language: lang,
    languages: langs,
    vendor: "Google Inc.",
    hardwareConcurrency: 4,
    maxTouchPoints: 0,
    onLine: true,
    cookieEnabled: true,
    sendBeacon(url, data) {
      beaconCalls.push({
        url: String(url ?? ""),
        data: data === undefined || data === null ? "" : String(data)
      });
      return true;
    }
  });

  const sw = Number(cfg.screen_width) || 1920;
  const sh = Number(cfg.screen_height) || 1080;
  const iw = Number(cfg.inner_width) || sw;
  const ih = Number(cfg.inner_height) || sh;
  const dpr = Number(cfg.device_pixel_ratio) || 1.0;

  ctx.installIfMissing(global, "screen", {
    width: sw,
    height: sh,
    availWidth: sw,
    availHeight: sh,
    colorDepth: 24,
    pixelDepth: 24,
    orientation: { type: "landscape-primary", angle: 0 }
  });
  ctx.installIfMissing(global, "innerWidth", iw);
  ctx.installIfMissing(global, "innerHeight", ih);
  ctx.installIfMissing(global, "outerWidth", sw);
  ctx.installIfMissing(global, "outerHeight", sh);
  ctx.installIfMissing(global, "devicePixelRatio", dpr);
  ctx.installIfMissing(global, "scrollX", 0);
  ctx.installIfMissing(global, "scrollY", 0);
  ctx.installIfMissing(global, "pageXOffset", 0);
  ctx.installIfMissing(global, "pageYOffset", 0);
  ctx.installFnIfMissing(global, "scrollTo", function() {});
  ctx.installFnIfMissing(global, "scrollBy", function() {});

  if (!global.history) {
    let histLen = 1;
    let histState = null;
    global.history = {
      get length() { return histLen; },
      get state() { return histState; },
      pushState(state, _title, url) {
        histState = state ?? null;
        histLen++;
        if (url !== undefined && url !== null) {
          global.location = new global.URL(String(url), global.location.href);
        }
      },
      replaceState(state, _title, url) {
        histState = state ?? null;
        if (url !== undefined && url !== null) {
          global.location = new global.URL(String(url), global.location.href);
        }
      },
      back() {},
      forward() {},
      go() {}
    };
  }

  const timeOrigin = Date.now();
  const perfEntries = [];
  if (!global.performance) global.performance = {};
  const perf = global.performance;
  ctx.installIfMissing(perf, "timeOrigin", timeOrigin);
  ctx.installFnIfMissing(perf, "now", function() { return Math.max(0, Date.now() - timeOrigin); });
  ctx.installFnIfMissing(perf, "mark", function(name) {
    const entry = { name: String(name), entryType: "mark", startTime: perf.now(), duration: 0 };
    perfEntries.push(entry);
    return entry;
  });
  ctx.installFnIfMissing(perf, "measure", function(name, startMark, endMark) {
    const s = startMark ? (perf.getEntriesByName(startMark, "mark").pop()?.startTime ?? 0) : 0;
    const e = endMark ? (perf.getEntriesByName(endMark, "mark").pop()?.startTime ?? perf.now()) : perf.now();
    const entry = { name: String(name), entryType: "measure", startTime: s, duration: Math.max(0, e - s) };
    perfEntries.push(entry);
    return entry;
  });
  ctx.installFnIfMissing(perf, "getEntriesByType", function(t) {
    return perfEntries.filter(e => e.entryType === String(t));
  });
  ctx.installFnIfMissing(perf, "getEntriesByName", function(n, t) {
    return perfEntries.filter(e => e.name === String(n) && (!t || e.entryType === String(t)));
  });
  function clearEntries(type, n) {
    for (let i = perfEntries.length - 1; i >= 0; --i) {
      if (perfEntries[i].entryType === type && (!n || perfEntries[i].name === String(n))) {
        perfEntries.splice(i, 1);
      }
    }
  }
  ctx.installFnIfMissing(perf, "clearMarks", n => clearEntries("mark", n));
  ctx.installFnIfMissing(perf, "clearMeasures", n => clearEntries("measure", n));
  ctx.installIfMissing(perf, "timing", { navigationStart: timeOrigin });

  ctx.registerStateProvider("location_href", () => global.location ? String(global.location.href || "") : "");
  ctx.registerStateProvider("history", () => ({
    length: global.history ? Number(global.history.length || 1) : 1,
    state: global.history ? (global.history.state ?? null) : null
  }));
  ctx.registerStateProvider("performance_entries", () => perfEntries.slice());

  const mediaMocks = new Map();
  ctx.defineHook("__xsel_add_media_mock", function(query, matches) {
    mediaMocks.set(String(query), !!matches);
  });
  ctx.installFnIfMissing(global, "matchMedia", function(query) {
    const q = String(query);
    if (!mediaMocks.has(q)) {
      ctx.reportNeededMock("match_media", "matchMedia", q, q, []);
    }
    return {
      get matches() { return mediaMocks.has(q) ? mediaMocks.get(q) : false; },
      media: q,
      onchange: null,
      addListener() {},
      removeListener() {},
      addEventListener() {},
      removeEventListener() {},
      dispatchEvent() { return false; }
    };
  });
  ctx.installFnIfMissing(global, "getComputedStyle", function() {
    return { getPropertyValue() { return ""; } };
  });
}
)XSEL_SHIMS"