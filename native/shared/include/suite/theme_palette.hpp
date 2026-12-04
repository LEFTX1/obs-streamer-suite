#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <string>
#include <string_view>

namespace suite {

struct Rgba {
  float r = 1.0f;
  float g = 1.0f;
  float b = 1.0f;
  float a = 1.0f;

  Rgba WithAlpha(float alpha) const {
    return Rgba{r, g, b, std::clamp(alpha, 0.0f, 1.0f)};
  }
};

inline int HexNibble(char c) {
  if (c >= '0' && c <= '9') return c - '0';
  if (c >= 'a' && c <= 'f') return 10 + (c - 'a');
  if (c >= 'A' && c <= 'F') return 10 + (c - 'A');
  return -1;
}

inline bool IsValidHex6(std::string_view hex) {
  if (hex.size() != 7 || hex[0] != '#') return false;
  for (size_t i = 1; i < 7; ++i) {
    if (HexNibble(hex[i]) < 0) return false;
  }
  return true;
}

inline Rgba ParseHexColor(std::string_view hex, Rgba fallback = {0.22f, 0.74f, 0.97f, 1.0f}) {
  if (!IsValidHex6(hex)) return fallback;
  auto byteAt = [&](size_t off) -> float {
    int hi = HexNibble(hex[off]);
    int lo = HexNibble(hex[off + 1]);
    return static_cast<float>((hi << 4) | lo) / 255.0f;
  };
  return Rgba{byteAt(1), byteAt(3), byteAt(5), 1.0f};
}

inline Rgba MixColor(Rgba a, Rgba b, float t) {
  float w = std::clamp(t, 0.0f, 1.0f);
  return Rgba{
      a.r * (1.0f - w) + b.r * w,
      a.g * (1.0f - w) + b.g * w,
      a.b * (1.0f - w) + b.b * w,
      a.a * (1.0f - w) + b.a * w,
  };
}

inline Rgba PickContrastText(Rgba bg) {
  float lum = 0.299f * bg.r + 0.587f * bg.g + 0.114f * bg.b;
  if (lum > 0.56f) {
    return ParseHexColor("#061220");
  }
  return Rgba{1.0f, 1.0f, 1.0f, 1.0f};
}

enum class HrTier { Low, Mid, High };

struct HrVisuals {
  bool active = false;
  HrTier tier = HrTier::Low;
  Rgba accent = ParseHexColor("#38bdf8");
  Rgba camC1 = ParseHexColor("#38bdf8");
  Rgba camC2 = ParseHexColor("#818cf8");
  float glowBonus = 8.0f;
  float beatSec = 1.0f;
  float camSpeedSec = 4.4f;
};

inline HrVisuals ResolveHrTier(
    int bpm,
    int midBpm,
    int highBpm,
    bool stale,
    bool zoneColor,
    std::string_view customColorHex = "#ff3b6b",
    std::string_view fallbackCamC2Hex = "#ff4d6d") {
  HrVisuals res;
  if (stale || bpm <= 0) {
    res.active = false;
    return res;
  }
  res.active = true;
  int clampedBpm = std::clamp(bpm, 40, 200);
  res.beatSec = 60.0f / static_cast<float>(clampedBpm);

  if (bpm >= highBpm) {
    res.tier = HrTier::High;
  } else if (bpm >= midBpm) {
    res.tier = HrTier::Mid;
  } else {
    res.tier = HrTier::Low;
  }

  if (!zoneColor && IsValidHex6(customColorHex)) {
    res.accent = ParseHexColor(customColorHex);
    res.camC1 = res.accent;
    res.camC2 = IsValidHex6(fallbackCamC2Hex) ? ParseHexColor(fallbackCamC2Hex) : res.accent;
    res.glowBonus = res.tier == HrTier::High ? 28.0f : (res.tier == HrTier::Mid ? 16.0f : 8.0f);
    res.camSpeedSec = res.tier == HrTier::High ? 1.6f : (res.tier == HrTier::Mid ? 2.8f : 4.4f);
    return res;
  }

  switch (res.tier) {
    case HrTier::High:
      res.accent = ParseHexColor("#ff3b6b");
      res.camC1 = ParseHexColor("#ff2e4c");
      res.camC2 = ParseHexColor("#ff8a00");
      res.glowBonus = 28.0f;
      res.camSpeedSec = 1.6f;
      break;
    case HrTier::Mid:
      res.accent = ParseHexColor("#e879f9");
      res.camC1 = ParseHexColor("#e879f9");
      res.camC2 = ParseHexColor("#ff4d6d");
      res.glowBonus = 18.0f;
      res.camSpeedSec = 2.8f;
      break;
    case HrTier::Low:
    default:
      res.accent = ParseHexColor("#38bdf8");
      res.camC1 = ParseHexColor("#38bdf8");
      res.camC2 = ParseHexColor("#818cf8");
      res.glowBonus = 8.0f;
      res.camSpeedSec = 4.4f;
      break;
  }
  return res;
}

inline float ComputeBeatPulse(double nowSec, float beatSec) {
  if (beatSec <= 0.05f) return 0.0f;
  double phase = std::fmod(std::max(0.0, nowSec) / static_cast<double>(beatSec), 1.0);
  double lub = std::exp(-std::pow(phase - 0.24, 2.0) / 0.0025);
  double dub = 0.52 * std::exp(-std::pow(phase - 0.42, 2.0) / 0.0038);
  return static_cast<float>(std::clamp(lub + dub, 0.0, 1.25));
}

}  // namespace suite
