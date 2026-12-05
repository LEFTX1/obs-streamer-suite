#pragma once
// AUTO-GENERATED from shared/design-spec.json by scripts/sync_design.py — DO NOT EDIT MANUALLY.

namespace suite::design {

struct HrTierSpec {
  const char* accentHex;
  const char* camC1Hex;
  const char* camC2Hex;
  const char* barC1Hex;
  const char* barC2Hex;
  const char* barBorderHex;
  float glowBonus;
  float camSpeedSec;
  float auraRotSpeed;
  float moteSpeed;
};

inline constexpr HrTierSpec kHrLow  = {"#38bdf8", "#38bdf8", "#818cf8", "#38bdf8", "#38bdf8", "#bae6fd", 8.0f, 4.40f, 12.0f, 1.00f};
inline constexpr HrTierSpec kHrMid  = {"#e879f9", "#e879f9", "#ff4d6d", "#f472b6", "#e879f9", "#fae8ff", 18.0f, 2.80f, 18.0f, 1.80f};
inline constexpr HrTierSpec kHrHigh = {"#ff3b6b", "#ff2e4c", "#ff8a00", "#ff4655", "#f43f5e", "#ffe4e6", 28.0f, 1.60f, 28.0f, 2.80f};

// Obsidian Titanium v5 Material Tokens
inline constexpr const char* kObsidianTopHex = "#141d30";
inline constexpr const char* kObsidianMidHex = "#080d18";
inline constexpr const char* kObsidianBotHex = "#040710";
inline constexpr const char* kShadowHex      = "#02050c";
inline constexpr const char* kSkirtHex       = "#02040c";
inline constexpr const char* kCasingHex      = "#03060e";
inline constexpr float kObsidianTopRgb[4]   = {0.078431f, 0.113725f, 0.188235f, 1.0000f};
inline constexpr float kObsidianMidRgb[4]   = {0.031373f, 0.050980f, 0.094118f, 1.0000f};
inline constexpr float kObsidianBotRgb[4]   = {0.015686f, 0.027451f, 0.062745f, 1.0000f};
inline constexpr float kShadowRgb[4]        = {0.007843f, 0.019608f, 0.047059f, 1.0000f};
inline constexpr float kSkirtRgb[4]         = {0.007843f, 0.015686f, 0.047059f, 1.0000f};
inline constexpr float kCasingRgb[4]        = {0.011765f, 0.023529f, 0.054902f, 1.0000f};
inline constexpr float kSpecIdleAlpha       = 0.18f;
inline constexpr float kSpecActiveAlpha     = 0.54f;
inline constexpr float kBottomReliefAlpha   = 0.46f;
inline constexpr float kPressSinkPx         = 2.20f;
inline constexpr float kSkirtDropPx         = 2.50f;
inline constexpr float kShadowDropPx        = 3.40f;
inline constexpr float kKeyChamferPx        = 4.20f;
inline constexpr float kInnerChamferPx      = 3.20f;

// Input HUD canonical metrics
inline constexpr float kKeyUnit             = 42.0f;
inline constexpr float kKeyHeight           = 36.0f;
inline constexpr float kKeyGap              = 4.0f;
inline constexpr float kModWidth            = 60.0f;
inline constexpr int   kMouseBodyMaxOpacity = 50;
inline constexpr float kMouseOptX           = 56.0f;
inline constexpr float kMouseOptY           = 114.0f;

// Cam canonical halo & slot defaults
struct CamHaloLayer { float addWidth; float alpha; };
inline constexpr CamHaloLayer kCamHaloLayers[4] = {
    {28.0f, 0.07f},
    {15.0f, 0.15f},
    {7.5f, 0.24f},
    {3.2f, 0.36f},
};
inline constexpr float kCamRivetOuterR      = 2.10f;
inline constexpr float kCamRivetInnerR      = 1.15f;
inline constexpr float kCamShadowDx         = 1.8f;
inline constexpr float kCamShadowDy         = 2.6f;
inline constexpr const char* kCamMainC1     = "#ff0033";
inline constexpr const char* kCamMainC2     = "#ff4d6d";
inline constexpr const char* kCamHandC1     = "#38bdf8";
inline constexpr const char* kCamHandC2     = "#e879f9";

// Pulse & Gear v5 VFX constants
inline constexpr float kCloveOrbitTiltDeg   = -18.0f;
inline constexpr float kCloveOrbitRxRatio   = 0.49f;
inline constexpr float kCloveOrbitRyRatio   = 0.17f;
inline constexpr float kEcgAreaTopAlpha     = 0.26f;
inline constexpr float kBpmShadowDx         = 2.4f;
inline constexpr float kBpmShadowDy         = 3.4f;
inline constexpr float kGearBladeShadowDx   = 2.0f;
inline constexpr float kGearBladeShadowDy   = 2.4f;

}  // namespace suite::design
