R"XSEL_SHIMS(
function installUrl(ctx) {
  function safeDecodeURIComponent(s) {
    try { return decodeURIComponent(s); } catch (_) { return s; }
  }

  function resolveDotSegments(path) {
    const parts = path.split("/");
    const stack = [];
    for (let i = 0; i < parts.length; ++i) {
      const seg = parts[i];
      if (seg === "" && i === 0) continue;
      if (seg === "." || (seg === "" && i < parts.length - 1)) continue;
      if (seg === "..") {
        if (stack.length > 0) stack.pop();
      } else {
        stack.push(seg);
      }
    }
    const trailing = path.endsWith("/") || path.endsWith("/.") || path.endsWith("/..");
    const joined = "/" + stack.join("/");
    return trailing && joined !== "/" ? joined + "/" : joined;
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
      } else if (Array.isArray(init)) {
        for (const pair of init) {
          if (pair && pair.length >= 2) this._entries.push([String(pair[0]), String(pair[1])]);
        }
      } else if (init && typeof init === "object") {
        for (const [k, v] of Object.entries(init)) {
          this._entries.push([String(k), String(v)]);
        }
      }
    }
    get size() { return this._entries.length; }
    get(name) {
      const key = String(name);
      for (const [k, v] of this._entries) if (k === key) return v;
      return null;
    }
    getAll(name) {
      const key = String(name);
      return this._entries.filter(([k]) => k === key).map(([, v]) => v);
    }
    has(name) {
      const key = String(name);
      return this._entries.some(([k]) => k === key);
    }
    set(name, value) {
      const key = String(name);
      this.delete(key);
      this._entries.push([key, String(value)]);
    }
    append(name, value) { this._entries.push([String(name), String(value)]); }
    delete(name) {
      const key = String(name);
      this._entries = this._entries.filter(([k]) => k !== key);
    }
    sort() {
      this._entries.sort((a, b) => (a[0] < b[0] ? -1 : (a[0] > b[0] ? 1 : 0)));
    }
    forEach(cb, thisArg) {
      for (const [k, v] of this._entries) cb.call(thisArg, v, k, this);
    }
    *keys() { for (const [k] of this._entries) yield k; }
    *values() { for (const [, v] of this._entries) yield v; }
    entries() { return this._entries[Symbol.iterator](); }
    [Symbol.iterator]() { return this._entries[Symbol.iterator](); }
    toString() {
      return this._entries
        .map(([k, v]) => encodeURIComponent(k) + "=" + encodeURIComponent(v))
        .join("&");
    }
  }

  class XselURL {
    constructor(url, base) {
      let raw = String(url);
      if (base !== undefined && !/^[a-zA-Z][a-zA-Z0-9+.-]*:/.test(raw)) {
        const b = base instanceof XselURL ? base : new XselURL(String(base));
        if (raw === "") {
          raw = b.href;
        } else if (raw.startsWith("//")) {
          raw = b.protocol + raw;
        } else if (raw.startsWith("/")) {
          raw = b.origin + raw;
        } else if (raw.startsWith("?")) {
          raw = b.origin + b.pathname + raw;
        } else if (raw.startsWith("#")) {
          raw = b.origin + b.pathname + b.search + raw;
        } else {
          const dir = b.pathname.slice(0, b.pathname.lastIndexOf("/") + 1);
          const qIdx = raw.indexOf("?");
          const hIdx = raw.indexOf("#");
          const splitAt = qIdx >= 0 && hIdx >= 0 ? Math.min(qIdx, hIdx) : (qIdx >= 0 ? qIdx : hIdx);
          const relPath = splitAt >= 0 ? raw.slice(0, splitAt) : raw;
          const tail = splitAt >= 0 ? raw.slice(splitAt) : "";
          raw = b.origin + resolveDotSegments(dir + relPath) + tail;
        }
      }
      const m = raw.match(/^([a-zA-Z][a-zA-Z0-9+.-]*:)\/\/([^\/?#]*)([^?#]*)(\?[^#]*)?(#.*)?$/);
      if (!m) {
        this._opaque = true;
        this.href = raw;
        const colon = raw.indexOf(":");
        this.protocol = colon > 0 ? raw.slice(0, colon + 1).toLowerCase() : "";
        this.host = "";
        this.hostname = "";
        this.port = "";
        this._pathname = colon > 0 ? raw.slice(colon + 1) : raw;
        this._search = "";
        this._hash = "";
        this.origin = "null";
      } else {
        this._opaque = false;
        this.protocol = m[1].toLowerCase();
        const authority = m[2] || "";
        const at = authority.lastIndexOf("@");
        this.host = at >= 0 ? authority.slice(at + 1) : authority;
        if (this.host.startsWith("[")) {
          const rb = this.host.indexOf("]");
          if (rb >= 0) {
            this.hostname = this.host.slice(0, rb + 1);
            this.port = this.host[rb + 1] === ":" ? this.host.slice(rb + 2) : "";
          } else {
            this.hostname = this.host;
            this.port = "";
          }
        } else {
          const colon = this.host.indexOf(":");
          this.hostname = colon >= 0 ? this.host.slice(0, colon) : this.host;
          this.port = colon >= 0 ? this.host.slice(colon + 1) : "";
        }
        this._pathname = m[3] || "/";
        this._search = m[4] || "";
        this._hash = m[5] || "";
        this.origin = this.protocol + "//" + this.host;
        this._syncHref();
      }
      this.searchParams = new XselURLSearchParams(this._search);
    }
    _syncHref() {
      if (!this._opaque) {
        this.href = this.origin + this._pathname + this._search + this._hash;
      }
    }
    get pathname() { return this._pathname; }
    set pathname(v) {
      const s = String(v);
      this._pathname = s.startsWith("/") ? s : "/" + s;
      this._syncHref();
    }
    get search() { return this._search; }
    set search(v) {
      const s = String(v);
      this._search = !s ? "" : (s.startsWith("?") ? s : "?" + s);
      this.searchParams = new XselURLSearchParams(this._search);
      this._syncHref();
    }
    get hash() { return this._hash; }
    set hash(v) {
      const s = String(v);
      this._hash = !s ? "" : (s.startsWith("#") ? s : "#" + s);
      this._syncHref();
    }
    toString() { return this.href; }
  }

  ctx.installFnIfMissing(ctx.global, "URL", XselURL);
  ctx.installFnIfMissing(ctx.global, "URLSearchParams", XselURLSearchParams);
}
)XSEL_SHIMS"