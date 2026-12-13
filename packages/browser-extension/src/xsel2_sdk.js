function isDomHandle(target) {
  return Boolean(target && target._native);
}

function toSnakeCase(name) {
  return name.replace(/[A-Z]/g, (ch) => '_' + ch.toLowerCase());
}

function parseEnvelope(raw) {
  const parsed = JSON.parse(raw);
  if (parsed && typeof parsed.output === 'string' && parsed.output.length > 0) {
    try {
      parsed.data = JSON.parse(parsed.output);
    } catch {
      parsed.data = parsed.output;
    }
  }
  return parsed;
}

function defaultUrl(relPath) {
  if (typeof chrome !== 'undefined' && chrome.runtime && chrome.runtime.getURL) {
    return chrome.runtime.getURL(relPath);
  }
  return relPath;
}

/**
 * Registers a CSP-safe host JS callback that xsel2 DSL/steps can invoke via
 * `eval_js("@cb:<name>")` without `new Function` / `eval`.
 */
export function registerCallback(name, fn) {
  if (!name || typeof fn !== 'function') {
    throw new TypeError('registerCallback(name, fn) requires a non-empty name and a function.');
  }
  if (!globalThis.__xsel2Callbacks) {
    globalThis.__xsel2Callbacks = Object.create(null);
  }
  globalThis.__xsel2Callbacks[name] = fn;
}

/**
 * Initializes the `XSEL_USE_BROWSER_DOM` WASM module and returns an ergonomic JS API.
 */
export async function initXsel2(options = {}) {
  const moduleUrl = options.moduleUrl || defaultUrl('wasm/xsel2.js');
  const wasmUrl = options.wasmUrl || defaultUrl('wasm/xsel2.wasm');

  const modFactory = await import(moduleUrl);
  const createXsel2Module = modFactory.default || modFactory.createXsel2Module;
  if (typeof createXsel2Module !== 'function') {
    throw new Error(`Expected default/createXsel2Module export from ${moduleUrl}`);
  }

  const mod = await createXsel2Module({
    locateFile(path) {
      if (path.endsWith('.wasm')) {
        return wasmUrl;
      }
      return path;
    },
  });

  function createScraper() {
    const native = new mod.Scraper();
    let disposed = false;

    const target = {
      step(name, positionalArgs = [], namedArgs = {}) {
        if (disposed) throw new Error('Scraper has been disposed.');
        native.step(
          String(name),
          JSON.stringify(positionalArgs),
          JSON.stringify(namedArgs)
        );
        return proxy;
      },
      setStrictJs(strict) {
        if (disposed) throw new Error('Scraper has been disposed.');
        native.setStrictJs(Boolean(strict));
        return proxy;
      },
      setJsUrl(url) {
        if (disposed) throw new Error('Scraper has been disposed.');
        native.setJsUrl(String(url));
        return proxy;
      },
      scrape(domNode, scraperName = '', compact = true) {
        if (disposed) throw new Error('Scraper has been disposed.');
        try {
          return target.scrapeKeep(domNode, scraperName, compact);
        } finally {
          target.dispose();
        }
      },
      scrapeKeep(domNode, scraperName = '', compact = true) {
        if (disposed) throw new Error('Scraper has been disposed.');
        if (isDomHandle(domNode)) {
          return parseEnvelope(
            native.scrapeHandle(domNode._native, scraperName, Boolean(compact))
          );
        }
        return parseEnvelope(
          native.scrape(domNode, scraperName, Boolean(compact))
        );
      },
      dispose() {
        if (!disposed) {
          disposed = true;
          native.delete();
        }
      },
    };

    const proxy = new Proxy(target, {
      get(obj, prop, receiver) {
        if (Reflect.has(obj, prop)) {
          return Reflect.get(obj, prop, receiver);
        }
        if (typeof prop === 'string') {
          const stepName = toSnakeCase(prop);
          return (...args) => obj.step(stepName, args, {});
        }
        return undefined;
      },
    });

    return proxy;
  }

  function attachDom(domNode, options) {
    const handle =
      options !== undefined
        ? mod.DomHandle.attachWithOptions(domNode, options)
        : mod.DomHandle.attach(domNode);
    let disposed = false;
    return {
      _native: handle,
      isValid: () => !disposed && handle.isValid(),
      isHtml: () => !disposed && handle.isHtml(),
      isStale: () => !disposed && handle.isStale(),
      sync: () => !disposed && handle.sync(),
      syncIfStale: () => !disposed && handle.syncIfStale(),
      setAutoSync: (enabled) => {
        if (!disposed) {
          handle.setAutoSync(!!enabled);
        }
      },
      autoSync: () => !disposed && handle.autoSync(),
      dispose: () => {
        if (!disposed) {
          disposed = true;
          handle.dispose();
          handle.delete();
        }
      },
    };
  }

  function runDsl(dsl, domNode, options = {}) {
    const name = options.scraperName || '';
    const compact = options.compact !== false;
    if (isDomHandle(domNode)) {
      return parseEnvelope(mod.run_dsl_handle(domNode._native, dsl, name, compact));
    }
    if (options.attachOptions !== undefined) {
      return parseEnvelope(
        mod.run_dsl_with_options(domNode, dsl, name, compact, options.attachOptions)
      );
    }
    return parseEnvelope(mod.run_dsl(domNode, dsl, name, compact));
  }

  function runDslTrace(dsl, domNode, options = {}) {
    const name = options.scraperName || '';
    const compact = options.compact !== false;
    if (isDomHandle(domNode)) {
      return parseEnvelope(
        mod.run_dsl_trace_handle(domNode._native, dsl, name, compact)
      );
    }
    return parseEnvelope(mod.run_dsl_trace(domNode, dsl, name, compact));
  }

  function runSelector(selector, domNode, options = {}) {
    const compact = options.compact !== false;
    if (isDomHandle(domNode)) {
      return parseEnvelope(
        mod.run_selector_handle(domNode._native, selector, compact)
      );
    }
    if (options.attachOptions !== undefined) {
      return parseEnvelope(
        mod.run_selector_with_options(
          domNode,
          selector,
          compact,
          options.attachOptions
        )
      );
    }
    return parseEnvelope(mod.run_selector(domNode, selector, compact));
  }

  function runPipeline(steps, targetOrInput, options = {}) {
    const compact = options.compact !== false;
    const stepsJson = JSON.stringify(steps);
    if (isDomHandle(targetOrInput)) {
      return parseEnvelope(
        mod.run_pipeline_handle(targetOrInput._native, stepsJson, compact)
      );
    }
    const isDomNode =
      typeof Node !== 'undefined' && targetOrInput instanceof Node;
    const domNode = isDomNode ? targetOrInput : null;
    const inputJson = isDomNode ? '' : JSON.stringify(targetOrInput ?? null);
    if (isDomNode && options.attachOptions !== undefined) {
      return parseEnvelope(
        mod.run_pipeline_with_options(
          domNode,
          stepsJson,
          inputJson,
          compact,
          options.attachOptions
        )
      );
    }
    return parseEnvelope(mod.run_pipeline(domNode, stepsJson, inputJson, compact));
  }

  function applyStep(name, input, ...args) {
    if (typeof Node !== 'undefined' && input instanceof Node) {
      return runPipeline([{ name: toSnakeCase(name), args }], input);
    }
    return parseEnvelope(
      mod.apply_step(
        toSnakeCase(name),
        JSON.stringify(input ?? null),
        JSON.stringify(args),
        '{}',
        true
      )
    );
  }

  function listSteps() {
    return JSON.parse(mod.list_steps());
  }

  return {
    module: mod,
    scraper: createScraper,
    attachDom,
    runDsl,
    runDslTrace,
    runSelector,
    runPipeline,
    applyStep,
    listSteps,
    registerCallback,
  };
}
