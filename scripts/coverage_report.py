#!/usr/bin/env python3
"""Zero-dependency gcov coverage reporter for xsel2 src/."""

from __future__ import annotations

import argparse
import os
import re
import subprocess
import sys
import tempfile
from pathlib import Path

LINE_RE = re.compile(r"^\s*([^:]+):\s*(\d+):(.*)$")
BRANCH_RE = re.compile(r"^branch\s+\d+\s+(?:taken\s+(\d+%|\d+)|never executed)")


def find_repo_root(start: Path) -> Path:
    cur = start.resolve()
    for candidate in [cur, *cur.parents]:
        if (candidate / "CMakeLists.txt").is_file() and (candidate / "src").is_dir():
            return candidate
    return Path.cwd().resolve()


def collect_gcda_files(build_dir: Path) -> list[Path]:
    gcda_files: list[Path] = []
    for root, dirs, files in os.walk(build_dir):
        norm_root = Path(root).as_posix()
        if "/_deps/" in norm_root or norm_root.endswith("/_deps"):
            dirs[:] = []
            continue
        for fname in files:
            if fname.endswith(".gcda"):
                p = Path(root) / fname
                p_posix = p.as_posix()
                if (
                    "/CMakeFiles/scraper.dir/" in p_posix
                    or "/CMakeFiles/xsel_warc.dir/" in p_posix
                    or "/CMakeFiles/xsel2.dir/" in p_posix
                ):
                    gcda_files.append(p)
    return sorted(gcda_files)


def parse_gcov_file(
    gcov_path: Path,
    repo_root: Path,
    src_root: Path,
    file_lines: dict[str, dict[int, int]],
    file_branches: dict[str, dict[tuple[int, int], int]],
) -> None:
    source_rel: str | None = None
    cur_line = 0
    branch_idx = 0

    with gcov_path.open("r", encoding="utf-8", errors="replace") as fh:
        for raw_line in fh:
            line = raw_line.rstrip("\r\n")
            m = LINE_RE.match(line)
            if m:
                count_str, lineno_str, text = m.group(1).strip(), m.group(2), m.group(3)
                lineno = int(lineno_str)
                if lineno == 0 and text.startswith("Source:"):
                    raw_src = text[len("Source:") :].strip()
                    src_path = Path(raw_src)
                    src_path = (gcov_path.parent / src_path).resolve() if not src_path.is_absolute() else src_path.resolve()
                    try:
                        src_path.relative_to(src_root)
                        source_rel = src_path.relative_to(repo_root).as_posix()
                    except ValueError:
                        source_rel = None
                    continue

                if source_rel is None or lineno <= 0:
                    continue

                cur_line = lineno
                branch_idx = 0

                if count_str in ("-", "====="):
                    continue
                if count_str == "#####":
                    hits = 0
                else:
                    clean = count_str.rstrip("*")
                    if not clean.isdigit():
                        continue
                    hits = int(clean)

                lines_map = file_lines.setdefault(source_rel, {})
                prev = lines_map.get(lineno, 0)
                if hits > prev:
                    lines_map[lineno] = hits
                elif lineno not in lines_map:
                    lines_map[lineno] = hits
                continue

            if source_rel is not None and cur_line > 0:
                bm = BRANCH_RE.match(line)
                if bm:
                    val = bm.group(1)
                    taken = 0
                    if val is not None:
                        if val.endswith("%"):
                            taken = 1 if int(val[:-1]) > 0 else 0
                        else:
                            taken = 1 if int(val) > 0 else 0
                    br_map = file_branches.setdefault(source_rel, {})
                    key = (cur_line, branch_idx)
                    if taken > br_map.get(key, 0):
                        br_map[key] = taken
                    elif key not in br_map:
                        br_map[key] = 0
                    branch_idx += 1


def main() -> int:
    parser = argparse.ArgumentParser(description="Generate gcov line/branch coverage summary for xsel2 src/.")
    parser.add_argument("--build-dir", default="build-cov", help="Coverage build directory (default: build-cov)")
    parser.add_argument("--gcov", default="gcov", help="gcov binary to invoke (default: gcov)")
    parser.add_argument("--min-lines", type=int, default=0, help="Only print files with >= N instrumented lines")
    parser.add_argument("--top", type=int, default=40, help="Max files to display sorted by lowest coverage (0 = all)")
    args = parser.parse_args()

    repo_root = find_repo_root(Path(__file__))
    src_root = (repo_root / "src").resolve()
    build_dir = (repo_root / args.build_dir).resolve() if not Path(args.build_dir).is_absolute() else Path(args.build_dir)

    if not build_dir.is_dir():
        print(f"Error: build dir does not exist: {build_dir}", file=sys.stderr)
        return 1

    gcda_files = collect_gcda_files(build_dir)
    if not gcda_files:
        print(f"Error: no .gcda files found under {build_dir}. Did you build with -DXSEL_COVERAGE=ON and run ctest?", file=sys.stderr)
        return 1

    file_lines: dict[str, dict[int, int]] = {}
    file_branches: dict[str, dict[tuple[int, int], int]] = {}

    with tempfile.TemporaryDirectory(prefix="xsel_gcov_") as tmp:
        tmp_path = Path(tmp)
        for gcda in gcda_files:
            subprocess.run(
                [args.gcov, "-b", "-o", str(gcda.parent), str(gcda)],
                cwd=str(tmp_path),
                stdout=subprocess.DEVNULL,
                stderr=subprocess.DEVNULL,
                check=False,
            )
            for gcov_file in tmp_path.glob("*.gcov"):
                parse_gcov_file(gcov_file, repo_root, src_root, file_lines, file_branches)
                gcov_file.unlink()

    rows: list[tuple[float, str, int, int, int, int]] = []
    tot_l = tot_lh = tot_b = tot_bh = 0
    for rel, lmap in file_lines.items():
        l_total = len(lmap)
        l_hit = sum(1 for v in lmap.values() if v > 0)
        bmap = file_branches.get(rel, {})
        b_total = len(bmap)
        b_hit = sum(1 for v in bmap.values() if v > 0)
        tot_l += l_total
        tot_lh += l_hit
        tot_b += b_total
        tot_bh += b_hit
        if l_total >= args.min_lines:
            pct = (100.0 * l_hit / l_total) if l_total else 100.0
            rows.append((pct, rel, l_hit, l_total, b_hit, b_total))

    rows.sort(key=lambda r: (r[0], -r[3], r[1]))
    display = rows[: args.top] if args.top > 0 else rows

    print(f"Coverage summary for {build_dir} ({len(gcda_files)} .gcda files, {len(file_lines)} src/ files):\n")
    print(f"{'Line %':>7}  {'Lines':>11}  {'Branch %':>8}  {'Branches':>11}  File")
    print("-" * 80)
    for pct, rel, lh, lt, bh, bt in display:
        bpct = (100.0 * bh / bt) if bt else 100.0
        print(f"{pct:6.1f}%  {lh:5d}/{lt:<5d}  {bpct:7.1f}%  {bh:5d}/{bt:<5d}  {rel}")

    print("-" * 80)
    tpct = (100.0 * tot_lh / tot_l) if tot_l else 100.0
    tbpct = (100.0 * tot_bh / tot_b) if tot_b else 100.0
    print(f"{tpct:6.1f}%  {tot_lh:5d}/{tot_l:<5d}  {tbpct:7.1f}%  {tot_bh:5d}/{tot_b:<5d}  TOTAL")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
