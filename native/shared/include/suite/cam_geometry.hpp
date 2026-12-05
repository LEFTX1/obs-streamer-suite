#pragma once

#include <algorithm>
#include <cmath>
#include <string>
#include <string_view>
#include <vector>

#include "suite/design_tokens.hpp"
#include "suite/json_lite.hpp"
#include "suite/theme_palette.hpp"

namespace suite {

struct Pt2 {
  float x = 0.0f;
  float y = 0.0f;
};

struct CamRect {
  float x = 0.0f;
  float y = 0.0f;
  float w = 0.0f;
  float h = 0.0f;
};

struct CamLineSeg {
  float x1 = 0.0f;
  float y1 = 0.0f;
  float x2 = 0.0f;
  float y2 = 0.0f;
};

struct CamSlotConfig {
  std::string slot = "main";
  std::string preset = "yt-red";
  int w = 640;
  int h = 360;
  std::string corner = "chamfer";
  float thick = 6.0f;
  int cornerSize = 18;
  int glow = 70;
  std::string c1 = design::kCamMainC1;
  std::string c2 = design::kCamMainC2;
  bool showLive = true;
  bool showBar = true;
  bool showBrackets = true;
  bool bpmSync = false;
  std::string tag = "GAMING LIVE";
  std::string badgePos = "tl";  // tl, tr, bl, br
  bool inputPulse = false;
};

inline CamSlotConfig DefaultCamConfig(std::string_view slot = "main") {
  CamSlotConfig c;
  if (slot == "hand") {
    c.slot = "hand";
    c.preset = "val-clove";
    c.w = 380;
    c.h = 285;
    c.corner = "chamfer";
    c.thick = 4.5f;
    c.cornerSize = 14;
    c.glow = 60;
    c.c1 = design::kCamHandC1;
    c.c2 = design::kCamHandC2;
    c.showLive = true;
    c.showBar = false;
    c.showBrackets = true;
    c.bpmSync = false;
    c.tag = "HANDCAM";
    c.badgePos = "tl";
    c.inputPulse = true;
  }
  return c;
}

inline std::vector<Pt2> BuildChamferPolygon(float x, float y, float w, float h, float cs) {
  float cut = std::min({cs, w * 0.22f, h * 0.22f});
  if (cut <= 1.0f) {
    return {{x, y}, {x + w, y}, {x + w, y + h}, {x, y + h}};
  }
  float c1 = cut;
  float c2 = std::round(cut * 0.62f);
  return {
      {x + c1, y},
      {x + w - c2, y},
      {x + w, y + c2},
      {x + w, y + h - c1},
      {x + w - c1, y + h},
      {x + c2, y + h},
      {x, y + h - c2},
      {x, y + c1},
  };
}

struct CamLayoutGeometry {
  float W = 640.0f;
  float H = 360.0f;
  float pad = 16.0f;
  float fw = 608.0f;
  float fh = 328.0f;
  float T = 6.0f;
  float bracketThick = 4.0f;
  float cs = 18.0f;
  float sheenHalf = 64.0f;
  float sheenW = 2.0f;
  bool showLive = true;
  bool showBar = true;
  bool showBrackets = true;
  bool hrActive = false;
  float beatSec = 1.0f;
  float camSpeedSec = 4.4f;
  float hrGlowBonus = 0.0f;
  CamRect livePill;
  Pt2 liveDotCenter;
  CamRect barTrack;
  CamRect barFill;
  Pt2 barKnobCenter;
  float barKnobR = 5.0f;
  CamRect tagPlate;
  std::string displayTag;
  Rgba effC1;
  Rgba effC2;
  Rgba baseC1;
  Rgba baseC2;
  float effGlow = 0.7f;
  float hrBeat = 0.0f;
  float pulseBoost = 0.0f;
  std::vector<Pt2> outerPoly;
  std::vector<Pt2> innerPoly;
  std::vector<std::vector<Pt2>> cornerBrackets;  // 4 L-shaped polylines
  std::vector<std::vector<Pt2>> accentCorners;
};

class CamModel {
 public:
  explicit CamModel(std::string_view slot = "main") : cfg_(DefaultCamConfig(slot)) {}

  void ApplyConfigJson(const JsonValue& raw) {
    const JsonValue* src = &raw;
    if (raw.GetString("type") == "cam_config") {
      std::string msgSlot = raw.GetString("slot", "main");
      if (msgSlot != cfg_.slot) return;
      if (const JsonValue* c = raw.Find("config")) src = c;
    }
    if (!src->IsObject()) return;

    auto preset = src->GetString("preset", cfg_.preset);
    if (preset == "yt-red" || preset == "yt-gold" || preset == "val-clove" || preset == "minimal") {
      cfg_.preset = preset;
    }
    cfg_.w = std::clamp(src->GetInt("w", cfg_.w), 120, 1920);
    cfg_.h = std::clamp(src->GetInt("h", cfg_.h), 90, 1080);
    auto corner = src->GetString("corner", cfg_.corner);
    if (corner == "chamfer" || corner == "round" || corner == "sharp") cfg_.corner = corner;
    double th = std::clamp(src->GetDouble("thick", cfg_.thick), 2.0, 36.0);
    cfg_.thick = static_cast<float>(std::round(th * 2.0) / 2.0);
    cfg_.cornerSize = std::clamp(src->GetInt("cornerSize", cfg_.cornerSize), 4, 60);
    cfg_.glow = std::clamp(src->GetInt("glow", cfg_.glow), 0, 100);
    auto c1 = src->GetString("c1", cfg_.c1);
    if (IsValidHex6(c1)) cfg_.c1 = c1;
    auto c2 = src->GetString("c2", cfg_.c2);
    if (IsValidHex6(c2)) cfg_.c2 = c2;
    cfg_.showLive = src->GetBool("showLive", cfg_.showLive);
    cfg_.showBar = src->GetBool("showBar", cfg_.showBar);
    cfg_.showBrackets = src->GetBool("showBrackets", cfg_.showBrackets);
    cfg_.bpmSync = src->GetBool("bpmSync", cfg_.bpmSync);
    if (src->Has("tag")) {
      std::string t = src->GetString("tag", cfg_.tag);
      if (t.size() > 24) t.resize(24);
      cfg_.tag = std::move(t);
    }
    auto bp = src->GetString("badgePos", cfg_.badgePos);
    if (bp == "tl" || bp == "tr" || bp == "bl" || bp == "br") cfg_.badgePos = bp;
    cfg_.inputPulse = src->GetBool("inputPulse", cfg_.inputPulse);
  }

  void TriggerInputPulse(double nowSec, float intensity = 1.0f) {
    if (!cfg_.inputPulse) return;
    pulsePeakSec_ = nowSec;
    pulsePeakLevel_ = std::max(pulseStrength(nowSec), std::clamp(intensity, 0.2f, 1.0f));
  }

  float pulseStrength(double nowSec) const {
    if (!cfg_.inputPulse || pulsePeakSec_ <= 0.0) return 0.0f;
    double dt = nowSec - pulsePeakSec_;
    if (dt < 0.0 || dt >= 0.42) return 0.0f;
    float t = static_cast<float>(dt / 0.42);
    return pulsePeakLevel_ * (1.0f - t) * (1.0f - t);
  }

  bool Tick(double nowSec) const {
    if (cfg_.glow > 0) return true;
    if (cfg_.showLive) return true;
    if (cfg_.bpmSync) return true;
    return pulseStrength(nowSec) > 0.01f;
  }

  CamLayoutGeometry ComputeGeometry(
      double nowSec,
      int liveBpm,
      int midBpm,
      int highBpm,
      bool liveStale,
      bool zoneColor,
      std::string_view customColor,
      bool buildPolys = true) const {
    CamLayoutGeometry g;
    g.W = static_cast<float>(std::clamp(cfg_.w, 120, 1920));
    g.H = static_cast<float>(std::clamp(cfg_.h, 80, 1080));
    g.T = std::clamp(cfg_.thick, 2.0f, 36.0f);
    g.bracketThick = std::clamp(std::max(2.8f, g.T * 0.52f), 2.8f, 12.0f);
    float bOff = std::ceil(g.bracketThick * 0.5f);
    float minDim = std::min(g.W, g.H);
    float minPad = cfg_.showBrackets
                       ? (bOff + g.bracketThick * 0.5f + g.T * 0.5f + 3.0f)
                       : (g.T * 0.5f + 3.0f);
    g.pad = std::round(std::clamp(minPad, 6.0f, minDim * 0.24f));
    g.fw = std::max(40.0f, g.W - g.pad * 2.0f);
    g.fh = std::max(40.0f, g.H - g.pad * 2.0f);
    g.cs = std::round(std::clamp(static_cast<float>(cfg_.cornerSize), 4.0f, std::min(g.fw, g.fh) * 0.24f));

    g.effC1 = ParseHexColor(cfg_.c1);
    g.effC2 = ParseHexColor(cfg_.c2);
    std::string bpmTag;
    float hrBeat = 0.0f;
    if (cfg_.bpmSync && !liveStale && liveBpm > 0) {
      HrVisuals hr = ResolveHrTier(liveBpm, midBpm, highBpm, liveStale, zoneColor, customColor, cfg_.c2);
      g.effC1 = hr.camC1;
      g.effC2 = hr.camC2;
      g.hrActive = true;
      g.beatSec = hr.beatSec;
      g.camSpeedSec = hr.camSpeedSec;
      g.hrGlowBonus = hr.glowBonus;
      hrBeat = ComputeBeatPulse(nowSec, hr.beatSec);
      bpmTag = std::to_string(liveBpm) + " BPM";
    }

    float pBoost = pulseStrength(nowSec);
    g.hrBeat = hrBeat;
    g.pulseBoost = pBoost;
    float baseGlow = static_cast<float>(cfg_.glow) / 100.0f;
    float hrGlowAdd = g.hrActive ? (hrBeat * (g.hrGlowBonus / 100.0f) * 0.85f) : 0.0f;
    g.effGlow = std::clamp(baseGlow + pBoost * 0.35f + hrGlowAdd, 0.0f, 1.0f);
    g.baseC1 = g.effC1;
    g.baseC2 = g.effC2;
    if (pBoost > 0.01f || hrBeat > 0.05f) {
      g.effC1 = MixColor(g.effC1, Rgba{1.0f, 1.0f, 1.0f, 1.0f}, std::clamp(pBoost * 0.28f + hrBeat * 0.14f, 0.0f, 0.36f));
    }

    if (buildPolys) {
      g.outerPoly = BuildChamferPolygon(
          g.pad, g.pad, g.fw, g.fh, cfg_.corner == "sharp" ? 0.0f : g.cs);
      float innerInset = g.T * 0.52f + 2.5f;
      g.innerPoly = BuildChamferPolygon(
          g.pad + innerInset,
          g.pad + innerInset,
          std::max(20.0f, g.fw - innerInset * 2.0f),
          std::max(20.0f, g.fh - innerInset * 2.0f),
          cfg_.corner == "sharp" ? 0.0f : std::max(2.0f, g.cs - 3.0f));
    }

    g.sheenW = std::clamp(std::max(1.8f, g.T * 0.34f), 1.8f, 6.0f);
    g.sheenHalf = std::min(g.fw * 0.24f, std::max(48.0f, g.fw * 0.16f));

    g.showBrackets = cfg_.showBrackets;
    if (cfg_.showBrackets && buildPolys) {
      float arm = std::round(std::clamp(std::min(g.fw, g.fh) * 0.14f, 18.0f, 44.0f));
      float bw = g.W - bOff * 2.0f;
      float bh = g.H - bOff * 2.0f;
      float acOff = bOff + std::max(3.5f, g.bracketThick * 0.5f + 1.5f);
      g.cornerBrackets = {
          {{bOff, bOff + arm}, {bOff, bOff}, {bOff + arm, bOff}},
          {{bOff + bw - arm, bOff}, {bOff + bw, bOff}, {bOff + bw, bOff + arm}},
          {{bOff + bw, bOff + bh - arm}, {bOff + bw, bOff + bh}, {bOff + bw - arm, bOff + bh}},
          {{bOff + arm, bOff + bh}, {bOff, bOff + bh}, {bOff, bOff + bh - arm}},
      };
      g.accentCorners = {
          {{acOff, bOff + arm * 0.55f}, {acOff, acOff}, {bOff + arm * 0.55f, acOff}},
          {{bOff + bw - arm * 0.55f, bOff + bh - (acOff - bOff)}, {bOff + bw - (acOff - bOff), bOff + bh - (acOff - bOff)}, {bOff + bw - (acOff - bOff), bOff + bh - arm * 0.55f}},
      };
    }

    g.showLive = cfg_.showLive;
    float edgeMargin = std::max(12.0f, g.cs * 0.72f);
    if (cfg_.showLive) {
      float pw = 68.0f;
      float ph = std::round(std::clamp(22.0f + std::max(0.0f, g.T - 10.0f) * 0.24f, 22.0f, 28.0f));
      float lx = (cfg_.badgePos == "tr" || cfg_.badgePos == "br")
                     ? (g.pad + g.fw - pw - edgeMargin)
                     : (g.pad + edgeMargin);
      float ly = (cfg_.badgePos == "bl" || cfg_.badgePos == "br")
                     ? std::min(g.H - ph - 1.0f, g.pad + g.fh - std::round(ph * 0.5f))
                     : std::max(1.0f, g.pad - std::round(ph * 0.5f));
      g.livePill = {lx, ly, pw, ph};
      g.liveDotCenter = {lx + 13.0f, ly + ph * 0.5f};
    }

    std::string trimmedTag = cfg_.tag;
    while (!trimmedTag.empty() && trimmedTag.front() == ' ') trimmedTag.erase(trimmedTag.begin());
    while (!trimmedTag.empty() && trimmedTag.back() == ' ') trimmedTag.pop_back();
    g.displayTag = !bpmTag.empty() ? (!trimmedTag.empty() ? (trimmedTag + " · " + bpmTag) : bpmTag) : trimmedTag;

    if (!g.displayTag.empty()) {
      float tw = std::max(76.0f, std::min(g.fw * 0.56f, static_cast<float>(g.displayTag.size()) * 6.8f + 28.0f));
      float th = std::round(std::clamp(23.0f + std::max(0.0f, g.T - 10.0f) * 0.22f, 23.0f, 29.0f));
      bool liveAtBottomRight = cfg_.showLive && cfg_.badgePos == "br";
      bool liveAtBottomLeft = cfg_.showLive && cfg_.badgePos == "bl";
      float tx = liveAtBottomRight
                     ? (g.pad + std::max(12.0f, g.cs * 0.65f))
                     : (g.pad + g.fw - tw - std::max(12.0f, g.cs * 0.65f));
      float ty = std::min(g.H - th - 1.0f, g.pad + g.fh - std::round(th * 0.5f));
      if (liveAtBottomRight && liveAtBottomLeft) tx += 76.0f;
      g.tagPlate = {tx, ty, tw, th};
    }

    g.showBar = cfg_.showBar && g.fw > 160.0f;
    if (g.showBar) {
      float bx0 = g.pad + std::max(24.0f, g.cs + 14.0f);
      float bx1 = g.pad + g.fw - std::max(24.0f, g.cs + 14.0f);
      if (!g.displayTag.empty() && g.tagPlate.x > bx0 + 48.0f) {
        bx1 = std::min(bx1, g.tagPlate.x - 14.0f);
      }
      if (bx1 > bx0 + 48.0f) {
        float by = g.pad + g.fh;
        float barH = std::clamp(std::max(3.6f, g.T * 0.34f), 3.6f, 10.0f);
        g.barKnobR = std::clamp(std::max(4.6f, g.T * 0.38f), 4.6f, 11.0f);
        float span = bx1 - bx0;
        float activeLen = std::round(span * 0.72f);
        g.barTrack = {bx0, by - barH * 0.5f, span, barH};
        g.barFill = {bx0, by - barH * 0.5f, activeLen, barH};
        g.barKnobCenter = {bx0 + activeLen, by};
      } else {
        g.showBar = false;
      }
    }
    return g;
  }

  void SetSize(int w, int h) {
    cfg_.w = std::clamp(w, 120, 1920);
    cfg_.h = std::clamp(h, 90, 1080);
  }

  const CamSlotConfig& Config() const { return cfg_; }

 private:
  CamSlotConfig cfg_;
  double pulsePeakSec_ = 0.0;
  float pulsePeakLevel_ = 0.0f;
};

}  // namespace suite
