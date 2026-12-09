R"XSEL_SHIMS(
function installEncodingAndCrypto(ctx) {
  const { global, cfg } = ctx;

  if (cfg.enable_encoding !== false) {
    class XselTextEncoder {
      constructor() { this.encoding = "utf-8"; }
      encode(input) {
        const str = input === undefined ? "" : String(input);
        const bytes = [];
        for (let i = 0; i < str.length; ++i) {
          let cp = str.charCodeAt(i);
          if (cp >= 0xd800 && cp <= 0xdbff && i + 1 < str.length) {
            const lo = str.charCodeAt(i + 1);
            if (lo >= 0xdc00 && lo <= 0xdfff) {
              cp = 0x10000 + ((cp - 0xd800) << 10) + (lo - 0xdc00);
              i++;
            }
          }
          if (cp <= 0x7f) {
            bytes.push(cp);
          } else if (cp <= 0x7ff) {
            bytes.push(0xc0 | (cp >> 6), 0x80 | (cp & 0x3f));
          } else if (cp <= 0xffff) {
            bytes.push(0xe0 | (cp >> 12), 0x80 | ((cp >> 6) & 0x3f), 0x80 | (cp & 0x3f));
          } else {
            bytes.push(
              0xf0 | (cp >> 18),
              0x80 | ((cp >> 12) & 0x3f),
              0x80 | ((cp >> 6) & 0x3f),
              0x80 | (cp & 0x3f)
            );
          }
        }
        return new Uint8Array(bytes);
      }
      encodeInto(str, dest) {
        const s = String(str);
        let read = 0;
        let written = 0;
        for (let i = 0; i < s.length;) {
          const cp = s.codePointAt(i);
          const cu = cp > 0xffff ? 2 : 1;
          const b = this.encode(s.slice(i, i + cu));
          if (written + b.length > dest.length) {
            break;
          }
          dest.set(b, written);
          written += b.length;
          read += cu;
          i += cu;
        }
        return { read, written };
      }
    }

    class XselTextDecoder {
      constructor(label) {
        this.encoding = label ? String(label).toLowerCase() : "utf-8";
      }
      decode(input) {
        if (!input) return "";
        const u8 = input instanceof Uint8Array
          ? input
          : new Uint8Array(input.buffer || input, input.byteOffset || 0, input.byteLength || input.length || 0);
        let out = "";
        for (let i = 0; i < u8.length;) {
          const b0 = u8[i++];
          if (b0 < 0x80) {
            out += String.fromCharCode(b0);
          } else if ((b0 & 0xe0) === 0xc0 && i < u8.length) {
            const b1 = u8[i++] & 0x3f;
            out += String.fromCharCode(((b0 & 0x1f) << 6) | b1);
          } else if ((b0 & 0xf0) === 0xe0 && i + 1 < u8.length) {
            const b1 = u8[i++] & 0x3f;
            const b2 = u8[i++] & 0x3f;
            out += String.fromCharCode(((b0 & 0x0f) << 12) | (b1 << 6) | b2);
          } else if ((b0 & 0xf8) === 0xf0 && i + 2 < u8.length) {
            const b1 = u8[i++] & 0x3f;
            const b2 = u8[i++] & 0x3f;
            const b3 = u8[i++] & 0x3f;
            let cp = ((b0 & 0x07) << 18) | (b1 << 12) | (b2 << 6) | b3;
            if (cp < 0x10000 || cp > 0x10ffff) {
              out += "\ufffd";
            } else {
              cp -= 0x10000;
              out += String.fromCharCode(0xd800 + (cp >> 10), 0xdc00 + (cp & 0x3ff));
            }
          } else {
            out += "\ufffd";
          }
        }
        return out;
      }
    }

    ctx.installFnIfMissing(global, "TextEncoder", XselTextEncoder);
    ctx.installFnIfMissing(global, "TextDecoder", XselTextDecoder);
  }

  if (cfg.enable_crypto !== false && !global.crypto) {
    const HEX = [];
    for (let i = 0; i < 256; ++i) HEX.push(i.toString(16).padStart(2, "0"));
    global.crypto = {
      getRandomValues(arr) {
        if (!arr || typeof arr.length !== "number") {
          throw new TypeError("Expected TypedArray");
        }
        const isBigInt = (typeof BigInt64Array !== "undefined" && arr instanceof BigInt64Array) ||
                         (typeof BigUint64Array !== "undefined" && arr instanceof BigUint64Array);
        for (let i = 0; i < arr.length; ++i) {
          if (isBigInt) {
            const hi = BigInt((Math.random() * 0x100000000) >>> 0);
            const lo = BigInt((Math.random() * 0x100000000) >>> 0);
            arr[i] = (hi << 32n) | lo;
          } else {
            arr[i] = (Math.random() * 0x100000000) >>> 0;
          }
        }
        return arr;
      },
      randomUUID() {
        const b = new Uint8Array(16);
        this.getRandomValues(b);
        b[6] = (b[6] & 0x0f) | 0x40;
        b[8] = (b[8] & 0x3f) | 0x80;
        return (
          HEX[b[0]] + HEX[b[1]] + HEX[b[2]] + HEX[b[3]] + "-" +
          HEX[b[4]] + HEX[b[5]] + "-" +
          HEX[b[6]] + HEX[b[7]] + "-" +
          HEX[b[8]] + HEX[b[9]] + "-" +
          HEX[b[10]] + HEX[b[11]] + HEX[b[12]] + HEX[b[13]] + HEX[b[14]] + HEX[b[15]]
        );
      }
    };
  }
}
)XSEL_SHIMS"