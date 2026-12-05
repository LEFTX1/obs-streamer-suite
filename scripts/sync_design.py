# -*- coding: utf-8 -*-
"""Generate synchronized Web (JS) and Native (C++17) design tokens from shared/design-spec.json."""

from __future__ import annotations

import argparse
import json
from pathlib import Path
import sys

ROOT = Path(__file__).resolve().parent.parent
SPEC_PATH = ROOT / "shared" / "design-spec.json"
JS_OUT_PATH = ROOT / "overlay" / "shared" / "design-tokens.js"
HPP_OUT_PATH = ROOT / "native" / "shared" / "include" / "suite" / "design_tokens.hpp"


def _hex_to_rgb_tuple(hex_str: str) -> tuple[float, float, float]:
    h = hex_str.strip().lstrip("#")
    r = int(h[0:2], 16) / 255.0
    g = int(h[2:4], 16) / 255.0
    b = int(h[4:6], 16) / 255.0
    return (r, g, b)


def _fmt_rgba_lit(hex_str: str, alpha: float = 1.0) -> str:
    r, g, b = _hex_to_rgb_tuple(hex_str)
    return f"{{{r:.6f}f, {g:.6f}f, {b:.6f}f, {alpha:.4f}f}}"


def build_js(spec: dict) -> str:
    compact = json.dumps(spec, ensure_ascii=False, indent=2)
    return (
        "// AUTO-GENERATED from shared/design-spec.json by scripts/sync_design.py — DO NOT EDIT MANUALLY.\n"
        "(function (root) {\n"
        "  'use strict';\n"
        f"  var SPEC = {compact};\n"
        "  root.SUITE_DESIGN = Object.freeze(SPEC);\n"
        "})(typeof window !== 'undefined' ? window : globalThis);\n"
    )


def build_hpp(spec: dict) -> str:
    hr = spec["hrTiers"]
    mat = spec["materials"]
    inp = spec["input"]
    cam = spec["cam"]
    pulse = spec["pulse"]
    gear = spec["gear"]

    def tier_lit(t: dict) -> str:
        return (
            "{"
            + f'"{t["accent"]}", "{t["camC1"]}", "{t["camC2"]}", '
            + f'"{t["barC1"]}", "{t["barC2"]}", "{t["barBorder"]}", '
            + f'{float(t["glowBonus"]):.1f}f, {float(t["camSpeedSec"]):.2f}f, '
            + f'{float(t["auraRotSpeed"]):.1f}f, {float(t["moteSpeed"]):.2f}f'
            + "}"
        )

    cam_main = cam["defaults"]["main"]
    cam_hand = cam["defaults"]["hand"]
    halos = cam["haloLayers"]

    lines = [
        "#pragma once",
        "// AUTO-GENERATED from shared/design-spec.json by scripts/sync_design.py — DO NOT EDIT MANUALLY.",
        "",
        "namespace suite::design {",
        "",
        "struct HrTierSpec {",
        "  const char* accentHex;",
        "  const char* camC1Hex;",
        "  const char* camC2Hex;",
        "  const char* barC1Hex;",
        "  const char* barC2Hex;",
        "  const char* barBorderHex;",
        "  float glowBonus;",
        "  float camSpeedSec;",
        "  float auraRotSpeed;",
        "  float moteSpeed;",
        "};",
        "",
        f"inline constexpr HrTierSpec kHrLow  = {tier_lit(hr['low'])};",
        f"inline constexpr HrTierSpec kHrMid  = {tier_lit(hr['mid'])};",
        f"inline constexpr HrTierSpec kHrHigh = {tier_lit(hr['high'])};",
        "",
        "// Obsidian Titanium v5 Material Tokens",
        f"inline constexpr const char* kObsidianTopHex = \"{mat['obsidianTop']}\";",
        f"inline constexpr const char* kObsidianMidHex = \"{mat['obsidianMid']}\";",
        f"inline constexpr const char* kObsidianBotHex = \"{mat['obsidianBot']}\";",
        f"inline constexpr const char* kShadowHex      = \"{mat['shadowColor']}\";",
        f"inline constexpr const char* kSkirtHex       = \"{mat['skirtColor']}\";",
        f"inline constexpr const char* kCasingHex      = \"{mat['casingColor']}\";",
        f"inline constexpr float kObsidianTopRgb[4]   = {_fmt_rgba_lit(mat['obsidianTop'])};",
        f"inline constexpr float kObsidianMidRgb[4]   = {_fmt_rgba_lit(mat['obsidianMid'])};",
        f"inline constexpr float kObsidianBotRgb[4]   = {_fmt_rgba_lit(mat['obsidianBot'])};",
        f"inline constexpr float kShadowRgb[4]        = {_fmt_rgba_lit(mat['shadowColor'])};",
        f"inline constexpr float kSkirtRgb[4]         = {_fmt_rgba_lit(mat['skirtColor'])};",
        f"inline constexpr float kCasingRgb[4]        = {_fmt_rgba_lit(mat['casingColor'])};",
        f"inline constexpr float kSpecIdleAlpha       = {float(mat['specHighlightAlphaIdle']):.2f}f;",
        f"inline constexpr float kSpecActiveAlpha     = {float(mat['specHighlightAlphaActive']):.2f}f;",
        f"inline constexpr float kBottomReliefAlpha   = {float(mat['bottomReliefAlpha']):.2f}f;",
        f"inline constexpr float kPressSinkPx         = {float(mat['pressSinkPx']):.2f}f;",
        f"inline constexpr float kSkirtDropPx         = {float(mat['skirtDropPx']):.2f}f;",
        f"inline constexpr float kShadowDropPx        = {float(mat['shadowDropPx']):.2f}f;",
        f"inline constexpr float kKeyChamferPx        = {float(mat['keyChamferPx']):.2f}f;",
        f"inline constexpr float kInnerChamferPx      = {float(mat['innerChamferPx']):.2f}f;",
        "",
        "// Input HUD canonical metrics",
        f"inline constexpr float kKeyUnit             = {float(inp['keyUnit']):.1f}f;",
        f"inline constexpr float kKeyHeight           = {float(inp['keyHeight']):.1f}f;",
        f"inline constexpr float kKeyGap              = {float(inp['keyGap']):.1f}f;",
        f"inline constexpr float kModWidth            = {float(inp['modWidth']):.1f}f;",
        f"inline constexpr int   kMouseBodyMaxOpacity = {int(inp['mouseBodyMaxOpacity'])};",
        f"inline constexpr float kMouseOptX           = {float(inp['mousePaths']['opticalCenter'][0]):.1f}f;",
        f"inline constexpr float kMouseOptY           = {float(inp['mousePaths']['opticalCenter'][1]):.1f}f;",
        "",
        "// Cam canonical halo & slot defaults",
        "struct CamHaloLayer { float addWidth; float alpha; };",
        "inline constexpr CamHaloLayer kCamHaloLayers[4] = {",
        f"    {{{float(halos[0][0]):.1f}f, {float(halos[0][1]):.2f}f}},",
        f"    {{{float(halos[1][0]):.1f}f, {float(halos[1][1]):.2f}f}},",
        f"    {{{float(halos[2][0]):.1f}f, {float(halos[2][1]):.2f}f}},",
        f"    {{{float(halos[3][0]):.1f}f, {float(halos[3][1]):.2f}f}},",
        "};",
        f"inline constexpr float kCamRivetOuterR      = {float(cam['rivetRadii'][0]):.2f}f;",
        f"inline constexpr float kCamRivetInnerR      = {float(cam['rivetRadii'][1]):.2f}f;",
        f"inline constexpr float kCamShadowDx         = {float(cam['shadowOffset'][0]):.1f}f;",
        f"inline constexpr float kCamShadowDy         = {float(cam['shadowOffset'][1]):.1f}f;",
        f"inline constexpr const char* kCamMainC1     = \"{cam_main['c1']}\";",
        f"inline constexpr const char* kCamMainC2     = \"{cam_main['c2']}\";",
        f"inline constexpr const char* kCamHandC1     = \"{cam_hand['c1']}\";",
        f"inline constexpr const char* kCamHandC2     = \"{cam_hand['c2']}\";",
        "",
        "// Pulse & Gear v5 VFX constants",
        f"inline constexpr float kCloveOrbitTiltDeg   = {float(pulse['cloveOrbitTiltDeg']):.1f}f;",
        f"inline constexpr float kCloveOrbitRxRatio   = {float(pulse['cloveOrbitRxRatio']):.2f}f;",
        f"inline constexpr float kCloveOrbitRyRatio   = {float(pulse['cloveOrbitRyRatio']):.2f}f;",
        f"inline constexpr float kEcgAreaTopAlpha     = {float(pulse['ecgAreaTopAlpha']):.2f}f;",
        f"inline constexpr float kBpmShadowDx         = {float(pulse['bpmShadowOffset'][0]):.1f}f;",
        f"inline constexpr float kBpmShadowDy         = {float(pulse['bpmShadowOffset'][1]):.1f}f;",
        f"inline constexpr float kGearBladeShadowDx   = {float(gear['bladeShadowOffset'][0]):.1f}f;",
        f"inline constexpr float kGearBladeShadowDy   = {float(gear['bladeShadowOffset'][1]):.1f}f;",
        "",
        "}  // namespace suite::design",
        "",
    ]
    return "\n".join(lines)


def check_or_write(check_only: bool) -> int:
    spec = json.loads(SPEC_PATH.read_text(encoding="utf-8"))
    js_src = build_js(spec)
    hpp_src = build_hpp(spec)

    if check_only:
        diffs = []
        for path, expected in ((JS_OUT_PATH, js_src), (HPP_OUT_PATH, hpp_src)):
            if not path.is_file():
                diffs.append(f"Missing generated file: {path.relative_to(ROOT).as_posix()}")
            elif path.read_text(encoding="utf-8") != expected:
                diffs.append(f"Out-of-sync generated file: {path.relative_to(ROOT).as_posix()}")
        if diffs:
            for d in diffs:
                print(d, file=sys.stderr)
            print("Run: python scripts/sync_design.py", file=sys.stderr)
            return 1
        print("sync_design.py OK: JS & C++ design tokens match shared/design-spec.json.")
        return 0

    for path, content in ((JS_OUT_PATH, js_src), (HPP_OUT_PATH, hpp_src)):
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_text(content, encoding="utf-8")
        print(f"Generated {path.relative_to(ROOT).as_posix()} ({len(content)} bytes)")
    return 0


def main() -> int:
    parser = argparse.ArgumentParser(description="Sync shared/design-spec.json to JS and C++ tokens.")
    parser.add_argument("--check", action="store_true", help="Verify generated files are up to date without writing.")
    args = parser.parse_args()
    return check_or_write(args.check)


if __name__ == "__main__":
    raise SystemExit(main())
