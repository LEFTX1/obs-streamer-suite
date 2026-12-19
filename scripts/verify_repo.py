# -*- coding: utf-8 -*-
"""Repository hygiene, license cleanliness, manifest sync, and code quality checks."""

from __future__ import annotations

import ast
import json
from pathlib import Path
import re
import subprocess
import sys

ROOT = Path(__file__).resolve().parent.parent

FORBIDDEN_TRACKED_SUFFIXES = (".apk", ".aab", ".jks", ".keystore", ".exe", ".obj", ".pdb", ".lib", ".ilk")
FORBIDDEN_TRACKED_EXACT = {
    "android/keystore.properties",
    "android/local.properties",
}
REQUIRED_FILES = (
    "LICENSE",
    "README.md",
    "CONTRIBUTING.md",
    "CHANGELOG.md",
    "install.ps1",
    "install.sh",
    "start-suite.bat",
    "overlay/server.mjs",
    "overlay/preview-server.mjs",
    "overlay/lib/input-hub.mjs",
    "overlay/lib/suite-configs.mjs",
    "overlay/lib/native-overlay-manager.mjs",
    "overlay/index.html",
    "overlay/cam.html",
    "overlay/input.html",
    "overlay/gear.html",
    "overlay/stage.html",
    "shared/design-spec.json",
    "scripts/sync_design.py",
    "overlay/shared/design-tokens.js",
    "overlay/shared/studio.css",
    "overlay/shared/core.js",
    "overlay/shared/widgets.js",
    "overlay/shared/pulse-history.js",
    "native/shared/include/suite/design_tokens.hpp",
    "native/overlay-renderer/src/d2d_kit.hpp",
    "overlay/assets/clove_low.png",
    "overlay/assets/clove_mid.png",
    "overlay/assets/clove_high.png",
    "native/shared/tests/suite_core_test.cpp",
    "native/rawinput-agent/src/main.cpp",
    "native/rawinput-agent/src/rawinput_codec.hpp",
    "native/rawinput-agent/src/ws_client.hpp",
    "native/rawinput-agent/tests/rawinput_codec_test.cpp",
    "native/overlay-renderer/src/main.cpp",
    "native/overlay-renderer/src/d3d_d2d_host.hpp",
)
EXECUTABLE_TRACKED_FILES = frozenset({"android/gradlew", "install.sh"})
DELEGATE_OR_OPERATOR_IMPORTS = frozenset({"getValue", "setValue"})


def _check_required_files(errors: list[str]) -> None:
    for rel in REQUIRED_FILES:
        if not (ROOT / rel).is_file():
            errors.append(f"[structure] Missing required file: {rel}")


def _check_git_hygiene(errors: list[str]) -> None:
    if not (ROOT / ".git").exists():
        return
    staged = subprocess.check_output(
        ["git", "-C", str(ROOT), "ls-files", "--stage"],
        text=True,
        encoding="utf-8",
    ).splitlines()
    for line in staged:
        meta, _, path = line.partition("\t")
        norm = path.replace("\\", "/").strip()
        low = norm.lower()
        if norm in EXECUTABLE_TRACKED_FILES and not meta.startswith("100755"):
            errors.append(f"[git] {norm} must have mode 100755, got {meta.split()[0]}")
        if low.endswith(FORBIDDEN_TRACKED_SUFFIXES) or norm in FORBIDDEN_TRACKED_EXACT:
            errors.append(f"[git] Forbidden binary/secret file tracked: {norm}")
        if norm.startswith("overlay/data/") or norm.startswith("android/keystore/"):
            errors.append(f"[git] Local runtime/secret path tracked: {norm}")
        if "__pycache__/" in norm or low.endswith((".pyc", ".pyo")):
            errors.append(f"[git] Python cache file tracked: {norm}")


def _check_license_cleanliness(errors: list[str]) -> None:
    lic = ROOT / "LICENSE"
    if lic.is_file():
        txt = lic.read_text(encoding="utf-8")
        if "MIT License" not in txt or "LEFTX1" not in txt:
            errors.append("[license] LICENSE must be MIT License attributed to LEFTX1")

    gpl_markers = ("GNU GENERAL PUBLIC LICENSE", "univrsal/input-overlay")
    for sub in ("native", "overlay"):
        base = ROOT / sub
        if not base.is_dir():
            continue
        for p in sorted(base.rglob("*")):
            if not p.is_file() or p.suffix.lower() not in {".cpp", ".hpp", ".h", ".rs", ".mjs", ".js", ".html"}:
                continue
            content = p.read_text(encoding="utf-8", errors="ignore")
            for marker in gpl_markers:
                if marker in content:
                    errors.append(f"[license] Unexpected third-party GPL marker {marker!r} in {p.relative_to(ROOT).as_posix()}")


def _check_manifest_alignment(errors: list[str]) -> None:
    gradle_path = ROOT / "android" / "app" / "build.gradle.kts"
    manifest_path = ROOT / "update" / "version.json"
    if not gradle_path.is_file() or not manifest_path.is_file():
        errors.append("[manifest] Missing android/app/build.gradle.kts or update/version.json")
        return

    gradle_txt = gradle_path.read_text(encoding="utf-8")
    vc_m = re.search(r"versionCode\s*=\s*(\d+)", gradle_txt)
    vn_m = re.search(r'versionName\s*=\s*"([^"]+)"', gradle_txt)
    if not vc_m or not vn_m:
        errors.append("[manifest] Could not parse versionCode / versionName")
        return

    gradle_vc = int(vc_m.group(1))
    gradle_vn = vn_m.group(1)
    manifest = json.loads(manifest_path.read_text(encoding="utf-8"))
    if manifest.get("versionCode") != gradle_vc or manifest.get("versionName") != gradle_vn:
        errors.append(
            f"[manifest] Version drift: Gradle={gradle_vn}({gradle_vc}) vs "
            f"update/version.json={manifest.get('versionName')}({manifest.get('versionCode')})"
        )
    sha = str(manifest.get("sha256", ""))
    if not re.fullmatch(r"[0-9a-f]{64}", sha):
        errors.append(f"[manifest] Invalid sha256 in update/version.json: {sha!r}")


def _check_python_quality(errors: list[str]) -> None:
    for folder in ("scripts", "tests"):
        base = ROOT / folder
        if not base.is_dir():
            continue
        for p in sorted(base.rglob("*.py")):
            if "__pycache__" in p.parts:
                continue
            rel = p.relative_to(ROOT).as_posix()
            src = p.read_text(encoding="utf-8")
            try:
                tree = ast.parse(src, filename=rel)
                compile(tree, rel, "exec")
            except SyntaxError as exc:
                errors.append(f"[python] SyntaxError in {rel}:{exc.lineno}: {exc.msg}")
                continue
            used = {n.id for n in ast.walk(tree) if isinstance(n, ast.Name)}
            for node in ast.walk(tree):
                if isinstance(node, ast.Import):
                    for alias in node.names:
                        sym = alias.asname or alias.name.split(".")[0]
                        if sym not in used:
                            errors.append(f"[python] Unused import {sym!r} in {rel}:{node.lineno}")
                elif isinstance(node, ast.ImportFrom):
                    if node.module == "__future__":
                        continue
                    for alias in node.names:
                        if alias.name == "*":
                            continue
                        sym = alias.asname or alias.name
                        if sym not in used:
                            errors.append(f"[python] Unused import {sym!r} in {rel}:{node.lineno}")


def _check_kotlin_cleanliness(errors: list[str]) -> None:
    kt_root = ROOT / "android" / "app" / "src" / "main" / "java"
    if not kt_root.is_dir():
        return
    for kt in sorted(kt_root.rglob("*.kt")):
        rel = kt.relative_to(ROOT).as_posix()
        txt = kt.read_text(encoding="utf-8")
        lines = txt.splitlines()
        body = "\n".join(line for line in lines if not line.startswith("import ") and not line.startswith("package "))
        for i, line in enumerate(lines, 1):
            m = re.match(r"^import\s+[\w.]+\.(\w+)(?:\s+as\s+(\w+))?$", line.strip())
            if m:
                sym = m.group(2) or m.group(1)
                if sym in DELEGATE_OR_OPERATOR_IMPORTS:
                    continue
                if not re.search(rf"\b{re.escape(sym)}\b", body):
                    errors.append(f"[kotlin] Unused import {sym} in {rel}:{i}")


def _check_design_sync(errors: list[str]) -> None:
    sync_script = ROOT / "scripts" / "sync_design.py"
    if not sync_script.is_file():
        return
    proc = subprocess.run(
        [sys.executable, str(sync_script), "--check"],
        capture_output=True,
        text=True,
        encoding="utf-8",
    )
    if proc.returncode != 0:
        msg = (proc.stderr or proc.stdout).strip().splitlines()
        errors.append(f"[design] Out of sync: {msg[0] if msg else 'sync_design --check failed'}")


def run_all_checks() -> list[str]:
    errors: list[str] = []
    _check_required_files(errors)
    _check_git_hygiene(errors)
    _check_license_cleanliness(errors)
    _check_manifest_alignment(errors)
    _check_design_sync(errors)
    _check_python_quality(errors)
    _check_kotlin_cleanliness(errors)
    return errors


def main() -> int:
    errors = run_all_checks()
    if errors:
        print(f"verify_repo.py FAILED ({len(errors)} issue(s)):", file=sys.stderr)
        for err in errors:
            print(f"  - {err}", file=sys.stderr)
        return 1
    print("verify_repo.py PASSED: structure, git hygiene, MIT license cleanliness, manifest, Python & Kotlin checks green.")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
