#!/usr/bin/env node
/**
 * Headless Chrome TDD test suite for xsel2 Browser DOM WASM + SDK + content.js.
 *
 * Usage:
 *   node tests/browser_dom/test_browser_dom.mjs [--ext-dir packages/browser-extension] [--chrome /usr/bin/google-chrome]
 */

import http from 'node:http';
import fs from 'node:fs';
import path from 'node:path';
import assert from 'node:assert/strict';
import { spawn } from 'node:child_process';
import { fileURLToPath, pathToFileURL } from 'node:url';

const __dirname = path.dirname(fileURLToPath(import.meta.url));
const ROOT_DIR = path.resolve(__dirname, '..', '..');

function parseArgs(argv) {
  const opts = {
    extDir: path.join(ROOT_DIR, 'packages', 'browser-extension'),
    chromePath: process.env.CHROME_BIN || '/usr/bin/google-chrome',
  };
  for (let i = 2; i < argv.length; i++) {
    if (argv[i] === '--ext-dir' && argv[i + 1]) opts.extDir = path.resolve(argv[++i]);
    else if (argv[i] === '--chrome' && argv[i + 1]) opts.chromePath = argv[++i];
  }
  return opts;
}

const opts = parseArgs(process.argv);

const TEST_HTML = `<!doctype html>
<html lang="en">
<head>
  <meta charset="utf-8" />
  <title>xsel2 Browser DOM TDD</title>
</head>
<body>
  <main id="test-root"></main>
  <script type="module">
    async function postReport(payload) {
      await fetch('/report', {
        method: 'POST',
        headers: { 'Content-Type': 'application/json' },
        body: JSON.stringify(payload),
      });
    }
    window.addEventListener('error', (e) => {
      postReport({ ok: false, passed: 0, failed: 1, results: [{ name: 'window.error', ok: false, error: String(e.message || e.error) }] });
    });
    window.addEventListener('unhandledrejection', (e) => {
      postReport({ ok: false, passed: 0, failed: 1, results: [{ name: 'unhandledrejection', ok: false, error: String(e.reason && e.reason.stack ? e.reason.stack : e.reason) }] });
    });
    const results = [];
    let passed = 0;
    let failed = 0;

    function assertEq(actual, expected, msg) {
      const a = JSON.stringify(actual);
      const e = JSON.stringify(expected);
      if (a !== e) {
        throw new Error((msg ? msg + ': ' : '') + 'expected ' + e + ', got ' + a);
      }
    }

    function assertTrue(cond, msg) {
      if (!cond) {
        throw new Error(msg || 'Expected condition to be true');
      }
    }

    async function runTest(name, fn) {
      try {
        await fn();
        passed++;
        results.push({ name, ok: true });
      } catch (err) {
        failed++;
        results.push({
          name,
          ok: false,
          error: String(err && err.stack ? err.stack : err),
        });
      }
    }

    function resetDom(html) {
      const root = document.getElementById('test-root');
      root.innerHTML = html;
      return root;
    }

    const { initXsel2 } = await import('/src/xsel2_sdk.js');
    const xsel = await initXsel2({
      moduleUrl: '/wasm/xsel2.js',
      wasmUrl: '/wasm/xsel2.wasm',
    });

    // 1. autoSync: attributes mutation without manual syncIfStale()
    await runTest('autoSync: attributes mutation updates without manual syncIfStale', async () => {
      const root = resetDom('<article class="card" data-price="10"><h2 class="title">Alpha</h2></article>');
      const handle = xsel.attachDom(root);
      try {
        const dsl = 'main = Scraper() | find_all(".card", Value.Attribute, "data-price") -> "items"';
        assertEq(xsel.runDsl(dsl, handle).data.items, '10', 'initial attr');
        root.querySelector('.card').setAttribute('data-price', '99');
        await Promise.resolve();
        assertEq(xsel.runDsl(dsl, handle).data.items, '99', 'mutated attr without syncIfStale');
      } finally {
        handle.dispose();
      }
    });

    // 2. autoSync: characterData mutation without manual syncIfStale()
    await runTest('autoSync: characterData mutation updates runDsl and scrapeKeep without syncIfStale', async () => {
      const root = resetDom('<article class="card"><h2 class="title">Initial</h2></article>');
      const handle = xsel.attachDom(root);
      try {
        const dsl = 'main = Scraper() | find_all(".card .title", Value.Text) -> "items"';
        assertEq(xsel.runDsl(dsl, handle).data.items, 'Initial', 'initial text');

        const textNode = root.querySelector('.card .title').firstChild;
        textNode.data = 'Updated';
        await Promise.resolve();
        assertEq(xsel.runDsl(dsl, handle).data.items, 'Updated', 'runDsl after characterData');

        const sc = xsel.scraper();
        try {
          sc.findAll('.card .title', 'text').as('items');
          const res = sc.scrapeKeep(handle);
          assertEq(res.data.items, 'Updated', 'scrapeKeep after characterData');
        } finally {
          sc.dispose();
        }
      } finally {
        handle.dispose();
      }
    });

    // 3. autoSync: childList mutation (textContent + appendChild) without manual syncIfStale()
    await runTest('autoSync: childList mutation updates without manual syncIfStale', async () => {
      const root = resetDom('<div class="list"><span class="item">One</span></div>');
      const handle = xsel.attachDom(root);
      try {
        const dsl = 'main = Scraper() | find_all(".item", Value.Text) -> "items"';
        assertEq(xsel.runDsl(dsl, handle).data.items, 'One', 'initial childList');

        root.querySelector('.item').textContent = 'Replaced';
        const second = document.createElement('span');
        second.className = 'item';
        second.textContent = 'Two';
        root.querySelector('.list').appendChild(second);
        await Promise.resolve();

        assertEq(xsel.runDsl(dsl, handle).data.items, ['Replaced', 'Two'], 'mutated childList');
      } finally {
        handle.dispose();
      }
    });

    // 4. autoSync: false keeps snapshot stale until explicit syncIfStale()
    await runTest('autoSync=false stays stale until syncIfStale()', async () => {
      const root = resetDom('<p class="msg">Before</p>');
      const handle = xsel.attachDom(root, { observeMutations: true, autoSync: false });
      try {
        const dsl = 'main = Scraper() | find_all(".msg", Value.Text) -> "items"';
        assertEq(xsel.runDsl(dsl, handle).data.items, 'Before', 'initial');
        root.querySelector('.msg').firstChild.data = 'After';
        await Promise.resolve();
        assertTrue(handle.isStale(), 'handle.isStale() should be true');
        assertEq(xsel.runDsl(dsl, handle).data.items, 'Before', 'stale read before syncIfStale');
        assertTrue(handle.syncIfStale(), 'syncIfStale() should return true');
        assertEq(xsel.runDsl(dsl, handle).data.items, 'After', 'fresh read after syncIfStale');
      } finally {
        handle.dispose();
      }
    });

    // 5. BrowserAttachOptions subtree filters: default vs opt-in
    await runTest('BrowserAttachOptions subtree filters (default vs skipScriptStyle/skipSvg/skipWhitespaceText)', async () => {
      const root = resetDom(
        '<div id="box">\\n' +
        '  <script>var x = 1;<' + '/script>\\n' +
        '  <style>.a { color: red; }</style>\\n' +
        '  <svg><path d="M0 0"></path></svg>\\n' +
        '  <div id="ws">   \\n   <span>Hello</span>   \\n   </div>\\n' +
        '</div>'
      );

      // Default: all nodes present
      const hDef = xsel.attachDom(root);
      try {
        assertEq(xsel.runDsl('main = Scraper() | find_all("script", Value.Text) -> "items"', hDef).data.items, 'var x = 1;', 'default script');
        assertEq(xsel.runDsl('main = Scraper() | find_all("style", Value.Text) -> "items"', hDef).data.items, '.a { color: red; }', 'default style');
        assertEq(xsel.runDsl('main = Scraper() | find_all("svg path", Value.Attribute, "d") -> "items"', hDef).data.items, 'M0 0', 'default svg');
      } finally {
        hDef.dispose();
      }

      // skipScriptStyle: true
      const hNoScript = xsel.attachDom(root, { skipScriptStyle: true });
      try {
        assertEq(xsel.runDsl('main = Scraper() | find_all("script", Value.Text) -> "items"', hNoScript).data.items, undefined, 'skipScriptStyle script');
        assertEq(xsel.runDsl('main = Scraper() | find_all("style", Value.Text) -> "items"', hNoScript).data.items, undefined, 'skipScriptStyle style');
        assertEq(xsel.runDsl('main = Scraper() | find_all("svg path", Value.Attribute, "d") -> "items"', hNoScript).data.items, 'M0 0', 'skipScriptStyle keeps svg');
      } finally {
        hNoScript.dispose();
      }

      // skipSvg: true
      const hNoSvg = xsel.attachDom(root, { skipSvg: true });
      try {
        assertEq(xsel.runDsl('main = Scraper() | find_all("svg path", Value.Attribute, "d") -> "items"', hNoSvg).data.items, undefined, 'skipSvg excludes path');
        assertEq(xsel.runDsl('main = Scraper() | find_all("script", Value.Text) -> "items"', hNoSvg).data.items, 'var x = 1;', 'skipSvg keeps script');
      } finally {
        hNoSvg.dispose();
      }

      // skipWhitespaceText: true
      const hNoWs = xsel.attachDom(root, { skipWhitespaceText: true });
      try {
        const xpText = xsel.runDsl('main = Scraper() | xpath(".//div[@id=\\'ws\\']/text()") -> "items"', hNoWs).data.items;
        assertEq(xpText, undefined, 'skipWhitespaceText omits whitespace-only text nodes');
        assertEq(xsel.runDsl('main = Scraper() | find_all("#ws span", Value.Text) -> "items"', hNoWs).data.items, 'Hello', 'skipWhitespaceText keeps span text');
      } finally {
        hNoWs.dispose();
      }
    });

    // 6. Uniform DomHandle support for runSelector, runPipeline, runDslTrace
    await runTest('Uniform DomHandle support across runSelector, runPipeline, and runDslTrace', async () => {
      const root = resetDom('<section><div class="card"><h2 class="title">Card A</h2></div><div class="card"><h2 class="title">Card B</h2></div></section>');
      const handle = xsel.attachDom(root);
      try {
        const selRes = xsel.runSelector('.card .title', handle);
        assertTrue(selRes.ok, 'runSelector(handle) ok');
        assertEq(selRes.data.matches, [{ text: 'Card A' }, { text: 'Card B' }], 'runSelector(handle) matches');

        const pipeRes = xsel.runPipeline(
          [
            { name: 'find_all', args: ['.card .title', 'text'] },
            { name: 'as', args: ['titles'] },
          ],
          handle
        );
        assertTrue(pipeRes.ok, 'runPipeline(handle) ok');
        assertEq(pipeRes.data.titles, ['Card A', 'Card B'], 'runPipeline(handle) titles');

        assertTrue(typeof xsel.module.run_dsl_trace_handle === 'function', 'run_dsl_trace_handle bound');
        const traceRes = xsel.runDslTrace('main = Scraper() | find_all(".card .title", Value.Text) -> "items"', handle);
        // Either succeeds (if trace enabled) or returns explicit trace-disabled error without crashing
        assertTrue(typeof traceRes.ok === 'boolean', 'runDslTrace(handle) returns envelope');
      } finally {
        handle.dispose();
      }
    });

    // 7. One-shot attachOptions on runDsl, runSelector, runPipeline
    await runTest('One-shot attachOptions forwarded on runDsl, runSelector, runPipeline', async () => {
      const root = resetDom('<div><script>var secret = 42;<' + '/script><svg><path d="M1 1"></path></svg><p class="ok">Yes</p></div>');

      const dslRes = xsel.runDsl('main = Scraper() | find_all("script", Value.Text) -> "items"', root, {
        attachOptions: { skipScriptStyle: true },
      });
      assertEq(dslRes.data.items, undefined, 'runDsl one-shot skipScriptStyle');

      const selRes = xsel.runSelector('script', root, {
        attachOptions: { skipScriptStyle: true },
      });
      assertEq(selRes.data.matches, undefined, 'runSelector one-shot skipScriptStyle');

      const pipeRes = xsel.runPipeline(
        [{ name: 'find_all', args: ['svg path', 'attr', 'd'] }, { name: 'as', args: ['paths'] }],
        root,
        { attachOptions: { skipSvg: true } }
      );
      assertEq(pipeRes.data.paths, undefined, 'runPipeline one-shot skipSvg');
    });

    await postReport({ ok: failed === 0, passed, failed, results });
  </script>
</body>
</html>
`;

// Node-side unit test for content.js lifecycle (lazy DomHandle cache, rootSelector, RESET_DOM, pagehide)
async function runContentJsLifecycleTests(extDir) {
  let listener = null;
  const pagehideListeners = [];
  let attachCalls = 0;
  let disposeCalls = 0;
  const runCalls = [];

  const makeHandle = (node) => {
    let valid = true;
    return {
      _native: { node },
      isValid: () => valid,
      dispose: () => {
        if (valid) {
          valid = false;
          disposeCalls++;
        }
      },
    };
  };

  const fakeSdk = {
    attachDom: (node) => {
      attachCalls++;
      return makeHandle(node);
    },
    runDsl: (dsl, target, options) => {
      runCalls.push({ op: 'runDsl', target, options });
      return { ok: true, data: { dsl } };
    },
    runSelector: (selector, target, options) => {
      runCalls.push({ op: 'runSelector', target, options });
      return { ok: true, data: { selector } };
    },
    runPipeline: (steps, target, options) => {
      runCalls.push({ op: 'runPipeline', target, options });
      return { ok: true, data: { steps } };
    },
    applyStep: (name, input, ...args) => ({ ok: true, data: { name, input, args } }),
    listSteps: () => ({ ok: true, methods: [] }),
  };

  const fakeDoc = {
    querySelector: (sel) => (sel === '#scoped' ? { id: 'scoped' } : null),
  };

  // Serve content.js + a mock xsel2_sdk.js? No, content.js imports via chrome.runtime.getURL + dynamic import,
  // so we load content.js via a temporary data/http or test its behavior by mocking globals before import.
  // Since Node's native ESM loader cannot import `chrome-extension://` URLs without a hook, we test
  // content.js by rewriting chrome.runtime.getURL to point to a tiny local temp module or checking
  // a mockable factory. Let's serve a local test-only module if needed, or load content.js with a temp file.
  const tmpSdkPath = path.join(__dirname, '.tmp_mock_sdk.mjs');
  fs.writeFileSync(tmpSdkPath, 'export async function initXsel2() { return globalThis.__TEST_FAKE_SDK__; }\n');

  globalThis.__TEST_FAKE_SDK__ = fakeSdk;
  globalThis.chrome = {
    runtime: {
      getURL: (p) => (p === 'src/xsel2_sdk.js' ? pathToFileURL(tmpSdkPath).href : p),
      onMessage: {
        addListener: (fn) => {
          listener = fn;
        },
      },
    },
  };
  globalThis.document = fakeDoc;
  globalThis.window = {
    addEventListener: (ev, fn) => {
      if (ev === 'pagehide') pagehideListeners.push(fn);
    },
  };

  try {
    await import(pathToFileURL(path.join(extDir, 'src', 'content.js')).href + '?t=' + Date.now());
    assert.ok(typeof listener === 'function', 'content.js must register chrome.runtime.onMessage listener');

    const send = (msg) =>
      new Promise((resolve) => {
        listener(msg, {}, resolve);
      });

    // 1. Lazy attach once and reuse across RUN_DSL, RUN_SELECTOR, RUN_PIPELINE
    const r1 = await send({ type: 'RUN_DSL', dsl: 'a' });
    assert.equal(r1.ok, true);
    const r2 = await send({ type: 'RUN_SELECTOR', selector: '.x' });
    assert.equal(r2.ok, true);
    const r3 = await send({ type: 'RUN_PIPELINE', steps: [] });
    assert.equal(r3.ok, true);
    assert.equal(attachCalls, 1, 'content.js should reuse single lazy DomHandle');
    assert.ok(runCalls[0].target._native && runCalls[1].target === runCalls[0].target && runCalls[2].target === runCalls[0].target, 'all three calls should receive cached DomHandle');

    // 2. Scoped rootSelector bypasses page handle
    const rScoped = await send({ type: 'RUN_DSL', dsl: 'b', rootSelector: '#scoped' });
    assert.equal(rScoped.ok, true);
    assert.deepEqual(runCalls[3].target, { id: 'scoped' }, 'rootSelector should pass matched element');
    assert.equal(attachCalls, 1, 'rootSelector should not re-attach page handle');

    const rMissing = await send({ type: 'RUN_DSL', dsl: 'b', rootSelector: '#missing' });
    assert.equal(rMissing.ok, false, 'missing rootSelector should return ok:false');

    // 3. RESET_DOM disposes handle; next call re-attaches
    const rReset = await send({ type: 'RESET_DOM' });
    assert.equal(rReset.ok, true, 'RESET_DOM should succeed');
    assert.equal(disposeCalls, 1, 'RESET_DOM should dispose cached DomHandle');

    await send({ type: 'RUN_DSL', dsl: 'c' });
    assert.equal(attachCalls, 2, 'next call after RESET_DOM should re-attach');

    // 4. pagehide disposes handle
    for (const fn of pagehideListeners) fn();
    assert.equal(disposeCalls, 2, 'pagehide should dispose cached DomHandle');
  } finally {
    if (fs.existsSync(tmpSdkPath)) fs.unlinkSync(tmpSdkPath);
    delete globalThis.__TEST_FAKE_SDK__;
    delete globalThis.chrome;
    delete globalThis.document;
    delete globalThis.window;
  }
}

const mimeTypes = {
  '.html': 'text/html; charset=utf-8',
  '.js': 'application/javascript; charset=utf-8',
  '.mjs': 'application/javascript; charset=utf-8',
  '.wasm': 'application/wasm',
};

let reportResolve;
const reportPromise = new Promise((resolve) => {
  reportResolve = resolve;
});

const server = http.createServer((req, res) => {
  const reqPath = req.url.split('?')[0];
  if (req.method === 'POST' && reqPath === '/report') {
    let body = '';
    req.on('data', (chunk) => { body += chunk; });
    req.on('end', () => {
      res.writeHead(200);
      res.end('ok');
      reportResolve(JSON.parse(body));
    });
    return;
  }

  if (reqPath === '/' || reqPath === '/index.html') {
    res.writeHead(200, { 'Content-Type': mimeTypes['.html'] });
    res.end(TEST_HTML);
    return;
  }

  const filePath = path.join(opts.extDir, reqPath.replace(/^\/+/, ''));
  if (!fs.existsSync(filePath) || fs.statSync(filePath).isDirectory()) {
    res.writeHead(404);
    res.end('Not found');
    return;
  }

  const ext = path.extname(filePath);
  res.writeHead(200, { 'Content-Type': mimeTypes[ext] || 'application/octet-stream' });
  fs.createReadStream(filePath).pipe(res);
});

await new Promise((resolve) => server.listen(0, '127.0.0.1', resolve));
const { port } = server.address();
const url = `http://127.0.0.1:${port}/`;

const chrome = spawn(opts.chromePath, [
  '--headless=new',
  '--no-sandbox',
  '--disable-gpu',
  '--disable-dev-shm-usage',
  url,
], { stdio: ['ignore', 'pipe', 'pipe'] });

let stderr = '';
chrome.stderr.on('data', (d) => { stderr += d.toString(); });

const timeout = setTimeout(() => {
  console.error('Timed out waiting for headless Chrome test report.');
  console.error(stderr);
  chrome.kill('SIGKILL');
  server.close();
  process.exit(1);
}, 60000);

const report = await reportPromise;
clearTimeout(timeout);
chrome.kill('SIGKILL');
server.close();

let nodeTestError = null;
try {
  await runContentJsLifecycleTests(opts.extDir);
  report.results.push({ name: 'content.js: lazy DomHandle reuse, rootSelector, RESET_DOM, pagehide', ok: true });
  report.passed++;
} catch (err) {
  nodeTestError = String(err && err.stack ? err.stack : err);
  report.results.push({ name: 'content.js: lazy DomHandle reuse, rootSelector, RESET_DOM, pagehide', ok: false, error: nodeTestError });
  report.failed++;
  report.ok = false;
}

console.log(`=== xsel2 Browser DOM TDD Suite (${report.passed} passed, ${report.failed} failed) ===`);
for (const r of report.results) {
  if (r.ok) {
    console.log(`  [PASS] ${r.name}`);
  } else {
    console.log(`  [FAIL] ${r.name}\n    ${r.error.replace(/\n/g, '\n    ')}`);
  }
}

if (!report.ok) {
  process.exit(1);
}
