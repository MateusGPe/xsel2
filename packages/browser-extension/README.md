# xsel2 MV3 Browser Extension

Runs `xsel2` DSL scrapers and direct JS step pipelines against the live page DOM using the `XSEL_USE_BROWSER_DOM=ON` WebAssembly build.

## Build WASM Binary

From the repository root (with Emscripten `emsdk` activated):

```bash
./scripts/build_wasm_browser_dom.sh
```

This builds the `wasm-browser-dom` preset and copies `xsel2.js` and `xsel2.wasm` into `packages/browser-extension/wasm/`.

## Load in Chrome / Edge

1. Open `chrome://extensions` (or `edge://extensions`).
2. Enable **Developer mode**.
3. Click **Load unpacked** and select `packages/browser-extension`.
4. Navigate to any web page and click the **xsel2 Live DOM Scraper** extension icon.

## JS SDK Usage

```js
import { initXsel2, registerCallback } from './xsel2_sdk.js';

const xsel = await initXsel2();

// 1. Run a DSL string against the live document
const dslRes = xsel.runDsl(`S = Scraper().find("h1").trim().set("title")`, document);

// 2. Fluent Scraper builder (Proxy dispatches any xsel2 step)
const res = xsel
  .scraper()
  .find('a', 'attribute', 'href')
  .unique()
  .set('links')
  .scrape(document);

// 3. Call a single step directly on JS values or a DOM Node
const trimmed = xsel.applyStep('trim', ['  hello  ']);
const price = xsel.applyStep('parse_price', '$19.99');

// 4. CSP-safe JS callback (avoids new Function / eval)
registerCallback('extractTitle', (node, doc, values) => values.map((v) => v.toUpperCase()));
const cbRes = xsel.runDsl(`S = Scraper().find("h1").eval_js("@cb:extractTitle").set("title")`, document);
```
