#pragma once

#include <algorithm>
#include <cstdio>
#include <string>
#include <vector>

#include "module_interface.hpp"
#include "suite/gear_model.hpp"
#include "suite/theme_palette.hpp"

namespace suite::native {

class GearCarouselModule : public IOverlayModule {
 public:
  const char* Name() const override { return "gear"; }

  void OnMessage(const JsonValue& msg, double /*nowSec*/) override {
    std::string t = msg.GetString("type");
    if (t == "gear_config") {
      model_.ApplyConfigJson(msg);
    } else if (t == "input_event" || t == "input_status") {
      int kps = msg.Has("kps") ? msg.GetInt("kps", 0) : (msg.Find("status") ? msg.Find("status")->GetInt("kps", 0) : 0);
      model_.ObservePeaks(lastBpm_, lastStale_, kps);
    } else if (msg.Has("bpm") || msg.Has("heart_rate")) {
      int b = msg.Has("bpm") ? msg.GetInt("bpm", 0) : msg.GetInt("heart_rate", 0);
      bool stale = msg.GetBool("stale", b <= 0);
      lastBpm_ = b;
      lastStale_ = stale;
      model_.ObservePeaks(b, stale, 0);
    }
  }

  bool Tick(double nowSec) override { return model_.Tick(nowSec); }

  D2D1_SIZE_F MeasurePreferredSize() const override {
    float s = static_cast<float>(model_.Config().scale) / 100.0f;
    float w = static_cast<float>(model_.Config().width);
    float baseH = (model_.Config().displayMode == "card") ? 172.0f : 52.0f;
    return D2D1::SizeF(std::round(w * s), std::round(baseH * s));
  }

  void Render(const RenderContext& ctx) override {
    const GearConfig& cfg = model_.Config();
    float s = static_cast<float>(cfg.scale) / 100.0f;
    float cardW = static_cast<float>(cfg.width);

    model_.ObservePeaks(ctx.pulse.bpm, ctx.pulse.stale, 0);
    HrVisuals hr = ResolveHrTier(
        ctx.pulse.bpm, ctx.pulse.midBpm, ctx.pulse.highBpm,
        ctx.pulse.stale || !cfg.bpmSync, ctx.pulse.zoneColor, ctx.pulse.customColor);
    Rgba accent = (cfg.bpmSync && hr.active) ? hr.accent : ParseHexColor(cfg.accent);
    float op = static_cast<float>(cfg.opacity) / 100.0f;

    EnsureResources(ctx.d2dFactory, ctx.dwrite);
    Microsoft::WRL::ComPtr<ID2D1SolidColorBrush> brush;
    ctx.d2d->CreateSolidColorBrush(D2D1::ColorF(1, 1, 1, 1), &brush);
    if (!brush) return;

    D2D1_MATRIX_3X2_F saved{};
    ctx.d2d->GetTransform(&saved);
    ctx.d2d->SetTransform(D2D1::Matrix3x2F::Scale(s, s) * saved);

    if (cfg.displayMode != "card") {
      RenderTickerStrip(ctx, brush.Get(), cfg, cardW, accent, hr, op);
      ctx.d2d->SetTransform(saved);
      return;
    }

    float cardH = 164.0f;

    // Card background
    D2D1_ROUNDED_RECT cardRect = D2D1::RoundedRect(D2D1::RectF(4.0f, 4.0f, cardW - 4.0f, cardH), 14.0f, 14.0f);
    brush->SetColor(D2D1::ColorF(8.0f / 255.0f, 13.0f / 255.0f, 24.0f / 255.0f, (cfg.solidBg ? 0.98f : 0.82f) * op));
    ctx.d2d->FillRoundedRectangle(cardRect, brush.Get());

    brush->SetColor(ToD2D(accent, 0.56f * op));
    ctx.d2d->DrawRoundedRectangle(cardRect, brush.Get(), 1.5f);

    // Top accent bar
    brush->SetColor(ToD2D(accent, op));
    ctx.d2d->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(18.0f, 4.0f, cardW - 18.0f, 6.8f), 1.4f, 1.4f), brush.Get());

    // Pagination dots
    if (cfg.pages.size() > 1) {
      float dx = cardW - 22.0f;
      for (int i = static_cast<int>(cfg.pages.size()) - 1; i >= 0; --i) {
        bool active = (static_cast<size_t>(i) == model_.CurrentPageIndex());
        float dw = active ? 16.0f : 6.0f;
        dx -= dw;
        brush->SetColor(active ? ToD2D(accent, op) : D2D1::ColorF(0.58f, 0.64f, 0.72f, 0.35f * op));
        ctx.d2d->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(dx, 17.0f, dx + dw, 23.0f), 3.0f, 3.0f), brush.Get());
        dx -= 5.0f;
      }
    }

    float t = model_.TransitionProgress();
    float slideOffset = (1.0f - t) * 14.0f;
    float contentAlpha = op * t;

    const std::string& pageId = model_.CurrentPageId();
    if (pageId == "sens") {
      DrawBadge(ctx.d2d, brush.Get(), L"AIM & SENSITIVITY", accent, op);
      const auto& g = model_.ActiveGame();
      std::wstring gameName = Utf8ToWide(g.name);
      char sensBuf[64];
      std::snprintf(sensBuf, sizeof(sensBuf), "%d × %.2f", g.dpi, g.sens);
      std::wstring sensW = Utf8ToWide(sensBuf);

      brush->SetColor(D2D1::ColorF(1, 1, 1, contentAlpha));
      if (titleFmt_) {
        ctx.d2d->DrawText(gameName.c_str(), static_cast<UINT32>(gameName.size()), titleFmt_.Get(),
                          D2D1::RectF(18.0f, 38.0f + slideOffset, cardW * 0.55f, 64.0f + slideOffset), brush.Get());
      }
      brush->SetColor(ToD2D(accent, contentAlpha));
      if (heroFmt_) {
        ctx.d2d->DrawText(sensW.c_str(), static_cast<UINT32>(sensW.size()), heroFmt_.Get(),
                          D2D1::RectF(cardW * 0.44f, 35.0f + slideOffset, cardW - 18.0f, 64.0f + slideOffset), brush.Get());
      }

      double edpi = ComputeEdpi(g.dpi, g.sens);
      double cm360 = ComputeCm360(g.dpi, g.sens, g.yaw);
      char pill1[48], pill2[48];
      std::snprintf(pill1, sizeof(pill1), "eDPI  %.0f", edpi);
      std::snprintf(pill2, sizeof(pill2), "360°  %.1f cm", cm360);
      float halfW = (cardW - 44.0f) * 0.5f;
      DrawPill(ctx.d2d, brush.Get(), 18.0f, 74.0f + slideOffset, halfW, 32.0f, Utf8ToWide(pill1), contentAlpha);
      DrawPill(ctx.d2d, brush.Get(), 26.0f + halfW, 74.0f + slideOffset, halfW, 32.0f, Utf8ToWide(pill2), contentAlpha);

      std::string note = g.scopeNote;
      if (!g.crosshair.empty()) {
        if (!note.empty()) note += " · ";
        note += "准星 " + g.crosshair;
      }
      if (!note.empty() && subFmt_) {
        std::wstring wnote = Utf8ToWide(note);
        brush->SetColor(D2D1::ColorF(0.80f, 0.85f, 0.92f, contentAlpha));
        ctx.d2d->DrawText(wnote.c_str(), static_cast<UINT32>(wnote.size()), subFmt_.Get(),
                          D2D1::RectF(18.0f, 118.0f + slideOffset, cardW - 18.0f, 146.0f + slideOffset), brush.Get());
      }
    } else if (pageId == "gear") {
      DrawBadge(ctx.d2d, brush.Get(), L"PERIPHERALS // 外设", accent, op);
      struct Row { const wchar_t* label; const std::string& val; };
      std::vector<Row> rows;
      const auto& p = cfg.peripherals;
      if (!p.mouse.empty()) rows.push_back({L"鼠标", p.mouse});
      if (!p.keyboard.empty()) rows.push_back({L"键盘", p.keyboard});
      if (!p.mousepad.empty()) rows.push_back({L"鼠标垫", p.mousepad});
      if (rows.size() < 4 && !p.headset.empty()) rows.push_back({L"耳机", p.headset});
      if (rows.size() < 4 && !p.monitor.empty()) rows.push_back({L"显示器", p.monitor});

      float y = 38.0f + slideOffset;
      for (size_t i = 0; i < rows.size() && i < 4; ++i) {
        brush->SetColor(D2D1::ColorF(1, 1, 1, 0.05f * contentAlpha));
        ctx.d2d->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(18.0f, y, cardW - 18.0f, y + 25.0f), 6.0f, 6.0f), brush.Get());
        brush->SetColor(D2D1::ColorF(0.58f, 0.64f, 0.72f, contentAlpha));
        if (rowKeyFmt_) {
          ctx.d2d->DrawText(rows[i].label, static_cast<UINT32>(wcslen(rows[i].label)), rowKeyFmt_.Get(),
                            D2D1::RectF(26.0f, y + 2.0f, 92.0f, y + 23.0f), brush.Get());
        }
        std::wstring wv = Utf8ToWide(rows[i].val);
        brush->SetColor(D2D1::ColorF(0.97f, 0.98f, 0.99f, contentAlpha));
        if (rowValFmt_) {
          ctx.d2d->DrawText(wv.c_str(), static_cast<UINT32>(wv.size()), rowValFmt_.Get(),
                            D2D1::RectF(88.0f, y + 2.0f, cardW - 26.0f, y + 23.0f), brush.Get());
        }
        y += 29.0f;
      }
    } else {
      DrawBadge(ctx.d2d, brush.Get(), L"SESSION // 今日状态", accent, op);
      float halfW = (cardW - 44.0f) * 0.5f;
      char b1[32], b2[32], b3[32], b4[32];
      std::snprintf(b1, sizeof(b1), "战绩  %dW-%dL", cfg.stats.wins, cfg.stats.losses);
      std::snprintf(b2, sizeof(b2), "心率  %s", (ctx.pulse.stale || ctx.pulse.bpm <= 0) ? "--" : std::to_string(ctx.pulse.bpm).c_str());
      std::snprintf(b3, sizeof(b3), "峰值  %d BPM", model_.PeakBpm());
      std::snprintf(b4, sizeof(b4), "手速  %d KPS", model_.PeakKps());
      DrawPill(ctx.d2d, brush.Get(), 18.0f, 44.0f + slideOffset, halfW, 44.0f, Utf8ToWide(b1), contentAlpha);
      DrawPill(ctx.d2d, brush.Get(), 26.0f + halfW, 44.0f + slideOffset, halfW, 44.0f, Utf8ToWide(b2), contentAlpha);
      DrawPill(ctx.d2d, brush.Get(), 18.0f, 98.0f + slideOffset, halfW, 44.0f, Utf8ToWide(b3), contentAlpha);
      DrawPill(ctx.d2d, brush.Get(), 26.0f + halfW, 98.0f + slideOffset, halfW, 44.0f, Utf8ToWide(b4), contentAlpha);
    }

    ctx.d2d->SetTransform(saved);
  }

  const GearModel& Model() const { return model_; }

  void ReleaseGpuResources() override {
    roundCapStroke_.Reset();
    badgeFmt_.Reset();
    titleFmt_.Reset();
    heroFmt_.Reset();
    pillFmt_.Reset();
    subFmt_.Reset();
    rowKeyFmt_.Reset();
    rowValFmt_.Reset();
    tickerTagFmt_.Reset();
    tickerValFmt_.Reset();
    tickerSubFmt_.Reset();
  }

 private:
  static Rgba ResolveAccentPair(const GearConfig& cfg, const Rgba& accent, const HrVisuals& hr) {
    if (cfg.bpmSync && hr.active) {
      if (hr.tier == HrTier::Low) return ParseHexColor("#c084fc");
      return hr.camC2;
    }
    if (cfg.accent == "#38bdf8" || cfg.accent == "#38BDF8") {
      return ParseHexColor("#c084fc");
    }
    return MixColor(accent, Rgba{1.0f, 1.0f, 1.0f, 1.0f}, 0.45f);
  }

  static void DrawOutlinedLayout(
      ID2D1DeviceContext* d2d,
      ID2D1SolidColorBrush* solidBrush,
      IDWriteTextLayout* layout,
      float originX,
      float originY,
      ID2D1Brush* fillBrush,
      float contourRadius,
      float alpha,
      const Rgba* neonGlowOpt = nullptr) {
    if (!layout || alpha <= 0.005f) return;

    if (neonGlowOpt) {
      solidBrush->SetColor(ToD2D(*neonGlowOpt, 0.28f * alpha));
      const float gx[4] = {-1.4f, 1.4f, 0.0f, 0.0f};
      const float gy[4] = {0.0f, 0.0f, -1.4f, 1.4f};
      for (int i = 0; i < 4; ++i) {
        d2d->DrawTextLayout(D2D1::Point2F(originX + gx[i], originY + gy[i]), layout, solidBrush,
                            D2D1_DRAW_TEXT_OPTIONS_NONE);
      }
    }

    // Soft diffuse drop shadow for depth
    solidBrush->SetColor(D2D1::ColorF(2.0f / 255.0f, 5.0f / 255.0f, 12.0f / 255.0f, 0.34f * alpha));
    d2d->DrawTextLayout(D2D1::Point2F(originX, originY + 1.8f), layout, solidBrush, D2D1_DRAW_TEXT_OPTIONS_NONE);
    solidBrush->SetColor(D2D1::ColorF(2.0f / 255.0f, 5.0f / 255.0f, 12.0f / 255.0f, 0.52f * alpha));
    d2d->DrawTextLayout(D2D1::Point2F(originX + 1.5f, originY + 2.4f), layout, solidBrush, D2D1_DRAW_TEXT_OPTIONS_NONE);

    // Crisp 8-direction dark contour for universal bright/dark scene legibility
    float d = contourRadius * 0.707f;
    const float cx[8] = {-contourRadius, contourRadius, 0.0f, 0.0f, -d, d, -d, d};
    const float cy[8] = {0.0f, 0.0f, -contourRadius, contourRadius, -d, -d, d, d};
    solidBrush->SetColor(D2D1::ColorF(3.0f / 255.0f, 7.0f / 255.0f, 18.0f / 255.0f, 0.90f * alpha));
    for (int i = 0; i < 8; ++i) {
      d2d->DrawTextLayout(D2D1::Point2F(originX + cx[i], originY + cy[i]), layout, solidBrush,
                          D2D1_DRAW_TEXT_OPTIONS_NONE);
    }

    d2d->DrawTextLayout(D2D1::Point2F(originX, originY), layout, fillBrush, D2D1_DRAW_TEXT_OPTIONS_NONE);
  }

  void RenderTickerStrip(
      const RenderContext& ctx,
      ID2D1SolidColorBrush* brush,
      const GearConfig& cfg,
      float cardW,
      const Rgba& accent,
      const HrVisuals& hr,
      float op) {
    bool isBare = (cfg.displayMode == "bare");
    Rgba accent2 = ResolveAccentPair(cfg, accent, hr);

    // 100% transparent background unless solid-mode legacy window capture is explicitly enabled
    if (cfg.solidBg) {
      D2D1_ROUNDED_RECT backing = D2D1::RoundedRect(D2D1::RectF(2.0f, 3.0f, cardW - 2.0f, 49.0f), 12.0f, 12.0f);
      brush->SetColor(D2D1::ColorF(10.0f / 255.0f, 15.0f / 255.0f, 28.0f / 255.0f, 0.96f * op));
      ctx.d2d->FillRoundedRectangle(backing, brush);
    }

    float t = model_.TransitionProgress();
    float slideY = (1.0f - t) * 14.0f;
    float contentAlpha = op * t;

    GearTickerLine line = model_.CurrentTickerLine(ctx.pulse.bpm, ctx.pulse.stale);
    std::wstring wTag = Utf8ToWide(line.tag);
    std::wstring wVal = Utf8ToWide(line.text);
    std::wstring wSub = Utf8ToWide(line.sub);

    float tagStartX = 27.0f;
    if (!isBare) {
      // 1. Left Slanted Neon Blade (-14 deg) with radial bloom + vertical gradient + center sheen
      D2D1_GRADIENT_STOP bloomStops[3] = {
          {0.0f, ToD2D(accent, 0.40f * op)},
          {0.55f, ToD2D(accent, 0.12f * op)},
          {1.0f, ToD2D(accent, 0.0f)},
      };
      Microsoft::WRL::ComPtr<ID2D1GradientStopCollection> bsc;
      Microsoft::WRL::ComPtr<ID2D1RadialGradientBrush> radBrush;
      if (SUCCEEDED(ctx.d2d->CreateGradientStopCollection(bloomStops, 3, &bsc)) &&
          SUCCEEDED(ctx.d2d->CreateRadialGradientBrush(
              D2D1::RadialGradientBrushProperties(D2D1::Point2F(15.2f, 22.5f), D2D1::Point2F(0, 0), 16.0f, 22.0f),
              bsc.Get(), &radBrush))) {
        ctx.d2d->FillEllipse(D2D1::Ellipse(D2D1::Point2F(15.2f, 22.5f), 16.0f, 22.0f), radBrush.Get());
      }

      Microsoft::WRL::ComPtr<ID2D1PathGeometry> bladeGeo;
      if (SUCCEEDED(CreatePolygonGeometry(ctx.d2dFactory,
                                          {{16.0f, 9.5f}, {20.5f, 9.5f}, {14.5f, 35.5f}, {10.0f, 35.5f}},
                                          true, bladeGeo))) {
        brush->SetColor(D2D1::ColorF(3.0f / 255.0f, 7.0f / 255.0f, 18.0f / 255.0f, 0.78f * op));
        ctx.d2d->DrawGeometry(bladeGeo.Get(), brush, 2.0f, roundCapStroke_.Get());

        D2D1_GRADIENT_STOP bStops[2] = {
            {0.0f, ToD2D(accent, op)},
            {1.0f, ToD2D(accent2, op)},
        };
        Microsoft::WRL::ComPtr<ID2D1GradientStopCollection> gsc;
        Microsoft::WRL::ComPtr<ID2D1LinearGradientBrush> bladeGrad;
        if (SUCCEEDED(ctx.d2d->CreateGradientStopCollection(bStops, 2, &gsc)) &&
            SUCCEEDED(ctx.d2d->CreateLinearGradientBrush(
                D2D1::LinearGradientBrushProperties(D2D1::Point2F(16.0f, 9.5f), D2D1::Point2F(14.5f, 35.5f)),
                gsc.Get(), &bladeGrad))) {
          ctx.d2d->FillGeometry(bladeGeo.Get(), bladeGrad.Get());
        } else {
          brush->SetColor(ToD2D(accent, op));
          ctx.d2d->FillGeometry(bladeGeo.Get(), brush);
        }

        brush->SetColor(D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.85f * op));
        ctx.d2d->DrawLine(D2D1::Point2F(17.7f, 12.0f), D2D1::Point2F(13.2f, 33.0f),
                          brush, 1.1f, roundCapStroke_.Get());
      }
    } else {
      // Bare mode: subtle glowing neon diamond anchor (◆)
      D2D1_GRADIENT_STOP bloomStops[2] = {
          {0.0f, ToD2D(accent, 0.36f * op)},
          {1.0f, ToD2D(accent, 0.0f)},
      };
      Microsoft::WRL::ComPtr<ID2D1GradientStopCollection> bsc;
      Microsoft::WRL::ComPtr<ID2D1RadialGradientBrush> radBrush;
      if (SUCCEEDED(ctx.d2d->CreateGradientStopCollection(bloomStops, 2, &bsc)) &&
          SUCCEEDED(ctx.d2d->CreateRadialGradientBrush(
              D2D1::RadialGradientBrushProperties(D2D1::Point2F(12.0f, 22.0f), D2D1::Point2F(0, 0), 11.0f, 11.0f),
              bsc.Get(), &radBrush))) {
        ctx.d2d->FillEllipse(D2D1::Ellipse(D2D1::Point2F(12.0f, 22.0f), 11.0f, 11.0f), radBrush.Get());
      }
      Microsoft::WRL::ComPtr<ID2D1PathGeometry> diaGeo;
      if (SUCCEEDED(CreatePolygonGeometry(ctx.d2dFactory,
                                          {{12.0f, 17.5f}, {16.5f, 22.0f}, {12.0f, 26.5f}, {7.5f, 22.0f}},
                                          true, diaGeo))) {
        brush->SetColor(D2D1::ColorF(3.0f / 255.0f, 7.0f / 255.0f, 18.0f / 255.0f, 0.85f * op));
        ctx.d2d->DrawGeometry(diaGeo.Get(), brush, 1.6f, roundCapStroke_.Get());
        brush->SetColor(ToD2D(accent, op));
        ctx.d2d->FillGeometry(diaGeo.Get(), brush);
      }
      tagStartX = 23.0f;
    }

    // 2. Clipped silky slide-up text band
    ctx.d2d->PushAxisAlignedClip(D2D1::RectF(0.0f, 0.0f, cardW, 41.5f), D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);

    float tagW = 28.0f;
    if (ctx.dwrite && tickerTagFmt_) {
      Microsoft::WRL::ComPtr<IDWriteTextLayout> tagLayout;
      if (SUCCEEDED(ctx.dwrite->CreateTextLayout(wTag.c_str(), static_cast<UINT32>(wTag.size()),
                                                 tickerTagFmt_.Get(), 110.0f, 38.0f, &tagLayout))) {
        DWRITE_TEXT_METRICS tm{};
        if (SUCCEEDED(tagLayout->GetMetrics(&tm))) {
          tagW = std::clamp(tm.width, 16.0f, 108.0f);
        }
        Microsoft::WRL::ComPtr<ID2D1SolidColorBrush> tagBrush;
        ctx.d2d->CreateSolidColorBrush(ToD2D(MixColor(accent, Rgba{1, 1, 1, 1}, 0.28f), contentAlpha), &tagBrush);
        if (tagBrush) {
          DrawOutlinedLayout(ctx.d2d, brush, tagLayout.Get(), tagStartX, 2.0f + slideY,
                             tagBrush.Get(), 1.25f, contentAlpha, &accent);
        }
      }
    }

    float valX = tagStartX + tagW + 8.0f;
    if (!isBare) {
      float slashX = tagStartX + tagW + 9.0f;
      float syTop = 15.5f + slideY;
      float syBot = 28.0f + slideY;
      // Double slanted neon // separator with crisp dark backing
      brush->SetColor(D2D1::ColorF(3.0f / 255.0f, 7.0f / 255.0f, 18.0f / 255.0f, 0.76f * contentAlpha));
      ctx.d2d->DrawLine(D2D1::Point2F(slashX + 3.4f, syTop), D2D1::Point2F(slashX, syBot),
                        brush, 3.2f, roundCapStroke_.Get());
      ctx.d2d->DrawLine(D2D1::Point2F(slashX + 8.2f, syTop), D2D1::Point2F(slashX + 4.8f, syBot),
                        brush, 3.2f, roundCapStroke_.Get());
      brush->SetColor(ToD2D(accent, 0.94f * contentAlpha));
      ctx.d2d->DrawLine(D2D1::Point2F(slashX + 3.4f, syTop), D2D1::Point2F(slashX, syBot),
                        brush, 1.75f, roundCapStroke_.Get());
      brush->SetColor(ToD2D(accent2, 0.72f * contentAlpha));
      ctx.d2d->DrawLine(D2D1::Point2F(slashX + 8.2f, syTop), D2D1::Point2F(slashX + 4.8f, syBot),
                        brush, 1.75f, roundCapStroke_.Get());
      valX = slashX + 16.0f;
    } else {
      float slashX = tagStartX + tagW + 7.0f;
      float syTop = 16.5f + slideY;
      float syBot = 27.5f + slideY;
      brush->SetColor(D2D1::ColorF(3.0f / 255.0f, 7.0f / 255.0f, 18.0f / 255.0f, 0.78f * contentAlpha));
      ctx.d2d->DrawLine(D2D1::Point2F(slashX + 2.8f, syTop), D2D1::Point2F(slashX, syBot),
                        brush, 2.8f, roundCapStroke_.Get());
      brush->SetColor(ToD2D(accent, 0.85f * contentAlpha));
      ctx.d2d->DrawLine(D2D1::Point2F(slashX + 2.8f, syTop), D2D1::Point2F(slashX, syBot),
                        brush, 1.5f, roundCapStroke_.Get());
      valX = slashX + 10.0f;
    }

    float contentRight = valX + 80.0f;
    if (ctx.dwrite && tickerValFmt_) {
      float maxValW = std::max(60.0f, cardW - valX - 12.0f);
      Microsoft::WRL::ComPtr<IDWriteTextLayout> valLayout;
      if (SUCCEEDED(ctx.dwrite->CreateTextLayout(wVal.c_str(), static_cast<UINT32>(wVal.size()),
                                                 tickerValFmt_.Get(), maxValW, 38.0f, &valLayout))) {
        DWRITE_TEXT_METRICS tm{};
        float valW = 80.0f;
        if (SUCCEEDED(valLayout->GetMetrics(&tm))) {
          valW = std::min(maxValW, tm.width);
        }
        contentRight = valX + valW;

        D2D1_GRADIENT_STOP valStops[2] = {
            {0.0f, D2D1::ColorF(1.0f, 1.0f, 1.0f, contentAlpha)},
            {1.0f, D2D1::ColorF(226.0f / 255.0f, 238.0f / 255.0f, 1.0f, contentAlpha)},
        };
        Microsoft::WRL::ComPtr<ID2D1GradientStopCollection> vsc;
        Microsoft::WRL::ComPtr<ID2D1LinearGradientBrush> valGrad;
        Microsoft::WRL::ComPtr<ID2D1SolidColorBrush> valFallback;
        ID2D1Brush* fillPtr = nullptr;
        if (SUCCEEDED(ctx.d2d->CreateGradientStopCollection(valStops, 2, &vsc)) &&
            SUCCEEDED(ctx.d2d->CreateLinearGradientBrush(
                D2D1::LinearGradientBrushProperties(D2D1::Point2F(valX, 11.0f + slideY),
                                                    D2D1::Point2F(valX, 31.0f + slideY)),
                vsc.Get(), &valGrad))) {
          fillPtr = valGrad.Get();
        } else {
          ctx.d2d->CreateSolidColorBrush(D2D1::ColorF(1.0f, 1.0f, 1.0f, contentAlpha), &valFallback);
          fillPtr = valFallback.Get();
        }
        if (fillPtr) {
          DrawOutlinedLayout(ctx.d2d, brush, valLayout.Get(), valX, 2.0f + slideY,
                             fillPtr, 1.45f, contentAlpha, nullptr);
        }
      }
    }

    if (!wSub.empty() && ctx.dwrite && tickerSubFmt_) {
      float subX = contentRight + 10.0f;
      float availSubW = cardW - subX - 10.0f;
      if (availSubW >= 42.0f) {
        Microsoft::WRL::ComPtr<IDWriteTextLayout> subLayout;
        if (SUCCEEDED(ctx.dwrite->CreateTextLayout(wSub.c_str(), static_cast<UINT32>(wSub.size()),
                                                   tickerSubFmt_.Get(), availSubW, 38.0f, &subLayout))) {
          DWRITE_TEXT_METRICS tm{};
          if (SUCCEEDED(subLayout->GetMetrics(&tm))) {
            contentRight = subX + std::min(availSubW, tm.width);
          }
          Microsoft::WRL::ComPtr<ID2D1SolidColorBrush> subBrush;
          ctx.d2d->CreateSolidColorBrush(ToD2D(MixColor(accent2, Rgba{1, 1, 1, 1}, 0.54f), contentAlpha), &subBrush);
          if (subBrush) {
            DrawOutlinedLayout(ctx.d2d, brush, subLayout.Get(), subX, 3.2f + slideY,
                               subBrush.Get(), 1.15f, contentAlpha, nullptr);
          }
        }
      }
    }

    ctx.d2d->PopAxisAlignedClip();

    // 3. Dynamic-width glowing neon laser underline (ticker mode only)
    if (!isBare) {
      float barY = 43.0f;
      float barStart = 10.0f;
      float barEnd = std::clamp(contentRight + 10.0f, 136.0f, cardW - 10.0f);
      float prog = std::clamp(model_.CycleProgress(), 0.04f, 1.0f);
      float tipX = barStart + (barEnd - barStart) * prog;

      brush->SetColor(D2D1::ColorF(3.0f / 255.0f, 7.0f / 255.0f, 18.0f / 255.0f, 0.46f * op));
      ctx.d2d->DrawLine(D2D1::Point2F(barStart, barY), D2D1::Point2F(barEnd, barY),
                        brush, 3.2f, roundCapStroke_.Get());
      brush->SetColor(D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.20f * op));
      ctx.d2d->DrawLine(D2D1::Point2F(barStart, barY), D2D1::Point2F(barEnd, barY),
                        brush, 1.2f, roundCapStroke_.Get());

      // Outer laser glow
      brush->SetColor(ToD2D(accent, 0.34f * op));
      ctx.d2d->DrawLine(D2D1::Point2F(barStart, barY), D2D1::Point2F(tipX, barY),
                        brush, 5.8f, roundCapStroke_.Get());

      // Linear gradient laser core
      D2D1_GRADIENT_STOP lStops[3] = {
          {0.0f, ToD2D(accent, op)},
          {0.72f, ToD2D(accent2, op)},
          {1.0f, D2D1::ColorF(1.0f, 1.0f, 1.0f, op)},
      };
      Microsoft::WRL::ComPtr<ID2D1GradientStopCollection> lsc;
      Microsoft::WRL::ComPtr<ID2D1LinearGradientBrush> laserGrad;
      if (SUCCEEDED(ctx.d2d->CreateGradientStopCollection(lStops, 3, &lsc)) &&
          SUCCEEDED(ctx.d2d->CreateLinearGradientBrush(
              D2D1::LinearGradientBrushProperties(D2D1::Point2F(barStart, barY), D2D1::Point2F(tipX, barY)),
              lsc.Get(), &laserGrad))) {
        ctx.d2d->DrawLine(D2D1::Point2F(barStart, barY), D2D1::Point2F(tipX, barY),
                          laserGrad.Get(), 2.0f, roundCapStroke_.Get());
      } else {
        brush->SetColor(ToD2D(accent, op));
        ctx.d2d->DrawLine(D2D1::Point2F(barStart, barY), D2D1::Point2F(tipX, barY),
                          brush, 2.0f, roundCapStroke_.Get());
      }

      // Comet spark at laser tip
      D2D1_GRADIENT_STOP sparkStops[2] = {
          {0.0f, ToD2D(accent2, 0.72f * op)},
          {1.0f, ToD2D(accent2, 0.0f)},
      };
      Microsoft::WRL::ComPtr<ID2D1GradientStopCollection> ssc;
      Microsoft::WRL::ComPtr<ID2D1RadialGradientBrush> sparkRad;
      if (SUCCEEDED(ctx.d2d->CreateGradientStopCollection(sparkStops, 2, &ssc)) &&
          SUCCEEDED(ctx.d2d->CreateRadialGradientBrush(
              D2D1::RadialGradientBrushProperties(D2D1::Point2F(tipX, barY), D2D1::Point2F(0, 0), 8.5f, 5.5f),
              ssc.Get(), &sparkRad))) {
        ctx.d2d->FillEllipse(D2D1::Ellipse(D2D1::Point2F(tipX, barY), 8.5f, 5.5f), sparkRad.Get());
      }
      brush->SetColor(D2D1::ColorF(1.0f, 1.0f, 1.0f, op));
      ctx.d2d->FillEllipse(D2D1::Ellipse(D2D1::Point2F(tipX, barY), 2.0f, 2.0f), brush);
    }
  }
  void DrawBadge(ID2D1DeviceContext* d2d, ID2D1SolidColorBrush* brush, const wchar_t* text, const Rgba& accent, float op) {
    if (!badgeFmt_) return;
    brush->SetColor(ToD2D(accent, op));
    d2d->DrawText(text, static_cast<UINT32>(wcslen(text)), badgeFmt_.Get(),
                  D2D1::RectF(18.0f, 13.0f, 240.0f, 30.0f), brush);
  }

  void DrawPill(ID2D1DeviceContext* d2d, ID2D1SolidColorBrush* brush, float x, float y, float w, float h, const std::wstring& txt, float op) {
    brush->SetColor(D2D1::ColorF(1, 1, 1, 0.06f * op));
    d2d->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(x, y, x + w, y + h), 8.0f, 8.0f), brush);
    brush->SetColor(D2D1::ColorF(1, 1, 1, 0.09f * op));
    d2d->DrawRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(x, y, x + w, y + h), 8.0f, 8.0f), brush, 1.0f);
    if (pillFmt_) {
      brush->SetColor(D2D1::ColorF(0.96f, 0.98f, 1.0f, op));
      d2d->DrawText(txt.c_str(), static_cast<UINT32>(txt.size()), pillFmt_.Get(),
                    D2D1::RectF(x + 8.0f, y, x + w - 8.0f, y + h), brush);
    }
  }

  void EnsureResources(ID2D1Factory* factory, IDWriteFactory* dw) {
    if (factory && !roundCapStroke_) {
      D2D1_STROKE_STYLE_PROPERTIES props = D2D1::StrokeStyleProperties(
          D2D1_CAP_STYLE_ROUND, D2D1_CAP_STYLE_ROUND, D2D1_CAP_STYLE_ROUND, D2D1_LINE_JOIN_ROUND);
      factory->CreateStrokeStyle(props, nullptr, 0, &roundCapStroke_);
    }
    if (!dw || badgeFmt_) return;
    dw->CreateTextFormat(L"Bahnschrift", nullptr, DWRITE_FONT_WEIGHT_BLACK, DWRITE_FONT_STYLE_NORMAL,
                         DWRITE_FONT_STRETCH_NORMAL, 10.5f, L"zh-CN", &badgeFmt_);
    dw->CreateTextFormat(L"Bahnschrift", nullptr, DWRITE_FONT_WEIGHT_BLACK, DWRITE_FONT_STYLE_NORMAL,
                         DWRITE_FONT_STRETCH_NORMAL, 15.0f, L"zh-CN", &titleFmt_);
    dw->CreateTextFormat(L"Bahnschrift", nullptr, DWRITE_FONT_WEIGHT_BLACK, DWRITE_FONT_STYLE_NORMAL,
                         DWRITE_FONT_STRETCH_NORMAL, 18.0f, L"zh-CN", &heroFmt_);
    if (heroFmt_) heroFmt_->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_TRAILING);
    dw->CreateTextFormat(L"Microsoft YaHei UI", nullptr, DWRITE_FONT_WEIGHT_BOLD, DWRITE_FONT_STYLE_NORMAL,
                         DWRITE_FONT_STRETCH_NORMAL, 12.0f, L"zh-CN", &pillFmt_);
    if (pillFmt_) pillFmt_->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
    dw->CreateTextFormat(L"Microsoft YaHei UI", nullptr, DWRITE_FONT_WEIGHT_NORMAL, DWRITE_FONT_STYLE_NORMAL,
                         DWRITE_FONT_STRETCH_NORMAL, 11.0f, L"zh-CN", &subFmt_);
    dw->CreateTextFormat(L"Microsoft YaHei UI", nullptr, DWRITE_FONT_WEIGHT_BOLD, DWRITE_FONT_STYLE_NORMAL,
                         DWRITE_FONT_STRETCH_NORMAL, 11.5f, L"zh-CN", &rowKeyFmt_);
    if (rowKeyFmt_) rowKeyFmt_->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
    dw->CreateTextFormat(L"Microsoft YaHei UI", nullptr, DWRITE_FONT_WEIGHT_BOLD, DWRITE_FONT_STYLE_NORMAL,
                         DWRITE_FONT_STRETCH_NORMAL, 12.0f, L"zh-CN", &rowValFmt_);
    if (rowValFmt_) {
      rowValFmt_->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
      rowValFmt_->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_TRAILING);
    }
    dw->CreateTextFormat(L"Bahnschrift", nullptr, DWRITE_FONT_WEIGHT_BLACK, DWRITE_FONT_STYLE_NORMAL,
                         DWRITE_FONT_STRETCH_NORMAL, 14.5f, L"zh-CN", &tickerTagFmt_);
    if (tickerTagFmt_) {
      tickerTagFmt_->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_LEADING);
      tickerTagFmt_->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
      tickerTagFmt_->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
    }
    dw->CreateTextFormat(L"Bahnschrift", nullptr, DWRITE_FONT_WEIGHT_BOLD, DWRITE_FONT_STYLE_NORMAL,
                         DWRITE_FONT_STRETCH_NORMAL, 19.5f, L"zh-CN", &tickerValFmt_);
    if (tickerValFmt_) {
      tickerValFmt_->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_LEADING);
      tickerValFmt_->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
      tickerValFmt_->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
      Microsoft::WRL::ComPtr<IDWriteInlineObject> ellipsis;
      if (SUCCEEDED(dw->CreateEllipsisTrimmingSign(tickerValFmt_.Get(), &ellipsis))) {
        DWRITE_TRIMMING trim{DWRITE_TRIMMING_GRANULARITY_CHARACTER, 0, 0};
        tickerValFmt_->SetTrimming(&trim, ellipsis.Get());
      }
    }
    dw->CreateTextFormat(L"Bahnschrift", nullptr, DWRITE_FONT_WEIGHT_BOLD, DWRITE_FONT_STYLE_NORMAL,
                         DWRITE_FONT_STRETCH_NORMAL, 13.0f, L"zh-CN", &tickerSubFmt_);
    if (tickerSubFmt_) {
      tickerSubFmt_->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_LEADING);
      tickerSubFmt_->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
      tickerSubFmt_->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
    }
  }

  GearModel model_;
  int lastBpm_ = 0;
  bool lastStale_ = true;
  Microsoft::WRL::ComPtr<ID2D1StrokeStyle> roundCapStroke_;
  Microsoft::WRL::ComPtr<IDWriteTextFormat> badgeFmt_;
  Microsoft::WRL::ComPtr<IDWriteTextFormat> titleFmt_;
  Microsoft::WRL::ComPtr<IDWriteTextFormat> heroFmt_;
  Microsoft::WRL::ComPtr<IDWriteTextFormat> pillFmt_;
  Microsoft::WRL::ComPtr<IDWriteTextFormat> subFmt_;
  Microsoft::WRL::ComPtr<IDWriteTextFormat> rowKeyFmt_;
  Microsoft::WRL::ComPtr<IDWriteTextFormat> rowValFmt_;
  Microsoft::WRL::ComPtr<IDWriteTextFormat> tickerTagFmt_;
  Microsoft::WRL::ComPtr<IDWriteTextFormat> tickerValFmt_;
  Microsoft::WRL::ComPtr<IDWriteTextFormat> tickerSubFmt_;
};

}  // namespace suite::native
