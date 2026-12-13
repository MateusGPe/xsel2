#!/usr/bin/env node
/**
 * Benchmark comparing xsel2 v0.8.1 Browser DOM WASM (custom EMVAL bridge)
 * vs. HEAD Browser DOM WASM (lxml2-query BROWSER backend with snapshot arena).
 *
 * Usage:
 *   node scripts/benchmark_browser_dom.mjs [--v081-dir tmp/v0.8.1] [--head-dir packages/browser-extension] [--chrome /usr/bin/google-chrome]
 */

import http from 'node:http';
import fs from 'node:fs';
import path from 'node:path';
import { spawn } from 'node:child_process';
import { fileURLToPath } from 'node:url';

const __dirname = path.dirname(fileURLToPath(import.meta.url));
const ROOT_DIR = path.resolve(__dirname, '..');

function parseArgs(argv) {
  const opts = {
    v081Dir: path.join(ROOT_DIR, 'tmp', 'v0.8.1'),
    headDir: path.join(ROOT_DIR, 'packages', 'browser-extension'),
    chromePath: process.env.CHROME_BIN || '/usr/bin/google-chrome',
  };
  for (let i = 2; i < argv.length; i++) {
    if (argv[i] === '--v081-dir' && argv[i + 1]) opts.v081Dir = path.resolve(argv[++i]);
    else if (argv[i] === '--head-dir' && argv[i + 1]) opts.headDir = path.resolve(argv[++i]);
    else if (argv[i] === '--chrome' && argv[i + 1]) opts.chromePath = argv[++i];
  }
  return opts;
}

const opts = parseArgs(process.argv);

for (const [label, file] of [
  ['v0.8.1 xsel2_sdk.js', path.join(opts.v081Dir, 'xsel2_sdk.js')],
  ['v0.8.1 xsel2.js', path.join(opts.v081Dir, 'xsel2.js')],
  ['v0.8.1 xsel2.wasm', path.join(opts.v081Dir, 'xsel2.wasm')],
  ['HEAD xsel2_sdk.js', path.join(opts.headDir, 'src', 'xsel2_sdk.js')],
  ['HEAD xsel2.js', path.join(opts.headDir, 'wasm', 'xsel2.js')],
  ['HEAD xsel2.wasm', path.join(opts.headDir, 'wasm', 'xsel2.wasm')],
]) {
  if (!fs.existsSync(file)) {
    console.error(`Missing ${label} at ${file}`);
    process.exit(1);
  }
}

const binaryStats = {
  v081: {
    jsBytes: fs.statSync(path.join(opts.v081Dir, 'xsel2.js')).size,
    wasmBytes: fs.statSync(path.join(opts.v081Dir, 'xsel2.wasm')).size,
  },
  head: {
    jsBytes: fs.statSync(path.join(opts.headDir, 'wasm', 'xsel2.js')).size,
    wasmBytes: fs.statSync(path.join(opts.headDir, 'wasm', 'xsel2.wasm')).size,
  },
};

const BENCH_HTML = `<!doctype html>
<html lang="en">
<head>
  <meta charset="utf-8" />
  <title>xsel2 Browser DOM Benchmark</title>
</head>
<body>
  <main id="bench-root"></main>
  <script type="module">
    function buildDom(cardCount) {
      const root = document.getElementById('bench-root');
      const parts = [];
      for (let i = 0; i < cardCount; i++) {
        const cat = i % 3 === 0 ? 'electronics' : (i % 3 === 1 ? 'books' : 'home');
        parts.push(
          '<article class="card" data-id="' + i + '" data-category="' + cat + '">' +
            '<h2 class="title">Item ' + i + '</h2>' +
            '<span class="price">$' + ((i % 100) + 9.99).toFixed(2) + '</span>' +
            '<ul class="tags"><li>tag-a</li><li>tag-b</li></ul>' +
            '<a class="link" href="/item/' + i + '">View ' + i + '</a>' +
          '</article>'
        );
      }
      root.innerHTML = parts.join('');
      return root;
    }

    function buildRealisticDom(cardCount) {
      const root = document.getElementById('bench-root');
      const parts = [
        '<style>.card{display:block}.title{font-weight:700}</style>',
        '<script>window.__DATA__={ok:true};<' + '/script>',
      ];
      for (let i = 0; i < cardCount; i++) {
        parts.push(
          '\\n  <article class="card" data-id="' + i + '">\\n' +
          '    <svg width="16" height="16"><path d="M0 0 L16 16"></path></svg>\\n' +
          '    <h2 class="title">Item ' + i + '</h2>\\n' +
          '    <span class="price">$' + ((i % 100) + 9.99).toFixed(2) + '</span>\\n' +
          '  </article>\\n'
        );
      }
      root.innerHTML = parts.join('');
      return root;
    }

    function median(arr) {
      const sorted = [...arr].sort((a, b) => a - b);
      const mid = Math.floor(sorted.length / 2);
      return sorted.length % 2 === 0
        ? (sorted[mid - 1] + sorted[mid]) / 2
        : sorted[mid];
    }

    function p95(arr) {
      const sorted = [...arr].sort((a, b) => a - b);
      const idx = Math.min(sorted.length - 1, Math.floor(sorted.length * 0.95));
      return sorted[idx];
    }

    function measureSync(iters, warmup, fn) {
      for (let i = 0; i < warmup; i++) fn(i);
      const samples = [];
      for (let i = 0; i < iters; i++) {
        const t0 = performance.now();
        fn(i);
        samples.push(performance.now() - t0);
      }
      return {
        medianMs: median(samples),
        p95Ms: p95(samples),
        meanMs: samples.reduce((a, b) => a + b, 0) / samples.length,
        iters,
      };
    }

    const DSL_CSS = 'main = Scraper() | find_all(".card .title", Value.Text) -> "items"';
    const DSL_XPATH = 'main = Scraper() | xpath(".//article[@class=\\'card\\']//h2[@class=\\'title\\']/text()") -> "items"';
    const DSL_EXTRACT = [
      'main = Scraper()',
      '  | select(".card") {',
      '      fields({',
      '        title: ".title",',
      '        price: ".price",',
      '        href: { sel: "a.link", attr: "href" }',
      '      })',
      '    } -> "items"',
    ].join('\\n');

    function extractItems(res) {
      if (!res || !res.data) return null;
      if (Array.isArray(res.data)) return res.data;
      if (Array.isArray(res.data.items)) return res.data.items;
      return null;
    }

    function assertResult(res, expectedCount, label) {
      if (!res || res.ok === false) {
        throw new Error(label + ' failed: ' + JSON.stringify(res));
      }
      const items = extractItems(res);
      if (!items || items.length !== expectedCount) {
        throw new Error(
          label + ' expected ' + expectedCount + ' items, got: ' +
          JSON.stringify(res.data).slice(0, 240)
        );
      }
    }

    async function logProgress(msg) {
      await fetch('/log', { method: 'POST', body: msg }).catch(() => {});
    }

    async function benchVariant(name, sdkUrl, moduleUrl, wasmUrl) {
      await logProgress('Starting ' + name + '...');
      const { initXsel2 } = await import(sdkUrl);
      const tInit0 = performance.now();
      const sdk = await initXsel2({ moduleUrl, wasmUrl });
      const initMs = performance.now() - tInit0;
      await logProgress(name + ' initialized in ' + initMs.toFixed(1) + ' ms');

      const sizes = [
        { label: 'small_200n', cards: 20, coldIters: 10, warmIters: 25, mutIters: 10 },
        { label: 'medium_2kn', cards: 200, coldIters: 5, warmIters: 15, mutIters: 5 },
        { label: 'large_10kn', cards: 1000, coldIters: 3, warmIters: 5, mutIters: 3 },
      ];

      const results = { name, initMs, scenarios: {} };

      for (const sz of sizes) {
        await logProgress(name + ' running ' + sz.label + '...');
        const root = buildDom(sz.cards);

        const wu = sz.cards >= 1000 ? 1 : 2;
        // 1. Attach only
        const attachOnly = measureSync(sz.coldIters, wu, () => {
          const h = sdk.attachDom(root);
          h.dispose();
        });

        // 2. Cold (one-shot runDsl on DOM node: attach + query + dispose)
        const coldCss = measureSync(sz.coldIters, wu, () => {
          const r = sdk.runDsl(DSL_CSS, root);
          assertResult(r, sz.cards, name + ' ' + sz.label + ' coldCss');
        });
        const coldXpath = measureSync(sz.coldIters, wu, () => {
          const r = sdk.runDsl(DSL_XPATH, root);
          assertResult(r, sz.cards, name + ' ' + sz.label + ' coldXpath');
        });
        const coldExtract = measureSync(sz.coldIters, wu, () => {
          const r = sdk.runDsl(DSL_EXTRACT, root);
          assertResult(r, sz.cards, name + ' ' + sz.label + ' coldExtract');
        });

        // 3. Warm (reusing attached DomHandle)
        const handle = sdk.attachDom(root);
        const warmCss = measureSync(sz.warmIters, wu, () => {
          const r = sdk.runDsl(DSL_CSS, handle);
          assertResult(r, sz.cards, name + ' ' + sz.label + ' warmCss');
        });
        const warmXpath = measureSync(sz.warmIters, wu, () => {
          const r = sdk.runDsl(DSL_XPATH, handle);
          assertResult(r, sz.cards, name + ' ' + sz.label + ' warmXpath');
        });
        const warmExtract = measureSync(sz.warmIters, wu, () => {
          const r = sdk.runDsl(DSL_EXTRACT, handle);
          assertResult(r, sz.cards, name + ' ' + sz.label + ' warmExtract');
        });

        // 4. Mutation + re-query on attached DomHandle (automatic autoSync)
        const firstTitle = root.querySelector('.card .title');
        const mutSamples = [];
        for (let i = 0; i < sz.mutIters + wu; i++) {
          firstTitle.textContent = 'Mutated ' + i;
          await Promise.resolve();
          const t0 = performance.now();
          const r = sdk.runDsl(DSL_CSS, handle);
          const dt = performance.now() - t0;
          assertResult(r, sz.cards, name + ' ' + sz.label + ' mutationCss');
          if (extractItems(r)[0] !== 'Mutated ' + i) {
            throw new Error(name + ' ' + sz.label + ' mutation did not sync! got: ' + extractItems(r)[0]);
          }
          if (i >= wu) mutSamples.push(dt);
        }
        const mutationCss = {
          medianMs: median(mutSamples),
          p95Ms: p95(mutSamples),
          meanMs: mutSamples.reduce((a, b) => a + b, 0) / mutSamples.length,
          iters: sz.mutIters,
        };

        handle.dispose();

        results.scenarios[sz.label] = {
          cards: sz.cards,
          approxNodes: sz.cards * 9 + 1,
          attachOnly,
          coldCss,
          coldXpath,
          coldExtract,
          warmCss,
          warmXpath,
          warmExtract,
          mutationCss,
        };
      }

      return { results, sdk };
    }

    async function benchHeadEnhancements(sdk) {

      const enhancements = { mutations: {}, filters: {}, handleVsOneshot: {} };
      const DSL_ATTR = 'main = Scraper() | find_all(".card", Value.Attribute, "data-id") -> "items"';
      const PIPE_STEPS = [
        { name: 'find_all', args: ['.card .title', 'text'] },
        { name: 'as', args: ['items'] },
      ];

      for (const sz of [
        { label: 'medium_2kn', cards: 200, iters: 8, wu: 2 },
        { label: 'large_10kn', cards: 1000, iters: 5, wu: 1 },
      ]) {
        const root = buildDom(sz.cards);
        const handle = sdk.attachDom(root);
        const firstCard = root.querySelector('.card');
        const firstTitle = root.querySelector('.card .title');
        const textNode = firstTitle.firstChild;

        // Incremental characterData autoSync
        const charSamples = [];
        for (let i = 0; i < sz.iters + sz.wu; i++) {
          textNode.data = 'Char ' + i;
          await Promise.resolve();
          const t0 = performance.now();
          const r = sdk.runDsl(DSL_CSS, handle);
          const dt = performance.now() - t0;
          assertResult(r, sz.cards, 'charData ' + sz.label);
          if (extractItems(r)[0] !== 'Char ' + i) {
            throw new Error('charData did not sync at i=' + i + ': got ' + extractItems(r)[0]);
          }
          if (i >= sz.wu) charSamples.push(dt);
        }

        // Incremental attributes autoSync
        const attrSamples = [];
        for (let i = 0; i < sz.iters + sz.wu; i++) {
          firstCard.setAttribute('data-id', 'attr-' + i);
          await Promise.resolve();
          const t0 = performance.now();
          const r = sdk.runDsl(DSL_ATTR, handle);
          const dt = performance.now() - t0;
          assertResult(r, sz.cards, 'attr ' + sz.label);
          if (extractItems(r)[0] !== 'attr-' + i) throw new Error('attr did not sync');
          if (i >= sz.wu) attrSamples.push(dt);
        }

        // Fallback childList autoSync
        const childSamples = [];
        for (let i = 0; i < sz.iters + sz.wu; i++) {
          firstTitle.textContent = 'Child ' + i;
          await Promise.resolve();
          const t0 = performance.now();
          const r = sdk.runDsl(DSL_CSS, handle);
          const dt = performance.now() - t0;
          assertResult(r, sz.cards, 'childList ' + sz.label);
          if (extractItems(r)[0] !== 'Child ' + i) throw new Error('childList did not sync');
          if (i >= sz.wu) childSamples.push(dt);
        }

        enhancements.mutations[sz.label] = {
          characterDataMs: median(charSamples),
          attributesMs: median(attrSamples),
          childListMs: median(childSamples),
        };

        // One-shot vs Warm DomHandle for runSelector and runPipeline
        const coldSel = measureSync(sz.iters, sz.wu, () => {
          const r = sdk.runSelector('.card .title', root);
          if (!r.ok || !Array.isArray(r.data.matches) || r.data.matches.length !== sz.cards) {
            throw new Error('cold runSelector failed');
          }
        });
        const warmSel = measureSync(sz.iters * 2, sz.wu, () => {
          const r = sdk.runSelector('.card .title', handle);
          if (!r.ok || !Array.isArray(r.data.matches) || r.data.matches.length !== sz.cards) {
            throw new Error('warm runSelector failed');
          }
        });
        const coldPipe = measureSync(sz.iters, sz.wu, () => {
          const r = sdk.runPipeline(PIPE_STEPS, root);
          assertResult(r, sz.cards, 'cold runPipeline');
        });
        const warmPipe = measureSync(sz.iters * 2, sz.wu, () => {
          const r = sdk.runPipeline(PIPE_STEPS, handle);
          assertResult(r, sz.cards, 'warm runPipeline');
        });

        enhancements.handleVsOneshot[sz.label] = {
          coldSelectorMs: coldSel.medianMs,
          warmSelectorMs: warmSel.medianMs,
          coldPipelineMs: coldPipe.medianMs,
          warmPipelineMs: warmPipe.medianMs,
        };

        handle.dispose();
      }

      // Subtree filters on realistic formatted DOM with <script>, <style>, <svg>, whitespace
      const realisticRoot = buildRealisticDom(400);
      const attachDefault = measureSync(6, 1, () => {
        const h = sdk.attachDom(realisticRoot);
        h.dispose();
      });
      const attachFiltered = measureSync(6, 1, () => {
        const h = sdk.attachDom(realisticRoot, {
          skipScriptStyle: true,
          skipSvg: true,
          skipWhitespaceText: true,
        });
        h.dispose();
      });
      enhancements.filters = {
        cards: 400,
        defaultAttachMs: attachDefault.medianMs,
        filteredAttachMs: attachFiltered.medianMs,
      };

      return enhancements;
    }

    (async () => {
      try {
        const v081Run = await benchVariant(
          'v0.8.1',
          '/v081/xsel2_sdk.js',
          '/v081/xsel2.js',
          '/v081/xsel2.wasm'
        );
        const headRun = await benchVariant(
          'HEAD (lxml2-query)',
          '/head/src/xsel2_sdk.js',
          '/head/wasm/xsel2.js',
          '/head/wasm/xsel2.wasm'
        );
        const enhancements = await benchHeadEnhancements(headRun.sdk);
        await fetch('/report', {
          method: 'POST',
          headers: { 'Content-Type': 'application/json' },
          body: JSON.stringify({ ok: true, v081: v081Run.results, head: headRun.results, enhancements }),
        });
      } catch (err) {
        await fetch('/report', {
          method: 'POST',
          headers: { 'Content-Type': 'application/json' },
          body: JSON.stringify({ ok: false, error: String(err && err.stack ? err.stack : err) }),
        });
      }
    })();
  </script>
</body>
</html>
`;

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
  if (req.method === 'POST' && reqPath === '/log') {
    let body = '';
    req.on('data', (chunk) => { body += chunk; });
    req.on('end', () => {
      res.writeHead(200);
      res.end('ok');
      console.error('[bench]', body);
    });
    return;
  }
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
    res.end(BENCH_HTML);
    return;
  }

  let filePath = null;
  if (reqPath.startsWith('/v081/')) {
    filePath = path.join(opts.v081Dir, reqPath.slice('/v081/'.length));
  } else if (reqPath.startsWith('/head/')) {
    filePath = path.join(opts.headDir, reqPath.slice('/head/'.length));
  }

  if (!filePath || !fs.existsSync(filePath) || fs.statSync(filePath).isDirectory()) {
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
  console.error('Timed out waiting for headless Chrome benchmark report.');
  console.error(stderr);
  chrome.kill('SIGKILL');
  server.close();
  process.exit(1);
}, 120000);

const report = await reportPromise;
clearTimeout(timeout);
chrome.kill('SIGKILL');
server.close();

if (!report.ok) {
  console.error('Benchmark failed in browser:\n', report.error);
  process.exit(1);
}

function fmtMs(v) {
  return `${v.toFixed(2)} ms`;
}

function fmtSpeedup(oldMs, newMs) {
  if (oldMs <= 0 || newMs <= 0) return 'n/a (<0.05 ms)';
  const ratio = oldMs / newMs;
  if (ratio >= 1) return `${ratio.toFixed(2)}x faster`;
  return `${(1 / ratio).toFixed(2)}x slower`;
}

function fmtMb(bytes) {
  return `${(bytes / (1024 * 1024)).toFixed(2)} MB`;
}

console.log('=== xsel2 Browser DOM WASM Benchmark: v0.8.1 vs HEAD (lxml2-query BROWSER) ===\n');
console.log('Binary & Initialization:');
console.log(`  xsel2.wasm : v0.8.1 = ${fmtMb(binaryStats.v081.wasmBytes)} | HEAD = ${fmtMb(binaryStats.head.wasmBytes)} (${((binaryStats.head.wasmBytes - binaryStats.v081.wasmBytes) / binaryStats.v081.wasmBytes * 100).toFixed(1)}%)`);
console.log(`  xsel2.js   : v0.8.1 = ${(binaryStats.v081.jsBytes / 1024).toFixed(1)} KB | HEAD = ${(binaryStats.head.jsBytes / 1024).toFixed(1)} KB`);
console.log(`  initXsel2(): v0.8.1 = ${fmtMs(report.v081.initMs)} | HEAD = ${fmtMs(report.head.initMs)}\n`);

const metricLabels = [
  ['attachOnly', 'attachDom() + dispose()'],
  ['coldCss', 'Cold CSS (runDsl)'],
  ['coldXpath', 'Cold XPath (runDsl)'],
  ['coldExtract', 'Cold Extract (runDsl)'],
  ['warmCss', 'Warm CSS (DomHandle)'],
  ['warmXpath', 'Warm XPath (DomHandle)'],
  ['warmExtract', 'Warm Extract (DomHandle)'],
  ['mutationCss', 'Mutation + CSS (DomHandle)'],
];

for (const szKey of Object.keys(report.v081.scenarios)) {
  const o = report.v081.scenarios[szKey];
  const n = report.head.scenarios[szKey];
  console.log(`--- ${szKey} (${o.cards} cards, ~${o.approxNodes} DOM nodes) [median] ---`);
  console.log('  Metric                       | v0.8.1      | HEAD (lxq)  | Speedup');
  console.log('  -----------------------------+-------------+-------------+--------------');
  for (const [key, label] of metricLabels) {
    const oMs = o[key].medianMs;
    const nMs = n[key].medianMs;
    console.log(
      `  ${label.padEnd(28)} | ${fmtMs(oMs).padStart(11)} | ${fmtMs(nMs).padStart(11)} | ${fmtSpeedup(oMs, nMs)}`
    );
  }
  console.log('');
}

if (report.enhancements) {
  const e = report.enhancements;
  console.log('=== HEAD New Enhancements Breakdown [median] ===\n');
  console.log('Incremental Auto-Sync (no manual syncIfStale):');
  console.log('  DOM Size   | characterData (in-place) | attributes (in-place) | childList (rebuild)');
  console.log('  -----------+--------------------------+-----------------------+--------------------');
  for (const [k, m] of Object.entries(e.mutations)) {
    console.log(
      `  ${k.padEnd(10)} | ${fmtMs(m.characterDataMs).padStart(24)} | ${fmtMs(m.attributesMs).padStart(21)} | ${fmtMs(m.childListMs).padStart(18)}`
    );
  }
  console.log('\nOne-Shot vs Warm DomHandle (runSelector / runPipeline):');
  console.log('  DOM Size   | Cold Selector | Warm Selector | Cold Pipeline | Warm Pipeline');
  console.log('  -----------+---------------+---------------+---------------+--------------');
  for (const [k, h] of Object.entries(e.handleVsOneshot)) {
    console.log(
      `  ${k.padEnd(10)} | ${fmtMs(h.coldSelectorMs).padStart(13)} | ${fmtMs(h.warmSelectorMs).padStart(13)} | ${fmtMs(h.coldPipelineMs).padStart(13)} | ${fmtMs(h.warmPipelineMs).padStart(13)}`
    );
  }
  console.log('\nSubtree Filter Impact (400 formatted cards w/ <script>, <style>, <svg>, whitespace):');
  console.log(
    `  attachDom() default: ${fmtMs(e.filters.defaultAttachMs)} | filtered (skipScriptStyle+skipSvg+skipWhitespaceText): ${fmtMs(e.filters.filteredAttachMs)} (${fmtSpeedup(e.filters.defaultAttachMs, e.filters.filteredAttachMs)})`
  );
  console.log('');
}
