R"XSEL_SHIMS(
function installEventsAndTimers(ctx) {
  const { global, cfg } = ctx;

  class XselEvent {
    constructor(type, init) {
      const opts = init && typeof init === "object" ? init : {};
      this.type = String(type);
      this.bubbles = !!opts.bubbles;
      this.cancelable = !!opts.cancelable;
      this.defaultPrevented = false;
      this.target = null;
      this.currentTarget = null;
      this._stopped = false;
      this._stoppedImmediate = false;
    }
    preventDefault() { if (this.cancelable) this.defaultPrevented = true; }
    stopPropagation() { this._stopped = true; }
    stopImmediatePropagation() { this._stopped = true; this._stoppedImmediate = true; }
  }

  class XselCustomEvent extends XselEvent {
    constructor(type, init) {
      super(type, init);
      this.detail = init && typeof init === "object" && "detail" in init ? init.detail : null;
    }
  }

  ctx.installFnIfMissing(global, "Event", XselEvent);
  ctx.installFnIfMissing(global, "CustomEvent", XselCustomEvent);

  const listenerRegistry = new WeakMap();
  function getTargetMap(target) {
    let m = listenerRegistry.get(target);
    if (!m) {
      m = new Map();
      listenerRegistry.set(target, m);
    }
    return m;
  }
  function addTargetListener(target, type, fn) {
    if (typeof fn !== "function") return;
    const m = getTargetMap(target);
    const key = String(type);
    if (!m.has(key)) m.set(key, []);
    const list = m.get(key);
    if (!list.includes(fn)) list.push(fn);
  }
  function removeTargetListener(target, type, fn) {
    const m = listenerRegistry.get(target);
    if (!m) return;
    const list = m.get(String(type));
    if (!list) return;
    const idx = list.indexOf(fn);
    if (idx >= 0) list.splice(idx, 1);
  }
  function dispatchTargetEvent(target, ev) {
    const event = typeof ev === "string" ? new XselEvent(ev) : ev;
    if (!event || !event.type) return true;
    event.target = event.target || target;
    event.currentTarget = target;
    const m = listenerRegistry.get(target);
    const list = m ? m.get(event.type) : null;
    if (list && list.length > 0) {
      for (const fn of list.slice()) {
        if (event._stoppedImmediate) break;
        ctx.safeCall(fn, target, [event]);
      }
    }
    return !event.defaultPrevented;
  }

  class XselAbortSignal {
    constructor() {
      this.aborted = false;
      this.reason = undefined;
    }
    addEventListener(type, fn) { addTargetListener(this, type, fn); }
    removeEventListener(type, fn) { removeTargetListener(this, type, fn); }
    dispatchEvent(ev) { return dispatchTargetEvent(this, ev); }
  }

  class XselAbortController {
    constructor() { this.signal = new XselAbortSignal(); }
    abort(reason) {
      if (this.signal.aborted) return;
      this.signal.aborted = true;
      this.signal.reason = reason !== undefined ? reason : new Error("AbortError");
      dispatchTargetEvent(this.signal, new XselEvent("abort"));
    }
  }

  ctx.installFnIfMissing(global, "AbortSignal", XselAbortSignal);
  ctx.installFnIfMissing(global, "AbortController", XselAbortController);

  global.addEventListener = (type, fn) => addTargetListener(global, type, fn);
  global.removeEventListener = (type, fn) => removeTargetListener(global, type, fn);
  global.dispatchEvent = (ev) => dispatchTargetEvent(global, ev);

  if (global.document) {
    global.document.addEventListener = (type, fn) => addTargetListener(global.document, type, fn);
    global.document.removeEventListener = (type, fn) => removeTargetListener(global.document, type, fn);
    global.document.dispatchEvent = (ev) => dispatchTargetEvent(global.document, ev);
    ctx.installFnIfMissing(global.document, "createEvent", function() { return new XselEvent(""); });

    const sample = global.document.documentElement || global.document.createElement("div");
    const elProto = sample ? Object.getPrototypeOf(sample) : null;
    if (elProto) {
      ctx.installFnIfMissing(elProto, "addEventListener", function(type, fn) {
        addTargetListener(this, type, fn);
      });
      ctx.installFnIfMissing(elProto, "removeEventListener", function(type, fn) {
        removeTargetListener(this, type, fn);
      });
      ctx.installFnIfMissing(elProto, "dispatchEvent", function(ev) {
        return dispatchTargetEvent(this, ev);
      });
    }
  }

  const timers = [];
  const microtasks = [];
  let microHead = 0;
  let nextTimerId = 1;
  let seqCounter = 0;
  const maxIntervalTicks = Number.isFinite(cfg.max_interval_ticks) ? Math.max(0, cfg.max_interval_ticks) : 3;

  function scheduleTimer(fn, delay, args, repeatRemaining) {
    const id = nextTimerId++;
    if (typeof fn === "function") {
      timers.push({
        id,
        fn,
        delay: Math.max(0, Number(delay) || 0),
        seq: seqCounter++,
        args,
        repeatRemaining
      });
    }
    return id;
  }

  if (cfg.enable_timers !== false) {
    global.setTimeout = function(fn, delay, ...args) {
      return scheduleTimer(fn, delay, args, 0);
    };
    global.clearTimeout = function(id) {
      const idx = timers.findIndex(t => t.id === id);
      if (idx >= 0) timers.splice(idx, 1);
    };
    global.setInterval = function(fn, delay, ...args) {
      if (maxIntervalTicks <= 0) return nextTimerId++;
      return scheduleTimer(fn, delay, args, maxIntervalTicks);
    };
    global.clearInterval = global.clearTimeout;
    global.requestAnimationFrame = function(fn) { return global.setTimeout(fn, 0); };
    global.cancelAnimationFrame = function(id) { global.clearTimeout(id); };
  }

  global.queueMicrotask = function(fn) {
    if (typeof fn === "function") microtasks.push(fn);
  };

  function drainMicrotasks() {
    while (microHead < microtasks.length) {
      const fn = microtasks[microHead++];
      ctx.safeCall(fn, undefined, []);
    }
    if (microHead > 0) {
      microtasks.length = 0;
      microHead = 0;
    }
  }

  ctx.defineHook("__xsel_flush_events", function() {
    if (global.document) global.document.readyState = "complete";
    for (const evName of ["DOMContentLoaded", "load"]) {
      if (global.document) dispatchTargetEvent(global.document, new XselEvent(evName));
      dispatchTargetEvent(global, new XselEvent(evName));
    }
    let ticks = 0;
    while ((microHead < microtasks.length || timers.length > 0) && ticks < 256) {
      ticks++;
      drainMicrotasks();
      if (timers.length > 0) {
        let bestIdx = 0;
        for (let i = 1; i < timers.length; ++i) {
          const a = timers[i];
          const b = timers[bestIdx];
          if (a.delay < b.delay || (a.delay === b.delay && a.seq < b.seq)) {
            bestIdx = i;
          }
        }
        const t = timers.splice(bestIdx, 1)[0];
        ctx.safeCall(t.fn, undefined, t.args);
        if (t.repeatRemaining > 1) {
          t.repeatRemaining--;
          t.seq = seqCounter++;
          timers.push(t);
        }
      }
    }
    drainMicrotasks();
  });
}
)XSEL_SHIMS"