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

  bool Tick(double nowSec) override {
    bool anim = model_.Tick(nowSec);
    if (model_.Config().displayMode != "card") {
      anim = true;
    }
    if (model_.Config().bpmSync && !lastStale_ && lastBpm_ > 0) {
      anim = true;
    }
    return anim;
  }

  void PrepareFrame(const RenderContext& ctx) override {
    const GearConfig& cfg = model_.Config();
    if (cfg.displayMode == "card") return;
    EnsureResources(ctx);
    if (!ctx.d2d || !ctx.dwrite || !solidBrush_) return;

    float cardW = static_cast<float>(cfg.width);
    bool isBare = (cfg.displayMode == "bare");
    HrVisuals hr = ResolveHrTier(
        ctx.pulse.bpm, ctx.pulse.midBpm, ctx.pulse.highBpm,
        ctx.pulse.stale || !cfg.bpmSync, ctx.pulse.zoneColor, ctx.pulse.customColor);
    Rgba accent = (cfg.bpmSync && hr.active) ? hr.accent : ParseHexColor(cfg.accent);
    Rgba accent2 = ResolveAccentPair(cfg, accent, hr);
    const GearTickerLine& line = model_.CurrentTickerLine(ctx.pulse.bpm, ctx.pulse.stale);
    uint32_t accentRgb = PackRgb(accent);
    uint32_t accent2Rgb = PackRgb(accent2);
    int wInt = static_cast<int>(std::round(cardW));

    bool layoutChanged = (wInt != cachedTickerW_ || isBare != cachedTickerBare_ ||
                          line.tag != cachedTickerTag_ || line.text != cachedTickerText_ || line.sub != cachedTickerSub_);
    bool spriteValid = (tickerSprite_ && !layoutChanged &&
                        cachedTickerRgb1_ == accentRgb && cachedTickerRgb2_ == accent2Rgb);
    if (spriteValid) return;

    float tagStartX = isBare ? 23.0f : 27.0f;
    if (layoutChanged) {
      tagLayout_.Reset();
      valLayout_.Reset();
      subLayout_.Reset();
      std::wstring wTag = Utf8ToWide(line.tag);
      std::wstring wVal = Utf8ToWide(line.text);
      std::wstring wSub = Utf8ToWide(line.sub);

      float tagW = 28.0f;
      if (tickerTagFmt_ &&
          SUCCEEDED(ctx.dwrite->CreateTextLayout(wTag.c_str(), static_cast<UINT32>(wTag.size()),
                                                 tickerTagFmt_.Get(), 110.0f, 38.0f, &tagLayout_))) {
        DWRITE_TEXT_METRICS tm{};
        if (SUCCEEDED(tagLayout_->GetMetrics(&tm))) {
          tagW = std::clamp(tm.width, 16.0f, 108.0f);
        }
      }

      float slashX = tagStartX + tagW + (isBare ? 7.0f : 9.0f);
      float valX = slashX + (isBare ? 10.0f : 16.0f);
      float contentRight = valX + 80.0f;
      if (tickerValFmt_) {
        float maxValW = std::max(60.0f, cardW - valX - 12.0f);
        if (SUCCEEDED(ctx.dwrite->CreateTextLayout(wVal.c_str(), static_cast<UINT32>(wVal.size()),
                                                   tickerValFmt_.Get(), maxValW, 38.0f, &valLayout_))) {
          DWRITE_TEXT_METRICS tm{};
          float valW = 80.0f;
          if (SUCCEEDED(valLayout_->GetMetrics(&tm))) {
            valW = std::min(maxValW, tm.width);
          }
          contentRight = valX + valW;
        }
      }

      float subX = contentRight + 10.0f;
      float availSubW = cardW - subX - 10.0f;
      if (!wSub.empty() && tickerSubFmt_ && availSubW >= 42.0f) {
        ctx.dwrite->CreateTextLayout(wSub.c_str(), static_cast<UINT32>(wSub.size()),
                                     tickerSubFmt_.Get(), availSubW, 38.0f, &subLayout_);
      }

      cachedSlashX_ = slashX;
      cachedValX_ = valX;
      cachedSubX_ = subX;
      cachedTickerW_ = wInt;
      cachedTickerBare_ = isBare;
      cachedTickerTag_ = line.tag;
      cachedTickerText_ = line.text;
      cachedTickerSub_ = line.sub;
    }

    UINT32 pxW = std::max(440u, static_cast<UINT32>(std::ceil(cardW * 2.0f)));
    UINT32 pxH = 88u;
    if (!tickerSprite_ || pxW != cachedSpritePxW_) {
      tickerSprite_.Reset();
      D2D1_BITMAP_PROPERTIES1 bp = D2D1::BitmapProperties1(
          D2D1_BITMAP_OPTIONS_TARGET,
          D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED));
      if (FAILED(ctx.d2d->CreateBitmap(D2D1::SizeU(pxW, pxH), nullptr, 0, bp, &tickerSprite_))) {
        return;
      }
      cachedSpritePxW_ = pxW;
    }
    tickerSpriteW_ = static_cast<float>(pxW) * 0.5f;

    ID2D1SolidColorBrush* brush = solidBrush_.Get();
    ctx.d2d->SetTarget(tickerSprite_.Get());
    ctx.d2d->BeginDraw();
    ctx.d2d->SetPrimitiveBlend(D2D1_PRIMITIVE_BLEND_SOURCE_OVER);
    ctx.d2d->SetTransform(D2D1::Matrix3x2F::Scale(2.0f, 2.0f));
    ctx.d2d->Clear(D2D1::ColorF(0.0f, 0.0f, 0.0f, 0.0f));

    if (tagLayout_ && solidBrush2_) {
      solidBrush2_->SetColor(ToD2D(MixColor(accent, Rgba{1, 1, 1, 1}, 0.30f), 1.0f));
      DrawOutlinedLayout(ctx.d2d, brush, tagLayout_.Get(), tagStartX, 2.0f,
                         solidBrush2_.Get(), 1.25f, 1.0f, &accent);
    }

    if (!isBare) {
      float sx = cachedSlashX_;
      float syTop = 15.5f;
      float syBot = 28.0f;
      brush->SetColor(D2D1::ColorF(3.0f / 255.0f, 7.0f / 255.0f, 18.0f / 255.0f, 0.80f));
      ctx.d2d->DrawLine(D2D1::Point2F(sx + 3.4f, syTop), D2D1::Point2F(sx, syBot),
                        brush, 3.2f, roundCapStroke_.Get());
      ctx.d2d->DrawLine(D2D1::Point2F(sx + 8.2f, syTop), D2D1::Point2F(sx + 4.8f, syBot),
                        brush, 3.2f, roundCapStroke_.Get());
      brush->SetColor(ToD2D(accent, 0.96f));
      ctx.d2d->DrawLine(D2D1::Point2F(sx + 3.4f, syTop), D2D1::Point2F(sx, syBot),
                        brush, 1.75f, roundCapStroke_.Get());
      brush->SetColor(ToD2D(accent2, 0.78f));
      ctx.d2d->DrawLine(D2D1::Point2F(sx + 8.2f, syTop), D2D1::Point2F(sx + 4.8f, syBot),
                        brush, 1.75f, roundCapStroke_.Get());
    } else {
      float sx = cachedSlashX_;
      float syTop = 16.5f;
      float syBot = 27.5f;
      brush->SetColor(D2D1::ColorF(3.0f / 255.0f, 7.0f / 255.0f, 18.0f / 255.0f, 0.82f));
      ctx.d2d->DrawLine(D2D1::Point2F(sx + 2.8f, syTop), D2D1::Point2F(sx, syBot),
                        brush, 2.8f, roundCapStroke_.Get());
      brush->SetColor(ToD2D(accent, 0.88f));
      ctx.d2d->DrawLine(D2D1::Point2F(sx + 2.8f, syTop), D2D1::Point2F(sx, syBot),
                        brush, 1.5f, roundCapStroke_.Get());
    }

    if (valLayout_) {
      ID2D1Brush* fillPtr = nullptr;
      if (valGradBrush_) {
        valGradBrush_->SetStartPoint(D2D1::Point2F(cachedValX_, 11.0f));
        valGradBrush_->SetEndPoint(D2D1::Point2F(cachedValX_, 31.0f));
        valGradBrush_->SetOpacity(1.0f);
        fillPtr = valGradBrush_.Get();
      } else if (solidBrush2_) {
        solidBrush2_->SetColor(D2D1::ColorF(1.0f, 1.0f, 1.0f, 1.0f));
        fillPtr = solidBrush2_.Get();
      }
      if (fillPtr) {
        DrawOutlinedLayout(ctx.d2d, brush, valLayout_.Get(), cachedValX_, 2.0f,
                           fillPtr, 1.45f, 1.0f, nullptr);
      }
    }

    if (subLayout_ && solidBrush2_) {
      solidBrush2_->SetColor(ToD2D(MixColor(accent2, Rgba{1, 1, 1, 1}, 0.56f), 1.0f));
      DrawOutlinedLayout(ctx.d2d, brush, subLayout_.Get(), cachedSubX_, 3.2f,
                         solidBrush2_.Get(), 1.15f, 1.0f, nullptr);
    }

    ctx.d2d->EndDraw();
    ctx.d2d->SetTarget(nullptr);

    cachedTickerRgb1_ = accentRgb;
    cachedTickerRgb2_ = accent2Rgb;
  }

  D2D1_SIZE_F MeasurePreferredSize() const override {
    float s = static_cast<float>(model_.Config().scale) / 100.0f;
    float w = static_cast<float>(model_.Config().width);
    float baseH = (model_.Config().displayMode == "card") ? 172.0f : 44.0f;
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

    EnsureResources(ctx);
    if (!solidBrush_) return;
    ID2D1SolidColorBrush* brush = solidBrush_.Get();

    D2D1_MATRIX_3X2_F saved{};
    ctx.d2d->GetTransform(&saved);
    ctx.d2d->SetTransform(D2D1::Matrix3x2F::Scale(s, s) * saved);

    if (cfg.displayMode != "card") {
      RenderTickerStrip(ctx, brush, cfg, cardW, accent, hr, op);
      ctx.d2d->SetTransform(saved);
      return;
    }

    float cardH = 164.0f;

    // Card background
    D2D1_ROUNDED_RECT cardRect = D2D1::RoundedRect(D2D1::RectF(4.0f, 4.0f, cardW - 4.0f, cardH), 14.0f, 14.0f);
    brush->SetColor(D2D1::ColorF(8.0f / 255.0f, 13.0f / 255.0f, 24.0f / 255.0f, (cfg.solidBg ? 0.98f : 0.82f) * op));
    ctx.d2d->FillRoundedRectangle(cardRect, brush);

    brush->SetColor(ToD2D(accent, 0.56f * op));
    ctx.d2d->DrawRoundedRectangle(cardRect, brush, 1.5f);

    // Top accent bar
    brush->SetColor(ToD2D(accent, op));
    ctx.d2d->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(18.0f, 4.0f, cardW - 18.0f, 6.8f), 1.4f, 1.4f), brush);

    // Pagination dots
    if (cfg.pages.size() > 1) {
      float dx = cardW - 22.0f;
      for (int i = static_cast<int>(cfg.pages.size()) - 1; i >= 0; --i) {
        bool active = (static_cast<size_t>(i) == model_.CurrentPageIndex());
        float dw = active ? 16.0f : 6.0f;
        dx -= dw;
        brush->SetColor(active ? ToD2D(accent, op) : D2D1::ColorF(0.58f, 0.64f, 0.72f, 0.35f * op));
        ctx.d2d->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(dx, 17.0f, dx + dw, 23.0f), 3.0f, 3.0f), brush);
        dx -= 5.0f;
      }
    }

    float t = model_.TransitionProgress();
    float slideOffset = (1.0f - t) * 14.0f;
    float contentAlpha = op * t;

    const std::string& pageId = model_.CurrentPageId();
    if (pageId == "sens") {
      DrawBadge(ctx.d2d, brush, L"AIM & SENSITIVITY", accent, op);
      const auto& g = model_.ActiveGame();
      std::wstring gameName = Utf8ToWide(g.name);
      char sensBuf[64];
      std::snprintf(sensBuf, sizeof(sensBuf), "%d × %.2f", g.dpi, g.sens);
      std::wstring sensW = Utf8ToWide(sensBuf);

      brush->SetColor(D2D1::ColorF(1, 1, 1, contentAlpha));
      if (titleFmt_) {
        ctx.d2d->DrawText(gameName.c_str(), static_cast<UINT32>(gameName.size()), titleFmt_.Get(),
                          D2D1::RectF(18.0f, 38.0f + slideOffset, cardW * 0.55f, 64.0f + slideOffset), brush);
      }
      brush->SetColor(ToD2D(accent, contentAlpha));
      if (heroFmt_) {
        ctx.d2d->DrawText(sensW.c_str(), static_cast<UINT32>(sensW.size()), heroFmt_.Get(),
                          D2D1::RectF(cardW * 0.44f, 35.0f + slideOffset, cardW - 18.0f, 64.0f + slideOffset), brush);
      }

      double edpi = ComputeEdpi(g.dpi, g.sens);
      double cm360 = ComputeCm360(g.dpi, g.sens, g.yaw);
      char pill1[48], pill2[48];
      std::snprintf(pill1, sizeof(pill1), "eDPI  %.0f", edpi);
      std::snprintf(pill2, sizeof(pill2), "360°  %.1f cm", cm360);
      float halfW = (cardW - 44.0f) * 0.5f;
      DrawPill(ctx.d2d, brush, 18.0f, 74.0f + slideOffset, halfW, 32.0f, Utf8ToWide(pill1), contentAlpha);
      DrawPill(ctx.d2d, brush, 26.0f + halfW, 74.0f + slideOffset, halfW, 32.0f, Utf8ToWide(pill2), contentAlpha);

      std::string note = g.scopeNote;
      if (!g.crosshair.empty()) {
        if (!note.empty()) note += " · ";
        note += "准星 " + g.crosshair;
      }
      if (!note.empty() && subFmt_) {
        std::wstring wnote = Utf8ToWide(note);
        brush->SetColor(D2D1::ColorF(0.80f, 0.85f, 0.92f, contentAlpha));
        ctx.d2d->DrawText(wnote.c_str(), static_cast<UINT32>(wnote.size()), subFmt_.Get(),
                          D2D1::RectF(18.0f, 118.0f + slideOffset, cardW - 18.0f, 146.0f + slideOffset), brush);
      }
    } else if (pageId == "gear") {
      DrawBadge(ctx.d2d, brush, L"PERIPHERALS // 外设", accent, op);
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
        ctx.d2d->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(18.0f, y, cardW - 18.0f, y + 25.0f), 6.0f, 6.0f), brush);
        brush->SetColor(D2D1::ColorF(0.58f, 0.64f, 0.72f, contentAlpha));
        if (rowKeyFmt_) {
          ctx.d2d->DrawText(rows[i].label, static_cast<UINT32>(wcslen(rows[i].label)), rowKeyFmt_.Get(),
                            D2D1::RectF(26.0f, y + 2.0f, 92.0f, y + 23.0f), brush);
        }
        std::wstring wv = Utf8ToWide(rows[i].val);
        brush->SetColor(D2D1::ColorF(0.97f, 0.98f, 0.99f, contentAlpha));
        if (rowValFmt_) {
          ctx.d2d->DrawText(wv.c_str(), static_cast<UINT32>(wv.size()), rowValFmt_.Get(),
                            D2D1::RectF(88.0f, y + 2.0f, cardW - 26.0f, y + 23.0f), brush);
        }
        y += 29.0f;
      }
    } else {
      DrawBadge(ctx.d2d, brush, L"SESSION // 今日状态", accent, op);
      float halfW = (cardW - 44.0f) * 0.5f;
      char b1[32], b2[32], b3[32], b4[32];
      std::snprintf(b1, sizeof(b1), "战绩  %dW-%dL", cfg.stats.wins, cfg.stats.losses);
      std::snprintf(b2, sizeof(b2), "心率  %s", (ctx.pulse.stale || ctx.pulse.bpm <= 0) ? "--" : std::to_string(ctx.pulse.bpm).c_str());
      std::snprintf(b3, sizeof(b3), "峰值  %d BPM", model_.PeakBpm());
      std::snprintf(b4, sizeof(b4), "手速  %d KPS", model_.PeakKps());
      DrawPill(ctx.d2d, brush, 18.0f, 44.0f + slideOffset, halfW, 44.0f, Utf8ToWide(b1), contentAlpha);
      DrawPill(ctx.d2d, brush, 26.0f + halfW, 44.0f + slideOffset, halfW, 44.0f, Utf8ToWide(b2), contentAlpha);
      DrawPill(ctx.d2d, brush, 18.0f, 98.0f + slideOffset, halfW, 44.0f, Utf8ToWide(b3), contentAlpha);
      DrawPill(ctx.d2d, brush, 26.0f + halfW, 98.0f + slideOffset, halfW, 44.0f, Utf8ToWide(b4), contentAlpha);
    }

    ctx.d2d->SetTransform(saved);
  }

  const GearModel& Model() const { return model_; }

  void ReleaseGpuResources() override {
    solidBrush_.Reset();
    solidBrush2_.Reset();
    bladeGeo_.Reset();
    bareDiaGeo_.Reset();
    bladeBloomBrush_.Reset();
    bareBloomBrush_.Reset();
    bladeGradBrush_.Reset();
    valGradBrush_.Reset();
    tagLayout_.Reset();
    valLayout_.Reset();
    subLayout_.Reset();
    tickerSprite_.Reset();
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
    cachedBladeRgb_ = 0xFFFFFFFFu;
    cachedBareRgb_ = 0xFFFFFFFFu;
    cachedBladeGradKey_ = 0xFFFFFFFFFFFFFFFFull;
    cachedTickerW_ = -1;
    cachedTickerBare_ = false;
    cachedTickerRgb1_ = 0xFFFFFFFFu;
    cachedTickerRgb2_ = 0xFFFFFFFFu;
    cachedSpritePxW_ = 0;
    cachedTickerTag_.clear();
    cachedTickerText_.clear();
    cachedTickerSub_.clear();
  }

 private:
  static uint32_t PackRgb(const Rgba& c) {
    auto ch = [](float v) -> uint32_t {
      return static_cast<uint32_t>(std::clamp(static_cast<int>(std::round(v * 255.0f)), 0, 255));
    };
    return (ch(c.r) << 16) | (ch(c.g) << 8) | ch(c.b);
  }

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

    // Crisp 4-direction cardinal dark contour for bright/dark gameplay legibility
    const float cx[4] = {-contourRadius, contourRadius, 0.0f, 0.0f};
    const float cy[4] = {0.0f, 0.0f, -contourRadius, contourRadius};
    solidBrush->SetColor(D2D1::ColorF(3.0f / 255.0f, 7.0f / 255.0f, 18.0f / 255.0f, 0.90f * alpha));
    for (int i = 0; i < 4; ++i) {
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
      D2D1_ROUNDED_RECT backing = D2D1::RoundedRect(D2D1::RectF(2.0f, 3.0f, cardW - 2.0f, 41.0f), 12.0f, 12.0f);
      brush->SetColor(D2D1::ColorF(10.0f / 255.0f, 15.0f / 255.0f, 28.0f / 255.0f, 0.96f * op));
      ctx.d2d->FillRoundedRectangle(backing, brush);
    }

    float t = model_.TransitionProgress();
    float slideY = (1.0f - t) * 12.0f;
    float slideX = (1.0f - t) * 6.0f;
    float contentAlpha = op * t;

    uint32_t accentRgb = PackRgb(accent);
    uint64_t gradKey = (static_cast<uint64_t>(accentRgb) << 32) | static_cast<uint64_t>(PackRgb(accent2));

    float beatPulse = (cfg.bpmSync && hr.active) ? ComputeBeatPulse(ctx.nowSec, hr.beatSec) : 0.0f;
    float tagStartX = isBare ? 23.0f : 27.0f;

    // 1. SOURCE_OVER base geometry + clipped pre-baked 2x text sprite
    if (!isBare) {
      if (bladeGeo_) {
        brush->SetColor(D2D1::ColorF(3.0f / 255.0f, 7.0f / 255.0f, 18.0f / 255.0f, 0.78f * op));
        ctx.d2d->DrawGeometry(bladeGeo_.Get(), brush, 2.0f, roundCapStroke_.Get());

        if (ctx.d2d && (!bladeGradBrush_ || cachedBladeGradKey_ != gradKey)) {
          bladeGradBrush_.Reset();
          D2D1_GRADIENT_STOP bStops[2] = {
              {0.0f, ToD2D(accent, 1.0f)},
              {1.0f, ToD2D(accent2, 1.0f)},
          };
          Microsoft::WRL::ComPtr<ID2D1GradientStopCollection> gsc;
          if (SUCCEEDED(ctx.d2d->CreateGradientStopCollection(bStops, 2, &gsc))) {
            ctx.d2d->CreateLinearGradientBrush(
                D2D1::LinearGradientBrushProperties(D2D1::Point2F(16.0f, 9.5f), D2D1::Point2F(14.5f, 35.5f)),
                gsc.Get(), &bladeGradBrush_);
          }
          cachedBladeGradKey_ = gradKey;
        }
        if (bladeGradBrush_) {
          bladeGradBrush_->SetOpacity(op);
          ctx.d2d->FillGeometry(bladeGeo_.Get(), bladeGradBrush_.Get());
        } else {
          brush->SetColor(ToD2D(accent, op));
          ctx.d2d->FillGeometry(bladeGeo_.Get(), brush);
        }

        brush->SetColor(D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.78f * op));
        ctx.d2d->DrawLine(D2D1::Point2F(17.7f, 12.0f), D2D1::Point2F(13.2f, 33.0f),
                          brush, 1.05f, roundCapStroke_.Get());
      }
    } else {
      if (bareDiaGeo_) {
        brush->SetColor(D2D1::ColorF(3.0f / 255.0f, 7.0f / 255.0f, 18.0f / 255.0f, 0.85f * op));
        ctx.d2d->DrawGeometry(bareDiaGeo_.Get(), brush, 1.6f, roundCapStroke_.Get());
        brush->SetColor(ToD2D(accent, op));
        ctx.d2d->FillGeometry(bareDiaGeo_.Get(), brush);
      }
    }

    ctx.d2d->PushAxisAlignedClip(D2D1::RectF(0.0f, 0.0f, cardW, 44.0f), D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
    if (tickerSprite_) {
      ctx.d2d->DrawBitmap(
          tickerSprite_.Get(),
          D2D1::RectF(slideX, slideY, slideX + tickerSpriteW_, slideY + 44.0f),
          contentAlpha, D2D1_INTERPOLATION_MODE_LINEAR);
    }
    ctx.d2d->PopAxisAlignedClip();

    // 2. Single contiguous ADD pass: blade/bare bloom + laser glint + cross-flare + 3 rising embers + swap flash
    ctx.d2d->SetPrimitiveBlend(D2D1_PRIMITIVE_BLEND_ADD);
    if (!isBare) {
      float bloomRx = 16.5f * (1.0f + beatPulse * 0.18f);
      float bloomRy = 22.5f * (1.0f + beatPulse * 0.18f);
      if (ctx.d2d && (!bladeBloomBrush_ || cachedBladeRgb_ != accentRgb)) {
        bladeBloomBrush_.Reset();
        D2D1_GRADIENT_STOP bloomStops[3] = {
            {0.0f, ToD2D(accent, 1.0f)},
            {0.55f, ToD2D(accent, 0.30f)},
            {1.0f, ToD2D(accent, 0.0f)},
        };
        Microsoft::WRL::ComPtr<ID2D1GradientStopCollection> bsc;
        if (SUCCEEDED(ctx.d2d->CreateGradientStopCollection(bloomStops, 3, &bsc))) {
          ctx.d2d->CreateRadialGradientBrush(
              D2D1::RadialGradientBrushProperties(D2D1::Point2F(15.2f, 22.5f), D2D1::Point2F(0, 0), bloomRx, bloomRy),
              bsc.Get(), &bladeBloomBrush_);
        }
        cachedBladeRgb_ = accentRgb;
      }
      if (bladeBloomBrush_) {
        bladeBloomBrush_->SetRadiusX(bloomRx);
        bladeBloomBrush_->SetRadiusY(bloomRy);
        bladeBloomBrush_->SetOpacity(std::min(1.0f, 0.45f + beatPulse * 0.28f) * op);
        ctx.d2d->FillEllipse(D2D1::Ellipse(D2D1::Point2F(15.2f, 22.5f), bloomRx, bloomRy), bladeBloomBrush_.Get());
      }
      if (bladeGeo_) {
        float uGlint = 0.5f + 0.36f * std::sin(static_cast<float>(ctx.nowSec * 2.4));
        float gx = 17.7f + (13.2f - 17.7f) * uGlint;
        float gy = 12.0f + (33.0f - 12.0f) * uGlint;
        float dx = -0.68f, dy = 3.2f;
        brush->SetColor(ToD2D(accent2, 0.62f * op));
        ctx.d2d->DrawLine(D2D1::Point2F(gx - dx, gy - dy), D2D1::Point2F(gx + dx, gy + dy),
                          brush, 3.4f, roundCapStroke_.Get());
        brush->SetColor(D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.98f * op));
        ctx.d2d->DrawLine(D2D1::Point2F(gx - dx * 0.65f, gy - dy * 0.65f),
                          D2D1::Point2F(gx + dx * 0.65f, gy + dy * 0.65f),
                          brush, 1.6f, roundCapStroke_.Get());
        brush->SetColor(D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.68f * op));
        ctx.d2d->DrawLine(D2D1::Point2F(gx - 5.2f, gy), D2D1::Point2F(gx + 5.2f, gy),
                          brush, 1.0f, roundCapStroke_.Get());

        for (int ei = 0; ei < 3; ++ei) {
          float ep = static_cast<float>(std::fmod(ctx.nowSec * (0.55 + ei * 0.17) + ei * 0.33, 1.0));
          float ex = 14.0f + static_cast<float>(ei) * 1.8f + ep * 4.5f;
          float ey = 32.0f - ep * 20.0f;
          float ea = (1.0f - ep) * (1.0f - ep) * 0.72f * op;
          brush->SetColor(ToD2D(MixColor(accent, Rgba{1, 1, 1, 1}, 0.5f), ea));
          ctx.d2d->FillEllipse(D2D1::Ellipse(D2D1::Point2F(ex, ey), 1.3f * (1.0f - 0.3f * ep), 1.3f * (1.0f - 0.3f * ep)), brush);
        }
      }
    } else {
      float bareR = 11.0f * (1.0f + beatPulse * 0.16f);
      if (ctx.d2d && (!bareBloomBrush_ || cachedBareRgb_ != accentRgb)) {
        bareBloomBrush_.Reset();
        D2D1_GRADIENT_STOP bloomStops[2] = {
            {0.0f, ToD2D(accent, 1.0f)},
            {1.0f, ToD2D(accent, 0.0f)},
        };
        Microsoft::WRL::ComPtr<ID2D1GradientStopCollection> bsc;
        if (SUCCEEDED(ctx.d2d->CreateGradientStopCollection(bloomStops, 2, &bsc))) {
          ctx.d2d->CreateRadialGradientBrush(
              D2D1::RadialGradientBrushProperties(D2D1::Point2F(12.0f, 22.0f), D2D1::Point2F(0, 0), bareR, bareR),
              bsc.Get(), &bareBloomBrush_);
        }
        cachedBareRgb_ = accentRgb;
      }
      if (bareBloomBrush_) {
        bareBloomBrush_->SetRadiusX(bareR);
        bareBloomBrush_->SetRadiusY(bareR);
        bareBloomBrush_->SetOpacity(std::min(1.0f, 0.38f + beatPulse * 0.24f) * op);
        ctx.d2d->FillEllipse(D2D1::Ellipse(D2D1::Point2F(12.0f, 22.0f), bareR, bareR), bareBloomBrush_.Get());
      }
    }
    if (t < 0.99f) {
      float flashSpan = std::max(40.0f, (cardW - tagStartX - 18.0f) * t);
      brush->SetColor(ToD2D(accent2, 0.72f * (1.0f - t) * op));
      ctx.d2d->DrawLine(
          D2D1::Point2F(tagStartX, 39.0f),
          D2D1::Point2F(tagStartX + flashSpan, 39.0f),
          brush, 1.8f, roundCapStroke_.Get());
    }
    ctx.d2d->SetPrimitiveBlend(D2D1_PRIMITIVE_BLEND_SOURCE_OVER);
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

  void EnsureResources(const RenderContext& ctx) {
    if (ctx.d2d && !solidBrush_) {
      ctx.d2d->CreateSolidColorBrush(D2D1::ColorF(1, 1, 1, 1), &solidBrush_);
    }
    if (ctx.d2d && !solidBrush2_) {
      ctx.d2d->CreateSolidColorBrush(D2D1::ColorF(1, 1, 1, 1), &solidBrush2_);
    }
    if (ctx.d2d && !valGradBrush_) {
      D2D1_GRADIENT_STOP valStops[2] = {
          {0.0f, D2D1::ColorF(1.0f, 1.0f, 1.0f, 1.0f)},
          {1.0f, D2D1::ColorF(226.0f / 255.0f, 238.0f / 255.0f, 1.0f, 1.0f)},
      };
      Microsoft::WRL::ComPtr<ID2D1GradientStopCollection> vsc;
      if (SUCCEEDED(ctx.d2d->CreateGradientStopCollection(valStops, 2, &vsc))) {
        ctx.d2d->CreateLinearGradientBrush(
            D2D1::LinearGradientBrushProperties(D2D1::Point2F(0.0f, 11.0f), D2D1::Point2F(0.0f, 31.0f)),
            vsc.Get(), &valGradBrush_);
      }
    }
    ID2D1Factory* factory = ctx.d2dFactory;
    IDWriteFactory* dw = ctx.dwrite;
    if (factory && !bladeGeo_) {
      CreatePolygonGeometry(factory, {{16.0f, 9.5f}, {20.5f, 9.5f}, {14.5f, 35.5f}, {10.0f, 35.5f}}, true, bladeGeo_);
    }
    if (factory && !bareDiaGeo_) {
      CreatePolygonGeometry(factory, {{12.0f, 17.5f}, {16.5f, 22.0f}, {12.0f, 26.5f}, {7.5f, 22.0f}}, true, bareDiaGeo_);
    }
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
  uint32_t cachedBladeRgb_ = 0xFFFFFFFFu;
  uint32_t cachedBareRgb_ = 0xFFFFFFFFu;
  uint64_t cachedBladeGradKey_ = 0xFFFFFFFFFFFFFFFFull;
  int cachedTickerW_ = -1;
  bool cachedTickerBare_ = false;
  uint32_t cachedTickerRgb1_ = 0xFFFFFFFFu;
  uint32_t cachedTickerRgb2_ = 0xFFFFFFFFu;
  UINT32 cachedSpritePxW_ = 0;
  float tickerSpriteW_ = 360.0f;
  std::string cachedTickerTag_;
  std::string cachedTickerText_;
  std::string cachedTickerSub_;
  float cachedSlashX_ = 55.0f;
  float cachedValX_ = 71.0f;
  float cachedSubX_ = 160.0f;
  Microsoft::WRL::ComPtr<ID2D1SolidColorBrush> solidBrush_;
  Microsoft::WRL::ComPtr<ID2D1SolidColorBrush> solidBrush2_;
  Microsoft::WRL::ComPtr<ID2D1PathGeometry> bladeGeo_;
  Microsoft::WRL::ComPtr<ID2D1PathGeometry> bareDiaGeo_;
  Microsoft::WRL::ComPtr<ID2D1RadialGradientBrush> bladeBloomBrush_;
  Microsoft::WRL::ComPtr<ID2D1RadialGradientBrush> bareBloomBrush_;
  Microsoft::WRL::ComPtr<ID2D1LinearGradientBrush> bladeGradBrush_;
  Microsoft::WRL::ComPtr<ID2D1LinearGradientBrush> valGradBrush_;
  Microsoft::WRL::ComPtr<IDWriteTextLayout> tagLayout_;
  Microsoft::WRL::ComPtr<IDWriteTextLayout> valLayout_;
  Microsoft::WRL::ComPtr<IDWriteTextLayout> subLayout_;
  Microsoft::WRL::ComPtr<ID2D1Bitmap1> tickerSprite_;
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
