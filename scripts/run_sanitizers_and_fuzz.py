#!/usr/bin/env python3
"""Run xsel2 sanitizer test suites and libFuzzer smoke tests with structured reports."""

from __future__ import annotations

import argparse
import dataclasses
import datetime as dt
import json
import os
import re
import shutil
import subprocess
import sys
import time
from pathlib import Path
from typing import Any

DEFAULT_MODES = "asan,ubsan-strict,tsan,fuzz"
VALID_MODES = ("asan", "ubsan", "ubsan-strict", "tsan", "msan", "fuzz")
FUZZ_TARGETS = (
    ("xsel_fuzz_dsl_parser", "dsl_parser"),
    ("xsel_fuzz_spec_json", "spec_json"),
    ("xsel_fuzz_spec_yaml", "spec_yaml"),
    ("xsel_fuzz_scraper_pipeline", "scraper_pipeline"),
    ("xsel_fuzz_json_query", "json_query"),
    ("xsel_fuzz_digger", "digger"),
    ("xsel_fuzz_text_utils", "text_utils"),
    ("xsel_fuzz_warc_http", "warc_http"),
    ("xsel_fuzz_quickjs_step", "quickjs_step"),
)

PROFILES: dict[str, dict[str, Any]] = {
    "quick": {
        "modes": "asan",
        "fuzz_time": 0,
        "fuzz_max_len": 512,
        "strict_runtime": False,
        "description": "Fast ASan CTest suite including all fuzz_replay_* corpus tests",
    },
    "fuzz-smoke": {
        "modes": "fuzz",
        "fuzz_time": 15,
        "fuzz_max_len": 512,
        "strict_runtime": False,
        "description": "High-throughput libFuzzer smoke run (15s/target, 512B, dicts enabled)",
    },
    "fuzz-extreme": {
        "modes": "fuzz",
        "fuzz_time": 30,
        "fuzz_max_len": 8192,
        "strict_runtime": False,
        "description": "Extreme-size libFuzzer run (30s/target, 8KB for deep HTML/DSL/JSON/WARC)",
    },
    "fuzz-deep": {
        "modes": "fuzz",
        "fuzz_time": 120,
        "fuzz_max_len": 65536,
        "strict_runtime": True,
        "description": "Deep libFuzzer run (120s/target, 64KB, strict runtime sanitizer checks)",
    },
    "ci": {
        "modes": "asan,ubsan-strict,tsan,fuzz",
        "fuzz_time": 15,
        "fuzz_max_len": 512,
        "strict_runtime": False,
        "description": "CI-equivalent matrix (asan, ubsan-strict, tsan, 15s fuzz)",
    },
    "full": {
        "modes": "asan,ubsan-strict,tsan,fuzz",
        "fuzz_time": 60,
        "fuzz_max_len": 8192,
        "strict_runtime": True,
        "description": "Full local audit (all sanitizers + 60s 8KB fuzz + strict runtime)",
    },
}

CTEST_RESULT_RE = re.compile(
    r"^\s*\d+/\d+\s+Test\s+#\d+:\s+(\S+)\s+\.+\s*([^*]*\*{0,3}[A-Za-z -]+?)\s+([0-9.]+)\s+sec\s*$"
)
CTEST_TOTAL_RE = re.compile(r"(\d+)\s+tests?\s+failed\s+out\s+of\s+(\d+)")
CTEST_TIME_RE = re.compile(r"Total Test time \(real\)\s*=\s*([0-9.]+)\s+sec")

ASAN_ERR_RE = re.compile(r"^==\d+==ERROR:\s+AddressSanitizer:\s+([^\s:]+)")
LSAN_ERR_RE = re.compile(r"^==\d+==ERROR:\s+LeakSanitizer:\s+(.+)$")
TSAN_ERR_RE = re.compile(r"^WARNING:\s+ThreadSanitizer:\s+(.+?)(?:\s+\(pid=\d+\))?$")
MSAN_ERR_RE = re.compile(r"^==\d+==WARNING:\s+MemorySanitizer:\s+(.+)$")
UBSAN_ERR_RE = re.compile(r"^([^\s:]+:\d+:\d+):\s+runtime error:\s+(.+)$")
FUZZ_DONE_RE = re.compile(
    r"#(\d+)\s+DONE\s+cov:\s+(\d+)\s+ft:\s+(\d+)\s+corp:\s+(\S+).*?exec/s:\s+(\d+)\s+rss:\s+(\d+)Mb"
)

THIRD_PARTY_MARKERS = (
    "/_deps/",
    "_deps/",
    "/usr/include/",
    "/usr/lib/",
    "libc++",
    "libstdc++",
    "libcxx",
    "jsoncons",
    "lexbor",
    "libxml2",
    "quickjs",
    "utf8proc",
    "catch2",
    "/re2/",
    "re2-src",
    "absl",
    "zstd",
)


@dataclasses.dataclass
class Finding:
    kind: str
    summary: str
    location: str
    third_party: bool


@dataclasses.dataclass
class TargetResult:
    name: str
    mode: str
    status: str
    duration_s: float
    return_code: int
    details: dict[str, Any] = dataclasses.field(default_factory=dict)
    findings: list[Finding] = dataclasses.field(default_factory=list)
    log_path: str = ""


def find_repo_root() -> Path:
    cur = Path(__file__).resolve()
    for parent in cur.parents:
        if (parent / "CMakeLists.txt").is_file() and (parent / "src").is_dir():
            return parent
    return Path.cwd().resolve()


def is_third_party(line: str) -> bool:
    return any(marker in line for marker in THIRD_PARTY_MARKERS)


def extract_findings(text: str) -> list[Finding]:
    findings: list[Finding] = []
    seen: set[tuple[str, str, str]] = set()
    for raw in text.splitlines():
        line = raw.strip()
        m = ASAN_ERR_RE.match(line)
        if m:
            key = ("asan", m.group(1), "")
            if key not in seen:
                seen.add(key)
                findings.append(Finding("asan", m.group(1), "", is_third_party(line)))
            continue
        m = LSAN_ERR_RE.match(line)
        if m:
            key = ("lsan", m.group(1), "")
            if key not in seen:
                seen.add(key)
                findings.append(Finding("lsan", m.group(1), "", is_third_party(line)))
            continue
        m = TSAN_ERR_RE.match(line)
        if m:
            key = ("tsan", m.group(1), "")
            if key not in seen:
                seen.add(key)
                findings.append(Finding("tsan", m.group(1), "", is_third_party(line)))
            continue
        m = MSAN_ERR_RE.match(line)
        if m:
            key = ("msan", m.group(1), "")
            if key not in seen:
                seen.add(key)
                findings.append(Finding("msan", m.group(1), "", is_third_party(line)))
            continue
        m = UBSAN_ERR_RE.match(line)
        if m:
            loc, summary = m.group(1), m.group(2)
            key = ("ubsan", summary, loc)
            if key not in seen:
                seen.add(key)
                findings.append(Finding("ubsan", summary, loc, is_third_party(loc)))
    return findings


def sanitizer_env(mode: str, strict_runtime: bool) -> dict[str, str]:
    env = os.environ.copy()
    asan_opts = [
        "detect_leaks=1",
        "halt_on_error=0" if not strict_runtime else "halt_on_error=1",
        "abort_on_error=0",
        "symbolize=1",
        "check_initialization_order=1",
        "strict_init_order=1",
        "detect_stack_use_after_return=1",
    ]
    if strict_runtime:
        asan_opts.append("strict_string_checks=1")
    ubsan_opts = [
        "print_stacktrace=1",
        "halt_on_error=0" if mode == "ubsan-strict" and not strict_runtime else "halt_on_error=1",
    ]
    tsan_opts = [
        "halt_on_error=0" if not strict_runtime else "halt_on_error=1",
        "second_deadlock_stack=1",
    ]
    if mode in ("asan", "fuzz"):
        env["ASAN_OPTIONS"] = ":".join(asan_opts)
        env["UBSAN_OPTIONS"] = ":".join(ubsan_opts)
    elif mode in ("ubsan", "ubsan-strict"):
        env["UBSAN_OPTIONS"] = ":".join(ubsan_opts)
    elif mode == "tsan":
        env["TSAN_OPTIONS"] = ":".join(tsan_opts)
    return env


def run_cmd(
    cmd: list[str],
    env: dict[str, str],
    log_file: Path,
    cwd: Path,
    verbose: bool = False,
) -> tuple[int, float, str]:
    log_file.parent.mkdir(parents=True, exist_ok=True)
    t0 = time.monotonic()
    chunks: list[str] = []
    with log_file.open("w", encoding="utf-8", errors="replace") as fh:
        proc = subprocess.Popen(
            cmd,
            cwd=str(cwd),
            env=env,
            stdout=subprocess.PIPE,
            stderr=subprocess.STDOUT,
            text=True,
            errors="replace",
        )
        assert proc.stdout is not None
        for line in proc.stdout:
            fh.write(line)
            chunks.append(line)
            if verbose:
                sys.stdout.write(line)
        rc = proc.wait()
    return rc, time.monotonic() - t0, "".join(chunks)


def build_dir_for_mode(root: Path, mode: str, backend: str) -> Path:
    suffix = "" if backend.upper() == "LEXBOR" else f"-{backend.lower()}"
    return root / f"build-{mode}{suffix}"


def configure_and_build(
    root: Path,
    mode: str,
    build_dir: Path,
    backend: str,
    jobs: int,
    logs_dir: Path,
    no_build: bool,
    verbose: bool,
) -> tuple[bool, str]:
    if no_build and build_dir.is_dir():
        return True, ""

    generator = "Ninja" if shutil.which("ninja") else "Unix Makefiles"
    cfg_cmd = [
        "cmake",
        "-B",
        str(build_dir),
        "-G",
        generator,
        f"-DLXML2_QUERY_BACKEND={backend.upper()}",
        "-DBUILD_TESTING=ON",
        "-DXSEL_BUILD_FUZZERS=ON",
        "-DCMAKE_BUILD_TYPE=Debug",
    ]
    if mode == "fuzz":
        cfg_cmd += [
            "-DCMAKE_C_COMPILER=clang",
            "-DCMAKE_CXX_COMPILER=clang++",
            "-DENABLE_FUZZING=ON",
        ]
    else:
        if mode in ("asan", "ubsan-strict", "tsan", "msan") and shutil.which("clang++"):
            cfg_cmd += [
                "-DCMAKE_C_COMPILER=clang",
                "-DCMAKE_CXX_COMPILER=clang++",
            ]
        cfg_cmd.append(f"-DXSEL_SANITIZER_MODE={mode}")

    env = os.environ.copy()
    rc, _, out = run_cmd(cfg_cmd, env, logs_dir / f"{mode}_configure.log", root, verbose)
    if rc != 0:
        return False, f"CMake configure failed for {mode} (rc={rc}):\n{out[-1500:]}"

    build_cmd = ["cmake", "--build", str(build_dir), "-j", str(jobs)]
    rc, _, out = run_cmd(build_cmd, env, logs_dir / f"{mode}_build.log", root, verbose)
    if rc != 0:
        return False, f"CMake build failed for {mode} (rc={rc}):\n{out[-1500:]}"
    return True, ""


def run_sanitizer_mode(
    root: Path,
    mode: str,
    backend: str,
    jobs: int,
    strict_runtime: bool,
    logs_dir: Path,
    no_build: bool,
    verbose: bool,
    ctest_filter: str | None,
) -> list[TargetResult]:
    bdir = build_dir_for_mode(root, mode, backend)
    ok, err = configure_and_build(root, mode, bdir, backend, jobs, logs_dir, no_build, verbose)
    if not ok:
        return [
            TargetResult(
                name=f"{mode}:build",
                mode=mode,
                status="FAIL",
                duration_s=0.0,
                return_code=1,
                details={"error": err},
                log_path=str(logs_dir / f"{mode}_build.log"),
            )
        ]

    ctest_cmd = ["ctest", "--test-dir", str(bdir), "--output-on-failure", "-j", str(jobs)]
    if ctest_filter:
        ctest_cmd += ["-R", ctest_filter]
    log_path = logs_dir / f"{mode}_ctest.log"
    rc, dur, out = run_cmd(ctest_cmd, sanitizer_env(mode, strict_runtime), log_path, root, verbose)

    passed = 0
    failed = 0
    for line in out.splitlines():
        m = CTEST_TOTAL_RE.search(line)
        if m:
            failed = int(m.group(1))
            passed = int(m.group(2)) - failed
        elif CTEST_RESULT_RE.match(line):
            pass

    findings = extract_findings(out)
    status = "PASS" if rc == 0 and not any(not f.third_party for f in findings) else "FAIL"
    return [
        TargetResult(
            name=f"{mode}:ctest",
            mode=mode,
            status=status,
            duration_s=round(dur, 2),
            return_code=rc,
            details={"passed": passed, "failed": failed, "build_dir": str(bdir)},
            findings=findings,
            log_path=str(log_path),
        )
    ]


def run_fuzz_mode(
    root: Path,
    backend: str,
    jobs: int,
    fuzz_time: int,
    fuzz_max_len: int,
    fuzz_timeout: int,
    fuzz_rss_mb: int,
    strict_runtime: bool,
    target_filter: set[str] | None,
    logs_dir: Path,
    no_build: bool,
    verbose: bool,
) -> list[TargetResult]:
    bdir = build_dir_for_mode(root, "fuzz", backend)
    ok, err = configure_and_build(root, "fuzz", bdir, backend, jobs, logs_dir, no_build, verbose)
    if not ok:
        return [
            TargetResult(
                name="fuzz:build",
                mode="fuzz",
                status="FAIL",
                duration_s=0.0,
                return_code=1,
                details={"error": err},
                log_path=str(logs_dir / "fuzz_build.log"),
            )
        ]

    results: list[TargetResult] = []
    env = sanitizer_env("fuzz", strict_runtime)
    for binary_name, corpus_name in FUZZ_TARGETS:
        if target_filter and binary_name not in target_filter and corpus_name not in target_filter:
            continue
        exe = bdir / "tests" / "fuzz" / binary_name
        if not exe.is_file():
            results.append(
                TargetResult(
                    name=binary_name,
                    mode="fuzz",
                    status="SKIP",
                    duration_s=0.0,
                    return_code=0,
                    details={"reason": f"binary not built: {exe}"},
                )
            )
            continue

        corpus_dir = root / "tests" / "fuzz" / "corpus" / corpus_name
        runtime_corpus_dir = logs_dir / "corpus" / corpus_name
        runtime_corpus_dir.mkdir(parents=True, exist_ok=True)
        dict_file = root / "tests" / "fuzz" / "dicts" / f"{corpus_name}.dict"
        artifact_dir = logs_dir / "artifacts" / corpus_name
        artifact_dir.mkdir(parents=True, exist_ok=True)

        cmd = [
            str(exe),
            f"-max_total_time={fuzz_time}",
            f"-max_len={fuzz_max_len}",
            f"-timeout={fuzz_timeout}",
            f"-rss_limit_mb={fuzz_rss_mb}",
            f"-artifact_prefix={artifact_dir}/",
            "-print_final_stats=1",
        ]
        if dict_file.is_file():
            cmd.append(f"-dict={dict_file}")
        cmd.append(str(runtime_corpus_dir))
        if corpus_dir.is_dir():
            cmd.append(str(corpus_dir))

        log_path = logs_dir / f"fuzz_{corpus_name}.log"
        rc, dur, out = run_cmd(cmd, env, log_path, root, verbose)
        findings = extract_findings(out)
        details: dict[str, Any] = {}
        for line in reversed(out.splitlines()):
            m = FUZZ_DONE_RE.search(line)
            if m:
                details = {
                    "runs": int(m.group(1)),
                    "cov": int(m.group(2)),
                    "ft": int(m.group(3)),
                    "corp": m.group(4),
                    "exec_s": int(m.group(5)),
                    "rss_mb": int(m.group(6)),
                }
                break
        status = "PASS" if rc == 0 else "FAIL"
        results.append(
            TargetResult(
                name=binary_name,
                mode="fuzz",
                status=status,
                duration_s=round(dur, 2),
                return_code=rc,
                details=details,
                findings=findings,
                log_path=str(log_path),
            )
        )
    return results


def write_reports(
    report_dir: Path,
    results: list[TargetResult],
    meta: dict[str, Any],
) -> tuple[Path, Path]:
    report_dir.mkdir(parents=True, exist_ok=True)
    json_path = report_dir / "latest.json"
    md_path = report_dir / "latest.md"

    payload = {
        "meta": meta,
        "summary": {
            "total": len(results),
            "passed": sum(1 for r in results if r.status == "PASS"),
            "failed": sum(1 for r in results if r.status == "FAIL"),
            "skipped": sum(1 for r in results if r.status == "SKIP"),
        },
        "results": [dataclasses.asdict(r) for r in results],
    }
    json_path.write_text(json.dumps(payload, indent=2) + "\n", encoding="utf-8")

    lines = [
        "# xsel2 Sanitizer & Fuzz Report",
        "",
        f"- Timestamp: `{meta['timestamp']}`",
        f"- Profile: `{meta.get('profile') or 'custom'}`",
        f"- Modes: `{meta['modes']}`",
        f"- Backend: `{meta['backend']}`",
        "",
        "| Mode | Target | Status | Duration (s) | Findings | Details |",
        "|---|---|---|---:|---:|---|",
    ]
    for r in results:
        own_findings = sum(1 for f in r.findings if not f.third_party)
        detail_str = ", ".join(f"{k}={v}" for k, v in r.details.items() if k != "error")
        lines.append(
            f"| {r.mode} | `{r.name}` | **{r.status}** | {r.duration_s:.2f} | {own_findings}/{len(r.findings)} | {detail_str} |"
        )
    md_path.write_text("\n".join(lines) + "\n", encoding="utf-8")
    return json_path, md_path


def parse_args() -> argparse.Namespace:
    parser = argparse.ArgumentParser(
        description="Run xsel2 sanitizer test suites and libFuzzer targets with structured reports."
    )
    parser.add_argument(
        "--profile",
        choices=sorted(PROFILES.keys()),
        help="Named preset profile: " + ", ".join(sorted(PROFILES.keys())),
    )
    parser.add_argument("--modes", default=None, help=f"Comma-separated modes ({', '.join(VALID_MODES)})")
    parser.add_argument(
        "--backend",
        choices=("lexbor", "libxml2"),
        default="lexbor",
        help="LXML2_QUERY_BACKEND to build/test (default: lexbor, matching eidos)",
    )
    parser.add_argument("--fuzz-time", type=int, default=None, help="Seconds per fuzz target")
    parser.add_argument("--fuzz-max-len", type=int, default=None, help="Max input length for libFuzzer")
    parser.add_argument("--fuzz-timeout", type=int, default=20, help="Per-input libFuzzer timeout (s)")
    parser.add_argument("--fuzz-rss-mb", type=int, default=2048, help="RSS limit per fuzz target (MB)")
    parser.add_argument("--targets", default=None, help="Comma-separated fuzz targets to run")
    parser.add_argument("--filter", dest="ctest_filter", default=None, help="CTest -R regex filter")
    parser.add_argument("--strict-runtime", action="store_true", help="Halt on first sanitizer error")
    parser.add_argument("--no-build", action="store_true", help="Reuse existing build directories")
    parser.add_argument("-j", "--jobs", type=int, default=os.cpu_count() or 4, help="Parallel build/test jobs")
    parser.add_argument("--report-dir", default="build-sanitizer-reports", help="Output directory for reports")
    parser.add_argument("-v", "--verbose", action="store_true", help="Stream subprocess output")
    return parser.parse_args()


def main() -> int:
    args = parse_args()
    root = find_repo_root()

    profile_cfg = PROFILES[args.profile] if args.profile else None
    modes_str = args.modes or (profile_cfg["modes"] if profile_cfg else DEFAULT_MODES)
    modes = [m.strip().lower() for m in modes_str.split(",") if m.strip()]
    for m in modes:
        if m not in VALID_MODES:
            print(f"Error: invalid mode '{m}'. Valid: {', '.join(VALID_MODES)}", file=sys.stderr)
            return 2

    fuzz_time = args.fuzz_time if args.fuzz_time is not None else (profile_cfg["fuzz_time"] if profile_cfg else 15)
    fuzz_max_len = args.fuzz_max_len if args.fuzz_max_len is not None else (profile_cfg["fuzz_max_len"] if profile_cfg else 512)
    strict_runtime = args.strict_runtime or bool(profile_cfg and profile_cfg["strict_runtime"])
    target_filter = (
        {t.strip() for t in args.targets.split(",") if t.strip()} if args.targets else None
    )

    report_dir = root / args.report_dir
    logs_dir = report_dir / "logs"
    logs_dir.mkdir(parents=True, exist_ok=True)

    results: list[TargetResult] = []
    for mode in modes:
        print(f"=== Running mode: {mode} (backend={args.backend.upper()}) ===")
        if mode == "fuzz":
            results.extend(
                run_fuzz_mode(
                    root=root,
                    backend=args.backend,
                    jobs=args.jobs,
                    fuzz_time=fuzz_time,
                    fuzz_max_len=fuzz_max_len,
                    fuzz_timeout=args.fuzz_timeout,
                    fuzz_rss_mb=args.fuzz_rss_mb,
                    strict_runtime=strict_runtime,
                    target_filter=target_filter,
                    logs_dir=logs_dir,
                    no_build=args.no_build,
                    verbose=args.verbose,
                )
            )
        else:
            results.extend(
                run_sanitizer_mode(
                    root=root,
                    mode=mode,
                    backend=args.backend,
                    jobs=args.jobs,
                    strict_runtime=strict_runtime,
                    logs_dir=logs_dir,
                    no_build=args.no_build,
                    verbose=args.verbose,
                    ctest_filter=args.ctest_filter,
                )
            )

    meta = {
        "timestamp": dt.datetime.now(dt.timezone.utc).isoformat(),
        "profile": args.profile,
        "modes": ",".join(modes),
        "backend": args.backend.upper(),
        "fuzz_time": fuzz_time,
        "fuzz_max_len": fuzz_max_len,
        "strict_runtime": strict_runtime,
    }
    json_path, md_path = write_reports(report_dir, results, meta)
    print(f"\nReport written to:\n  {md_path}\n  {json_path}")

    failed = [r for r in results if r.status == "FAIL"]
    for r in results:
        own = sum(1 for f in r.findings if not f.third_party)
        print(f"  [{r.status}] {r.mode}: {r.name} ({r.duration_s:.2f}s, own_findings={own})")
    return 1 if failed else 0


if __name__ == "__main__":
    raise SystemExit(main())
