let xselPromise = null;

async function getXsel() {
  if (!xselPromise) {
    const sdkUrl = chrome.runtime.getURL('src/xsel2_sdk.js');
    xselPromise = import(sdkUrl).then(({ initXsel2 }) =>
      initXsel2({
        moduleUrl: chrome.runtime.getURL('wasm/xsel2.js'),
        wasmUrl: chrome.runtime.getURL('wasm/xsel2.wasm'),
      })
    );
  }
  return xselPromise;
}

chrome.runtime.onMessage.addListener((msg, _sender, sendResponse) => {
  (async () => {
    const xsel = await getXsel();
    switch (msg?.type) {
      case 'RUN_DSL':
        return xsel.runDsl(msg.dsl || '', document, {
          scraperName: msg.scraperName || '',
        });
      case 'RUN_SELECTOR':
        return xsel.runSelector(msg.selector || '', document);
      case 'RUN_PIPELINE':
        return xsel.runPipeline(msg.steps || [], document);
      case 'APPLY_STEP':
        return xsel.applyStep(msg.name, msg.input, ...(msg.args || []));
      case 'LIST_STEPS':
        return xsel.listSteps();
      default:
        return { ok: false, error: `Unknown message type: ${msg?.type}` };
    }
  })()
    .then(sendResponse)
    .catch((err) =>
      sendResponse({ ok: false, error: err?.message || String(err) })
    );
  return true;
});
