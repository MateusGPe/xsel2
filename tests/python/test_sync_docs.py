"""Unit tests for scripts/sync_docs.py MDX-to-GFM conversion and --check."""

from __future__ import annotations

import importlib.util
from pathlib import Path
import sys
import tempfile
import unittest

REPO_ROOT = Path(__file__).resolve().parents[2]
SYNC_SCRIPT = REPO_ROOT / "scripts" / "sync_docs.py"

spec = importlib.util.spec_from_file_location("sync_docs", SYNC_SCRIPT)
assert spec is not None and spec.loader is not None
sync_docs = importlib.util.module_from_spec(spec)
sys.modules["sync_docs"] = sync_docs
spec.loader.exec_module(sync_docs)


class TestSyncDocs(unittest.TestCase):
    def test_converts_frontmatter_imports_and_depth_header(self) -> None:
        mdx = (
            "---\n"
            "title: DOM Steps\n"
            "description: DOM guide\n"
            "---\n\n"
            "import { Aside } from '@astrojs/starlight/components';\n\n"
            "```python\n"
            "import scraperpy as sp\n"
            "```\n"
        )
        valid = {Path("dsl/steps/dom-and-selection.md")}
        out = sync_docs.convert_mdx_to_gfm(
            mdx,
            Path("dsl/steps/dom-and-selection.mdx"),
            Path("dsl/steps/dom-and-selection.md"),
            valid,
        )
        self.assertIn("# DOM Steps", out)
        self.assertNotIn("import { Aside }", out)
        # Python import inside fenced code block must be preserved
        self.assertIn("import scraperpy as sp", out)
        # Depth 2 (docs/dsl/steps/*.md) should link to ../../../README.md and ../../images/xsel2-logo.svg
        self.assertIn('href="../../../README.md"', out)
        self.assertIn('src="../../images/xsel2-logo.svg"', out)

    def test_converts_nested_tabs_and_iopreview_and_asides(self) -> None:
        mdx = (
            "---\n"
            "title: Test Page\n"
            "---\n\n"
            '<Aside type="caution" title="Watch out">\n'
            "  Be careful with `strict`.\n"
            "</Aside>\n\n"
            "<Tabs>\n"
            '  <TabItem label="CLI">\n'
            "    <IoPreview\n"
            '      leftTitle="Cmd"\n'
            '      rightTitle="Out"\n'
            "      leftCode={`xsel2 -s \"h1\"`}\n"
            "      rightCode={`{\"ok\": true}`}\n"
            "    />\n"
            "  </TabItem>\n"
            '  <TabItem label="Python">\n'
            "    ```python\n"
            "    import scraperpy\n"
            "    ```\n"
            "  </TabItem>\n"
            "</Tabs>\n"
        )
        valid = {Path("cli.md")}
        out = sync_docs.convert_mdx_to_gfm(mdx, Path("cli.mdx"), Path("cli.md"), valid)
        self.assertIn("> [!CAUTION]\n> **Watch out**\n> Be careful with `strict`.", out)
        self.assertIn("### CLI\n\n**Cmd**\n\n```bash\nxsel2 -s \"h1\"\n```", out)
        self.assertIn("**Out**\n\n```json\n{\"ok\": true}\n```", out)
        self.assertIn("### Python\n\n```python\nimport scraperpy\n```", out)

    def test_converts_badge_linkcard_playground_and_rewrites_links(self) -> None:
        mdx = (
            "---\n"
            "title: Index\n"
            "---\n\n"
            '### `set()` <Badge text="dict" variant="success" />\n\n'
            "<XselPlayground compact />\n\n"
            "<CardGrid>\n"
            '  <LinkCard title="DOM" description="DOM steps" href="/xsel2/dsl/steps/dom-and-selection/" />\n'
            "</CardGrid>\n\n"
            "See [Playground](/xsel2/playground/) and [Quickstart](/xsel2/quickstart/#limitations).\n"
        )
        valid = {
            Path("dsl/steps-reference.md"),
            Path("dsl/steps/dom-and-selection.md"),
            Path("quickstart.md"),
        }
        out = sync_docs.convert_mdx_to_gfm(
            mdx,
            Path("dsl/steps-reference.mdx"),
            Path("dsl/steps-reference.md"),
            valid,
        )
        self.assertIn("### `set()` `dict`", out)
        self.assertIn("https://mateusgpe.github.io/xsel2/playground/", out)
        self.assertIn("**[DOM](steps/dom-and-selection.md)** — DOM steps", out)
        self.assertIn("[Quickstart](../quickstart.md#limitations)", out)

    def test_sync_and_check_with_stale_detection(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            tmp_path = Path(tmp)
            src = tmp_path / "src"
            out = tmp_path / "docs"
            src.mkdir()
            out.mkdir()
            (out / "stale.md").write_text("old", encoding="utf-8")
            (src / "guide.mdx").write_text(
                "---\ntitle: Guide\n---\n\nHello **world**.\n", encoding="utf-8"
            )

            # Check fails before sync
            self.assertEqual(sync_docs.sync_docs(src_dir=src, out_dir=out, check=True), 1)

            # Sync writes guide.md and removes stale.md
            self.assertEqual(sync_docs.sync_docs(src_dir=src, out_dir=out, check=False), 0)
            self.assertTrue((out / "guide.md").is_file())
            self.assertFalse((out / "stale.md").exists())

            # Check passes after sync
            self.assertEqual(sync_docs.sync_docs(src_dir=src, out_dir=out, check=True), 0)


if __name__ == "__main__":
    unittest.main()
