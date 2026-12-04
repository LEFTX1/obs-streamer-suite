#pragma once

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <string>
#include <vector>

#include "module_interface.hpp"
#include "suite/pulse_model.hpp"

namespace suite::native {

class PulseHeartModule : public IOverlayModule {
 public:
  const char* Name() const override { return "pulse"; }

  void OnMessage(const JsonValue& msg, double /*nowSec*/) override {
    std::string t = msg.GetString("type");
    if (t == "style") {
      model_.ApplyStyleJson(msg);
    } else if (msg.Has("bpm") || msg.Has("heart_rate")) {
      model_.ApplySnapshotJson(msg);
    }
  }

  void EnableDemo(double nowSec) override {
    if (model_.Stale() || model_.Bpm() <= 0) {
      model_.SetDemo(98, false);
    }
    for (int i = 0; i < 40; ++i) {
      model_.Tick(nowSec + i * 0.025);
    }
  }

  bool Tick(double nowSec) override { return model_.Tick(nowSec); }

  D2D1_SIZE_F MeasurePreferredSize() const override {
    const PulseStyleConfig& st = model_.Style();
    float s = static_cast<float>(st.scale) / 100.0f;
    float u = BaseUnit(st);
    float w = 20.0f;
    if (st.showHeart) w += u * 1.56f + u * 0.20f;
    w += u * 1.46f;
    if (st.showUnit) w += u * 0.72f;
    if (st.showEcg) w += u * 0.22f + u * 2.15f;
    w = std::max(w + 18.0f, 160.0f);
    float h = std::max(st.showHeart ? (u * 1.72f) : (u * 1.38f), 84.0f);
    return D2D1::SizeF(std::round(w * s), std::round(h * s));
  }

  void Render(const RenderContext& ctx) override {
    const PulseStyleConfig& st = model_.Style();
    HrVisuals hr = model_.Visuals();
    EnsureResources(ctx);

    float s = static_cast<float>(st.scale) / 100.0f;
    float u = BaseUnit(st);
    D2D1_SIZE_F pref = MeasurePreferredSize();
    float logicalW = pref.width / std::max(0.25f, s);
    float logicalH = pref.height / std::max(0.25f, s);

    D2D1_MATRIX_3X2_F saved{};
    ctx.d2d->GetTransform(&saved);
    ctx.d2d->SetTransform(D2D1::Matrix3x2F::Scale(s, s) * saved);

    if (!solidBrush_) {
      ctx.d2d->SetTransform(saved);
      return;
    }
    ID2D1SolidColorBrush* brush = solidBrush_.Get();

    Rgba accent = hr.active ? hr.accent : ParseHexColor("#38bdf8");
    bool isStale = model_.Stale() || model_.Bpm() <= 0;
    float beatPulse = model_.BeatPulse();

    // Optional card background / themed backing (respects bgAlpha == -1 / 0 pure transparency)
    float effBgAlpha = EffectiveBgAlpha(st);
    if (effBgAlpha > 0.005f) {
      float radius = (st.theme == "pixel") ? std::max(3.0f, u * 0.06f) : 20.0f;
      D2D1_ROUNDED_RECT bg = D2D1::RoundedRect(D2D1::RectF(3, 3, logicalW - 3, logicalH - 3), radius, radius);
      if (st.theme == "glass") {
        brush->SetColor(D2D1::ColorF(14.0f / 255.0f, 18.0f / 255.0f, 34.0f / 255.0f, effBgAlpha));
      } else {
        brush->SetColor(D2D1::ColorF(7.0f / 255.0f, 11.0f / 255.0f, 22.0f / 255.0f, effBgAlpha));
      }
      ctx.d2d->FillRoundedRectangle(bg, brush);

      float borderAlpha = (st.theme == "pixel") ? 0.85f : 0.44f;
      brush->SetColor(ToD2D(accent, borderAlpha));
      ctx.d2d->DrawRoundedRectangle(bg, brush, (st.theme == "pixel") ? 2.2f : 1.4f);

      if (st.theme == "cyber") {
        brush->SetColor(ToD2D(ParseHexColor("#ff4655"), 0.92f));
        float tick = std::max(8.0f, u * 0.16f);
        ctx.d2d->DrawLine(D2D1::Point2F(9, 9 + tick), D2D1::Point2F(9, 9), brush, 2.2f);
        ctx.d2d->DrawLine(D2D1::Point2F(9, 9), D2D1::Point2F(9 + tick, 9), brush, 2.2f);
        brush->SetColor(D2D1::ColorF(1, 1, 1, 0.035f));
        for (float sy = 8.0f; sy < logicalH - 8.0f; sy += 4.0f) {
          ctx.d2d->DrawLine(D2D1::Point2F(8, sy), D2D1::Point2F(logicalW - 8, sy), brush, 1.0f);
        }
      } else if (st.theme == "ecg") {
        brush->SetColor(D2D1::ColorF(40.0f / 255.0f, 1.0f, 126.0f / 255.0f, 0.07f));
        float step = std::max(10.0f, u * 0.20f);
        for (float gx = 10.0f; gx < logicalW - 10.0f; gx += step) {
          ctx.d2d->DrawLine(D2D1::Point2F(gx, 6), D2D1::Point2F(gx, logicalH - 6), brush, 1.0f);
        }
        for (float gy = 10.0f; gy < logicalH - 10.0f; gy += step) {
          ctx.d2d->DrawLine(D2D1::Point2F(6, gy), D2D1::Point2F(logicalW - 6, gy), brush, 1.0f);
        }
      }
    }

    float curX = 14.0f;
    float midY = logicalH * 0.5f;

    // 1. Clove Chibi Avatar + Rotating Dashed Diamond Aura (+ Ring theme arc)
    if (st.showHeart) {
      float slotW = u * 1.56f;
      float slotH = u * 1.54f;
      float cx = curX + slotW * 0.5f;
      float cy = midY;

      // Radial neon aura (cached radial gradient brush, updated in-place)
      float auraRad = slotW * 0.58f;
      uint32_t accentRgb = PackRgb(accent);
      if (ctx.d2d && (!auraRadBrush_ || cachedAuraRgb_ != accentRgb)) {
        auraRadBrush_.Reset();
        D2D1_GRADIENT_STOP stops[3] = {
            {0.0f, ToD2D(accent, 0.90f)},
            {0.62f, ToD2D(accent, 0.32f)},
            {1.0f, ToD2D(accent, 0.0f)},
        };
        Microsoft::WRL::ComPtr<ID2D1GradientStopCollection> sc;
        if (SUCCEEDED(ctx.d2d->CreateGradientStopCollection(stops, 3, &sc))) {
          ctx.d2d->CreateRadialGradientBrush(
              D2D1::RadialGradientBrushProperties(D2D1::Point2F(cx, cy), D2D1::Point2F(0, 0), auraRad, auraRad),
              sc.Get(), &auraRadBrush_);
        }
        cachedAuraRgb_ = accentRgb;
      }
      if (auraRadBrush_) {
        auraRadBrush_->SetCenter(D2D1::Point2F(cx, cy));
        auraRadBrush_->SetRadiusX(auraRad);
        auraRadBrush_->SetRadiusY(auraRad);
        auraRadBrush_->SetOpacity(std::min(1.0f, (0.34f + beatPulse * 0.18f) / 0.90f));
        ctx.d2d->FillEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), auraRad, auraRad), auraRadBrush_.Get());
      }

      // Rotating dashed diamond aura ring (#clove-aura-ring)
      float tierOpacity = (hr.tier == HrTier::High && !isStale)
                              ? 0.62f
                              : ((hr.tier == HrTier::Mid && !isStale) ? 0.38f : 0.18f);
      float auraScale = 0.96f + 0.08f * beatPulse + ((hr.tier == HrTier::High && !isStale) ? 0.05f : 0.0f);
      float ringR = slotW * 0.42f * auraScale;
      float baseDiaR = slotW * 0.42f * 0.94f;
      if (!auraDiaGeo_ || std::abs(cachedAuraDiaCx_ - cx) > 0.1f ||
          std::abs(cachedAuraDiaCy_ - cy) > 0.1f || std::abs(cachedAuraDiaR_ - baseDiaR) > 0.1f) {
        auraDiaGeo_.Reset();
        std::vector<D2D1_POINT_2F> auraDia = {
            {cx, cy - baseDiaR}, {cx + baseDiaR, cy}, {cx, cy + baseDiaR}, {cx - baseDiaR, cy}};
        CreatePolygonGeometry(ctx.d2dFactory, auraDia, true, auraDiaGeo_);
        cachedAuraDiaCx_ = cx;
        cachedAuraDiaCy_ = cy;
        cachedAuraDiaR_ = baseDiaR;
      }
      float rotAngle = static_cast<float>(std::fmod(ctx.nowSec * 12.0, 360.0));
      D2D1_MATRIX_3X2_F auraMat =
          D2D1::Matrix3x2F::Rotation(rotAngle, D2D1::Point2F(cx, cy)) *
          D2D1::Matrix3x2F::Scale(s, s) * saved;
      ctx.d2d->SetTransform(auraMat);
      brush->SetColor(ToD2D(accent, tierOpacity));
      ctx.d2d->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), ringR, ringR), brush, 1.6f, dashStroke_.Get());
      if (auraDiaGeo_) {
        ctx.d2d->SetTransform(D2D1::Matrix3x2F::Scale(auraScale, auraScale, D2D1::Point2F(cx, cy)) * auraMat);
        brush->SetColor(ToD2D(accent, tierOpacity * 0.55f));
        ctx.d2d->DrawGeometry(auraDiaGeo_.Get(), brush, 1.1f);
      }

      if (st.theme == "ring") {
        float arcR = slotW * 0.45f;
        brush->SetColor(D2D1::ColorF(1, 1, 1, 0.16f));
        ctx.d2d->SetTransform(D2D1::Matrix3x2F::Scale(s, s) * saved);
        ctx.d2d->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), arcR, arcR), brush, 4.2f);
        float pct = isStale ? 0.22f : std::clamp((static_cast<float>(model_.Bpm()) - 40.0f) / 160.0f, 0.06f, 1.0f);
        float sweepDeg = pct * 359.0f;
        float a0 = -90.0f * 3.14159265f / 180.0f;
        float a1 = (-90.0f + sweepDeg) * 3.14159265f / 180.0f;
        std::vector<D2D1_POINT_2F> arcPts;
        int segs = std::max(8, static_cast<int>(std::round(pct * 40.0f)));
        for (int k = 0; k <= segs; ++k) {
          float ang = a0 + (a1 - a0) * (static_cast<float>(k) / static_cast<float>(segs));
          arcPts.push_back(D2D1::Point2F(cx + std::cos(ang) * arcR, cy + std::sin(ang) * arcR));
        }
        Microsoft::WRL::ComPtr<ID2D1PathGeometry> arcGeo;
        if (SUCCEEDED(CreatePolygonGeometry(ctx.d2dFactory, arcPts, false, arcGeo))) {
          brush->SetColor(ToD2D(accent, 0.96f));
          ctx.d2d->DrawGeometry(arcGeo.Get(), brush, 4.2f, roundStroke_.Get());
        }
      }

      // Clove sprite with lub-dub + tier-specific bounce/wiggle (pivot 50% 62%)
      size_t tierIdx = 0;
      float chibiScale = 1.0f;
      float chibiDy = 0.0f;
      float chibiRot = 0.0f;
      if (!isStale && hr.tier == HrTier::High) {
        tierIdx = 2;
        chibiScale = 1.0f + 0.11f * beatPulse;
        chibiDy = -4.2f * beatPulse + std::sin(static_cast<float>(ctx.nowSec * 12.0)) * 1.1f;
        chibiRot = std::sin(static_cast<float>(ctx.nowSec * 32.0)) * 2.8f;
      } else if (!isStale && hr.tier == HrTier::Mid) {
        tierIdx = 1;
        chibiScale = 1.0f + 0.095f * beatPulse;
        chibiDy = -2.6f * beatPulse + std::sin(static_cast<float>(ctx.nowSec * 4.0)) * 1.2f;
        chibiRot = std::sin(static_cast<float>(ctx.nowSec * 2.8)) * 2.6f;
      } else {
        tierIdx = 0;
        chibiScale = 1.0f + 0.07f * beatPulse + std::sin(static_cast<float>(ctx.nowSec * 2.2)) * 0.012f;
        chibiDy = -1.4f * beatPulse + std::sin(static_cast<float>(ctx.nowSec * 2.2)) * 1.4f;
        chibiRot = std::sin(static_cast<float>(ctx.nowSec * 1.6)) * 1.6f;
      }

      float pivX = cx;
      float pivY = (cy - slotH * 0.5f) + slotH * 0.62f;
      D2D1_MATRIX_3X2_F chibiMat =
          D2D1::Matrix3x2F::Scale(chibiScale, chibiScale, D2D1::Point2F(pivX, pivY)) *
          D2D1::Matrix3x2F::Rotation(chibiRot, D2D1::Point2F(pivX, pivY)) *
          D2D1::Matrix3x2F::Translation(0.0f, chibiDy) *
          D2D1::Matrix3x2F::Scale(s, s) * saved;
      ctx.d2d->SetTransform(chibiMat);

      ID2D1Bitmap* bmp = cloveBitmaps_[tierIdx].Get();
      if (bmp) {
        D2D1_RECT_F dst = D2D1::RectF(cx - slotW * 0.5f, cy - slotH * 0.5f, cx + slotW * 0.5f, cy + slotH * 0.5f);
        ctx.d2d->DrawBitmap(bmp, dst, 1.0f, D2D1_INTERPOLATION_MODE_HIGH_QUALITY_CUBIC);
      } else {
        brush->SetColor(ToD2D(accent, 0.9f));
        ctx.d2d->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), slotW * 0.36f, slotW * 0.36f), brush, 3.0f);
      }

      ctx.d2d->SetTransform(D2D1::Matrix3x2F::Scale(s, s) * saved);
      curX += slotW + u * 0.20f;
    }

    // 2. Center Readout: [BPM + Diamond-Pip BPM Unit] / [3-Bar Slanted Tier Meter]
    float readoutTop = midY - (st.showMeta ? u * 0.56f : u * 0.44f);
    float readoutEndX = curX + u * 0.85f;
    std::wstring bpmStr = !isStale ? std::to_wstring(model_.Bpm()) : L"--";

    if (ctx.dwrite && bpmFmt_) {
      std::string bpmKey = std::to_string(cachedFontSize_) + "|" + (isStale ? "--" : std::to_string(model_.Bpm()));
      if (!bpmLayout_ || cachedBpmKey_ != bpmKey) {
        bpmLayout_.Reset();
        pipGeo_.Reset();
        if (SUCCEEDED(ctx.dwrite->CreateTextLayout(
                bpmStr.c_str(), static_cast<UINT32>(bpmStr.size()),
                bpmFmt_.Get(), u * 2.2f, u * 1.05f, &bpmLayout_))) {
          DWRITE_TEXT_METRICS tm{};
          cachedBpmNumW_ = u * 1.10f;
          cachedBpmNumH_ = u * 0.92f;
          if (SUCCEEDED(bpmLayout_->GetMetrics(&tm))) {
            cachedBpmNumW_ = std::max(u * 0.72f, tm.width);
            cachedBpmNumH_ = std::max(u * 0.80f, tm.height);
          }
          cachedBpmKey_ = bpmKey;
        }
      }
      if (bpmLayout_) {
        float numW = cachedBpmNumW_;
        float numH = cachedBpmNumH_;

        // Accent neon glow behind numerals
        brush->SetColor(ToD2D(accent, 0.34f));
        const float glowPts[4][2] = {{-2.2f, 0.0f}, {2.2f, 0.0f}, {0.0f, -2.2f}, {0.0f, 2.2f}};
        for (int k = 0; k < 4; ++k) {
          ctx.d2d->DrawTextLayout(D2D1::Point2F(curX + glowPts[k][0], readoutTop + glowPts[k][1]),
                                  bpmLayout_.Get(), brush, D2D1_DRAW_TEXT_OPTIONS_NONE);
        }
        // Dark contrast edge + shadow
        brush->SetColor(D2D1::ColorF(10.0f / 255.0f, 8.0f / 255.0f, 22.0f / 255.0f, 0.92f));
        const float darkPts[5][2] = {{-1.4f, 0.0f}, {1.4f, 0.0f}, {0.0f, -1.4f}, {0.0f, 1.4f}, {1.6f, 2.2f}};
        for (int k = 0; k < 5; ++k) {
          ctx.d2d->DrawTextLayout(D2D1::Point2F(curX + darkPts[k][0], readoutTop + darkPts[k][1]),
                                  bpmLayout_.Get(), brush, D2D1_DRAW_TEXT_OPTIONS_NONE);
        }
        brush->SetColor(D2D1::ColorF(0.973f, 0.980f, 0.988f, 1.0f));
        ctx.d2d->DrawTextLayout(D2D1::Point2F(curX, readoutTop), bpmLayout_.Get(), brush,
                                D2D1_DRAW_TEXT_OPTIONS_NONE);

        readoutEndX = curX + numW;
        if (st.showUnit && unitFmt_) {
          float ux = curX + numW + u * 0.09f;
          float uy = readoutTop + numH - u * 0.28f;
          float pipS = std::max(2.6f, u * 0.055f);
          float pipCx = ux + pipS;
          float pipCy = uy + u * 0.12f;
          if (!pipGeo_ || std::abs(cachedPipCx_ - pipCx) > 0.1f ||
              std::abs(cachedPipCy_ - pipCy) > 0.1f || std::abs(cachedPipS_ - pipS) > 0.1f) {
            pipGeo_.Reset();
            std::vector<D2D1_POINT_2F> pip = {
                {pipCx, pipCy - pipS}, {pipCx + pipS, pipCy}, {pipCx, pipCy + pipS}, {pipCx - pipS, pipCy}};
            CreatePolygonGeometry(ctx.d2dFactory, pip, true, pipGeo_);
            cachedPipCx_ = pipCx;
            cachedPipCy_ = pipCy;
            cachedPipS_ = pipS;
          }
          if (pipGeo_) {
            brush->SetColor(ToD2D(accent, 0.96f));
            ctx.d2d->FillGeometry(pipGeo_.Get(), brush);
          }
          brush->SetColor(D2D1::ColorF(10.0f / 255.0f, 8.0f / 255.0f, 22.0f / 255.0f, 0.88f));
          ctx.d2d->DrawText(L"BPM", 3, unitFmt_.Get(),
                            D2D1::RectF(ux + pipS * 2.5f + 1.0f, uy + 1.5f, ux + u * 0.9f + 1.0f, uy + u * 0.34f + 1.5f),
                            brush);
          brush->SetColor(ToD2D(accent, 0.98f));
          ctx.d2d->DrawText(L"BPM", 3, unitFmt_.Get(),
                            D2D1::RectF(ux + pipS * 2.5f, uy, ux + u * 0.9f, uy + u * 0.34f),
                            brush);
          readoutEndX = std::max(readoutEndX, ux + u * 0.66f);
        }
      }
    }

    // 3-segment slanted HR tier meter (.zone-meta)
    if (st.showMeta) {
      float metaAlpha = isStale ? 0.35f : 1.0f;
      float metaY = readoutTop + u * 0.96f;
      float hSize = std::max(8.0f, u * 0.18f);
      float hCx = curX + hSize * 0.5f;
      float hCy = metaY + hSize * 0.5f;
      float barW = std::max(12.0f, u * 0.28f);
      float barH = std::max(5.0f, u * 0.095f);
      float barGap = std::max(4.0f, u * 0.08f);
      float barSkew = barH * 0.40f;
      float bx0 = curX + hSize + barGap;
      float barTop = hCy - barH * 0.5f;

      if (!heartGeo_ || std::abs(cachedMetaU_ - u) > 0.1f ||
          std::abs(cachedMetaCurX_ - curX) > 0.1f || std::abs(cachedMetaTop_ - readoutTop) > 0.1f) {
        heartGeo_.Reset();
        std::vector<D2D1_POINT_2F> heartPts = {
            {hCx, hCy + hSize * 0.45f},
            {hCx - hSize * 0.50f, hCy - hSize * 0.05f},
            {hCx - hSize * 0.45f, hCy - hSize * 0.38f},
            {hCx - hSize * 0.18f, hCy - hSize * 0.46f},
            {hCx, hCy - hSize * 0.22f},
            {hCx + hSize * 0.18f, hCy - hSize * 0.46f},
            {hCx + hSize * 0.45f, hCy - hSize * 0.38f},
            {hCx + hSize * 0.50f, hCy - hSize * 0.05f},
        };
        CreatePolygonGeometry(ctx.d2dFactory, heartPts, true, heartGeo_);

        for (int bi = 0; bi < 3; ++bi) {
          tierBarGeos_[bi].Reset();
          float bx = bx0 + static_cast<float>(bi) * (barW + barGap);
          std::vector<D2D1_POINT_2F> bPts = {
              {bx + barSkew, barTop},
              {bx + barW + barSkew, barTop},
              {bx + barW - barSkew, barTop + barH},
              {bx - barSkew, barTop + barH},
          };
          CreatePolygonGeometry(ctx.d2dFactory, bPts, true, tierBarGeos_[bi]);
        }
        cachedMetaU_ = u;
        cachedMetaCurX_ = curX;
        cachedMetaTop_ = readoutTop;
      }

      if (heartGeo_) {
        brush->SetColor(ToD2D(accent, metaAlpha));
        ctx.d2d->FillGeometry(heartGeo_.Get(), brush);
      }

      int litBars = isStale ? 1 : (hr.tier == HrTier::High ? 3 : (hr.tier == HrTier::Mid ? 2 : 1));
      Rgba barC1 = accent;
      Rgba barC2 = accent;
      Rgba barBorder = MixColor(accent, Rgba{1, 1, 1, 1}, 0.65f);
      if (!isStale && st.zoneColor) {
        if (hr.tier == HrTier::High) {
          barC1 = ParseHexColor("#ff4655");
          barC2 = ParseHexColor("#f43f5e");
          barBorder = ParseHexColor("#ffe4e6");
        } else if (hr.tier == HrTier::Mid) {
          barC1 = ParseHexColor("#f472b6");
          barC2 = ParseHexColor("#e879f9");
          barBorder = ParseHexColor("#fae8ff");
        } else {
          barC1 = ParseHexColor("#38bdf8");
          barC2 = ParseHexColor("#38bdf8");
          barBorder = ParseHexColor("#bae6fd");
        }
      }

      uint64_t barColorKey = (static_cast<uint64_t>(PackRgb(barC1)) << 32) | static_cast<uint64_t>(PackRgb(barC2));
      if (ctx.d2d && (!tierBarGradBrush_ || cachedBarGradKey_ != barColorKey)) {
        tierBarGradBrush_.Reset();
        D2D1_GRADIENT_STOP bStops[2] = {
            {0.0f, ToD2D(barC1, 1.0f)},
            {1.0f, ToD2D(barC2, 1.0f)},
        };
        Microsoft::WRL::ComPtr<ID2D1GradientStopCollection> bgsc;
        if (SUCCEEDED(ctx.d2d->CreateGradientStopCollection(bStops, 2, &bgsc))) {
          ctx.d2d->CreateLinearGradientBrush(
              D2D1::LinearGradientBrushProperties(D2D1::Point2F(bx0, barTop), D2D1::Point2F(bx0 + barW, barTop)),
              bgsc.Get(), &tierBarGradBrush_);
        }
        cachedBarGradKey_ = barColorKey;
      }
      if (tierBarGradBrush_) {
        tierBarGradBrush_->SetOpacity(metaAlpha);
      }

      for (int bi = 0; bi < 3; ++bi) {
        if (!tierBarGeos_[bi]) continue;
        float bx = bx0 + static_cast<float>(bi) * (barW + barGap);
        if (bi < litBars) {
          if (tierBarGradBrush_) {
            tierBarGradBrush_->SetStartPoint(D2D1::Point2F(bx, barTop));
            tierBarGradBrush_->SetEndPoint(D2D1::Point2F(bx + barW, barTop));
            ctx.d2d->FillGeometry(tierBarGeos_[bi].Get(), tierBarGradBrush_.Get());
          } else {
            brush->SetColor(ToD2D(barC1, metaAlpha));
            ctx.d2d->FillGeometry(tierBarGeos_[bi].Get(), brush);
          }
          brush->SetColor(ToD2D(barBorder, metaAlpha));
          ctx.d2d->DrawGeometry(tierBarGeos_[bi].Get(), brush, 1.0f);
        } else {
          brush->SetColor(D2D1::ColorF(1, 1, 1, 0.16f * metaAlpha));
          ctx.d2d->FillGeometry(tierBarGeos_[bi].Get(), brush);
          brush->SetColor(D2D1::ColorF(1, 1, 1, 0.22f * metaAlpha));
          ctx.d2d->DrawGeometry(tierBarGeos_[bi].Get(), brush, 1.0f);
        }
      }
      readoutEndX = std::max(readoutEndX, bx0 + 3.0f * barW + 2.0f * barGap);
    }

    // 3. Horizontal Scrolling ECG Waveform with dashed baseline, left-to-right gradient fade, & diamond head
    if (st.showEcg) {
      float ecgX = readoutEndX + u * 0.20f;
      float ecgW = std::max(60.0f, logicalW - 14.0f - ecgX);
      float ecgH = u * 0.90f;
      float ecgMidY = midY + ecgH * 0.06f;
      float ecgAmp = ecgH * 0.38f;

      // Dashed baseline ruler
      brush->SetColor(ToD2D(accent, 0.22f));
      ctx.d2d->DrawLine(D2D1::Point2F(ecgX, ecgMidY), D2D1::Point2F(ecgX + ecgW, ecgMidY),
                        brush, 1.0f, dashStroke_.Get());

      ecgPts_.resize(PulseModel::kEcgSamples);
      for (size_t i = 0; i < PulseModel::kEcgSamples; ++i) {
        float t = static_cast<float>(i) / static_cast<float>(PulseModel::kEcgSamples - 1);
        float px = ecgX + t * (ecgW - 6.0f);
        float py = ecgMidY - model_.EcgSampleAt(i) * ecgAmp;
        ecgPts_[i] = D2D1::Point2F(px, py);
      }

      uint32_t ecgRgb = PackRgb(accent);
      if (ctx.d2d && (!ecgGradBrush_ || cachedEcgRgb_ != ecgRgb)) {
        ecgGradBrush_.Reset();
        D2D1_GRADIENT_STOP ecgStops[3] = {
            {0.0f, ToD2D(accent, 0.08f)},
            {0.72f, ToD2D(accent, 0.95f)},
            {1.0f, D2D1::ColorF(1.0f, 1.0f, 1.0f, 1.0f)},
        };
        Microsoft::WRL::ComPtr<ID2D1GradientStopCollection> egsc;
        if (SUCCEEDED(ctx.d2d->CreateGradientStopCollection(ecgStops, 3, &egsc))) {
          ctx.d2d->CreateLinearGradientBrush(
              D2D1::LinearGradientBrushProperties(D2D1::Point2F(ecgX, ecgMidY), D2D1::Point2F(ecgX + ecgW, ecgMidY)),
              egsc.Get(), &ecgGradBrush_);
        }
        cachedEcgRgb_ = ecgRgb;
      }
      if (ecgGradBrush_) {
        ecgGradBrush_->SetStartPoint(D2D1::Point2F(ecgX, ecgMidY));
        ecgGradBrush_->SetEndPoint(D2D1::Point2F(ecgX + ecgW, ecgMidY));
      }

      Microsoft::WRL::ComPtr<ID2D1PathGeometry> ecgGeo;
      if (SUCCEEDED(CreatePolygonGeometry(ctx.d2dFactory, ecgPts_, false, ecgGeo))) {
        if (ecgGradBrush_) {
          brush->SetColor(ToD2D(accent, 0.26f));
          ctx.d2d->DrawGeometry(ecgGeo.Get(), brush, 5.2f, roundStroke_.Get());
          ctx.d2d->DrawGeometry(ecgGeo.Get(), ecgGradBrush_.Get(), 2.2f, roundStroke_.Get());
        } else {
          brush->SetColor(ToD2D(accent, 0.96f));
          ctx.d2d->DrawGeometry(ecgGeo.Get(), brush, 2.2f, roundStroke_.Get());
        }
      }

      if (!ecgPts_.empty()) {
        D2D1_POINT_2F head = ecgPts_.back();
        brush->SetColor(ToD2D(accent, 0.42f));
        ctx.d2d->FillEllipse(D2D1::Ellipse(head, 6.0f, 6.0f), brush);
        if (unitSparkGeo_) {
          ctx.d2d->SetTransform(
              D2D1::Matrix3x2F::Translation(head.x, head.y) *
              D2D1::Matrix3x2F::Scale(s, s) * saved);
          brush->SetColor(D2D1::ColorF(1, 1, 1, 0.98f));
          ctx.d2d->FillGeometry(unitSparkGeo_.Get(), brush);
        }
      }
    }

    ctx.d2d->SetTransform(saved);
  }

  const PulseModel& Model() const { return model_; }

  void ReleaseGpuResources() override {
    for (auto& bmp : cloveBitmaps_) bmp.Reset();
    for (auto& bGeo : tierBarGeos_) bGeo.Reset();
    solidBrush_.Reset();
    auraRadBrush_.Reset();
    tierBarGradBrush_.Reset();
    ecgGradBrush_.Reset();
    auraDiaGeo_.Reset();
    pipGeo_.Reset();
    heartGeo_.Reset();
    unitSparkGeo_.Reset();
    bpmLayout_.Reset();
    dashStroke_.Reset();
    roundStroke_.Reset();
    bpmFmt_.Reset();
    unitFmt_.Reset();
    cachedFontSize_ = -1;
    cachedAuraRgb_ = 0xFFFFFFFFu;
    cachedBarGradKey_ = 0xFFFFFFFFFFFFFFFFull;
    cachedEcgRgb_ = 0xFFFFFFFFu;
    cachedBpmKey_.clear();
    cachedAuraDiaR_ = -1.0f;
    cachedPipS_ = -1.0f;
    cachedMetaU_ = -1.0f;
    assetsLoaded_ = false;
  }

 private:
  static uint32_t PackRgb(const Rgba& c) {
    auto ch = [](float v) -> uint32_t {
      return static_cast<uint32_t>(std::clamp(static_cast<int>(std::round(v * 255.0f)), 0, 255));
    };
    return (ch(c.r) << 16) | (ch(c.g) << 8) | ch(c.b);
  }

  static float BaseUnit(const PulseStyleConfig& st) {
    return std::clamp(static_cast<float>(st.fontSize), 36.0f, 110.0f);
  }

  static float EffectiveBgAlpha(const PulseStyleConfig& st) {
    if (st.bgAlpha >= 0) return static_cast<float>(st.bgAlpha) / 100.0f;
    if (st.theme == "glass") return 0.54f;
    if (st.theme == "cyber") return 0.72f;
    if (st.theme == "ecg") return 0.78f;
    if (st.theme == "pixel") return 0.85f;
    return 0.0f;  // neon & ring default pure transparent
  }

  void EnsureResources(const RenderContext& ctx) {
    if (ctx.d2d && !solidBrush_) {
      ctx.d2d->CreateSolidColorBrush(D2D1::ColorF(1, 1, 1, 1), &solidBrush_);
    }
    if (ctx.d2dFactory && !unitSparkGeo_) {
      CreatePolygonGeometry(
          ctx.d2dFactory,
          {{0.0f, -3.6f}, {3.6f, 0.0f}, {0.0f, 3.6f}, {-3.6f, 0.0f}},
          true, unitSparkGeo_);
    }
    int targetFs = std::clamp(model_.Style().fontSize, 36, 110);
    if (ctx.dwrite && (!bpmFmt_ || cachedFontSize_ != targetFs)) {
      bpmFmt_.Reset();
      unitFmt_.Reset();
      float fz = static_cast<float>(targetFs);
      ctx.dwrite->CreateTextFormat(L"Bahnschrift", nullptr, DWRITE_FONT_WEIGHT_BLACK, DWRITE_FONT_STYLE_NORMAL,
                                   DWRITE_FONT_STRETCH_NORMAL, fz, L"zh-CN", &bpmFmt_);
      if (bpmFmt_) {
        bpmFmt_->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
      }
      ctx.dwrite->CreateTextFormat(L"Bahnschrift", nullptr, DWRITE_FONT_WEIGHT_BLACK, DWRITE_FONT_STYLE_NORMAL,
                                   DWRITE_FONT_STRETCH_NORMAL, std::max(10.0f, fz * 0.24f), L"zh-CN", &unitFmt_);
      cachedFontSize_ = targetFs;
    }
    if (ctx.d2dFactory && !dashStroke_) {
      float dashes[2] = {4.0f, 4.0f};
      D2D1_STROKE_STYLE_PROPERTIES props = D2D1::StrokeStyleProperties(
          D2D1_CAP_STYLE_ROUND, D2D1_CAP_STYLE_ROUND, D2D1_CAP_STYLE_ROUND, D2D1_LINE_JOIN_ROUND,
          10.0f, D2D1_DASH_STYLE_CUSTOM, 0.0f);
      ctx.d2dFactory->CreateStrokeStyle(props, dashes, 2, &dashStroke_);
    }
    if (ctx.d2dFactory && !roundStroke_) {
      D2D1_STROKE_STYLE_PROPERTIES props = D2D1::StrokeStyleProperties(
          D2D1_CAP_STYLE_ROUND, D2D1_CAP_STYLE_ROUND, D2D1_CAP_STYLE_ROUND, D2D1_LINE_JOIN_ROUND);
      ctx.d2dFactory->CreateStrokeStyle(props, nullptr, 0, &roundStroke_);
    }
    if (!assetsLoaded_ && ctx.wic && ctx.d2d && !ctx.assetsDir.empty()) {
      assetsLoaded_ = true;
      const wchar_t* names[3] = {L"clove_low.png", L"clove_mid.png", L"clove_high.png"};
      for (int i = 0; i < 3; ++i) {
        std::wstring p = ctx.assetsDir;
        if (!p.empty() && p.back() != L'\\' && p.back() != L'/') p.push_back(L'\\');
        p += names[i];
        LoadWicBitmap(ctx.wic, ctx.d2d, p, cloveBitmaps_[i]);
      }
    }
  }

  static void LoadWicBitmap(
      IWICImagingFactory* wic,
      ID2D1DeviceContext* d2d,
      const std::wstring& path,
      Microsoft::WRL::ComPtr<ID2D1Bitmap>& outBmp) {
    Microsoft::WRL::ComPtr<IWICBitmapDecoder> dec;
    if (FAILED(wic->CreateDecoderFromFilename(path.c_str(), nullptr, GENERIC_READ,
                                              WICDecodeMetadataCacheOnDemand, &dec))) {
      return;
    }
    Microsoft::WRL::ComPtr<IWICBitmapFrameDecode> frame;
    if (FAILED(dec->GetFrame(0, &frame))) return;
    Microsoft::WRL::ComPtr<IWICFormatConverter> conv;
    if (FAILED(wic->CreateFormatConverter(&conv))) return;
    if (FAILED(conv->Initialize(frame.Get(), GUID_WICPixelFormat32bppPBGRA,
                                WICBitmapDitherTypeNone, nullptr, 0.0f, WICBitmapPaletteTypeCustom))) {
      return;
    }
    d2d->CreateBitmapFromWicBitmap(conv.Get(), nullptr, &outBmp);
  }

  PulseModel model_;
  bool assetsLoaded_ = false;
  int cachedFontSize_ = -1;
  uint32_t cachedAuraRgb_ = 0xFFFFFFFFu;
  uint64_t cachedBarGradKey_ = 0xFFFFFFFFFFFFFFFFull;
  uint32_t cachedEcgRgb_ = 0xFFFFFFFFu;
  std::string cachedBpmKey_;
  float cachedBpmNumW_ = 0.0f;
  float cachedBpmNumH_ = 0.0f;
  float cachedAuraDiaCx_ = -1.0f;
  float cachedAuraDiaCy_ = -1.0f;
  float cachedAuraDiaR_ = -1.0f;
  float cachedPipCx_ = -1.0f;
  float cachedPipCy_ = -1.0f;
  float cachedPipS_ = -1.0f;
  float cachedMetaU_ = -1.0f;
  float cachedMetaCurX_ = -1.0f;
  float cachedMetaTop_ = -1.0f;
  std::vector<D2D1_POINT_2F> ecgPts_;
  Microsoft::WRL::ComPtr<ID2D1SolidColorBrush> solidBrush_;
  Microsoft::WRL::ComPtr<ID2D1RadialGradientBrush> auraRadBrush_;
  Microsoft::WRL::ComPtr<ID2D1LinearGradientBrush> tierBarGradBrush_;
  Microsoft::WRL::ComPtr<ID2D1LinearGradientBrush> ecgGradBrush_;
  Microsoft::WRL::ComPtr<ID2D1PathGeometry> auraDiaGeo_;
  Microsoft::WRL::ComPtr<ID2D1PathGeometry> pipGeo_;
  Microsoft::WRL::ComPtr<ID2D1PathGeometry> heartGeo_;
  Microsoft::WRL::ComPtr<ID2D1PathGeometry> tierBarGeos_[3];
  Microsoft::WRL::ComPtr<ID2D1PathGeometry> unitSparkGeo_;
  Microsoft::WRL::ComPtr<IDWriteTextLayout> bpmLayout_;
  Microsoft::WRL::ComPtr<ID2D1Bitmap> cloveBitmaps_[3];
  Microsoft::WRL::ComPtr<ID2D1StrokeStyle> dashStroke_;
  Microsoft::WRL::ComPtr<ID2D1StrokeStyle> roundStroke_;
  Microsoft::WRL::ComPtr<IDWriteTextFormat> bpmFmt_;
  Microsoft::WRL::ComPtr<IDWriteTextFormat> unitFmt_;
};

}  // namespace suite::native
