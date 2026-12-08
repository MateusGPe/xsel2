R"XSEL_SHIMS(
const ctx = installCore(globalThis);
installUrl(ctx);
installEncodingAndCrypto(ctx);
installStorageAndBom(ctx);
installDomPolyfills(ctx);
installEventsAndTimers(ctx);
installFetchAndObservers(ctx);

(function() {
  const baselineGlobals = new Set(Object.getOwnPropertyNames(globalThis));
  const skipGlobals = new Set(["node", "values", "dict"]);
  ctx.defineHook("__xsel_get_shim_state", function() {
    const snap = ctx.getStateSnapshot();
    const winGlobals = {};
    for (const key of Object.getOwnPropertyNames(globalThis)) {
      if (baselineGlobals.has(key) || skipGlobals.has(key) || key.startsWith("__xsel_")) {
        continue;
      }
      const val = globalThis[key];
      if (typeof val === "function" || val === undefined) {
        continue;
      }
      try {
        winGlobals[key] = JSON.parse(JSON.stringify(val));
      } catch (_) {
        winGlobals[key] = String(val);
      }
    }
    snap.window_globals = winGlobals;
    return snap;
  });
})();
)XSEL_SHIMS"