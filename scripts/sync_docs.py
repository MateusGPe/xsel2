#!/usr/bin/env python3
"""Sync canonical docs-site/src/content/docs/ MDX pages to clean GFM in docs/."""

from __future__ import annotations

import argparse
import difflib
import os
from pathlib import Path
import re
import sys
import textwrap

REPO_ROOT = Path(__file__).resolve().parent.parent
DEFAULT_SRC_DIR = REPO_ROOT / "docs-site" / "src" / "content" / "docs"
DEFAULT_OUT_DIR = REPO_ROOT / "docs"

EXCLUDED_SRC_REL = frozenset({"index.mdx", "playground.mdx"})
PLAYGROUND_URL = "https://mateusgpe.github.io/xsel2/playground/"

_JSX_LEAK_RE = re.compile(
    r"<(?:Aside|Tabs|TabItem|IoPreview|XselPlayground|LinkCard|CardGrid|Badge)\b"
)
_MD_LINK_RE = re.compile(r"\[[^\]]*\]\(([^)]+)\)")
_XSEL2_LINK_RE = re.compile(r"\]\(/xsel2/([^)#\s]*)(#[^)\s]*)?\)")


def _parse_frontmatter(text: str) -> tuple[dict[str, str], str]:
    if not text.startswith("---\n"):
        return {}, text
    end = text.find("\n---\n", 4)
    if end == -1:
        return {}, text
    raw_fm = text[4:end]
    body = text[end + 5 :]
    meta: dict[str, str] = {}
    for line in raw_fm.splitlines():
        if ":" in line:
            k, v = line.split(":", 1)
            meta[k.strip()] = v.strip().strip('"').strip("'")
    return meta, body


def _strip_mdx_imports(text: str) -> str:
    out_lines: list[str] = []
    in_fence = False
    for line in text.splitlines(keepends=True):
        stripped = line.lstrip()
        if stripped.startswith("```") or stripped.startswith("~~~"):
            in_fence = not in_fence
            out_lines.append(line)
            continue
        if not in_fence and re.match(r"^import\s+.+\s+from\s+['\"].+['\"];?\s*$", stripped):
            continue
        out_lines.append(line)
    return "".join(out_lines)


def _unescape_js_template(raw: str) -> str:
    # Unescape common JS template literal escapes used in MDX props.
    out: list[str] = []
    i = 0
    n = len(raw)
    while i < n:
        if raw[i] == "\\" and i + 1 < n:
            nxt = raw[i + 1]
            if nxt in ("\\", "`", "$"):
                out.append(nxt)
                i += 2
                continue
        out.append(raw[i])
        i += 1
    return "".join(out)


def _parse_jsx_props(tag_body: str) -> dict[str, str]:
    """Parse key="value" and key={`template`} props from a JSX tag body."""
    props: dict[str, str] = {}
    i = 0
    n = len(tag_body)
    while i < n:
        while i < n and tag_body[i].isspace():
            i += 1
        if i >= n:
            break
        key_start = i
        while i < n and (tag_body[i].isalnum() or tag_body[i] in "_-"):
            i += 1
        key = tag_body[key_start:i]
        if not key:
            i += 1
            continue
        while i < n and tag_body[i].isspace():
            i += 1
        if i >= n or tag_body[i] != "=":
            props[key] = "true"
            continue
        i += 1
        while i < n and tag_body[i].isspace():
            i += 1
        if i >= n:
            break
        if tag_body[i] in ('"', "'"):
            quote = tag_body[i]
            i += 1
            val_start = i
            while i < n and tag_body[i] != quote:
                if tag_body[i] == "\\" and i + 1 < n:
                    i += 2
                else:
                    i += 1
            props[key] = tag_body[val_start:i]
            i += 1
        elif tag_body.startswith("{`", i):
            i += 2
            val_start = i
            while i < n:
                if tag_body[i] == "\\" and i + 1 < n:
                    i += 2
                elif tag_body.startswith("`}", i):
                    break
                else:
                    i += 1
            props[key] = _unescape_js_template(tag_body[val_start:i])
            i += 2
        elif tag_body[i] == "{":
            i += 1
            depth = 1
            val_start = i
            while i < n and depth > 0:
                if tag_body[i] == "{":
                    depth += 1
                elif tag_body[i] == "}":
                    depth -= 1
                    if depth == 0:
                        break
                i += 1
            props[key] = tag_body[val_start:i].strip()
            i += 1
    return props


def _replace_self_closing_component(text: str, name: str, renderer) -> str:
    """Scan and replace <Name ... /> outside fenced code blocks."""
    out: list[str] = []
    i = 0
    n = len(text)
    marker = f"<{name}"
    while i < n:
        idx = text.find(marker, i)
        if idx == -1:
            out.append(text[i:])
            break
        after_name = idx + len(marker)
        if after_name < n and not (text[after_name].isspace() or text[after_name] in "/>"):
            out.append(text[i:after_name])
            i = after_name
            continue
        out.append(text[i:idx])
        j = after_name
        in_quote: str | None = None
        in_tmpl = False
        brace_depth = 0
        while j < n:
            ch = text[j]
            if in_tmpl:
                if ch == "\\" and j + 1 < n:
                    j += 2
                    continue
                if text.startswith("`}", j):
                    in_tmpl = False
                    j += 2
                    continue
                j += 1
                continue
            if in_quote is not None:
                if ch == "\\" and j + 1 < n:
                    j += 2
                    continue
                if ch == in_quote:
                    in_quote = None
                j += 1
                continue
            if text.startswith("{`", j):
                in_tmpl = True
                j += 2
                continue
            if ch in ('"', "'"):
                in_quote = ch
                j += 1
                continue
            if ch == "{":
                brace_depth += 1
                j += 1
                continue
            if ch == "}" and brace_depth > 0:
                brace_depth -= 1
                j += 1
                continue
            if brace_depth == 0 and text.startswith("/>", j):
                props = _parse_jsx_props(text[after_name:j])
                out.append(renderer(props))
                i = j + 2
                break
            j += 1
        else:
            out.append(text[idx:])
            break
    return "".join(out)


def _convert_tabs(text: str) -> str:
    def _repl_tab_item(match: re.Match[str]) -> str:
        attrs = _parse_jsx_props(match.group(1))
        label = attrs.get("label", "Example")
        body = textwrap.dedent(match.group(2)).strip("\n")
        return f"### {label}\n\n{body}\n"

    text = re.sub(r"<Tabs>\s*", "", text)
    text = re.sub(r"\s*</Tabs>", "", text)
    text = re.sub(
        r"<TabItem\b([^>]*)>(.*?)</TabItem>",
        _repl_tab_item,
        text,
        flags=re.DOTALL,
    )
    return text


def _convert_asides(text: str) -> str:
    alert_map = {
        "tip": "TIP",
        "note": "NOTE",
        "caution": "CAUTION",
        "warning": "WARNING",
        "danger": "CAUTION",
    }

    def _repl_aside(match: re.Match[str]) -> str:
        props = _parse_jsx_props(match.group(1))
        kind = alert_map.get(props.get("type", "note").lower(), "NOTE")
        title = props.get("title", "").strip()
        body = textwrap.dedent(match.group(2)).strip()
        lines = [f"> [!{kind}]"]
        if title:
            lines.append(f"> **{title}**")
        for bline in body.splitlines():
            lines.append(f"> {bline}" if bline.strip() else ">")
        return "\n".join(lines)

    return re.sub(
        r"<Aside\b([^>]*)>(.*?)</Aside>",
        _repl_aside,
        text,
        flags=re.DOTALL,
    )


def _convert_iopreview(props: dict[str, str]) -> str:
    left_title = props.get("leftTitle", "Input")
    right_title = props.get("rightTitle", "Output")
    left_lang = props.get("leftLang", "bash")
    right_lang = props.get("rightLang", "json")
    left_code = props.get("leftCode", "").strip("\n")
    right_code = props.get("rightCode", "").strip("\n")
    return (
        f"**{left_title}**\n\n"
        f"```{left_lang}\n{left_code}\n```\n\n"
        f"**{right_title}**\n\n"
        f"```{right_lang}\n{right_code}\n```"
    )


def _convert_linkcard(props: dict[str, str]) -> str:
    title = props.get("title", "Link")
    desc = props.get("description", "").strip()
    href = props.get("href", "")
    if desc:
        return f"- **[{title}]({href})** — {desc}"
    return f"- **[{title}]({href})**"


def _convert_badge(props: dict[str, str]) -> str:
    text = props.get("text", "").strip()
    return f"`{text}`" if text else ""


def _convert_playground(_props: dict[str, str]) -> str:
    return (
        "> [!TIP]\n"
        f"> Try this interactively in the [Live WASM Playground]({PLAYGROUND_URL})."
    )


def _rewrite_links(text: str, rel_md_path: Path, valid_targets: set[Path]) -> str:
    def _repl(match: re.Match[str]) -> str:
        slug = match.group(1).strip("/")
        anchor = match.group(2) or ""
        if slug == "playground":
            return f"]({PLAYGROUND_URL})"
        if not slug:
            target = Path("README.md")
            rel = os.path.relpath(REPO_ROOT / target, (DEFAULT_OUT_DIR / rel_md_path).parent)
            return f"]({rel}{anchor})"
        target_rel = Path(f"{slug}.md")
        if target_rel not in valid_targets:
            # Fallback to docs/<slug>.md relative path
            target_rel = Path(f"{slug}.md")
        rel = os.path.relpath(
            DEFAULT_OUT_DIR / target_rel,
            (DEFAULT_OUT_DIR / rel_md_path).parent,
        )
        return f"]({Path(rel).as_posix()}{anchor})"

    return _XSEL2_LINK_RE.sub(_repl, text)


def _map_outside_fences(text: str, fn) -> str:
    """Apply `fn` only to segments outside ``` / ~~~ fenced code blocks."""
    lines = text.splitlines(keepends=True)
    result: list[str] = []
    buf: list[str] = []
    in_fence = False
    for line in lines:
        stripped = line.lstrip()
        if stripped.startswith("```") or stripped.startswith("~~~"):
            if not in_fence:
                if buf:
                    result.append(fn("".join(buf)))
                    buf.clear()
                in_fence = True
                result.append(line)
            else:
                in_fence = False
                result.append(line)
            continue
        if in_fence:
            result.append(line)
        else:
            buf.append(line)
    if buf:
        segment = "".join(buf)
        result.append(segment if in_fence else fn(segment))
    return "".join(result)


def convert_mdx_to_gfm(
    mdx_text: str,
    rel_src_path: Path,
    rel_md_path: Path,
    valid_targets: set[Path],
) -> str:
    """Convert a canonical Starlight MDX/MD file to clean GitHub-Flavored Markdown."""
    meta, body = _parse_frontmatter(mdx_text)
    title = meta.get("title", rel_md_path.stem.replace("-", " ").title())

    body = _strip_mdx_imports(body)
    body = _convert_tabs(body)
    body = _convert_asides(body)
    body = _map_outside_fences(
        body, lambda s: _replace_self_closing_component(s, "IoPreview", _convert_iopreview)
    )
    body = _map_outside_fences(
        body, lambda s: re.sub(r"</?CardGrid>\s*", "", s)
    )
    body = _map_outside_fences(
        body, lambda s: _replace_self_closing_component(s, "LinkCard", _convert_linkcard)
    )
    body = _map_outside_fences(
        body, lambda s: _replace_self_closing_component(s, "Badge", _convert_badge)
    )
    body = _map_outside_fences(
        body, lambda s: _replace_self_closing_component(s, "XselPlayground", _convert_playground)
    )
    body = _map_outside_fences(
        body, lambda s: _rewrite_links(s, rel_md_path, valid_targets)
    )

    out_dir = DEFAULT_OUT_DIR / rel_md_path.parent
    readme_rel = Path(os.path.relpath(REPO_ROOT / "README.md", out_dir)).as_posix()
    logo_rel = Path(os.path.relpath(DEFAULT_OUT_DIR / "images" / "xsel2-logo.svg", out_dir)).as_posix()

    header = (
        f"<!-- AUTO-GENERATED by scripts/sync_docs.py from docs-site/src/content/docs/{rel_src_path.as_posix()} — DO NOT EDIT DIRECTLY -->\n\n"
        "<p>\n"
        f'  <a href="{readme_rel}">\n'
        f'    <img src="{logo_rel}" alt="xsel2" width="40" align="left" />\n'
        "  </a>\n"
        "</p>\n\n"
        f"# {title}\n\n"
        '<br clear="left" />\n\n'
    )

    cleaned_body = re.sub(r"\n{3,}", "\n\n", body.strip())
    return header + cleaned_body + "\n"


def collect_canonical_files(src_dir: Path) -> dict[Path, Path]:
    """Return mapping of relative output .md path -> source .mdx/.md path."""
    mapping: dict[Path, Path] = {}
    for src_path in sorted(src_dir.rglob("*")):
        if not src_path.is_file() or src_path.suffix not in (".md", ".mdx"):
            continue
        rel_src = src_path.relative_to(src_dir)
        if rel_src.as_posix() in EXCLUDED_SRC_REL:
            continue
        rel_out = rel_src.with_suffix(".md")
        mapping[rel_out] = src_path
    return mapping


def validate_generated_output(
    generated: dict[Path, str],
    out_dir: Path,
) -> list[str]:
    errors: list[str] = []
    for rel_md, content in sorted(generated.items()):
        # Check for leaked JSX outside fenced code blocks
        def _check_jsx(seg: str) -> str:
            m = _JSX_LEAK_RE.search(seg)
            if m:
                errors.append(f"{rel_md.as_posix()}: leaked JSX tag {m.group(0)}")
            return seg

        _map_outside_fences(content, _check_jsx)

        # Check relative .md links resolve to a generated file or existing repo file
        md_dir = out_dir / rel_md.parent
        def _check_links(seg: str) -> str:
            for m in _MD_LINK_RE.finditer(seg):
                href = m.group(1).strip()
                if href.startswith(("http://", "https://", "mailto:", "#")):
                    continue
                target_part = href.split("#", 1)[0]
                if not target_part:
                    continue
                resolved = (md_dir / target_part).resolve()
                try:
                    rel_to_out = resolved.relative_to(out_dir.resolve())
                except ValueError:
                    if not resolved.exists():
                        errors.append(f"{rel_md.as_posix()}: broken link {href}")
                    continue
                if rel_to_out.suffix == ".md":
                    if rel_to_out not in generated:
                        errors.append(f"{rel_md.as_posix()}: broken docs link {href}")
                elif not resolved.exists():
                    errors.append(f"{rel_md.as_posix()}: missing asset {href}")
            return seg

        _map_outside_fences(content, _check_links)
    return errors


def sync_docs(
    src_dir: Path = DEFAULT_SRC_DIR,
    out_dir: Path = DEFAULT_OUT_DIR,
    check: bool = False,
) -> int:
    mapping = collect_canonical_files(src_dir)
    valid_targets = set(mapping.keys())

    generated: dict[Path, str] = {}
    for rel_md, src_path in mapping.items():
        rel_src = src_path.relative_to(src_dir)
        mdx_text = src_path.read_text(encoding="utf-8")
        generated[rel_md] = convert_mdx_to_gfm(mdx_text, rel_src, rel_md, valid_targets)

    validation_errors = validate_generated_output(generated, out_dir)
    if validation_errors:
        for err in validation_errors:
            print(f"ERROR: {err}", file=sys.stderr)
        return 1

    existing_mds = {
        p.relative_to(out_dir)
        for p in out_dir.rglob("*.md")
        if p.is_file()
    }
    stale_mds = sorted(existing_mds - valid_targets)

    if check:
        drift = False
        for rel_md, expected in sorted(generated.items()):
            target = out_dir / rel_md
            if not target.is_file():
                print(f"MISSING: docs/{rel_md.as_posix()}", file=sys.stderr)
                drift = True
                continue
            actual = target.read_text(encoding="utf-8")
            if actual != expected:
                print(f"DRIFT: docs/{rel_md.as_posix()}", file=sys.stderr)
                diff = difflib.unified_diff(
                    actual.splitlines(keepends=True),
                    expected.splitlines(keepends=True),
                    fromfile=f"a/docs/{rel_md.as_posix()}",
                    tofile=f"b/docs/{rel_md.as_posix()}",
                )
                sys.stderr.writelines(list(diff)[:40])
                drift = True
        for stale in stale_mds:
            print(f"STALE: docs/{stale.as_posix()}", file=sys.stderr)
            drift = True
        if drift:
            print(
                "\nRun `python3 scripts/sync_docs.py` to regenerate docs/.",
                file=sys.stderr,
            )
            return 1
        print(f"OK: {len(generated)} docs/ files are in sync with docs-site/.")
        return 0

    for rel_md, content in sorted(generated.items()):
        target = out_dir / rel_md
        target.parent.mkdir(parents=True, exist_ok=True)
        target.write_text(content, encoding="utf-8")

    for stale in stale_mds:
        (out_dir / stale).unlink()
        print(f"Removed stale docs/{stale.as_posix()}")

    print(f"Synced {len(generated)} files to {out_dir}.")
    return 0


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument(
        "--check",
        action="store_true",
        help="Verify docs/ is up to date without modifying files.",
    )
    args = parser.parse_args()
    return sync_docs(check=args.check)


if __name__ == "__main__":
    raise SystemExit(main())
