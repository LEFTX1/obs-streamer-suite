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
    return D2D1::SizeF(std::round(w * s), std::round(172.0f * s));
  }

  void Render(const RenderContext& ctx) override {
    const GearConfig& cfg = model_.Config();
    float s = static_cast<float>(cfg.scale) / 100.0f;
    float cardW = static_cast<float>(cfg.width);
    float cardH = 164.0f;

    model_.ObservePeaks(ctx.pulse.bpm, ctx.pulse.stale, 0);
    HrVisuals hr = ResolveHrTier(
        ctx.pulse.bpm, ctx.pulse.midBpm, ctx.pulse.highBpm,
        ctx.pulse.stale || !cfg.bpmSync, ctx.pulse.zoneColor, ctx.pulse.customColor);
    Rgba accent = (cfg.bpmSync && hr.active) ? hr.accent : ParseHexColor(cfg.accent);
    float op = static_cast<float>(cfg.opacity) / 100.0f;

    EnsureTextFormats(ctx.dwrite);
    Microsoft::WRL::ComPtr<ID2D1SolidColorBrush> brush;
    ctx.d2d->CreateSolidColorBrush(D2D1::ColorF(1, 1, 1, 1), &brush);
    if (!brush) return;

    D2D1_MATRIX_3X2_F saved{};
    ctx.d2d->GetTransform(&saved);
    ctx.d2d->SetTransform(D2D1::Matrix3x2F::Scale(s, s) * saved);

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
    badgeFmt_.Reset();
    titleFmt_.Reset();
    heroFmt_.Reset();
    pillFmt_.Reset();
    subFmt_.Reset();
    rowKeyFmt_.Reset();
    rowValFmt_.Reset();
  }

 private:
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

  void EnsureTextFormats(IDWriteFactory* dw) {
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
  }

  GearModel model_;
  int lastBpm_ = 0;
  bool lastStale_ = true;
  Microsoft::WRL::ComPtr<IDWriteTextFormat> badgeFmt_;
  Microsoft::WRL::ComPtr<IDWriteTextFormat> titleFmt_;
  Microsoft::WRL::ComPtr<IDWriteTextFormat> heroFmt_;
  Microsoft::WRL::ComPtr<IDWriteTextFormat> pillFmt_;
  Microsoft::WRL::ComPtr<IDWriteTextFormat> subFmt_;
  Microsoft::WRL::ComPtr<IDWriteTextFormat> rowKeyFmt_;
  Microsoft::WRL::ComPtr<IDWriteTextFormat> rowValFmt_;
};

}  // namespace suite::native
