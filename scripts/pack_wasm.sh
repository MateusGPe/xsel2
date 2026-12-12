#!/usr/bin/env bash
set -euo pipefail

ROOT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
OUT_DIR="${ROOT_DIR}/dist"
BUILD=0
CLEAN=0
VERSION=""

usage() {
  cat <<'EOF'
Usage: scripts/pack_wasm.sh [options]

Package xsel2 WASM builds and the MV3 browser extension for GitHub Releases.

Archives produced in <outdir> (with optional -<version> suffix):
  xsel2-wasm-browser-dom.{zip,tar.gz}   xsel2.js, xsel2.wasm, xsel2_sdk.js
  xsel2-wasm-playground.{zip,tar.gz}    xsel2.js, xsel2.wasm
  xsel2-browser-extension.zip           manifest.json, README.md, src/, wasm/

Options:
  -o, --outdir <dir>     Output directory (default: dist/)
  -b, --build            Run build_wasm.sh and build_wasm_browser_dom.sh first
  -v, --version <ver>    Append -<ver> to archive names (e.g. 0.8.1)
  -c, --clean            Remove existing WASM/extension archives in <outdir> first
  -h, --help             Show this help message
EOF
}

while [[ $# -gt 0 ]]; do
  case "$1" in
    -o|--outdir)
      OUT_DIR="${2:?Missing value for $1}"
      shift 2
      ;;
    -b|--build)
      BUILD=1
      shift
      ;;
    -v|--version)
      VERSION="${2:?Missing value for $1}"
      shift 2
      ;;
    -c|--clean)
      CLEAN=1
      shift
      ;;
    -h|--help)
      usage
      exit 0
      ;;
    *)
      echo "Unknown option: $1" >&2
      usage >&2
      exit 1
      ;;
  esac
done

if [[ "$BUILD" -eq 1 ]]; then
  echo "==> Building WASM playground..."
  "${ROOT_DIR}/scripts/build_wasm.sh"
  echo "==> Building WASM browser-dom..."
  "${ROOT_DIR}/scripts/build_wasm_browser_dom.sh"
fi

PLAYGROUND_DIR="${ROOT_DIR}/docs-site/public/wasm"
EXT_DIR="${ROOT_DIR}/packages/browser-extension"
BROWSER_DOM_WASM_DIR="${EXT_DIR}/wasm"

for required in \
  "${PLAYGROUND_DIR}/xsel2.js" \
  "${PLAYGROUND_DIR}/xsel2.wasm" \
  "${BROWSER_DOM_WASM_DIR}/xsel2.js" \
  "${BROWSER_DOM_WASM_DIR}/xsel2.wasm" \
  "${EXT_DIR}/src/xsel2_sdk.js" \
  "${EXT_DIR}/manifest.json"; do
  if [[ ! -f "$required" ]]; then
    echo "Error: missing required file: $required" >&2
    echo "Run with --build (or run scripts/build_wasm.sh and scripts/build_wasm_browser_dom.sh) first." >&2
    exit 1
  fi
done

mkdir -p "$OUT_DIR"
OUT_DIR="$(cd "$OUT_DIR" && pwd)"

if [[ "$CLEAN" -eq 1 ]]; then
  echo "Cleaning existing WASM/extension archives in ${OUT_DIR}..."
  rm -f "${OUT_DIR}"/xsel2-wasm-*.zip "${OUT_DIR}"/xsel2-wasm-*.tar.gz \
        "${OUT_DIR}"/xsel2-browser-extension*.zip "${OUT_DIR}/SHA256SUMS.wasm"
fi

SUFFIX="${VERSION:+-$VERSION}"
STAGE_DIR="$(mktemp -d)"
trap 'rm -rf "$STAGE_DIR"' EXIT

make_zip() {
  local src_dir="$1"
  local dest_zip="$2"
  rm -f "$dest_zip"
  if command -v zip >/dev/null 2>&1; then
    (cd "$src_dir" && zip -qr "$dest_zip" .)
  else
    python3 - "$src_dir" "$dest_zip" <<'PY'
import os, sys, zipfile
src_dir, dest_zip = sys.argv[1], sys.argv[2]
with zipfile.ZipFile(dest_zip, "w", compression=zipfile.ZIP_DEFLATED) as zf:
    for root, _, files in os.walk(src_dir):
        for name in sorted(files):
            full = os.path.join(root, name)
            zf.write(full, os.path.relpath(full, src_dir))
PY
  fi
}

make_tar_gz() {
  local src_dir="$1"
  local dest_tar="$2"
  rm -f "$dest_tar"
  tar -C "$src_dir" -czf "$dest_tar" .
}

echo "==> Packing WASM archives into ${OUT_DIR}..."

# 1. xsel2-wasm-browser-dom
BD_STAGE="${STAGE_DIR}/browser-dom"
mkdir -p "$BD_STAGE"
cp "${BROWSER_DOM_WASM_DIR}/xsel2.js" "${BD_STAGE}/xsel2.js"
cp "${BROWSER_DOM_WASM_DIR}/xsel2.wasm" "${BD_STAGE}/xsel2.wasm"
cp "${EXT_DIR}/src/xsel2_sdk.js" "${BD_STAGE}/xsel2_sdk.js"
make_zip "$BD_STAGE" "${OUT_DIR}/xsel2-wasm-browser-dom${SUFFIX}.zip"
make_tar_gz "$BD_STAGE" "${OUT_DIR}/xsel2-wasm-browser-dom${SUFFIX}.tar.gz"

# 2. xsel2-wasm-playground
PG_STAGE="${STAGE_DIR}/playground"
mkdir -p "$PG_STAGE"
cp "${PLAYGROUND_DIR}/xsel2.js" "${PG_STAGE}/xsel2.js"
cp "${PLAYGROUND_DIR}/xsel2.wasm" "${PG_STAGE}/xsel2.wasm"
make_zip "$PG_STAGE" "${OUT_DIR}/xsel2-wasm-playground${SUFFIX}.zip"
make_tar_gz "$PG_STAGE" "${OUT_DIR}/xsel2-wasm-playground${SUFFIX}.tar.gz"

# 3. xsel2-browser-extension
EXT_STAGE="${STAGE_DIR}/browser-extension"
mkdir -p "$EXT_STAGE"
cp "${EXT_DIR}/manifest.json" "${EXT_STAGE}/manifest.json"
if [[ -f "${EXT_DIR}/README.md" ]]; then
  cp "${EXT_DIR}/README.md" "${EXT_STAGE}/README.md"
fi
cp -r "${EXT_DIR}/src" "${EXT_STAGE}/src"
cp -r "${EXT_DIR}/wasm" "${EXT_STAGE}/wasm"
make_zip "$EXT_STAGE" "${OUT_DIR}/xsel2-browser-extension${SUFFIX}.zip"

echo "==> Generating SHA256SUMS.wasm..."
(
  cd "$OUT_DIR"
  ARTIFACTS=(
    "xsel2-wasm-browser-dom${SUFFIX}.zip"
    "xsel2-wasm-browser-dom${SUFFIX}.tar.gz"
    "xsel2-wasm-playground${SUFFIX}.zip"
    "xsel2-wasm-playground${SUFFIX}.tar.gz"
    "xsel2-browser-extension${SUFFIX}.zip"
  )
  if command -v sha256sum >/dev/null 2>&1; then
    sha256sum "${ARTIFACTS[@]}" > SHA256SUMS.wasm
  elif command -v shasum >/dev/null 2>&1; then
    shasum -a 256 "${ARTIFACTS[@]}" > SHA256SUMS.wasm
  fi
  ls -lh "${ARTIFACTS[@]}" SHA256SUMS.wasm 2>/dev/null || ls -lh "${ARTIFACTS[@]}"
)
