let xselPromise = null;
let pageDomHandle = null;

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

function getPageHandle(xsel) {
  if (!pageDomHandle || !pageDomHandle.isValid()) {
    pageDomHandle = xsel.attachDom(document);
  }
  return pageDomHandle;
}

function disposePageHandle() {
  if (pageDomHandle) {
    pageDomHandle.dispose();
    pageDomHandle = null;
  }
}

if (typeof window !== 'undefined' && typeof window.addEventListener === 'function') {
  window.addEventListener('pagehide', disposePageHandle);
}

function resolveTargetAndOptions(xsel, msg) {
  if (msg?.rootSelector) {
    const root = document.querySelector(msg.rootSelector);
    if (!root) {
      return { error: `rootSelector did not match any element: ${msg.rootSelector}` };
    }
    return {
      target: root,
      options: msg.attachOptions !== undefined ? { attachOptions: msg.attachOptions } : {},
    };
  }
  if (msg?.attachOptions !== undefined) {
    return {
      target: document,
      options: { attachOptions: msg.attachOptions },
    };
  }
  return {
    target: getPageHandle(xsel),
    options: {},
  };
}

chrome.runtime.onMessage.addListener((msg, _sender, sendResponse) => {
  (async () => {
    const xsel = await getXsel();
    switch (msg?.type) {
      case 'RUN_DSL': {
        const resolved = resolveTargetAndOptions(xsel, msg);
        if (resolved.error) return { ok: false, error: resolved.error };
        return xsel.runDsl(msg.dsl || '', resolved.target, {
          ...resolved.options,
          scraperName: msg.scraperName || '',
        });
      }
      case 'RUN_SELECTOR': {
        const resolved = resolveTargetAndOptions(xsel, msg);
        if (resolved.error) return { ok: false, error: resolved.error };
        return xsel.runSelector(msg.selector || '', resolved.target, resolved.options);
      }
      case 'RUN_PIPELINE': {
        const resolved = resolveTargetAndOptions(xsel, msg);
        if (resolved.error) return { ok: false, error: resolved.error };
        return xsel.runPipeline(msg.steps || [], resolved.target, resolved.options);
      }
      case 'RESET_DOM':
        disposePageHandle();
        return { ok: true };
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
