"""TDD verification for real-HTML QuickJS mock examples in examples/."""

from __future__ import annotations

import json
from pathlib import Path
import subprocess
import unittest

REPO_ROOT = Path(__file__).resolve().parent.parent
XSEL2_BIN = REPO_ROOT / "build" / "xsel2"


def _run_dsl(dsl_name: str, html_name: str) -> tuple[dict, dict]:
    """Run an example DSL file against its companion HTML and return (output, metrics)."""
    if not XSEL2_BIN.exists():
        raise unittest.SkipTest(f"xsel2 binary not built at {XSEL2_BIN}")

    res = subprocess.run(
        [
            str(XSEL2_BIN),
            "-d",
            str(REPO_ROOT / "examples" / f"{dsl_name}.dsl"),
            "-n",
            dsl_name,
            "--html",
            str(REPO_ROOT / "examples" / f"{html_name}.html"),
            "--metrics",
        ],
        cwd=str(REPO_ROOT),
        capture_output=True,
        text=True,
        encoding="utf-8",
        check=True,
    )
    output = json.loads(res.stdout)
    metrics_line = res.stderr.strip().splitlines()[-1]
    metrics = json.loads(metrics_line)
    return output, metrics


class TestRealHtmlMocks(unittest.TestCase):
    def test_youtube_video_page_globals_and_summary(self) -> None:
        """YouTube example must extract English locale metadata, globals, and mocks."""
        out, metrics = _run_dsl("video_page_globals_mock", "video_page_globals_mock")

        self.assertEqual(metrics["step_errors"], 0, metrics)

        summary = out.get("summary")
        self.assertIsInstance(summary, dict, f"Missing summary in output keys: {list(out.keys())}")
        self.assertEqual(summary["hl"], "en", summary)
        self.assertEqual(summary["gl"], "US", summary)
        self.assertEqual(summary["videoId"], "aqz-KE-bpKQ", summary)
        self.assertEqual(
            summary["title"],
            "Big Buck Bunny 60fps 4K - Official Blender Foundation Short Film",
            summary,
        )
        self.assertIsInstance(summary["author"], str)
        self.assertGreater(len(summary["author"]), 0)
        self.assertGreater(int(summary["lengthSeconds"]), 0)
        self.assertGreater(int(summary["viewCount"]), 0)
        self.assertGreater(int(summary["formatCount"]), 0)

        globals_obj = out.get("globals", {})
        for key in ("ytInitialPlayerResponse", "ytInitialData", "ytcfg", "dataLayer", "screen"):
            self.assertIn(key, globals_obj, f"Missing {key} in globals")

        mocked = out.get("js_debug", {}).get("mocked_paths", [])
        for path in ("window.dataLayer", "window.ytcfg", "window.screen", "document.getElementsByTagName"):
            self.assertIn(path, mocked, f"Missing mocked path {path}")

    def test_news_spa_hydration_globals_and_summary(self) -> None:
        """News SPA example must extract TechCrunch article metadata, globals, and mocks."""
        out, metrics = _run_dsl("news_spa_hydration_mock", "news_spa_hydration_mock")

        self.assertEqual(metrics["step_errors"], 0, metrics)

        summary = out.get("summary")
        self.assertIsInstance(summary, dict, f"Missing summary in output keys: {list(out.keys())}")
        self.assertEqual(
            summary["title"],
            "Wing and DoorDash ramp up as drone delivery goes mainstream",
            summary,
        )
        self.assertEqual(summary["author"], "Kirsten Korosec", summary)
        self.assertEqual(summary["primaryCategory"], "Transportation", summary)
        self.assertIn("Transportation", summary["categories"], summary)
        self.assertIn("DoorDash", summary["tags"], summary)
        self.assertIn("wing", summary["tags"], summary)
        self.assertIsInstance(summary["publishDate"], str)
        self.assertGreater(len(summary["publishDate"]), 0)
        self.assertEqual(
            summary["url"],
            "https://techcrunch.com/2026/12/07/wing-and-doordash-ramp-up-as-drone-delivery-goes-mainstream/",
            summary,
        )

        globals_obj = out.get("globals", {})
        for key in ("dataLayer", "tcFrontendData", "tenupDataLayer", "tcAnalytics", "sailthru_vars", "screen"):
            self.assertIn(key, globals_obj, f"Missing {key} in globals")

        mocked = out.get("js_debug", {}).get("mocked_paths", [])
        for path in ("window.dataLayer", "window.screen", "window.matchMedia", "document.getElementsByTagName"):
            self.assertIn(path, mocked, f"Missing mocked path {path}")


if __name__ == "__main__":
    unittest.main()
