#pragma once

#include <algorithm>
#include <cmath>
#include <string>
#include <vector>

#include "d2d_kit.hpp"
#include "module_interface.hpp"
#include "suite/cam_geometry.hpp"

namespace suite::native {

class CamFrameModule : public IOverlayModule {
 public:
  explicit CamFrameModule(std::string slot = "main")
      : slot_(slot.empty() ? "main" : std::move(slot)), model_(slot_) {}

  const char* Name() const override { return slot_ == "hand" ? "cam-hand" : "cam"; }

  void OnMessage(const JsonValue& msg, double nowSec) override {
    std::string t = msg.GetString("type");
    if (t == "cam_config") {
      model_.ApplyConfigJson(msg);
    } else if (t == "input_event") {
      std::string kind = msg.GetString("kind");
      bool isDown = msg.Has("down") ? msg.GetBool("down", false) : (msg.GetString("state") == "down");
      if ((kind == "mouse" || kind == "mouse_btn") && isDown) {
        model_.TriggerInputPulse(nowSec, 1.0f);
      } else if (kind == "mouse_move") {
        double spd = std::hypot(msg.GetDouble("dx", 0.0), msg.GetDouble("dy", 0.0));
        if (spd > 18.0) model_.TriggerInputPulse(nowSec, 0.72f);
      }
    } else if (t == "input_move") {
      double spd = std::hypot(msg.GetDouble("dx", 0.0), msg.GetDouble("dy", 0.0));
      if (spd > 18.0) model_.TriggerInputPulse(nowSec, 0.72f);
    }
  }

  void EnableDemo(double nowSec) override {
    if (slot_ == "hand") model_.TriggerInputPulse(nowSec, 0.9f);
  }

  bool Tick(double nowSec) override { return model_.Tick(nowSec); }

  D2D1_SIZE_F MeasurePreferredSize() const override {
    return D2D1::SizeF(static_cast<float>(model_.Config().w), static_cast<float>(model_.Config().h));
  }

  void PrepareFrame(const RenderContext& ctx) override {
    if (!ctx.d2d || !ctx.d2dFactory) return;
    const auto& cfg = model_.Config();
    int curLiveBpm = (!ctx.pulse.stale && ctx.pulse.bpm > 0 && cfg.bpmSync) ? ctx.pulse.bpm : -1;
    bool needGeo = (!outerGeo_ ||
                    cachedGeoW_ != cfg.w ||
                    cachedGeoH_ != cfg.h ||
                    cachedGeoThick_ != cfg.thick ||
                    cachedGeoCs_ != cfg.cornerSize ||
                    cachedGeoCorner_ != cfg.corner ||
                    cachedGeoShowBrackets_ != cfg.showBrackets ||
                    cachedGeoShowLive_ != cfg.showLive ||
                    cachedGeoShowBar_ != cfg.showBar ||
                    cachedGeoBadgePos_ != cfg.badgePos ||
                    cachedGeoRawTag_ != cfg.tag ||
                    cachedGeoBpmSync_ != cfg.bpmSync ||
                    cachedGeoLiveBpm_ != curLiveBpm);

    CamLayoutGeometry g = model_.ComputeGeometry(
        ctx.nowSec, ctx.pulse.bpm, ctx.pulse.midBpm, ctx.pulse.highBpm,
        ctx.pulse.stale, ctx.pulse.zoneColor, ctx.pulse.customColor, needGeo);

    EnsureResources(ctx.d2d, ctx.d2dFactory, ctx.dwrite);
    if (needGeo) {
      EnsureGeometryCache(ctx.d2dFactory, ctx.dwrite, g, cfg, curLiveBpm);
    }
    ID2D1SolidColorBrush* brush = solidBrush_.Get();
    if (!brush || !outerGeo_) return;

    uint64_t spriteColKey =
        (static_cast<uint64_t>(PackRgb(g.baseC1)) << 32) | static_cast<uint64_t>(PackRgb(g.baseC2));
    if (!needGeo && camHaloSprite_ && camChromeSprite_ && cachedSpriteColorKey_ == spriteColKey) {
      return;
    }

    UINT32 haloW = static_cast<UINT32>((std::max)(1.0f, std::ceil(g.W + 2.0f * kHaloPad)));
    UINT32 haloH = static_cast<UINT32>((std::max)(1.0f, std::ceil(g.H + 2.0f * kHaloPad)));
    UINT32 chromeW = static_cast<UINT32>((std::max)(1.0f, std::ceil(g.W)));
    UINT32 chromeH = static_cast<UINT32>((std::max)(1.0f, std::ceil(g.H)));
    d2dkit::EnsureTargetBitmap(ctx.d2d, haloW, haloH, cachedHaloPxW_, cachedHaloPxH_, camHaloSprite_);
    camHaloW_ = static_cast<float>(cachedHaloPxW_);
    camHaloH_ = static_cast<float>(cachedHaloPxH_);

    d2dkit::EnsureTargetBitmap(ctx.d2d, chromeW, chromeH, cachedChromePxW_, cachedChromePxH_, camChromeSprite_);
    camChromeW_ = static_cast<float>(cachedChromePxW_);
    camChromeH_ = static_cast<float>(cachedChromePxH_);

    // 1. Pre-bake 4-layer volumetric additive outer halo + accent corner bloom sprite
    if (camHaloSprite_) {
      ctx.d2d->SetTarget(camHaloSprite_.Get());
      ctx.d2d->BeginDraw();
      ctx.d2d->Clear(D2D1::ColorF(0.0f, 0.0f, 0.0f, 0.0f));
      ctx.d2d->SetTransform(D2D1::Matrix3x2F::Translation(kHaloPad, kHaloPad));
      ctx.d2d->SetPrimitiveBlend(D2D1_PRIMITIVE_BLEND_ADD);
      ID2D1StrokeStyle* haloStroke = bevelStroke_ ? bevelStroke_.Get() : roundStroke_.Get();
      Rgba hotHalo = MixColor(g.baseC1, Rgba{1.0f, 1.0f, 1.0f, 1.0f}, 0.45f);
      D2D1_ROUNDED_RECT rrOuter = D2D1::RoundedRect(D2D1::RectF(g.pad, g.pad, g.pad + g.fw, g.pad + g.fh), g.cs, g.cs);
      for (size_t hi = 0; hi < 4; ++hi) {
        const auto& hl = design::kCamHaloLayers[hi];
        const Rgba& hCol = (hi == 0) ? g.baseC2 : (hi == 3 ? hotHalo : g.baseC1);
        brush->SetColor(ToD2D(hCol, hl.alpha));
        if (cfg.corner == "round") {
          ctx.d2d->DrawRoundedRectangle(rrOuter, brush, g.T + hl.addWidth);
        } else {
          ctx.d2d->DrawGeometry(outerGeo_.Get(), brush, g.T + hl.addWidth, haloStroke);
        }
      }
      if (g.showBrackets) {
        for (size_t i = 0; i < accentGeos_.size(); ++i) {
          if (accentGeos_[i]) {
            const Rgba& aCol = (i == 0 ? g.baseC1 : g.baseC2);
            brush->SetColor(ToD2D(aCol, 0.42f));
            ctx.d2d->DrawGeometry(accentGeos_[i].Get(), brush, 6.8f, bracketStroke_.Get());
          }
        }
      }
      ctx.d2d->SetPrimitiveBlend(D2D1_PRIMITIVE_BLEND_SOURCE_OVER);
      ctx.d2d->EndDraw();
    }

    // 2. Pre-bake static cam chrome sprite (inner rim, brackets, LIVE pill & text, bar track & knob, HANDCAM plate)
    if (camChromeSprite_) {
      ctx.d2d->SetTarget(camChromeSprite_.Get());
      ctx.d2d->BeginDraw();
      ctx.d2d->Clear(D2D1::ColorF(0.0f, 0.0f, 0.0f, 0.0f));
      ctx.d2d->SetTransform(D2D1::Matrix3x2F::Identity());
      ctx.d2d->SetPrimitiveBlend(D2D1_PRIMITIVE_BLEND_SOURCE_OVER);

      if (innerGeo_ && cfg.corner != "round") {
        brush->SetColor(D2D1::ColorF(2.0f / 255.0f, 4.0f / 255.0f, 10.0f / 255.0f, 0.50f));
        D2D1_MATRIX_3X2_F innerSaved{};
        ctx.d2d->GetTransform(&innerSaved);
        ctx.d2d->SetTransform(D2D1::Matrix3x2F::Translation(0.8f, 0.8f) * innerSaved);
        ctx.d2d->DrawGeometry(innerGeo_.Get(), brush, 1.2f);
        ctx.d2d->SetTransform(innerSaved);
        brush->SetColor(D2D1::ColorF(1, 1, 1, 0.38f));
        ctx.d2d->DrawGeometry(innerGeo_.Get(), brush, 1.0f);
      }
      if (g.showBrackets) {
        brush->SetColor(D2D1::ColorF(0.97f, 0.98f, 0.99f, 0.94f));
        for (const auto& bGeo : bracketGeos_) {
          if (bGeo) ctx.d2d->DrawGeometry(bGeo.Get(), brush, g.bracketThick, bracketStroke_.Get());
        }
        for (size_t i = 0; i < accentGeos_.size(); ++i) {
          if (accentGeos_[i]) {
            const Rgba& aCol = (i == 0 ? g.baseC1 : g.baseC2);
            brush->SetColor(ToD2D(MixColor(aCol, Rgba{1.0f, 1.0f, 1.0f, 1.0f}, 0.18f)));
            ctx.d2d->DrawGeometry(accentGeos_[i].Get(), brush, 2.0f, bracketStroke_.Get());
          }
        }
        if (cfg.corner != "round") {
          float bOff = std::clamp(std::max(2.8f, g.T * 0.52f), 2.8f, 12.0f) * 0.5f;
          const float rPts[4][2] = {
              {bOff + 5.0f, bOff + 5.0f},
              {g.W - bOff - 5.0f, bOff + 5.0f},
              {bOff + 5.0f, g.H - bOff - 5.0f},
              {g.W - bOff - 5.0f, g.H - bOff - 5.0f},
          };
          for (int ri = 0; ri < 4; ++ri) {
            brush->SetColor(d2dkit::DesignColor(design::kShadowRgb, 0.82f));
            ctx.d2d->FillEllipse(D2D1::Ellipse(D2D1::Point2F(rPts[ri][0], rPts[ri][1]), design::kCamRivetOuterR, design::kCamRivetOuterR), brush);
            brush->SetColor(D2D1::ColorF(0.96f, 0.98f, 1.0f, 0.90f));
            ctx.d2d->FillEllipse(D2D1::Ellipse(D2D1::Point2F(rPts[ri][0], rPts[ri][1]), design::kCamRivetInnerR, design::kCamRivetInnerR), brush);
          }
        }
      }
      if (g.showLive) {
        D2D1_ROUNDED_RECT pill = D2D1::RoundedRect(
            D2D1::RectF(g.livePill.x, g.livePill.y, g.livePill.x + g.livePill.w, g.livePill.y + g.livePill.h),
            6.0f, 6.0f);
        brush->SetColor(ToD2D(g.baseC1));
        ctx.d2d->FillRoundedRectangle(pill, brush);
        D2D1_ROUNDED_RECT pillGloss = D2D1::RoundedRect(
            D2D1::RectF(g.livePill.x + 2.0f, g.livePill.y + 1.5f,
                        g.livePill.x + g.livePill.w - 2.0f, g.livePill.y + 1.5f + g.livePill.h * 0.42f),
            4.0f, 4.0f);
        brush->SetColor(D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.24f));
        ctx.d2d->FillRoundedRectangle(pillGloss, brush);
        brush->SetColor(D2D1::ColorF(15.0f / 255.0f, 17.0f / 255.0f, 24.0f / 255.0f, 1.0f));
        ctx.d2d->DrawRoundedRectangle(pill, brush, 2.0f);
        brush->SetColor(D2D1::ColorF(1, 1, 1, 1.0f));
        if (liveLayout_) {
          ctx.d2d->DrawTextLayout(
              D2D1::Point2F(g.livePill.x + 22.0f, g.livePill.y),
              liveLayout_.Get(), brush, D2D1_DRAW_TEXT_OPTIONS_NONE);
        }
      }
      if (g.showBar) {
        D2D1_ROUNDED_RECT bgBar = D2D1::RoundedRect(
            D2D1::RectF(g.barTrack.x - 2, g.barTrack.y - 2, g.barTrack.x + g.barTrack.w + 2, g.barTrack.y + g.barTrack.h + 2),
            (g.barTrack.h + 4) * 0.5f, (g.barTrack.h + 4) * 0.5f);
        brush->SetColor(D2D1::ColorF(9.0f / 255.0f, 11.0f / 255.0f, 16.0f / 255.0f, 0.88f));
        ctx.d2d->FillRoundedRectangle(bgBar, brush);

        D2D1_ROUNDED_RECT trk = D2D1::RoundedRect(
            D2D1::RectF(g.barTrack.x, g.barTrack.y, g.barTrack.x + g.barTrack.w, g.barTrack.y + g.barTrack.h),
            g.barTrack.h * 0.5f, g.barTrack.h * 0.5f);
        brush->SetColor(D2D1::ColorF(1, 1, 1, 0.28f));
        ctx.d2d->FillRoundedRectangle(trk, brush);

        D2D1_ROUNDED_RECT fillR = D2D1::RoundedRect(
            D2D1::RectF(g.barFill.x, g.barFill.y, g.barFill.x + g.barFill.w, g.barFill.y + g.barFill.h),
            g.barFill.h * 0.5f, g.barFill.h * 0.5f);
        brush->SetColor(ToD2D(g.baseC1));
        ctx.d2d->FillRoundedRectangle(fillR, brush);

        brush->SetColor(ToD2D(g.baseC1));
        ctx.d2d->FillEllipse(D2D1::Ellipse(D2D1::Point2F(g.barKnobCenter.x, g.barKnobCenter.y), g.barKnobR, g.barKnobR), brush);
        brush->SetColor(D2D1::ColorF(1, 1, 1, 1));
        ctx.d2d->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(g.barKnobCenter.x, g.barKnobCenter.y), g.barKnobR, g.barKnobR), brush, 1.8f);
        brush->SetColor(D2D1::ColorF(1, 1, 1, 0.90f));
        ctx.d2d->FillEllipse(
            D2D1::Ellipse(D2D1::Point2F(g.barKnobCenter.x - 1.2f, g.barKnobCenter.y - 1.2f), 1.6f, 1.6f), brush);
      }
      if (!g.displayTag.empty() && tagPlateGeo_) {
        float tx = g.tagPlate.x, ty = g.tagPlate.y, tw = g.tagPlate.w, th = g.tagPlate.h;
        brush->SetColor(D2D1::ColorF(17.0f / 255.0f, 19.0f / 255.0f, 26.0f / 255.0f, 0.95f));
        ctx.d2d->FillGeometry(tagPlateGeo_.Get(), brush);
        brush->SetColor(ToD2D(g.baseC1));
        ctx.d2d->DrawGeometry(tagPlateGeo_.Get(), brush, 1.8f);
        ctx.d2d->FillRoundedRectangle(
            D2D1::RoundedRect(D2D1::RectF(tx + 8, ty + 6, tx + 11, ty + th - 6), 1.5f, 1.5f), brush);
        brush->SetColor(D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.38f));
        ctx.d2d->DrawLine(D2D1::Point2F(tx + 8.0f, ty + 1.2f), D2D1::Point2F(tx + tw - 4.0f, ty + 1.2f), brush, 1.0f);
        if (tagLayout_) {
          brush->SetColor(D2D1::ColorF(0.97f, 0.98f, 0.99f, 1.0f));
          ctx.d2d->DrawTextLayout(
              D2D1::Point2F(tx + 12.0f, ty),
              tagLayout_.Get(), brush, D2D1_DRAW_TEXT_OPTIONS_NONE);
        }
      }
      ctx.d2d->EndDraw();
    }
    ctx.d2d->SetTarget(nullptr);
    cachedSpriteColorKey_ = spriteColKey;
  }

  void Render(const RenderContext& ctx) override {
    const auto& cfg = model_.Config();
    int curLiveBpm = (!ctx.pulse.stale && ctx.pulse.bpm > 0 && cfg.bpmSync) ? ctx.pulse.bpm : -1;
    bool needGeo = (!outerGeo_ ||
                    cachedGeoW_ != cfg.w ||
                    cachedGeoH_ != cfg.h ||
                    cachedGeoThick_ != cfg.thick ||
                    cachedGeoCs_ != cfg.cornerSize ||
                    cachedGeoCorner_ != cfg.corner ||
                    cachedGeoShowBrackets_ != cfg.showBrackets ||
                    cachedGeoShowLive_ != cfg.showLive ||
                    cachedGeoShowBar_ != cfg.showBar ||
                    cachedGeoBadgePos_ != cfg.badgePos ||
                    cachedGeoRawTag_ != cfg.tag ||
                    cachedGeoBpmSync_ != cfg.bpmSync ||
                    cachedGeoLiveBpm_ != curLiveBpm);

    CamLayoutGeometry g = model_.ComputeGeometry(
        ctx.nowSec, ctx.pulse.bpm, ctx.pulse.midBpm, ctx.pulse.highBpm,
        ctx.pulse.stale, ctx.pulse.zoneColor, ctx.pulse.customColor, needGeo);

    EnsureResources(ctx.d2d, ctx.d2dFactory, ctx.dwrite);
    if (needGeo) {
      EnsureGeometryCache(ctx.d2dFactory, ctx.dwrite, g, cfg, curLiveBpm);
    }
    ID2D1SolidColorBrush* brush = solidBrush_.Get();
    if (!brush || !outerGeo_) return;

    float flare = std::clamp(g.pulseBoost + g.hrBeat * 0.65f, 0.0f, 1.0f);
    ID2D1StrokeStyle* rimStroke = bevelStroke_ ? bevelStroke_.Get() : roundStroke_.Get();

    // Batch 1 (ADD): Pre-baked 4-layer volumetric outer halo + corner accent bloom
    if (camHaloSprite_ && g.effGlow > 0.01f) {
      ctx.d2d->SetPrimitiveBlend(D2D1_PRIMITIVE_BLEND_ADD);
      ctx.d2d->DrawBitmap(
          camHaloSprite_.Get(),
          D2D1::RectF(-kHaloPad, -kHaloPad, -kHaloPad + camHaloW_, -kHaloPad + camHaloH_),
          std::clamp(g.effGlow, 0.0f, 1.0f), D2D1_INTERPOLATION_MODE_LINEAR);
      ctx.d2d->SetPrimitiveBlend(D2D1_PRIMITIVE_BLEND_SOURCE_OVER);
    }

    // Batch 2 (SOURCE_OVER): Dark casing + rotating gradient rim + pre-baked chrome sprite + pulsing LIVE dot
    if (cfg.corner == "round") {
      D2D1_ROUNDED_RECT rrOuter = D2D1::RoundedRect(D2D1::RectF(g.pad, g.pad, g.pad + g.fw, g.pad + g.fh), g.cs, g.cs);
      brush->SetColor(D2D1::ColorF(9.0f / 255.0f, 11.0f / 255.0f, 16.0f / 255.0f, 0.88f));
      ctx.d2d->DrawRoundedRectangle(rrOuter, brush, g.T + 3.5f);
      ID2D1LinearGradientBrush* rimBrush = GetOrUpdateRimBrush(ctx.d2d, g, ctx.nowSec);
      if (rimBrush) {
        ctx.d2d->DrawRoundedRectangle(rrOuter, rimBrush, g.T);
      }
    } else {
      brush->SetColor(D2D1::ColorF(9.0f / 255.0f, 11.0f / 255.0f, 16.0f / 255.0f, 0.88f));
      ctx.d2d->DrawGeometry(outerGeo_.Get(), brush, g.T + 3.5f, rimStroke);
      ID2D1LinearGradientBrush* rimBrush = GetOrUpdateRimBrush(ctx.d2d, g, ctx.nowSec);
      if (rimBrush) {
        ctx.d2d->DrawGeometry(outerGeo_.Get(), rimBrush, g.T, rimStroke);
      }
    }

    if (camChromeSprite_) {
      ctx.d2d->DrawBitmap(
          camChromeSprite_.Get(),
          D2D1::RectF(0.0f, 0.0f, camChromeW_, camChromeH_),
          1.0f, D2D1_INTERPOLATION_MODE_LINEAR);
    }

    if (g.showLive) {
      double dotSpeed = g.hrActive ? (6.28318 / std::max(0.25f, g.beatSec)) : 4.6;
      float dotPulse = 0.55f + 0.45f * std::sin(static_cast<float>(ctx.nowSec * dotSpeed));
      brush->SetColor(D2D1::ColorF(1, 1, 1, dotPulse));
      ctx.d2d->FillEllipse(D2D1::Ellipse(D2D1::Point2F(g.liveDotCenter.x, g.liveDotCenter.y), 3.6f, 3.6f), brush);
    }

    // Batch 3 (ADD): Twin perimeter plasma comets + animated top light-runner + dual LIVE sonar rings + bar plasma pulse & knob glow
    float hVal = std::clamp(g.effGlow + flare * 0.40f, 0.0f, 1.0f);
    bool needAddBatch = (perimTotalLen_ > 40.0f && hVal > 0.05f) || g.showBrackets || g.showLive || g.showBar;
    if (needAddBatch) {
      ctx.d2d->SetPrimitiveBlend(D2D1_PRIMITIVE_BLEND_ADD);
      // Keep flat-cap stroke on tail segments so adjacent additive segments butt cleanly without circular joint beads.
      ID2D1StrokeStyle* cometStroke = flatStroke_ ? flatStroke_.Get() : rimStroke;
      if (perimTotalLen_ > 40.0f && hVal > 0.05f) {
        double orbitPeriod = (g.hrActive && g.camSpeedSec > 0.1f) ? static_cast<double>(g.camSpeedSec) : 5.4;
        float baseDist = static_cast<float>(std::fmod(ctx.nowSec / std::max(1.4, orbitPeriod), 1.0)) * perimTotalLen_ +
                         g.pulseBoost * perimTotalLen_ * 0.10f;
        constexpr int kTailSegs = 24;
        float spanLen = (0.09f + 0.06f * g.effGlow) * perimTotalLen_;
        float segLen = spanLen / static_cast<float>(kTailSegs);
        for (int c = 0; c < 2; ++c) {
          float headD = baseDist + (c == 1 ? perimTotalLen_ * 0.5f : 0.0f);
          const Rgba& cometCol = (c == 0) ? g.effC2 : g.effC1;
          D2D1_POINT_2F pPrev = SamplePerimeter(headD);
          for (int s = 0; s < kTailSegs; ++s) {
            float frac = 1.0f - static_cast<float>(s) / static_cast<float>(kTailSegs);
            D2D1_POINT_2F pCur = SamplePerimeter(headD - static_cast<float>(s + 1) * segLen);
            Rgba segC = (s < 6) ? MixColor(cometCol, Rgba{1.0f, 1.0f, 1.0f, 1.0f}, 0.50f * frac) : cometCol;
            float lw = 1.2f + (g.T * 0.60f + 1.8f) * frac;
            brush->SetColor(ToD2D(segC, 0.64f * frac * frac * hVal));
            ctx.d2d->DrawLine(pPrev, pCur, brush, lw, cometStroke);
            pPrev = pCur;
          }
          D2D1_POINT_2F headPt = SamplePerimeter(headD);
          float haloR = g.T * 0.58f + 3.2f;
          brush->SetColor(ToD2D(cometCol, 0.52f * hVal));
          ctx.d2d->FillEllipse(D2D1::Ellipse(headPt, haloR, haloR), brush);
          float coreR = g.T * 0.24f + 1.5f;
          brush->SetColor(D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.92f));
          ctx.d2d->FillEllipse(D2D1::Ellipse(headPt, coreR, coreR), brush);
          float gl = haloR * 1.45f;
          brush->SetColor(D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.55f * hVal));
          ctx.d2d->DrawLine(D2D1::Point2F(headPt.x - gl, headPt.y), D2D1::Point2F(headPt.x + gl, headPt.y),
                            brush, 1.1f, rimStroke);
        }
      }
      if (g.showBrackets) {
        float midX = g.pad + g.fw * 0.5f;
        float maxTravel = std::min(g.fw * 0.15f, std::max(0.0f, g.fw * 0.5f - g.sheenHalf - g.cs - 6.0f));
        float runnerShift = std::sin(static_cast<float>(ctx.nowSec * (g.hrActive ? 2.4 : 1.1))) * maxTravel;
        float sx0 = midX + runnerShift - g.sheenHalf;
        float sx1 = midX + runnerShift + g.sheenHalf;
        brush->SetColor(ToD2D(g.effC2, 0.36f + 0.28f * flare));
        ctx.d2d->DrawLine(D2D1::Point2F(sx0, g.pad), D2D1::Point2F(sx1, g.pad),
                          brush, g.sheenW + 4.8f, rimStroke);
        brush->SetColor(D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.72f + 0.25f * flare));
        ctx.d2d->DrawLine(D2D1::Point2F(sx0, g.pad), D2D1::Point2F(sx1, g.pad),
                          brush, g.sheenW, rimStroke);
      }
      if (g.showLive) {
        double sonarRate = g.hrActive ? (1.0 / std::max(0.28f, g.beatSec)) : 0.85;
        for (int sRing = 0; sRing < 2; ++sRing) {
          float sp = static_cast<float>(std::fmod(ctx.nowSec * sonarRate + (sRing == 1 ? 0.5 : 0.0), 1.0));
          float sr = 3.2f + sp * 6.8f;
          float sa = 0.62f * (1.0f - sp) * (1.0f - sp);
          brush->SetColor(D2D1::ColorF(1.0f, 1.0f, 1.0f, sa));
          ctx.d2d->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(g.liveDotCenter.x, g.liveDotCenter.y), sr, sr), brush, 1.2f);
        }
      }
      if (g.showBar) {
        float barPhase = static_cast<float>(std::fmod(ctx.nowSec * (g.hrActive ? 0.95 : 0.45), 1.0));
        float pulseX = g.barFill.x + g.barFill.w * barPhase;
        float pulseY = g.barFill.y + g.barFill.h * 0.5f;
        brush->SetColor(D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.55f * (1.0f - std::abs(barPhase - 0.5f) * 1.4f)));
        ctx.d2d->FillEllipse(D2D1::Ellipse(D2D1::Point2F(pulseX, pulseY), 6.0f, g.barFill.h * 0.95f), brush);

        brush->SetColor(ToD2D(g.effC1, 0.42f + 0.28f * g.hrBeat));
        ctx.d2d->FillEllipse(
            D2D1::Ellipse(D2D1::Point2F(g.barKnobCenter.x, g.barKnobCenter.y), g.barKnobR + 4.2f, g.barKnobR + 4.2f),
            brush);
      }
      ctx.d2d->SetPrimitiveBlend(D2D1_PRIMITIVE_BLEND_SOURCE_OVER);
    }
  }

  const CamSlotConfig& Config() const { return model_.Config(); }
  const std::string& Slot() const { return slot_; }
  void SetSize(int w, int h) { model_.SetSize(w, h); }

  void ReleaseGpuResources() override {
    solidBrush_.Reset();
    rimGradBrush_.Reset();
    camHaloSprite_.Reset();
    camChromeSprite_.Reset();
    outerGeo_.Reset();
    innerGeo_.Reset();
    bracketGeos_.clear();
    accentGeos_.clear();
    tagPlateGeo_.Reset();
    roundStroke_.Reset();
    bevelStroke_.Reset();
    flatStroke_.Reset();
    bracketStroke_.Reset();
    liveLayout_.Reset();
    tagLayout_.Reset();
    liveFmt_.Reset();
    tagFmt_.Reset();
    perimPts_.clear();
    perimCumLen_.clear();
    perimTotalLen_ = 0.0f;
    cachedGeoW_ = -1;
    cachedGeoH_ = -1;
    cachedGeoThick_ = -1.0f;
    cachedGeoCs_ = -1;
    cachedGeoCorner_.clear();
    cachedGeoShowBar_ = true;
    cachedGeoBadgePos_.clear();
    cachedGeoRawTag_.clear();
    cachedGeoLiveBpm_ = -999;
    cachedRimColorKey_ = 0;
    cachedSpriteColorKey_ = 0;
    cachedHaloPxW_ = 0;
    cachedHaloPxH_ = 0;
    cachedChromePxW_ = 0;
    cachedChromePxH_ = 0;
    camHaloW_ = 0.0f;
    camHaloH_ = 0.0f;
    camChromeW_ = 0.0f;
    camChromeH_ = 0.0f;
  }

 private:
  static uint32_t PackRgb(const Rgba& c) { return d2dkit::PackRgb(c); }

  void EnsureGeometryCache(
      ID2D1Factory* factory,
      IDWriteFactory* dw,
      const CamLayoutGeometry& g,
      const CamSlotConfig& cfg,
      int curLiveBpm) {
    if (!factory) return;
    cachedGeoW_ = cfg.w;
    cachedGeoH_ = cfg.h;
    cachedGeoThick_ = cfg.thick;
    cachedGeoCs_ = cfg.cornerSize;
    cachedGeoCorner_ = cfg.corner;
    cachedGeoShowBrackets_ = cfg.showBrackets;
    cachedGeoShowLive_ = cfg.showLive;
    cachedGeoShowBar_ = cfg.showBar;
    cachedGeoBadgePos_ = cfg.badgePos;
    cachedGeoRawTag_ = cfg.tag;
    cachedGeoBpmSync_ = cfg.bpmSync;
    cachedGeoLiveBpm_ = curLiveBpm;

    auto toD2dPts = [](const std::vector<Pt2>& pts) {
      std::vector<D2D1_POINT_2F> out;
      out.reserve(pts.size());
      for (const auto& p : pts) out.push_back(D2D1::Point2F(p.x, p.y));
      return out;
    };

    outerGeo_.Reset();
    innerGeo_.Reset();
    CreatePolygonGeometry(factory, toD2dPts(g.outerPoly), true, outerGeo_);
    CreatePolygonGeometry(factory, toD2dPts(g.innerPoly), true, innerGeo_);

    // Build closed perimeter arc-length lookup table for twin energy comets (zero per-frame alloc)
    perimPts_.clear();
    perimCumLen_.clear();
    perimTotalLen_ = 0.0f;
    if (cfg.corner == "round") {
      float x0 = g.pad, y0 = g.pad, x1 = g.pad + g.fw, y1 = g.pad + g.fh;
      float r = std::min({g.cs, g.fw * 0.45f, g.fh * 0.45f});
      const float centers[4][2] = {{x1 - r, y0 + r}, {x1 - r, y1 - r}, {x0 + r, y1 - r}, {x0 + r, y0 + r}};
      const float startDeg[4] = {-90.0f, 0.0f, 90.0f, 180.0f};
      for (int q = 0; q < 4; ++q) {
        for (int k = 0; k <= 6; ++k) {
          float ang = (startDeg[q] + static_cast<float>(k) * 15.0f) * 3.14159265f / 180.0f;
          perimPts_.push_back(D2D1::Point2F(centers[q][0] + std::cos(ang) * r, centers[q][1] + std::sin(ang) * r));
        }
      }
    } else {
      perimPts_ = toD2dPts(g.outerPoly);
    }
    if (perimPts_.size() >= 3) {
      perimCumLen_.reserve(perimPts_.size() + 1);
      perimCumLen_.push_back(0.0f);
      for (size_t i = 0; i < perimPts_.size(); ++i) {
        const auto& a = perimPts_[i];
        const auto& b = perimPts_[(i + 1) % perimPts_.size()];
        perimTotalLen_ += std::hypot(b.x - a.x, b.y - a.y);
        perimCumLen_.push_back(perimTotalLen_);
      }
    }

    bracketGeos_.clear();
    accentGeos_.clear();
    if (g.showBrackets) {
      for (const auto& poly : g.cornerBrackets) {
        Microsoft::WRL::ComPtr<ID2D1PathGeometry> bGeo;
        if (SUCCEEDED(CreatePolygonGeometry(factory, toD2dPts(poly), false, bGeo))) {
          bracketGeos_.push_back(std::move(bGeo));
        }
      }
      for (const auto& poly : g.accentCorners) {
        Microsoft::WRL::ComPtr<ID2D1PathGeometry> aGeo;
        if (SUCCEEDED(CreatePolygonGeometry(factory, toD2dPts(poly), false, aGeo))) {
          accentGeos_.push_back(std::move(aGeo));
        }
      }
    }

    liveLayout_.Reset();
    if (g.showLive && dw && liveFmt_) {
      dw->CreateTextLayout(L"LIVE", 4, liveFmt_.Get(),
                           std::max(24.0f, g.livePill.w - 22.0f), g.livePill.h, &liveLayout_);
    }

    tagPlateGeo_.Reset();
    tagLayout_.Reset();
    cachedTagW_.clear();
    if (!g.displayTag.empty()) {
      float tx = g.tagPlate.x, ty = g.tagPlate.y, tw = g.tagPlate.w, th = g.tagPlate.h;
      CreatePolygonGeometry(factory, {{tx + 7, ty}, {tx + tw, ty}, {tx + tw - 7, ty + th}, {tx, ty + th}}, true, tagPlateGeo_);
      cachedTagW_ = Utf8ToWide(g.displayTag);
      if (dw && tagFmt_ && !cachedTagW_.empty()) {
        dw->CreateTextLayout(cachedTagW_.c_str(), static_cast<UINT32>(cachedTagW_.size()),
                             tagFmt_.Get(), std::max(20.0f, tw - 16.0f), th, &tagLayout_);
      }
    }
  }

  ID2D1LinearGradientBrush* GetOrUpdateRimBrush(ID2D1DeviceContext* d2d, const CamLayoutGeometry& g, double nowSec) {
    uint64_t colKey = (static_cast<uint64_t>(PackRgb(g.baseC1)) << 32) | static_cast<uint64_t>(PackRgb(g.baseC2));
    if (!rimGradBrush_ || colKey != cachedRimColorKey_) {
      cachedRimColorKey_ = colKey;
      Rgba hotCore = MixColor(g.baseC2, Rgba{1.0f, 1.0f, 1.0f, 1.0f}, 0.60f);
      d2dkit::MakeLinearGrad(
          d2d, D2D1::Point2F(0.0f, 0.0f), D2D1::Point2F(g.W, g.H),
          {{0.00f, ToD2D(g.baseC1)}, {0.28f, ToD2D(g.baseC2)}, {0.50f, ToD2D(hotCore)},
           {0.72f, ToD2D(g.baseC2)}, {1.00f, ToD2D(g.baseC1)}},
          rimGradBrush_);
    }
    if (rimGradBrush_) {
      double period = (g.hrActive && g.camSpeedSec > 0.1f) ? static_cast<double>(g.camSpeedSec) : 6.4;
      double angle = nowSec * (6.28318530718 / period);
      float cx = g.W * 0.5f, cy = g.H * 0.5f;
      float rx = g.W * 0.54f, ry = g.H * 0.54f;
      float cs = std::cos(static_cast<float>(angle));
      float sn = std::sin(static_cast<float>(angle));
      rimGradBrush_->SetStartPoint(D2D1::Point2F(cx - cs * rx, cy - sn * ry));
      rimGradBrush_->SetEndPoint(D2D1::Point2F(cx + cs * rx, cy + sn * ry));
    }
    return rimGradBrush_.Get();
  }

  D2D1_POINT_2F SamplePerimeter(float dist) const {
    if (perimPts_.empty() || perimTotalLen_ <= 1e-3f) return D2D1::Point2F(0, 0);
    float d = std::fmod(dist, perimTotalLen_);
    if (d < 0.0f) d += perimTotalLen_;
    size_t n = perimPts_.size();
    for (size_t i = 0; i < n; ++i) {
      float s0 = perimCumLen_[i];
      float s1 = perimCumLen_[i + 1];
      if (d <= s1 || i == n - 1) {
        float span = std::max(1e-4f, s1 - s0);
        float frac = std::clamp((d - s0) / span, 0.0f, 1.0f);
        const auto& a = perimPts_[i];
        const auto& b = perimPts_[(i + 1) % n];
        return D2D1::Point2F(a.x + (b.x - a.x) * frac, a.y + (b.y - a.y) * frac);
      }
    }
    return perimPts_.front();
  }

  void EnsureResources(ID2D1DeviceContext* d2d, ID2D1Factory* factory, IDWriteFactory* dw) {
    if (d2d && !solidBrush_) {
      d2d->CreateSolidColorBrush(D2D1::ColorF(1, 1, 1, 1), &solidBrush_);
    }
    if (factory && !roundStroke_) {
      d2dkit::MakeStrokeStyle(factory, D2D1_CAP_STYLE_ROUND, D2D1_LINE_JOIN_ROUND, nullptr, 0, roundStroke_);
    }
    if (factory && !bevelStroke_) {
      d2dkit::MakeStrokeStyle(factory, D2D1_CAP_STYLE_ROUND, D2D1_LINE_JOIN_BEVEL, nullptr, 0, bevelStroke_);
    }
    if (factory && !flatStroke_) {
      d2dkit::MakeStrokeStyle(factory, D2D1_CAP_STYLE_FLAT, D2D1_LINE_JOIN_BEVEL, nullptr, 0, flatStroke_);
    }
    if (factory && !bracketStroke_) {
      d2dkit::MakeStrokeStyle(factory, D2D1_CAP_STYLE_SQUARE, D2D1_LINE_JOIN_MITER, nullptr, 0, bracketStroke_);
    }
    if (dw && !liveFmt_) {
      dw->CreateTextFormat(L"Bahnschrift", nullptr, DWRITE_FONT_WEIGHT_BLACK, DWRITE_FONT_STYLE_NORMAL,
                           DWRITE_FONT_STRETCH_NORMAL, 11.5f, L"zh-CN", &liveFmt_);
      if (liveFmt_) liveFmt_->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
    }
    if (dw && !tagFmt_) {
      dw->CreateTextFormat(L"Bahnschrift", nullptr, DWRITE_FONT_WEIGHT_BOLD, DWRITE_FONT_STYLE_NORMAL,
                           DWRITE_FONT_STRETCH_NORMAL, 11.0f, L"zh-CN", &tagFmt_);
      if (tagFmt_) {
        tagFmt_->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
        tagFmt_->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
      }
    }
  }

  static constexpr float kHaloPad = 24.0f;
  std::string slot_;
  CamModel model_;
  int cachedGeoW_ = -1;
  int cachedGeoH_ = -1;
  float cachedGeoThick_ = -1.0f;
  int cachedGeoCs_ = -1;
  std::string cachedGeoCorner_;
  bool cachedGeoShowBrackets_ = true;
  bool cachedGeoShowLive_ = true;
  bool cachedGeoShowBar_ = true;
  std::string cachedGeoBadgePos_;
  std::string cachedGeoRawTag_;
  bool cachedGeoBpmSync_ = false;
  int cachedGeoLiveBpm_ = -999;
  std::wstring cachedTagW_;
  uint64_t cachedRimColorKey_ = 0;
  uint64_t cachedSpriteColorKey_ = 0;
  UINT32 cachedHaloPxW_ = 0;
  UINT32 cachedHaloPxH_ = 0;
  UINT32 cachedChromePxW_ = 0;
  UINT32 cachedChromePxH_ = 0;
  float camHaloW_ = 0.0f;
  float camHaloH_ = 0.0f;
  float camChromeW_ = 0.0f;
  float camChromeH_ = 0.0f;
  std::vector<D2D1_POINT_2F> perimPts_;
  std::vector<float> perimCumLen_;
  float perimTotalLen_ = 0.0f;
  Microsoft::WRL::ComPtr<ID2D1SolidColorBrush> solidBrush_;
  Microsoft::WRL::ComPtr<ID2D1LinearGradientBrush> rimGradBrush_;
  Microsoft::WRL::ComPtr<ID2D1Bitmap1> camHaloSprite_;
  Microsoft::WRL::ComPtr<ID2D1Bitmap1> camChromeSprite_;
  Microsoft::WRL::ComPtr<ID2D1PathGeometry> outerGeo_;
  Microsoft::WRL::ComPtr<ID2D1PathGeometry> innerGeo_;
  std::vector<Microsoft::WRL::ComPtr<ID2D1PathGeometry>> bracketGeos_;
  std::vector<Microsoft::WRL::ComPtr<ID2D1PathGeometry>> accentGeos_;
  Microsoft::WRL::ComPtr<ID2D1PathGeometry> tagPlateGeo_;
  Microsoft::WRL::ComPtr<ID2D1StrokeStyle> roundStroke_;
  Microsoft::WRL::ComPtr<ID2D1StrokeStyle> bevelStroke_;
  Microsoft::WRL::ComPtr<ID2D1StrokeStyle> flatStroke_;
  Microsoft::WRL::ComPtr<ID2D1StrokeStyle> bracketStroke_;
  Microsoft::WRL::ComPtr<IDWriteTextLayout> liveLayout_;
  Microsoft::WRL::ComPtr<IDWriteTextLayout> tagLayout_;
  Microsoft::WRL::ComPtr<IDWriteTextFormat> liveFmt_;
  Microsoft::WRL::ComPtr<IDWriteTextFormat> tagFmt_;
};

}  // namespace suite::native
