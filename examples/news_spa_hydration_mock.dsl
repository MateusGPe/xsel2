# xsel2 DSL script runner with QuickJS browser / DOM mocks and debug reporting.
# Models a real News / Media article page (TechCrunch: dataLayer, tcFrontendData, tenupDataLayer).
#
# Usage:
# ./build/xsel2 -d examples/news_spa_hydration_mock.dsl -n news_spa_hydration_mock \
#     --html examples/news_spa_hydration_mock.html \
#     --metrics

let EXTRACT_GLOBALS_JS = "
    (() => {
        const base = new Set(window.__xsel_base_keys || []);
        const keep = new Set(['dataLayer', 'tcFrontendData', 'tenupDataLayer', 'tcAnalytics', 'sailthru_vars', 'screen']);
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
        const dl = Array.isArray(window.dataLayer) ? window.dataLayer : [];
        const article = dl.find(entry => entry && entry.template === 'single') || {};
        const meta = dl.find(entry => entry && 'primary_category' in entry) || {};
        return {
            id: article.id || null,
            title: article.title || null,
            author: article.author || null,
            primaryCategory: meta.primary_category || null,
            categories: article.category || [],
            tags: article.post_tag || [],
            publishDate: article.publish_date || null,
            url: article.url || null
        };
    })()
";

news_spa_hydration_mock := Scraper()
    .select("html") {
        eval_js("window.__xsel_base_keys = Object.keys(globalThis); undefined;")
        | js_mock("window.dataLayer", [])
        | js_mock("window.screen", {
            width: 1920,
            height: 1080,
            availWidth: 1920,
            availHeight: 1080,
            colorDepth: 24,
            pixelDepth: 24
        })
        | js_mock_fn("window.matchMedia", "
            function (query) {
                return { matches: false, media: query, addListener: function () {}, removeListener: function () {} };
            }")
        | js_mock_fn("document.getElementsByTagName", "
            function (tag) {
                return Array.from(document.querySelectorAll(tag));
            }")
        | exec_scripts("script", ignore_errors = true)
        | eval_js(EXTRACT_SUMMARY_JS, "summary")
        | eval_js(EXTRACT_GLOBALS_JS, "globals")
        | js_debug("js_debug")
    };
