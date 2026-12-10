const SAMPLES = {
  dsl: `Page = Scraper()\n  .find("h1").trim().set("heading")\n  .find("a", attr="href").unique().set("links")`,
  selector: 'h1, h2, a[href]',
  pipeline: JSON.stringify(
    [
      { name: 'find', args: ['h1'] },
      { name: 'trim' },
      { name: 'set', args: ['heading'] },
    ],
    null,
    2
  ),
};

let mode = 'dsl';
const inputEl = document.getElementById('input');
const outputEl = document.getElementById('output');
const metaEl = document.getElementById('meta');
const runBtn = document.getElementById('runBtn');

inputEl.value = SAMPLES.dsl;

for (const tab of document.querySelectorAll('.tab')) {
  tab.addEventListener('click', () => {
    document.querySelectorAll('.tab').forEach((t) => t.classList.remove('active'));
    tab.classList.add('active');
    mode = tab.dataset.mode;
    inputEl.value = SAMPLES[mode];
  });
}

runBtn.addEventListener('click', async () => {
  metaEl.textContent = 'Running...';
  outputEl.textContent = '';

  try {
    const [tab] = await chrome.tabs.query({ active: true, currentWindow: true });
    if (!tab?.id) {
      throw new Error('No active tab found.');
    }

    let payload;
    if (mode === 'dsl') {
      payload = { type: 'RUN_DSL', dsl: inputEl.value };
    } else if (mode === 'selector') {
      payload = { type: 'RUN_SELECTOR', selector: inputEl.value.trim() };
    } else {
      payload = { type: 'RUN_PIPELINE', steps: JSON.parse(inputEl.value) };
    }

    const res = await chrome.tabs.sendMessage(tab.id, payload);
    if (!res?.ok) {
      metaEl.textContent = `Error (${(res?.elapsedMs ?? 0).toFixed(2)} ms)`;
      outputEl.textContent = res?.error || 'Unknown error';
      return;
    }

    metaEl.textContent = `OK (${(res.elapsedMs ?? 0).toFixed(2)} ms)`;
    outputEl.textContent = JSON.stringify(res.data ?? res, null, 2);
  } catch (err) {
    metaEl.textContent = 'Error';
    outputEl.textContent = err?.message || String(err);
  }
});
