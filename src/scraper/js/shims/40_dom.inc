R"XSEL_SHIMS(
function installDomPolyfills(ctx) {
  const { global, cfg } = ctx;
  const doc = global.document;
  if (!doc || cfg.enable_dom_polyfills === false) return;

  function queryTag(root, tag) {
    const t = String(tag).trim();
    if (!t) return [];
    return Array.from(root.querySelectorAll(t === "*" ? "*" : t));
  }

  function queryClass(root, names) {
    const parts = String(names).trim().split(/\s+/).filter(Boolean);
    if (parts.length === 0) return [];
    const sel = parts.map(c => "." + c.replace(/([^\w-])/g, "\\$1")).join("");
    return Array.from(root.querySelectorAll(sel));
  }

  doc.URL = ctx.initialUrl;
  doc.readyState = "interactive";
  doc.referrer = typeof cfg.referrer === "string" ? cfg.referrer : "";
  doc.domain = global.location ? global.location.hostname : "";
  doc.compatMode = "CSS1Compat";
  doc.characterSet = "UTF-8";
  doc.charset = "UTF-8";
  doc.visibilityState = "visible";
  doc.hidden = false;
  ctx.installFnIfMissing(doc, "hasFocus", function() { return true; });

  Object.defineProperty(doc, "__xsel_current_script", {
    value: null,
    writable: true,
    configurable: true,
    enumerable: false
  });
  Object.defineProperty(doc, "currentScript", {
    get() { return this.__xsel_current_script || null; },
    configurable: true
  });

  const cookieJar = new Map();
  function setCookieString(raw) {
    const parts = String(raw).split(";");
    const kv = parts[0] || "";
    const eq = kv.indexOf("=");
    if (eq < 0) return;
    const name = kv.slice(0, eq).trim();
    const val = kv.slice(eq + 1).trim();
    if (!name) return;
    let expired = false;
    for (let i = 1; i < parts.length; ++i) {
      const attr = parts[i].trim();
      const aEq = attr.indexOf("=");
      if (aEq < 0) continue;
      const ak = attr.slice(0, aEq).trim().toLowerCase();
      const av = attr.slice(aEq + 1).trim();
      if (ak === "max-age" && Number(av) <= 0) expired = true;
      if (ak === "expires" && Date.parse(av) <= Date.now()) expired = true;
    }
    if (expired) cookieJar.delete(name);
    else cookieJar.set(name, val);
  }
  if (Array.isArray(cfg.initial_cookies)) {
    for (const c of cfg.initial_cookies) setCookieString(c);
  }
  ctx.registerStateProvider("cookies", () => Object.fromEntries(cookieJar.entries()));
  Object.defineProperty(doc, "cookie", {
    get() {
      if (cookieJar.size === 0) {
        ctx.reportNeededMock("cookie", "document.cookie", "", "document.cookie", []);
      }
      const out = [];
      for (const [k, v] of cookieJar.entries()) out.push(k + "=" + v);
      return out.join("; ");
    },
    set(v) { setCookieString(v); },
    configurable: true
  });

  ctx.installFnIfMissing(doc, "getElementsByTagName", function(tag) { return queryTag(doc, tag); });
  ctx.installFnIfMissing(doc, "getElementsByClassName", function(names) { return queryClass(doc, names); });
  ctx.installFnIfMissing(doc, "getElementsByName", function(name) {
    const escaped = String(name).replace(/\\/g, "\\\\").replace(/"/g, '\\"');
    return Array.from(doc.querySelectorAll('[name="' + escaped + '"]'));
  });

  for (const [prop, sel] of [["scripts", "script"], ["links", "a[href], area[href]"], ["images", "img"], ["forms", "form"]]) {
    Object.defineProperty(doc, prop, {
      get() { return Array.from(doc.querySelectorAll(sel)); },
      configurable: true
    });
  }

  ctx.installFnIfMissing(doc, "createDocumentFragment", function() {
    const frag = doc.createElement("div");
    frag.__xsel_is_fragment = true;
    frag.__xsel_frag_kids = [];
    const origFragAppend = frag.appendChild;
    frag.appendChild = function(k) {
      frag.__xsel_frag_kids.push(k);
      return origFragAppend.call(this, k);
    };
    return frag;
  });
  ctx.installFnIfMissing(doc, "createComment", function(text) { return doc.createTextNode(text || ""); });

  const sample = doc.documentElement || doc.createElement("div");
  const elProto = sample ? Object.getPrototypeOf(sample) : null;
  if (!elProto) return;

  if (typeof elProto.appendChild === "function" && !elProto.__xsel_frag_patched) {
    const origAppendChild = elProto.appendChild;
    elProto.appendChild = function(child) {
      if (child && child.__xsel_is_fragment) {
        const kids = (child.__xsel_frag_kids && child.__xsel_frag_kids.length > 0)
          ? child.__xsel_frag_kids.slice()
          : Array.from(child.children || []);
        child.__xsel_frag_kids = [];
        for (const k of kids) {
          origAppendChild.call(this, k);
        }
        return child;
      }
      return origAppendChild.call(this, child);
    };
    elProto.__xsel_frag_patched = true;
  }

  ctx.installFnIfMissing(elProto, "getElementsByTagName", function(tag) { return queryTag(this, tag); });
  ctx.installFnIfMissing(elProto, "getElementsByClassName", function(names) { return queryClass(this, names); });
  ctx.installFnIfMissing(elProto, "getBoundingClientRect", function() {
    return { top: 0, left: 0, right: 0, bottom: 0, width: 0, height: 0, x: 0, y: 0 };
  });
  ctx.installFnIfMissing(elProto, "focus", function() {});
  ctx.installFnIfMissing(elProto, "blur", function() {});
  ctx.installFnIfMissing(elProto, "click", function() {});
  ctx.installFnIfMissing(elProto, "contains", function(other) {
    let cur = other;
    while (cur) {
      if (cur === this) return true;
      cur = cur.parentElement;
    }
    return false;
  });

  function readClasses(el) {
    const raw = el.getAttribute("class") || "";
    return raw.trim() ? raw.trim().split(/\s+/) : [];
  }
  function writeClasses(el, list) {
    el.setAttribute("class", list.join(" "));
  }
  if (!("classList" in elProto)) {
    Object.defineProperty(elProto, "classList", {
      get() {
        const el = this;
        return {
          get length() { return readClasses(el).length; },
          item(i) { return readClasses(el)[i] ?? null; },
          contains(c) { return readClasses(el).includes(String(c)); },
          add(...tokens) {
            const list = readClasses(el);
            for (const t of tokens) {
              const s = String(t);
              if (s && !list.includes(s)) list.push(s);
            }
            writeClasses(el, list);
          },
          remove(...tokens) {
            const drop = new Set(tokens.map(String));
            writeClasses(el, readClasses(el).filter(c => !drop.has(c)));
          },
          toggle(token, force) {
            const s = String(token);
            const has = this.contains(s);
            const want = force === undefined ? !has : !!force;
            if (want && !has) this.add(s);
            else if (!want && has) this.remove(s);
            return want;
          },
          replace(oldToken, newToken) {
            const list = readClasses(el);
            const idx = list.indexOf(String(oldToken));
            if (idx < 0) return false;
            list[idx] = String(newToken);
            writeClasses(el, list);
            return true;
          },
          toString() { return el.getAttribute("class") || ""; }
        };
      },
      configurable: true
    });
  }

  function toDataAttr(prop) {
    return "data-" + String(prop).replace(/([A-Z])/g, "-$1").toLowerCase();
  }
  if (!("dataset" in elProto)) {
    Object.defineProperty(elProto, "dataset", {
      get() {
        const el = this;
        return new Proxy({}, {
          get(_t, k) {
            if (typeof k === "symbol") return undefined;
            const v = el.getAttribute(toDataAttr(k));
            return v === null ? undefined : v;
          },
          set(_t, k, v) {
            el.setAttribute(toDataAttr(k), String(v));
            return true;
          },
          deleteProperty(_t, k) {
            el.removeAttribute(toDataAttr(k));
            return true;
          },
          has(_t, k) {
            return typeof k === "string" && el.hasAttribute(toDataAttr(k));
          },
          ownKeys() {
            const keys = [];
            for (const name of Object.keys(el.attributes || {})) {
              if (name.startsWith("data-")) {
                keys.push(name.slice(5).replace(/-([a-z])/g, (_m, c) => c.toUpperCase()));
              }
            }
            return keys;
          },
          getOwnPropertyDescriptor(_t, k) {
            if (typeof k !== "string") return undefined;
            const v = el.getAttribute(toDataAttr(k));
            if (v === null) return undefined;
            return { value: v, writable: true, enumerable: true, configurable: true };
          }
        });
      },
      configurable: true
    });
  }

  const styleCache = new WeakMap();
  if (!("style" in elProto)) {
    Object.defineProperty(elProto, "style", {
      get() {
        let s = styleCache.get(this);
        if (s) return s;
        const map = new Map();
        const raw = this.getAttribute("style");
        if (raw) {
          for (const decl of raw.split(";")) {
            const idx = decl.indexOf(":");
            if (idx > 0) map.set(decl.slice(0, idx).trim().toLowerCase(), decl.slice(idx + 1).trim());
          }
        }
        const el = this;
        const toCss = k => String(k).replace(/([A-Z])/g, "-$1").toLowerCase();
        const syncAttr = () => {
          const css = api.cssText;
          if (css) {
            el.setAttribute("style", css);
          } else {
            el.removeAttribute("style");
          }
        };
        const api = {
          setProperty(k, v) { map.set(String(k).toLowerCase(), String(v)); syncAttr(); },
          getPropertyValue(k) { return map.get(String(k).toLowerCase()) || ""; },
          removeProperty(k) {
            const key = String(k).toLowerCase();
            const prev = map.get(key) || "";
            map.delete(key);
            syncAttr();
            return prev;
          },
          get cssText() {
            const parts = [];
            for (const [k, v] of map.entries()) parts.push(k + ": " + v);
            return parts.join("; ");
          },
          set cssText(v) {
            map.clear();
            for (const decl of String(v || "").split(";")) {
              const idx = decl.indexOf(":");
              if (idx > 0) map.set(decl.slice(0, idx).trim().toLowerCase(), decl.slice(idx + 1).trim());
            }
            syncAttr();
          }
        };
        s = new Proxy(api, {
          get(t, k) {
            if (k in t) return t[k];
            if (typeof k === "symbol") return undefined;
            return map.get(toCss(k)) || "";
          },
          set(t, k, v) {
            if (typeof k === "symbol") return false;
            if (k === "cssText") {
              t.cssText = v;
              return true;
            }
            map.set(toCss(k), String(v));
            syncAttr();
            return true;
          }
        });
        styleCache.set(this, s);
        return s;
      },
      configurable: true
    });
  }
}
)XSEL_SHIMS"