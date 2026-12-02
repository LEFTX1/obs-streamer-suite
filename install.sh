#!/usr/bin/env bash
set -euo pipefail

REPO="LEFTX1/obs-streamer-suite"
BRANCH="main"
TAR_URL="https://github.com/${REPO}/archive/refs/heads/${BRANCH}.tar.gz"
TARGET_DIR="${OBS_SUITE_DIR:-${HOME}/obs-streamer-suite}"
TMP_DIR="$(mktemp -d)"

cleanup() {
  rm -rf "${TMP_DIR}"
}
trap cleanup EXIT

echo "==> Installing OBS Streamer Suite to ${TARGET_DIR} ..."

if command -v curl >/dev/null 2>&1; then
  curl -fsSL "${TAR_URL}" -o "${TMP_DIR}/suite.tar.gz"
  tar -xzf "${TMP_DIR}/suite.tar.gz" -C "${TMP_DIR}"
elif command -v git >/dev/null 2>&1; then
  git clone --depth 1 --branch "${BRANCH}" "https://github.com/${REPO}.git" "${TMP_DIR}/repo"
else
  echo "Error: requires curl or git." >&2
  exit 1
fi

SRC_DIR="$(find "${TMP_DIR}" -mindepth 1 -maxdepth 1 -type d | head -n 1)"
if [ -z "${SRC_DIR}" ] || [ ! -f "${SRC_DIR}/overlay/server.mjs" ]; then
  echo "Error: overlay/server.mjs not found in downloaded package." >&2
  exit 1
fi

if [ -d "${TARGET_DIR}/overlay/data" ]; then
  cp -R "${TARGET_DIR}/overlay/data" "${TMP_DIR}/data-backup"
fi

mkdir -p "${TARGET_DIR}"
for f in README.md LICENSE CHANGELOG.md CONTRIBUTING.md install.ps1 install.sh pyproject.toml .gitignore; do
  if [ -f "${SRC_DIR}/${f}" ]; then
    cp -f "${SRC_DIR}/${f}" "${TARGET_DIR}/${f}"
  fi
done

for d in overlay native scripts tests update docs; do
  if [ -d "${SRC_DIR}/${d}" ]; then
    rm -rf "${TARGET_DIR:?}/${d}"
    cp -R "${SRC_DIR}/${d}" "${TARGET_DIR}/${d}"
  fi
done

if [ -d "${TMP_DIR}/data-backup" ]; then
  mkdir -p "${TARGET_DIR}/overlay"
  cp -R "${TMP_DIR}/data-backup" "${TARGET_DIR}/overlay/data"
  echo "    Preserved existing overlay/data."
fi

echo ""
echo "Done! Start overlay relay server with:"
echo "  node ${TARGET_DIR}/overlay/server.mjs"
echo "  OBS URLs: http://127.0.0.1:3030/?obs=1 | /cam?obs=1 | /input?obs=1"
