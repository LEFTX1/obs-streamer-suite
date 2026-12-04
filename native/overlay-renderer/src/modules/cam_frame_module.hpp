#pragma once

#include <algorithm>
#include <cmath>
#include <string>
#include <vector>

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

  void Render(const RenderContext& ctx) override {
    CamLayoutGeometry g = model_.ComputeGeometry(
        ctx.nowSec, ctx.pulse.bpm, ctx.pulse.midBpm, ctx.pulse.highBpm,
        ctx.pulse.stale, ctx.pulse.zoneColor, ctx.pulse.customColor);

    EnsureResources(ctx.d2dFactory, ctx.dwrite);
    Microsoft::WRL::ComPtr<ID2D1SolidColorBrush> brush;
    ctx.d2d->CreateSolidColorBrush(D2D1::ColorF(1, 1, 1, 1), &brush);
    if (!brush) return;

    auto toD2dPts = [](const std::vector<Pt2>& pts) {
      std::vector<D2D1_POINT_2F> out;
      out.reserve(pts.size());
      for (const auto& p : pts) out.push_back(D2D1::Point2F(p.x, p.y));
      return out;
    };

    Microsoft::WRL::ComPtr<ID2D1PathGeometry> outerGeo;
    Microsoft::WRL::ComPtr<ID2D1PathGeometry> innerGeo;
    CreatePolygonGeometry(ctx.d2dFactory, toD2dPts(g.outerPoly), true, outerGeo);
    CreatePolygonGeometry(ctx.d2dFactory, toD2dPts(g.innerPoly), true, innerGeo);
    if (!outerGeo) return;

    if (model_.Config().corner == "round") {
      D2D1_ROUNDED_RECT rrOuter = D2D1::RoundedRect(D2D1::RectF(g.pad, g.pad, g.pad + g.fw, g.pad + g.fh), g.cs, g.cs);
      if (g.effGlow > 0.0f) {
        brush->SetColor(ToD2D(g.effC1, 0.15f * g.effGlow));
        ctx.d2d->DrawRoundedRectangle(rrOuter, brush.Get(), g.T + 18.0f * g.effGlow + 3.5f);
        brush->SetColor(ToD2D(g.effC1, 0.36f * g.effGlow));
        ctx.d2d->DrawRoundedRectangle(rrOuter, brush.Get(), g.T + 8.0f * g.effGlow + 2.5f);
      }
      brush->SetColor(D2D1::ColorF(9.0f / 255.0f, 11.0f / 255.0f, 16.0f / 255.0f, 0.88f));
      ctx.d2d->DrawRoundedRectangle(rrOuter, brush.Get(), g.T + 3.5f);
      DrawRimGradRounded(ctx.d2d, g, ctx.nowSec, rrOuter);
    } else {
      if (g.effGlow > 0.0f) {
        brush->SetColor(ToD2D(g.effC1, 0.15f * g.effGlow));
        ctx.d2d->DrawGeometry(outerGeo.Get(), brush.Get(), g.T + 18.0f * g.effGlow + 3.5f, roundStroke_.Get());
        brush->SetColor(ToD2D(g.effC1, 0.36f * g.effGlow));
        ctx.d2d->DrawGeometry(outerGeo.Get(), brush.Get(), g.T + 8.0f * g.effGlow + 2.5f, roundStroke_.Get());
      }
      brush->SetColor(D2D1::ColorF(9.0f / 255.0f, 11.0f / 255.0f, 16.0f / 255.0f, 0.88f));
      ctx.d2d->DrawGeometry(outerGeo.Get(), brush.Get(), g.T + 3.5f, roundStroke_.Get());

      D2D1_GRADIENT_STOP stops[3] = {
          {0.0f, ToD2D(g.effC1)},
          {0.52f, ToD2D(g.effC2)},
          {1.0f, ToD2D(g.effC1)},
      };
      Microsoft::WRL::ComPtr<ID2D1LinearGradientBrush> rimBrush;
      if (CreateRimGradientBrush(ctx.d2d, g, ctx.nowSec, stops, rimBrush)) {
        ctx.d2d->DrawGeometry(outerGeo.Get(), rimBrush.Get(), g.T, roundStroke_.Get());
      }
    }

    if (innerGeo && model_.Config().corner != "round") {
      brush->SetColor(D2D1::ColorF(1, 1, 1, 0.22f));
      ctx.d2d->DrawGeometry(innerGeo.Get(), brush.Get(), 1.0f);
    }

    if (g.showBrackets) {
      float midX = g.pad + g.fw * 0.5f;
      brush->SetColor(D2D1::ColorF(1, 1, 1, 0.48f));
      ctx.d2d->DrawLine(D2D1::Point2F(midX - g.sheenHalf, g.pad), D2D1::Point2F(midX + g.sheenHalf, g.pad),
                        brush.Get(), g.sheenW, roundStroke_.Get());

      float bt = g.bracketThick;
      brush->SetColor(D2D1::ColorF(0.97f, 0.98f, 0.99f, 0.94f));
      for (const auto& poly : g.cornerBrackets) {
        Microsoft::WRL::ComPtr<ID2D1PathGeometry> bGeo;
        if (SUCCEEDED(CreatePolygonGeometry(ctx.d2dFactory, toD2dPts(poly), false, bGeo))) {
          ctx.d2d->DrawGeometry(bGeo.Get(), brush.Get(), bt, bracketStroke_.Get());
        }
      }
      for (size_t i = 0; i < g.accentCorners.size(); ++i) {
        brush->SetColor(ToD2D(i == 0 ? g.effC1 : g.effC2));
        Microsoft::WRL::ComPtr<ID2D1PathGeometry> aGeo;
        if (SUCCEEDED(CreatePolygonGeometry(ctx.d2dFactory, toD2dPts(g.accentCorners[i]), false, aGeo))) {
          ctx.d2d->DrawGeometry(aGeo.Get(), brush.Get(), 2.0f, bracketStroke_.Get());
        }
      }
    }

    if (g.showLive) {
      D2D1_ROUNDED_RECT pill = D2D1::RoundedRect(
          D2D1::RectF(g.livePill.x, g.livePill.y, g.livePill.x + g.livePill.w, g.livePill.y + g.livePill.h),
          6.0f, 6.0f);
      brush->SetColor(ToD2D(g.effC1));
      ctx.d2d->FillRoundedRectangle(pill, brush.Get());
      brush->SetColor(D2D1::ColorF(15.0f / 255.0f, 17.0f / 255.0f, 24.0f / 255.0f, 1.0f));
      ctx.d2d->DrawRoundedRectangle(pill, brush.Get(), 2.0f);

      double dotSpeed = g.hrActive ? (6.28318 / std::max(0.25f, g.beatSec)) : 4.6;
      float dotPulse = 0.55f + 0.45f * std::sin(static_cast<float>(ctx.nowSec * dotSpeed));
      brush->SetColor(D2D1::ColorF(1, 1, 1, dotPulse));
      ctx.d2d->FillEllipse(D2D1::Ellipse(D2D1::Point2F(g.liveDotCenter.x, g.liveDotCenter.y), 3.6f, 3.6f), brush.Get());
      brush->SetColor(D2D1::ColorF(1, 1, 1, 1.0f));
      if (liveFmt_) {
        ctx.d2d->DrawText(L"LIVE", 4, liveFmt_.Get(),
                          D2D1::RectF(g.livePill.x + 22.0f, g.livePill.y, g.livePill.x + g.livePill.w, g.livePill.y + g.livePill.h),
                          brush.Get());
      }
    }

    if (g.showBar) {
      D2D1_ROUNDED_RECT bgBar = D2D1::RoundedRect(
          D2D1::RectF(g.barTrack.x - 2, g.barTrack.y - 2, g.barTrack.x + g.barTrack.w + 2, g.barTrack.y + g.barTrack.h + 2),
          (g.barTrack.h + 4) * 0.5f, (g.barTrack.h + 4) * 0.5f);
      brush->SetColor(D2D1::ColorF(9.0f / 255.0f, 11.0f / 255.0f, 16.0f / 255.0f, 0.88f));
      ctx.d2d->FillRoundedRectangle(bgBar, brush.Get());

      D2D1_ROUNDED_RECT trk = D2D1::RoundedRect(
          D2D1::RectF(g.barTrack.x, g.barTrack.y, g.barTrack.x + g.barTrack.w, g.barTrack.y + g.barTrack.h),
          g.barTrack.h * 0.5f, g.barTrack.h * 0.5f);
      brush->SetColor(D2D1::ColorF(1, 1, 1, 0.28f));
      ctx.d2d->FillRoundedRectangle(trk, brush.Get());

      D2D1_ROUNDED_RECT fillR = D2D1::RoundedRect(
          D2D1::RectF(g.barFill.x, g.barFill.y, g.barFill.x + g.barFill.w, g.barFill.y + g.barFill.h),
          g.barFill.h * 0.5f, g.barFill.h * 0.5f);
      brush->SetColor(ToD2D(g.effC1));
      ctx.d2d->FillRoundedRectangle(fillR, brush.Get());

      ctx.d2d->FillEllipse(D2D1::Ellipse(D2D1::Point2F(g.barKnobCenter.x, g.barKnobCenter.y), g.barKnobR, g.barKnobR), brush.Get());
      brush->SetColor(D2D1::ColorF(1, 1, 1, 1));
      ctx.d2d->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(g.barKnobCenter.x, g.barKnobCenter.y), g.barKnobR, g.barKnobR), brush.Get(), 1.8f);
    }

    if (!g.displayTag.empty()) {
      float tx = g.tagPlate.x, ty = g.tagPlate.y, tw = g.tagPlate.w, th = g.tagPlate.h;
      Microsoft::WRL::ComPtr<ID2D1PathGeometry> plateGeo;
      if (SUCCEEDED(CreatePolygonGeometry(ctx.d2dFactory,
                                          {{tx + 7, ty}, {tx + tw, ty}, {tx + tw - 7, ty + th}, {tx, ty + th}},
                                          true, plateGeo))) {
        brush->SetColor(D2D1::ColorF(17.0f / 255.0f, 19.0f / 255.0f, 26.0f / 255.0f, 0.95f));
        ctx.d2d->FillGeometry(plateGeo.Get(), brush.Get());
        brush->SetColor(ToD2D(g.effC1));
        ctx.d2d->DrawGeometry(plateGeo.Get(), brush.Get(), 1.8f);
        ctx.d2d->FillRoundedRectangle(
            D2D1::RoundedRect(D2D1::RectF(tx + 8, ty + 6, tx + 11, ty + th - 6), 1.5f, 1.5f), brush.Get());
        if (tagFmt_) {
          std::wstring wtag = Utf8ToWide(g.displayTag);
          brush->SetColor(D2D1::ColorF(0.97f, 0.98f, 0.99f, 1.0f));
          ctx.d2d->DrawText(wtag.c_str(), static_cast<UINT32>(wtag.size()), tagFmt_.Get(),
                            D2D1::RectF(tx + 12, ty, tx + tw - 4, ty + th), brush.Get());
        }
      }
    }
  }

  const CamSlotConfig& Config() const { return model_.Config(); }
  const std::string& Slot() const { return slot_; }
  void SetSize(int w, int h) { model_.SetSize(w, h); }

  void ReleaseGpuResources() override {
    roundStroke_.Reset();
    bracketStroke_.Reset();
    liveFmt_.Reset();
    tagFmt_.Reset();
  }

 private:
  static bool CreateRimGradientBrush(
      ID2D1DeviceContext* d2d,
      const CamLayoutGeometry& g,
      double nowSec,
      const D2D1_GRADIENT_STOP (&stops)[3],
      Microsoft::WRL::ComPtr<ID2D1LinearGradientBrush>& outBrush) {
    Microsoft::WRL::ComPtr<ID2D1GradientStopCollection> sc;
    if (FAILED(d2d->CreateGradientStopCollection(stops, 3, &sc))) return false;
    D2D1_POINT_2F p0 = D2D1::Point2F(0.0f, 0.0f);
    D2D1_POINT_2F p1 = D2D1::Point2F(g.W, g.H);
    if (g.hrActive && g.camSpeedSec > 0.1f) {
      double angle = nowSec * (6.28318530718 / static_cast<double>(g.camSpeedSec));
      float cx = g.W * 0.5f;
      float cy = g.H * 0.5f;
      float rx = g.W * 0.52f;
      float ry = g.H * 0.52f;
      float cs = std::cos(static_cast<float>(angle));
      float sn = std::sin(static_cast<float>(angle));
      p0 = D2D1::Point2F(cx - cs * rx, cy - sn * ry);
      p1 = D2D1::Point2F(cx + cs * rx, cy + sn * ry);
    }
    return SUCCEEDED(d2d->CreateLinearGradientBrush(
        D2D1::LinearGradientBrushProperties(p0, p1), sc.Get(), &outBrush));
  }

  void DrawRimGradRounded(ID2D1DeviceContext* d2d, const CamLayoutGeometry& g, double nowSec, const D2D1_ROUNDED_RECT& rr) {
    D2D1_GRADIENT_STOP stops[3] = {
        {0.0f, ToD2D(g.effC1)},
        {0.52f, ToD2D(g.effC2)},
        {1.0f, ToD2D(g.effC1)},
    };
    Microsoft::WRL::ComPtr<ID2D1LinearGradientBrush> rimBrush;
    if (CreateRimGradientBrush(d2d, g, nowSec, stops, rimBrush)) {
      d2d->DrawRoundedRectangle(rr, rimBrush.Get(), g.T);
    }
  }

  void EnsureResources(ID2D1Factory* factory, IDWriteFactory* dw) {
    if (factory && !roundStroke_) {
      D2D1_STROKE_STYLE_PROPERTIES props = D2D1::StrokeStyleProperties(
          D2D1_CAP_STYLE_ROUND, D2D1_CAP_STYLE_ROUND, D2D1_CAP_STYLE_ROUND, D2D1_LINE_JOIN_ROUND);
      factory->CreateStrokeStyle(props, nullptr, 0, &roundStroke_);
    }
    if (factory && !bracketStroke_) {
      D2D1_STROKE_STYLE_PROPERTIES props = D2D1::StrokeStyleProperties(
          D2D1_CAP_STYLE_SQUARE, D2D1_CAP_STYLE_SQUARE, D2D1_CAP_STYLE_FLAT, D2D1_LINE_JOIN_MITER, 10.0f);
      factory->CreateStrokeStyle(props, nullptr, 0, &bracketStroke_);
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

  std::string slot_;
  CamModel model_;
  Microsoft::WRL::ComPtr<ID2D1StrokeStyle> roundStroke_;
  Microsoft::WRL::ComPtr<ID2D1StrokeStyle> bracketStroke_;
  Microsoft::WRL::ComPtr<IDWriteTextFormat> liveFmt_;
  Microsoft::WRL::ComPtr<IDWriteTextFormat> tagFmt_;
};

}  // namespace suite::native
