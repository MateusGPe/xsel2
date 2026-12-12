#!/usr/bin/env python3
"""Assemble and normalize all xsel2 release artifacts into a flat directory."""

from __future__ import annotations

import argparse
import hashlib
import os
from pathlib import Path
import re
import shutil
import subprocess
import sys
import tempfile
import zipfile

PLATFORMS = (
    "linux-x86_64",
    "linux-arm64",
    "macos-arm64",
    "macos-x86_64",
    "windows-amd64",
)
CLI_VARIANTS = ("lite", "lexbor", "full")
PY_PACKAGES = ("xsel2", "xsel2-xml")
PY_WHEEL_OS = (
    "ubuntu-24.04",
    "ubuntu-24.04-arm",
    "macos-15",
    "macos-15-intel",
    "windows-latest",
)

EXPECTED_CLI = {f"xsel2-cli-{p}-{v}" for p in PLATFORMS for v in CLI_VARIANTS}
EXPECTED_DBG = {f"xsel2-dbg-cli-{p}-full" for p in PLATFORMS}
EXPECTED_PY = {
    *{f"scraperpy-{pkg}-sdist" for pkg in PY_PACKAGES},
    *{f"scraperpy-{pkg}-wheels-{os_name}" for pkg in PY_PACKAGES for os_name in PY_WHEEL_OS},
}
DUP_SUFFIX_RE = re.compile(r"\s*\(\d+\)$")


def detect_version(root_dir: Path) -> str:
    """Read the project version from CMakeLists.txt."""
    cmake_file = root_dir / "CMakeLists.txt"
    text = cmake_file.read_text(encoding="utf-8")
    match = re.search(r"project\([^)]*?\bVERSION\s+([0-9A-Za-z._-]+)", text, re.S)
    if not match:
        raise RuntimeError(f"Could not detect VERSION in {cmake_file}")
    return match.group(1)


def canonical_artifact_key(zip_path: Path) -> str | None:
    """Return the canonical GitHub artifact name if zip_path matches a known xsel2 prefix."""
    stem = DUP_SUFFIX_RE.sub("", zip_path.stem)
    if stem.startswith(("xsel2-cli-", "xsel2-dbg-cli-", "scraperpy-xsel2-")):
        return stem
    return None


def discover_ci_zips(ci_dir: Path) -> dict[str, Path]:
    """Discover known xsel2 CI zips in ci_dir (flat or cli/dbg/scraperpy subdirs).

    Unrelated .zip files are ignored. When browser duplicate downloads exist
    (e.g. `foo (1).zip`), the newest file by modification time is selected.
    """
    if not ci_dir.is_dir():
        raise RuntimeError(f"CI artifact directory does not exist: {ci_dir}")

    search_dirs = [ci_dir]
    for sub in ("cli", "dbg", "scraperpy"):
        sub_dir = ci_dir / sub
        if sub_dir.is_dir():
            search_dirs.append(sub_dir)

    found: dict[str, Path] = {}
    for directory in search_dirs:
        for zip_path in directory.glob("*.zip"):
            if not zip_path.is_file():
                continue
            key = canonical_artifact_key(zip_path)
            if key is None:
                continue
            prev = found.get(key)
            if prev is None or zip_path.stat().st_mtime > prev.stat().st_mtime:
                found[key] = zip_path
    return found


def validate_ci_completeness(found: dict[str, Path], allow_partial: bool) -> None:
    """Verify all 32 expected CI artifacts are present unless allow_partial is set."""
    expected = EXPECTED_CLI | EXPECTED_DBG | EXPECTED_PY
    missing = sorted(expected - found.keys())
    if not missing:
        return
    msg = f"Missing {len(missing)} expected CI artifact(s):\n  - " + "\n  - ".join(missing)
    if allow_partial:
        print(f"WARNING: {msg}", file=sys.stderr)
        return
    raise RuntimeError(msg)


def versioned_cli_name(filename: str, version: str) -> str:
    """Insert -<version> after xsel2-dbg or xsel2 in a CLI archive filename."""
    for prefix in ("xsel2-dbg-", "xsel2-"):
        if filename.startswith(prefix):
            if filename.startswith(f"{prefix}{version}-"):
                return filename
            return f"{prefix}{version}-{filename[len(prefix):]}"
    raise ValueError(f"Unexpected CLI archive filename: {filename}")


def extract_cli_archives(
    found: dict[str, Path], keys: set[str], out_dir: Path, version: str
) -> list[Path]:
    """Unpack GitHub Actions CLI wrapper zips and rename with -<version>."""
    produced: list[Path] = []
    for key in sorted(keys):
        zip_path = found.get(key)
        if zip_path is None:
            continue
        with zipfile.ZipFile(zip_path) as zf:
            members = [m for m in zf.namelist() if not m.endswith("/")]
            if len(members) != 1:
                raise RuntimeError(f"Expected 1 file in {zip_path}, found {members}")
            member = members[0]
            dest = out_dir / versioned_cli_name(Path(member).name, version)
            with zf.open(member) as src, dest.open("wb") as dst:
                shutil.copyfileobj(src, dst, length=1024 * 1024)
            produced.append(dest)
    return produced


def collect_python_packages(
    found: dict[str, Path], out_dir: Path, version: str
) -> list[Path]:
    """Bundle xsel2 and xsel2_xml wheels + sdists into two ZIP_STORED archives."""
    grouped: dict[str, list[Path]] = {"xsel2": [], "xsel2-xml": []}
    for key in sorted(EXPECTED_PY):
        zip_path = found.get(key)
        if zip_path is None:
            continue
        pkg = "xsel2-xml" if key.startswith("scraperpy-xsel2-xml-") else "xsel2"
        grouped[pkg].append(zip_path)

    produced: list[Path] = []
    for pkg, zip_paths in grouped.items():
        if not zip_paths:
            continue
        dest = out_dir / f"{pkg}-{version}-wheels.zip"
        seen: set[str] = set()
        with zipfile.ZipFile(dest, "w", compression=zipfile.ZIP_STORED) as out_zf:
            for zip_path in zip_paths:
                with zipfile.ZipFile(zip_path) as in_zf:
                    for member in sorted(in_zf.namelist()):
                        if member.endswith("/"):
                            continue
                        name = Path(member).name
                        if name in seen:
                            continue
                        seen.add(name)
                        with in_zf.open(member) as src, out_zf.open(name, "w") as dst:
                            shutil.copyfileobj(src, dst, length=1024 * 1024)
        produced.append(dest)
    return produced


def pack_wasm_and_extension(
    root_dir: Path, out_dir: Path, version: str, build_wasm: bool
) -> list[Path]:
    """Run scripts/pack_wasm.sh into out_dir with -v <version>."""
    cmd = [str(root_dir / "scripts" / "pack_wasm.sh"), "-o", str(out_dir), "-v", version]
    if build_wasm:
        cmd.append("-b")
    subprocess.run(cmd, check=True)
    sha_wasm = out_dir / "SHA256SUMS.wasm"
    if sha_wasm.exists():
        sha_wasm.unlink()

    expected = [
        f"xsel2-wasm-browser-dom-{version}.zip",
        f"xsel2-wasm-browser-dom-{version}.tar.gz",
        f"xsel2-wasm-playground-{version}.zip",
        f"xsel2-wasm-playground-{version}.tar.gz",
        f"xsel2-browser-extension-{version}.zip",
    ]
    return [out_dir / name for name in expected if (out_dir / name).is_file()]


def handle_crx(
    dist_dir: Path, out_dir: Path, version: str, crx_key: Path | None
) -> Path | None:
    """Pack a .crx via Chrome if --crx-key is given, or copy an existing .crx."""
    dest = out_dir / f"xsel2-browser-extension-{version}.crx"

    if crx_key is not None:
        chrome = (
            shutil.which("google-chrome")
            or shutil.which("chromium")
            or shutil.which("chromium-browser")
        )
        if not chrome:
            raise RuntimeError(
                "--crx-key was provided, but no Chrome/Chromium binary was found in PATH"
            )
        ext_zip = out_dir / f"xsel2-browser-extension-{version}.zip"
        if not ext_zip.is_file():
            raise RuntimeError(f"Expected {ext_zip} before packing .crx")
        with tempfile.TemporaryDirectory() as tmp:
            tmp_dir = Path(tmp)
            ext_dir = tmp_dir / "ext"
            with zipfile.ZipFile(ext_zip) as zf:
                zf.extractall(ext_dir)
            subprocess.run(
                [chrome, f"--pack-extension={ext_dir}", f"--pack-extension-key={crx_key}"],
                check=True,
            )
            packed = tmp_dir / "ext.crx"
            if not packed.is_file():
                raise RuntimeError("Chrome did not produce ext.crx")
            shutil.copy2(packed, dest)
        os.chmod(dest, 0o644)
        return dest

    candidates = [
        dist_dir / f"xsel2-browser-extension-{version}.crx",
        dist_dir / "xsel2-browser-extension.crx",
        dist_dir / "xsel2-wasm-browser-extension.crx",
    ]
    for candidate in candidates:
        if candidate.is_file():
            shutil.copy2(candidate, dest)
            os.chmod(dest, 0o644)
            return dest
    return None


def write_sha256sums(out_dir: Path) -> Path:
    """Generate a unified SHA256SUMS file for all release artifacts in out_dir."""
    sha_path = out_dir / "SHA256SUMS"
    lines: list[str] = []
    for path in sorted(out_dir.iterdir()):
        if not path.is_file() or path.name == "SHA256SUMS":
            continue
        digest = hashlib.sha256()
        with path.open("rb") as f:
            for chunk in iter(lambda: f.read(1024 * 1024), b""):
                digest.update(chunk)
        lines.append(f"{digest.hexdigest()}  {path.name}")
    sha_path.write_text("\n".join(lines) + ("\n" if lines else ""), encoding="utf-8")
    return sha_path


def parse_args() -> argparse.Namespace:
    parser = argparse.ArgumentParser(
        description="Assemble all xsel2 release artifacts from GitHub Actions downloads."
    )
    parser.add_argument(
        "-v", "--version", default=None, help="Release version (default: from CMakeLists.txt)"
    )
    parser.add_argument(
        "--ci-dir",
        type=Path,
        default=None,
        help="Folder with downloaded GitHub artifact .zip files (default: dist/cli)",
    )
    parser.add_argument(
        "-o",
        "--outdir",
        type=Path,
        default=None,
        help="Output release directory (default: dist/release)",
    )
    parser.add_argument(
        "--build-wasm",
        action="store_true",
        help="Rebuild WASM playground and browser-dom targets before packing",
    )
    parser.add_argument(
        "--crx-key",
        type=Path,
        default=None,
        help="Optional .pem key to pack and sign the browser extension .crx",
    )
    parser.add_argument(
        "--allow-partial",
        action="store_true",
        help="Warn instead of failing if any of the 32 expected CI artifacts are missing",
    )
    parser.add_argument(
        "--no-clean",
        action="store_true",
        help="Do not wipe existing files in --outdir before assembling",
    )
    return parser.parse_args()


def main() -> int:
    args = parse_args()
    root_dir = Path(__file__).resolve().parent.parent
    dist_dir = root_dir / "dist"
    version = args.version or detect_version(root_dir)
    ci_dir = (args.ci_dir or (dist_dir / "cli")).expanduser().resolve()
    out_dir = (args.outdir or (dist_dir / "release")).expanduser().resolve()

    found = discover_ci_zips(ci_dir)
    validate_ci_completeness(found, args.allow_partial)

    if not args.no_clean and out_dir.exists():
        shutil.rmtree(out_dir)
    out_dir.mkdir(parents=True, exist_ok=True)

    print(f"==> Assembling xsel2 {version} release artifacts into {out_dir}")

    cli_files = extract_cli_archives(found, EXPECTED_CLI, out_dir, version)
    print(f"    CLI archives: {len(cli_files)}")

    dbg_files = extract_cli_archives(found, EXPECTED_DBG, out_dir, version)
    print(f"    Debug CLI archives: {len(dbg_files)}")

    py_files = collect_python_packages(found, out_dir, version)
    print(f"    Python wheel bundles: {len(py_files)}")

    wasm_files = pack_wasm_and_extension(root_dir, out_dir, version, args.build_wasm)
    print(f"    WASM + extension archives: {len(wasm_files)}")

    crx_file = handle_crx(dist_dir, out_dir, version, args.crx_key)
    print(f"    Browser extension .crx: {'1' if crx_file else '0 (not found)'}")

    sha_file = write_sha256sums(out_dir)
    total = len(cli_files) + len(dbg_files) + len(py_files) + len(wasm_files) + (1 if crx_file else 0)
    print(f"==> Wrote {sha_file.name} covering {total} artifacts.")
    return 0


if __name__ == "__main__":
    try:
        sys.exit(main())
    except RuntimeError as err:
        print(f"Error: {err}", file=sys.stderr)
        sys.exit(1)
