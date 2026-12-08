# xsel2 DSL script runner with QuickJS browser / DOM mocks and debug reporting.
# Models a real YouTube watch page (ytInitialPlayerResponse, ytInitialData, ytcfg, dataLayer).
#
# Usage:
# ./build/xsel2 -d examples/video_page_globals_mock.dsl -n video_page_globals_mock \
#     --html examples/video_page_globals_mock.html \
#     --metrics

let EXTRACT_GLOBALS_JS = "
    (() => {
        const base = new Set(window.__xsel_base_keys || []);
        const keep = new Set(['dataLayer', 'ytcfg', 'ytInitialPlayerResponse', 'ytInitialData', 'screen']);
        const out = {};
        for (const k of Object.keys(globalThis)) {
            if (k === '__xsel_base_keys') continue;
            if (!base.has(k) || keep.has(k)) {
                const v = globalThis[k];
                if (typeof v === 'function') continue;
                try {
                    out[k] = JSON.parse(JSON.stringify(v));
                } catch (e) {
                    out[k] = String(v);
                }
            }
        }
        return out;
    })()
";

let EXTRACT_SUMMARY_JS = "
    (() => {
        const vd = (window.ytInitialPlayerResponse && window.ytInitialPlayerResponse.videoDetails) || {};
        const cfg = (window.ytcfg && (window.ytcfg.data_ || window.ytcfg)) || {};
        const sd = (window.ytInitialPlayerResponse && window.ytInitialPlayerResponse.streamingData) || {};
        const formats = (sd.formats || []).concat(sd.adaptiveFormats || []);
        return {
            hl: cfg.HL || null,
            gl: cfg.GL || null,
            videoId: vd.videoId || null,
            title: vd.title || null,
            author: vd.author || null,
            lengthSeconds: vd.lengthSeconds || null,
            viewCount: vd.viewCount || null,
            formatCount: formats.length
        };
    })()
";

video_page_globals_mock := Scraper()
    .select("html") {
        eval_js("window.__xsel_base_keys = Object.keys(globalThis); undefined;")
        | js_mock("window.dataLayer", [])
        | js_mock("window.ytcfg", { EXPERIMENT_FLAGS: { lazy_load_comments: true } })
        | js_mock("window.screen", {
            width: 1920,
            height: 1080,
            availWidth: 1920,
            availHeight: 1080,
            colorDepth: 24,
            pixelDepth: 24
        })
        | js_mock_fn("document.getElementsByTagName", "
            function (tag) {
                return Array.from(document.querySelectorAll(tag));
            }")
        | exec_scripts("script", ignore_errors = true)
        | eval_js(EXTRACT_SUMMARY_JS, "summary")
        | eval_js(EXTRACT_GLOBALS_JS, "globals")
        | js_debug("js_debug")
    };
