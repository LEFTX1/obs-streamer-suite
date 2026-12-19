#pragma once

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <string>
#include <vector>

#include "d2d_kit.hpp"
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

  void PrepareFrame(const RenderContext& ctx) override {
    const PulseStyleConfig& st = model_.Style();
    HrVisuals hr = model_.Visuals();
    EnsureResources(ctx);
    if (!ctx.d2d || !ctx.dwrite || !bpmFmt_ || !solidBrush_) return;

    float u = BaseUnit(st);
    Rgba accent = hr.active ? hr.accent : ParseHexColor("#38bdf8");
    bool isStale = model_.Stale() || model_.Bpm() <= 0;
    int targetFs = std::clamp(st.fontSize, 36, 110);
    int keyBpmVal = isStale ? -1 : model_.Bpm();
    uint32_t accentRgb = PackRgb(accent);

    if (!bpmLayout_ || cachedBpmLayoutFs_ != targetFs || cachedBpmLayoutVal_ != keyBpmVal) {
      bpmLayout_.Reset();
      pipGeo_.Reset();
      std::wstring bpmStr = !isStale ? std::to_wstring(model_.Bpm()) : L"--";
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
        cachedBpmLayoutFs_ = targetFs;
        cachedBpmLayoutVal_ = keyBpmVal;
      }
    }
    if (!bpmLayout_) return;

    if (bpmSprite_ && cachedSpriteFs_ == targetFs && cachedSpriteBpm_ == keyBpmVal &&
        cachedSpriteRgb_ == accentRgb && cachedSpriteUnit_ == st.showUnit) {
      return;
    }

    float pad = kSpritePad;
    float numW = cachedBpmNumW_;
    float numH = cachedBpmNumH_;
    float wLog = numW + (st.showUnit ? (u * 0.09f + u * 0.95f) : 0.0f) + pad * 2.0f;
    float hLog = std::max(numH, u * 0.96f) + pad * 2.0f;
    UINT32 pxW = static_cast<UINT32>(std::ceil(wLog * 2.0f));
    UINT32 pxH = static_cast<UINT32>(std::ceil(hLog * 2.0f));
    if (!d2dkit::EnsureTargetBitmap(ctx.d2d, pxW, pxH, cachedSpritePxW_, cachedSpritePxH_, bpmSprite_)) {
      return;
    }
    bpmSpriteW_ = static_cast<float>(pxW) * 0.5f;
    bpmSpriteH_ = static_cast<float>(pxH) * 0.5f;

    if (!bpmFillGrad_ || cachedSpriteRgb_ != accentRgb || cachedSpriteFs_ != targetFs) {
      Rgba botCol = MixColor(accent, Rgba{1.0f, 1.0f, 1.0f, 1.0f}, 0.78f);
      d2dkit::MakeLinearGrad(
          ctx.d2d, D2D1::Point2F(0, pad), D2D1::Point2F(0, pad + numH),
          {{0.0f, D2D1::ColorF(0.99f, 0.995f, 1.0f, 1.0f)}, {1.0f, ToD2D(botCol, 1.0f)}},
          bpmFillGrad_);
    }

    float pipS = std::max(2.6f, u * 0.055f);
    float localUx = pad + numW + u * 0.09f;
    float localUy = pad + numH - u * 0.28f;
    float pipCx = localUx + pipS;
    float pipCy = localUy + u * 0.12f;
    if (st.showUnit && (!pipGeo_ || std::abs(cachedPipCx_ - pipCx) > 0.1f ||
                        std::abs(cachedPipCy_ - pipCy) > 0.1f || std::abs(cachedPipS_ - pipS) > 0.1f)) {
      pipGeo_.Reset();
      std::vector<D2D1_POINT_2F> pip = {
          {pipCx, pipCy - pipS}, {pipCx + pipS, pipCy}, {pipCx, pipCy + pipS}, {pipCx - pipS, pipCy}};
      CreatePolygonGeometry(ctx.d2dFactory, pip, true, pipGeo_);
      cachedPipCx_ = pipCx;
      cachedPipCy_ = pipCy;
      cachedPipS_ = pipS;
    }

    ID2D1SolidColorBrush* brush = solidBrush_.Get();
    ctx.d2d->SetTarget(bpmSprite_.Get());
    ctx.d2d->BeginDraw();
    ctx.d2d->SetPrimitiveBlend(D2D1_PRIMITIVE_BLEND_SOURCE_OVER);
    ctx.d2d->SetTransform(D2D1::Matrix3x2F::Scale(2.0f, 2.0f));
    ctx.d2d->Clear(D2D1::ColorF(0.0f, 0.0f, 0.0f, 0.0f));

    brush->SetColor(ToD2D(accent, 0.36f));
    const float glowPts[8][2] = {
        {-2.8f, 0.0f}, {2.8f, 0.0f}, {0.0f, -2.8f}, {0.0f, 2.8f},
        {-2.0f, -2.0f}, {2.0f, -2.0f}, {-2.0f, 2.0f}, {2.0f, 2.0f}};
    for (int k = 0; k < 8; ++k) {
      ctx.d2d->DrawTextLayout(D2D1::Point2F(pad + glowPts[k][0], pad + glowPts[k][1]),
                              bpmLayout_.Get(), brush, D2D1_DRAW_TEXT_OPTIONS_NONE);
    }
    brush->SetColor(d2dkit::DesignColor(design::kShadowRgb, 0.85f));
    ctx.d2d->DrawTextLayout(D2D1::Point2F(pad + design::kBpmShadowDx, pad + design::kBpmShadowDy),
                            bpmLayout_.Get(), brush, D2D1_DRAW_TEXT_OPTIONS_NONE);
    brush->SetColor(D2D1::ColorF(8.0f / 255.0f, 6.0f / 255.0f, 18.0f / 255.0f, 0.94f));
    const float darkPts[5][2] = {{-1.4f, 0.0f}, {1.4f, 0.0f}, {0.0f, -1.4f}, {0.0f, 1.4f}, {1.6f, 2.3f}};
    for (int k = 0; k < 5; ++k) {
      ctx.d2d->DrawTextLayout(D2D1::Point2F(pad + darkPts[k][0], pad + darkPts[k][1]),
                              bpmLayout_.Get(), brush, D2D1_DRAW_TEXT_OPTIONS_NONE);
    }
    brush->SetColor(D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.26f));
    ctx.d2d->DrawTextLayout(D2D1::Point2F(pad, pad - 0.7f), bpmLayout_.Get(), brush,
                            D2D1_DRAW_TEXT_OPTIONS_NONE);
    if (bpmFillGrad_) {
      bpmFillGrad_->SetStartPoint(D2D1::Point2F(0, pad));
      bpmFillGrad_->SetEndPoint(D2D1::Point2F(0, pad + numH));
      ctx.d2d->DrawTextLayout(D2D1::Point2F(pad, pad), bpmLayout_.Get(), bpmFillGrad_.Get(),
                              D2D1_DRAW_TEXT_OPTIONS_NONE);
    } else {
      brush->SetColor(D2D1::ColorF(0.98f, 0.99f, 1.0f, 1.0f));
      ctx.d2d->DrawTextLayout(D2D1::Point2F(pad, pad), bpmLayout_.Get(), brush,
                              D2D1_DRAW_TEXT_OPTIONS_NONE);
    }

    if (st.showUnit && unitLayout_) {
      if (pipGeo_) {
        brush->SetColor(ToD2D(accent, 0.98f));
        ctx.d2d->FillGeometry(pipGeo_.Get(), brush);
      }
      brush->SetColor(D2D1::ColorF(8.0f / 255.0f, 6.0f / 255.0f, 18.0f / 255.0f, 0.90f));
      ctx.d2d->DrawTextLayout(D2D1::Point2F(localUx + pipS * 2.5f + 1.0f, localUy + 1.5f), unitLayout_.Get(),
                              brush, D2D1_DRAW_TEXT_OPTIONS_NONE);
      brush->SetColor(ToD2D(accent, 0.98f));
      ctx.d2d->DrawTextLayout(D2D1::Point2F(localUx + pipS * 2.5f, localUy), unitLayout_.Get(),
                              brush, D2D1_DRAW_TEXT_OPTIONS_NONE);
    }

    ctx.d2d->EndDraw();
    ctx.d2d->SetTarget(nullptr);

    cachedSpriteFs_ = targetFs;
    cachedSpriteBpm_ = keyBpmVal;
    cachedSpriteRgb_ = accentRgb;
    cachedSpriteUnit_ = st.showUnit;
  }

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

      // Radial neon aura (cached radial gradient brush, volumetric ADD pulsing with heartbeat)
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
      ctx.d2d->SetPrimitiveBlend(D2D1_PRIMITIVE_BLEND_ADD);
      if (auraRadBrush_) {
        auraRadBrush_->SetCenter(D2D1::Point2F(cx, cy));
        auraRadBrush_->SetRadiusX(auraRad);
        auraRadBrush_->SetRadiusY(auraRad);
        auraRadBrush_->SetOpacity(std::min(1.0f, (0.38f + beatPulse * 0.22f) / 0.90f));
        ctx.d2d->FillEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), auraRad, auraRad), auraRadBrush_.Get());
      }

      // Rotating dashed diamond aura ring (#clove-aura-ring) + dual lub-dub shockwave rings + orbiting plasma motes
      float tierOpacity = (hr.tier == HrTier::High && !isStale)
                              ? 0.68f
                              : ((hr.tier == HrTier::Mid && !isStale) ? 0.44f : 0.22f);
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

      if (!isStale) {
        double bp = model_.BeatPhase();
        auto drawShockRing = [&](double startP, double durP, float baseR, float spanR, float maxAlpha, float maxW) {
          if (bp < startP || bp >= startP + durP) return;
          float swT = static_cast<float>((bp - startP) / durP);
          float swE = 1.0f - (1.0f - swT) * (1.0f - swT);
          float swR = slotW * (baseR + spanR * swE);
          float swFade = (1.0f - swT) * (1.0f - swT);
          brush->SetColor(ToD2D(accent, maxAlpha * 0.36f * swFade));
          ctx.d2d->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), swR, swR), brush, maxW * 2.4f);
          brush->SetColor(ToD2D(MixColor(accent, Rgba{1.0f, 1.0f, 1.0f, 1.0f}, 0.44f), maxAlpha * swFade));
          ctx.d2d->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), swR, swR), brush, maxW * (1.0f - 0.45f * swT));
        };
        drawShockRing(0.20, 0.54, 0.34f, 0.36f, 0.68f, 2.0f);  // Lub shockwave
        drawShockRing(0.38, 0.50, 0.31f, 0.28f, 0.44f, 1.6f);  // Dub echo wave
      }

      double rotSpeed = (hr.tier == HrTier::High && !isStale) ? 28.0 : ((hr.tier == HrTier::Mid && !isStale) ? 18.0 : 12.0);
      float rotAngle = static_cast<float>(std::fmod(ctx.nowSec * rotSpeed, 360.0));
      D2D1_MATRIX_3X2_F auraMat =
          D2D1::Matrix3x2F::Rotation(rotAngle, D2D1::Point2F(cx, cy)) *
          D2D1::Matrix3x2F::Scale(s, s) * saved;
      ctx.d2d->SetTransform(auraMat);
      brush->SetColor(ToD2D(accent, tierOpacity));
      ctx.d2d->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), ringR, ringR), brush, 1.7f, dashStroke_.Get());
      if (auraDiaGeo_) {
        float counterAngle = -static_cast<float>(std::fmod(ctx.nowSec * (rotSpeed * 0.72), 360.0));
        D2D1_MATRIX_3X2_F diaMat =
            D2D1::Matrix3x2F::Scale(auraScale, auraScale, D2D1::Point2F(cx, cy)) *
            D2D1::Matrix3x2F::Rotation(counterAngle, D2D1::Point2F(cx, cy)) *
            D2D1::Matrix3x2F::Scale(s, s) * saved;
        ctx.d2d->SetTransform(diaMat);
        brush->SetColor(ToD2D(accent, tierOpacity * 0.68f));
        ctx.d2d->DrawGeometry(auraDiaGeo_.Get(), brush, 1.2f);
      }

      // 6 orbiting bio-plasma motes around Clove (zero allocation, additive glowing cores)
      ctx.d2d->SetTransform(D2D1::Matrix3x2F::Scale(s, s) * saved);
      double moteSpeed = (hr.tier == HrTier::High && !isStale) ? 2.8 : ((hr.tier == HrTier::Mid && !isStale) ? 1.8 : 1.0);
      for (int mi = 0; mi < 6; ++mi) {
        float phase = static_cast<float>(ctx.nowSec * moteSpeed * (mi % 2 == 0 ? 1.0 : -0.82) + static_cast<double>(mi) * 1.0471975);
        float rx = slotW * (0.43f + 0.04f * static_cast<float>(mi % 3)) * (1.0f + 0.06f * beatPulse);
        float ry = slotH * (0.37f + 0.03f * static_cast<float>((mi + 1) % 3)) * (1.0f + 0.06f * beatPulse);
        float mx = cx + std::cos(phase) * rx;
        float my = cy + std::sin(phase) * ry;
        float mOp = (isStale ? 0.35f : 0.78f) * (0.55f + 0.45f * std::sin(phase * 2.0f));
        brush->SetColor(ToD2D(accent, mOp * 0.45f));
        ctx.d2d->FillEllipse(D2D1::Ellipse(D2D1::Point2F(mx, my), 3.6f, 3.6f), brush);
        brush->SetColor(D2D1::ColorF(1, 1, 1, mOp));
        ctx.d2d->FillEllipse(D2D1::Ellipse(D2D1::Point2F(mx, my), 1.5f, 1.5f), brush);
      }

      // 3D tilted holographic orbital ring + orbiting photon bead
      {
        float orbRx = slotW * design::kCloveOrbitRxRatio * auraScale;
        float orbRy = slotH * design::kCloveOrbitRyRatio * auraScale;
        D2D1_MATRIX_3X2_F orbMat =
            D2D1::Matrix3x2F::Rotation(design::kCloveOrbitTiltDeg, D2D1::Point2F(cx, cy)) *
            D2D1::Matrix3x2F::Scale(s, s) * saved;
        ctx.d2d->SetTransform(orbMat);
        brush->SetColor(ToD2D(accent, tierOpacity * 0.56f));
        ctx.d2d->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), orbRx, orbRy), brush, 1.25f);
        float orbAng = static_cast<float>(ctx.nowSec * 2.2);
        float bxOrb = cx + std::cos(orbAng) * orbRx;
        float byOrb = cy + std::sin(orbAng) * orbRy;
        brush->SetColor(ToD2D(accent, tierOpacity * 0.65f));
        ctx.d2d->FillEllipse(D2D1::Ellipse(D2D1::Point2F(bxOrb, byOrb), 4.6f, 4.6f), brush);
        brush->SetColor(D2D1::ColorF(1.0f, 1.0f, 1.0f, std::min(1.0f, tierOpacity * 1.15f)));
        ctx.d2d->FillEllipse(D2D1::Ellipse(D2D1::Point2F(bxOrb, byOrb), 2.1f, 2.1f), brush);
        ctx.d2d->SetTransform(D2D1::Matrix3x2F::Scale(s, s) * saved);
      }
      ctx.d2d->SetPrimitiveBlend(D2D1_PRIMITIVE_BLEND_SOURCE_OVER);

      if (st.theme == "ring") {
        float arcR = slotW * 0.45f;
        brush->SetColor(D2D1::ColorF(1, 1, 1, 0.16f));
        ctx.d2d->SetTransform(D2D1::Matrix3x2F::Scale(s, s) * saved);
        ctx.d2d->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), arcR, arcR), brush, 4.2f);
        if (ctx.d2dFactory &&
            (!arcGeo_ || cachedArcBpm_ != model_.Bpm() || cachedArcStale_ != isStale ||
             std::abs(cachedArcCx_ - cx) > 0.1f || std::abs(cachedArcCy_ - cy) > 0.1f ||
             std::abs(cachedArcR_ - arcR) > 0.1f)) {
          arcGeo_.Reset();
          float pct = isStale ? 0.22f : std::clamp((static_cast<float>(model_.Bpm()) - 40.0f) / 160.0f, 0.06f, 1.0f);
          float sweepDeg = pct * 359.0f;
          float a0 = -90.0f * 3.14159265f / 180.0f;
          float a1 = (-90.0f + sweepDeg) * 3.14159265f / 180.0f;
          std::vector<D2D1_POINT_2F> arcPts;
          int segs = std::max(8, static_cast<int>(std::round(pct * 40.0f)));
          arcPts.reserve(static_cast<size_t>(segs + 1));
          for (int k = 0; k <= segs; ++k) {
            float ang = a0 + (a1 - a0) * (static_cast<float>(k) / static_cast<float>(segs));
            arcPts.push_back(D2D1::Point2F(cx + std::cos(ang) * arcR, cy + std::sin(ang) * arcR));
          }
          CreatePolygonGeometry(ctx.d2dFactory, arcPts, false, arcGeo_);
          cachedArcBpm_ = model_.Bpm();
          cachedArcStale_ = isStale;
          cachedArcCx_ = cx;
          cachedArcCy_ = cy;
          cachedArcR_ = arcR;
        }
        if (arcGeo_) {
          brush->SetColor(ToD2D(accent, 0.96f));
          ctx.d2d->DrawGeometry(arcGeo_.Get(), brush, 4.2f, roundStroke_.Get());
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
        ctx.d2d->DrawBitmap(bmp, dst, 1.0f, D2D1_INTERPOLATION_MODE_LINEAR);
      } else {
        brush->SetColor(ToD2D(accent, 0.9f));
        ctx.d2d->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), slotW * 0.36f, slotW * 0.36f), brush, 3.0f);
      }

      ctx.d2d->SetTransform(D2D1::Matrix3x2F::Scale(s, s) * saved);
      curX += slotW + u * 0.20f;
    }

    // 2. Center Readout: pre-baked 2x supersampled luminous BPM + Unit sprite (single DrawBitmap)
    float readoutTop = midY - (st.showMeta ? u * 0.56f : u * 0.44f);
    float readoutEndX = curX + u * 0.85f;
    if (bpmSprite_) {
      float numW = cachedBpmNumW_;
      float numH = cachedBpmNumH_;
      float pad = kSpritePad;
      if (!isStale && beatPulse > 0.02f) {
        float ts = 1.0f + 0.022f * std::min(1.0f, beatPulse);
        ctx.d2d->SetTransform(
            D2D1::Matrix3x2F::Scale(ts, ts, D2D1::Point2F(curX + numW * 0.45f, readoutTop + numH * 0.5f)) *
            D2D1::Matrix3x2F::Scale(s, s) * saved);
      }
      ctx.d2d->DrawBitmap(
          bpmSprite_.Get(),
          D2D1::RectF(curX - pad, readoutTop - pad, curX - pad + bpmSpriteW_, readoutTop - pad + bpmSpriteH_),
          1.0f, D2D1_INTERPOLATION_MODE_LINEAR);
      ctx.d2d->SetTransform(D2D1::Matrix3x2F::Scale(s, s) * saved);
      readoutEndX = curX + numW;
      if (st.showUnit) {
        readoutEndX = std::max(readoutEndX, curX + numW + u * 0.09f + u * 0.66f);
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
        if (!isStale && beatPulse > 0.01f) {
          float hs = 1.0f + 0.14f * beatPulse;
          ctx.d2d->SetTransform(
              D2D1::Matrix3x2F::Scale(hs, hs, D2D1::Point2F(hCx, hCy)) *
              D2D1::Matrix3x2F::Scale(s, s) * saved);
        }
        brush->SetColor(ToD2D(accent, metaAlpha));
        ctx.d2d->FillGeometry(heartGeo_.Get(), brush);
        ctx.d2d->SetTransform(D2D1::Matrix3x2F::Scale(s, s) * saved);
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
        d2dkit::MakeLinearGrad(ctx.d2d, D2D1::Point2F(bx0, barTop), D2D1::Point2F(bx0 + barW, barTop),
                               {{0.0f, ToD2D(barC1, 1.0f)}, {1.0f, ToD2D(barC2, 1.0f)}}, tierBarGradBrush_);
        cachedBarGradKey_ = barColorKey;
      }
      if (tierBarGradBrush_) {
        tierBarGradBrush_->SetOpacity(metaAlpha);
      }

      for (int bi = 0; bi < 3; ++bi) {
        if (!tierBarGeos_[bi]) continue;
        float bx = bx0 + static_cast<float>(bi) * (barW + barGap);
        if (bi < litBars) {
          ctx.d2d->SetTransform(D2D1::Matrix3x2F::Translation(1.2f, 1.8f) * D2D1::Matrix3x2F::Scale(s, s) * saved);
          brush->SetColor(D2D1::ColorF(2.0f / 255.0f, 4.0f / 255.0f, 12.0f / 255.0f, 0.55f * metaAlpha));
          ctx.d2d->FillGeometry(tierBarGeos_[bi].Get(), brush);
          ctx.d2d->SetTransform(D2D1::Matrix3x2F::Scale(s, s) * saved);

          brush->SetColor(ToD2D(barC1, 0.24f * metaAlpha));
          ctx.d2d->DrawGeometry(tierBarGeos_[bi].Get(), brush, 3.6f, roundStroke_.Get());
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
          brush->SetColor(D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.55f * metaAlpha));
          ctx.d2d->DrawLine(D2D1::Point2F(bx + barSkew, barTop + 0.6f),
                            D2D1::Point2F(bx + barW + barSkew - 1.0f, barTop + 0.6f), brush, 1.0f);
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

      uint64_t ecgRev = model_.EcgRevision();
      bool needEcgGeo = (!ecgGeo_ ||
                         cachedEcgRev_ != ecgRev ||
                         std::abs(cachedEcgX_ - ecgX) > 0.1f ||
                         std::abs(cachedEcgW_ - ecgW) > 0.1f ||
                         std::abs(cachedEcgMidY_ - ecgMidY) > 0.1f ||
                         std::abs(cachedEcgAmp_ - ecgAmp) > 0.1f);
      if (needEcgGeo && ctx.d2dFactory) {
        ecgGeo_.Reset();
        ecgAreaGeo_.Reset();
        ecgPts_.resize(PulseModel::kEcgSamples);
        for (size_t i = 0; i < PulseModel::kEcgSamples; ++i) {
          float t = static_cast<float>(i) / static_cast<float>(PulseModel::kEcgSamples - 1);
          float px = ecgX + t * (ecgW - 6.0f);
          float py = ecgMidY - model_.EcgSampleAt(i) * ecgAmp;
          ecgPts_[i] = D2D1::Point2F(px, py);
        }
        CreatePolygonGeometry(ctx.d2dFactory, ecgPts_, false, ecgGeo_);
        cachedEcgHead_ = ecgPts_.empty() ? D2D1::Point2F(ecgX, ecgMidY) : ecgPts_.back();
        if (ecgPts_.size() >= 2) {
          std::vector<D2D1_POINT_2F> areaPts = ecgPts_;
          areaPts.push_back(D2D1::Point2F(cachedEcgHead_.x, ecgMidY));
          areaPts.push_back(D2D1::Point2F(ecgX, ecgMidY));
          CreatePolygonGeometry(ctx.d2dFactory, areaPts, true, ecgAreaGeo_);
        }
        cachedEcgRev_ = ecgRev;
        cachedEcgX_ = ecgX;
        cachedEcgW_ = ecgW;
        cachedEcgMidY_ = ecgMidY;
        cachedEcgAmp_ = ecgAmp;
      }

      uint32_t ecgRgb = PackRgb(accent);
      if (ctx.d2d && (!ecgGradBrush_ || !ecgAreaBrush_ || cachedEcgRgb_ != ecgRgb)) {
        d2dkit::MakeLinearGrad(
            ctx.d2d, D2D1::Point2F(ecgX, ecgMidY), D2D1::Point2F(ecgX + ecgW, ecgMidY),
            {{0.00f, ToD2D(accent, 0.04f)}, {0.55f, ToD2D(accent, 0.70f)},
             {0.88f, ToD2D(accent, 1.00f)}, {1.00f, D2D1::ColorF(1.0f, 1.0f, 1.0f, 1.0f)}},
            ecgGradBrush_);
        d2dkit::MakeLinearGrad(
            ctx.d2d, D2D1::Point2F(0.0f, ecgMidY - ecgAmp), D2D1::Point2F(0.0f, ecgMidY),
            {{0.00f, ToD2D(accent, design::kEcgAreaTopAlpha)}, {1.00f, ToD2D(accent, 0.00f)}},
            ecgAreaBrush_);
        cachedEcgRgb_ = ecgRgb;
      }
      if (ecgGradBrush_) {
        ecgGradBrush_->SetStartPoint(D2D1::Point2F(ecgX, ecgMidY));
        ecgGradBrush_->SetEndPoint(D2D1::Point2F(ecgX + ecgW, ecgMidY));
      }
      if (ecgAreaBrush_) {
        ecgAreaBrush_->SetStartPoint(D2D1::Point2F(0.0f, ecgMidY - ecgAmp));
        ecgAreaBrush_->SetEndPoint(D2D1::Point2F(0.0f, ecgMidY));
      }

      ID2D1StrokeStyle* glowStroke = bevelStroke_ ? bevelStroke_.Get() : roundStroke_.Get();
      ctx.d2d->SetPrimitiveBlend(D2D1_PRIMITIVE_BLEND_ADD);
      if (ecgAreaGeo_ && ecgAreaBrush_) {
        ctx.d2d->FillGeometry(ecgAreaGeo_.Get(), ecgAreaBrush_.Get());
      }
      if (ecgGeo_) {
        if (ecgGradBrush_) {
          // 1:1 with widgets.js drawEcgFrame: all 3 glow/core passes use strokeGrad so left tail fades smoothly
          ecgGradBrush_->SetOpacity(0.16f);
          ctx.d2d->DrawGeometry(ecgGeo_.Get(), ecgGradBrush_.Get(), 10.5f, glowStroke);
          ecgGradBrush_->SetOpacity(0.36f);
          ctx.d2d->DrawGeometry(ecgGeo_.Get(), ecgGradBrush_.Get(), 4.8f, glowStroke);
          ecgGradBrush_->SetOpacity(1.0f);
          ctx.d2d->DrawGeometry(ecgGeo_.Get(), ecgGradBrush_.Get(), 2.3f, roundStroke_.Get());
        } else {
          brush->SetColor(ToD2D(accent, 0.96f));
          ctx.d2d->DrawGeometry(ecgGeo_.Get(), brush, 2.3f, roundStroke_.Get());
        }
      }

      {
        D2D1_POINT_2F head = cachedEcgHead_;
        if (ctx.d2d && (!sparkGlowBrush_ || cachedSparkRgb_ != ecgRgb)) {
          sparkGlowBrush_.Reset();
          D2D1_GRADIENT_STOP sStops[3] = {
              {0.00f, D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.95f)},
              {0.40f, ToD2D(accent, 0.65f)},
              {1.00f, ToD2D(accent, 0.00f)},
          };
          Microsoft::WRL::ComPtr<ID2D1GradientStopCollection> sgsc;
          if (SUCCEEDED(ctx.d2d->CreateGradientStopCollection(sStops, 3, &sgsc))) {
            ctx.d2d->CreateRadialGradientBrush(
                D2D1::RadialGradientBrushProperties(head, D2D1::Point2F(0, 0), 11.5f, 11.5f),
                sgsc.Get(), &sparkGlowBrush_);
          }
          cachedSparkRgb_ = ecgRgb;
        }
        float sparkR = 11.5f * (1.0f + 0.30f * beatPulse);
        if (sparkGlowBrush_) {
          sparkGlowBrush_->SetCenter(head);
          sparkGlowBrush_->SetRadiusX(sparkR);
          sparkGlowBrush_->SetRadiusY(sparkR);
          ctx.d2d->FillEllipse(D2D1::Ellipse(head, sparkR, sparkR), sparkGlowBrush_.Get());
        } else {
          brush->SetColor(ToD2D(accent, 0.46f));
          ctx.d2d->FillEllipse(D2D1::Ellipse(head, 6.4f, 6.4f), brush);
        }
        // Star lens-flare spikes on the active ECG tracer tip
        float flH = 10.5f + 3.5f * beatPulse;
        float flV = 6.5f + 2.5f * beatPulse;
        brush->SetColor(D2D1::ColorF(1, 1, 1, 0.72f + 0.28f * std::min(1.0f, beatPulse)));
        ctx.d2d->DrawLine(D2D1::Point2F(head.x - flH, head.y), D2D1::Point2F(head.x + flH, head.y),
                          brush, 1.15f, roundStroke_.Get());
        ctx.d2d->DrawLine(D2D1::Point2F(head.x, head.y - flV), D2D1::Point2F(head.x, head.y + flV),
                          brush, 1.15f, roundStroke_.Get());
        ctx.d2d->SetPrimitiveBlend(D2D1_PRIMITIVE_BLEND_SOURCE_OVER);

        if (unitSparkGeo_) {
          float spScale = 1.0f + 0.25f * beatPulse;
          ctx.d2d->SetTransform(
              D2D1::Matrix3x2F::Scale(spScale, spScale) *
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
    sparkGlowBrush_.Reset();
    tierBarGradBrush_.Reset();
    ecgGradBrush_.Reset();
    ecgAreaBrush_.Reset();
    auraDiaGeo_.Reset();
    arcGeo_.Reset();
    ecgGeo_.Reset();
    ecgAreaGeo_.Reset();
    pipGeo_.Reset();
    heartGeo_.Reset();
    unitSparkGeo_.Reset();
    bpmLayout_.Reset();
    unitLayout_.Reset();
    bpmSprite_.Reset();
    bpmFillGrad_.Reset();
    dashStroke_.Reset();
    roundStroke_.Reset();
    bevelStroke_.Reset();
    bpmFmt_.Reset();
    unitFmt_.Reset();
    cachedFontSize_ = -1;
    cachedBpmLayoutFs_ = -1;
    cachedBpmLayoutVal_ = -999;
    cachedSpriteFs_ = -1;
    cachedSpriteBpm_ = -999;
    cachedSpriteRgb_ = 0xFFFFFFFFu;
    cachedSpritePxW_ = 0;
    cachedSpritePxH_ = 0;
    cachedAuraRgb_ = 0xFFFFFFFFu;
    cachedSparkRgb_ = 0xFFFFFFFFu;
    cachedBarGradKey_ = 0xFFFFFFFFFFFFFFFFull;
    cachedEcgRgb_ = 0xFFFFFFFFu;
    cachedEcgRev_ = 0;
    cachedArcBpm_ = -999;
    cachedAuraDiaR_ = -1.0f;
    cachedPipS_ = -1.0f;
    cachedMetaU_ = -1.0f;
    assetsLoaded_ = false;
  }

 private:
  static uint32_t PackRgb(const Rgba& c) { return d2dkit::PackRgb(c); }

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
    if (ctx.dwrite && (!bpmFmt_ || !unitLayout_ || cachedFontSize_ != targetFs)) {
      bpmFmt_.Reset();
      unitFmt_.Reset();
      unitLayout_.Reset();
      float fz = static_cast<float>(targetFs);
      ctx.dwrite->CreateTextFormat(L"Bahnschrift", nullptr, DWRITE_FONT_WEIGHT_BLACK, DWRITE_FONT_STYLE_NORMAL,
                                   DWRITE_FONT_STRETCH_NORMAL, fz, L"zh-CN", &bpmFmt_);
      if (bpmFmt_) {
        bpmFmt_->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
      }
      ctx.dwrite->CreateTextFormat(L"Bahnschrift", nullptr, DWRITE_FONT_WEIGHT_BLACK, DWRITE_FONT_STYLE_NORMAL,
                                   DWRITE_FONT_STRETCH_NORMAL, std::max(10.0f, fz * 0.24f), L"zh-CN", &unitFmt_);
      if (unitFmt_) {
        ctx.dwrite->CreateTextLayout(L"BPM", 3, unitFmt_.Get(), fz * 0.9f, fz * 0.34f, &unitLayout_);
      }
      cachedFontSize_ = targetFs;
    }
    if (ctx.d2dFactory && !dashStroke_) {
      float dashes[2] = {4.0f, 4.0f};
      d2dkit::MakeStrokeStyle(ctx.d2dFactory, D2D1_CAP_STYLE_ROUND, D2D1_LINE_JOIN_ROUND, dashes, 2, dashStroke_);
    }
    if (ctx.d2dFactory && !roundStroke_) {
      d2dkit::MakeStrokeStyle(ctx.d2dFactory, D2D1_CAP_STYLE_ROUND, D2D1_LINE_JOIN_ROUND, nullptr, 0, roundStroke_);
    }
    if (ctx.d2dFactory && !bevelStroke_) {
      d2dkit::MakeStrokeStyle(ctx.d2dFactory, D2D1_CAP_STYLE_ROUND, D2D1_LINE_JOIN_BEVEL, nullptr, 0, bevelStroke_);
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

  static constexpr float kSpritePad = 10.0f;
  PulseModel model_;
  bool assetsLoaded_ = false;
  int cachedFontSize_ = -1;
  int cachedBpmLayoutFs_ = -1;
  int cachedBpmLayoutVal_ = -999;
  int cachedSpriteFs_ = -1;
  int cachedSpriteBpm_ = -999;
  uint32_t cachedSpriteRgb_ = 0xFFFFFFFFu;
  bool cachedSpriteUnit_ = true;
  UINT32 cachedSpritePxW_ = 0;
  UINT32 cachedSpritePxH_ = 0;
  float bpmSpriteW_ = 0.0f;
  float bpmSpriteH_ = 0.0f;
  uint32_t cachedAuraRgb_ = 0xFFFFFFFFu;
  uint32_t cachedSparkRgb_ = 0xFFFFFFFFu;
  uint64_t cachedBarGradKey_ = 0xFFFFFFFFFFFFFFFFull;
  uint32_t cachedEcgRgb_ = 0xFFFFFFFFu;
  uint64_t cachedEcgRev_ = 0;
  float cachedEcgX_ = -1.0f;
  float cachedEcgW_ = -1.0f;
  float cachedEcgMidY_ = -1.0f;
  float cachedEcgAmp_ = -1.0f;
  D2D1_POINT_2F cachedEcgHead_{};
  int cachedArcBpm_ = -999;
  bool cachedArcStale_ = true;
  float cachedArcCx_ = -1.0f;
  float cachedArcCy_ = -1.0f;
  float cachedArcR_ = -1.0f;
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
  Microsoft::WRL::ComPtr<ID2D1RadialGradientBrush> sparkGlowBrush_;
  Microsoft::WRL::ComPtr<ID2D1LinearGradientBrush> tierBarGradBrush_;
  Microsoft::WRL::ComPtr<ID2D1LinearGradientBrush> ecgGradBrush_;
  Microsoft::WRL::ComPtr<ID2D1LinearGradientBrush> ecgAreaBrush_;
  Microsoft::WRL::ComPtr<ID2D1PathGeometry> auraDiaGeo_;
  Microsoft::WRL::ComPtr<ID2D1PathGeometry> arcGeo_;
  Microsoft::WRL::ComPtr<ID2D1PathGeometry> ecgGeo_;
  Microsoft::WRL::ComPtr<ID2D1PathGeometry> ecgAreaGeo_;
  Microsoft::WRL::ComPtr<ID2D1PathGeometry> pipGeo_;
  Microsoft::WRL::ComPtr<ID2D1PathGeometry> heartGeo_;
  Microsoft::WRL::ComPtr<ID2D1PathGeometry> tierBarGeos_[3];
  Microsoft::WRL::ComPtr<ID2D1PathGeometry> unitSparkGeo_;
  Microsoft::WRL::ComPtr<IDWriteTextLayout> bpmLayout_;
  Microsoft::WRL::ComPtr<IDWriteTextLayout> unitLayout_;
  Microsoft::WRL::ComPtr<ID2D1Bitmap1> bpmSprite_;
  Microsoft::WRL::ComPtr<ID2D1LinearGradientBrush> bpmFillGrad_;
  Microsoft::WRL::ComPtr<ID2D1Bitmap> cloveBitmaps_[3];
  Microsoft::WRL::ComPtr<ID2D1StrokeStyle> dashStroke_;
  Microsoft::WRL::ComPtr<ID2D1StrokeStyle> roundStroke_;
  Microsoft::WRL::ComPtr<ID2D1StrokeStyle> bevelStroke_;
  Microsoft::WRL::ComPtr<IDWriteTextFormat> bpmFmt_;
  Microsoft::WRL::ComPtr<IDWriteTextFormat> unitFmt_;
};

}  // namespace suite::native
