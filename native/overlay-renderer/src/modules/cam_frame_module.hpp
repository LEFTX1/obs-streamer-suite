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
    Rgba hotGlowCol = MixColor(g.effC1, Rgba{1.0f, 1.0f, 1.0f, 1.0f}, 0.40f);

    if (model_.Config().corner == "round") {
      D2D1_ROUNDED_RECT rrOuter = D2D1::RoundedRect(D2D1::RectF(g.pad, g.pad, g.pad + g.fw, g.pad + g.fh), g.cs, g.cs);
      if (g.effGlow > 0.0f) {
        brush->SetColor(ToD2D(g.effC2, 0.10f * g.effGlow));
        ctx.d2d->DrawRoundedRectangle(rrOuter, brush, g.T + 22.0f * g.effGlow + 4.0f);
        brush->SetColor(ToD2D(g.effC1, 0.28f * g.effGlow));
        ctx.d2d->DrawRoundedRectangle(rrOuter, brush, g.T + 10.5f * g.effGlow + 2.6f);
        brush->SetColor(ToD2D(hotGlowCol, 0.48f * g.effGlow));
        ctx.d2d->DrawRoundedRectangle(rrOuter, brush, g.T + 3.6f * g.effGlow + 1.2f);
      }
      brush->SetColor(D2D1::ColorF(9.0f / 255.0f, 11.0f / 255.0f, 16.0f / 255.0f, 0.88f));
      ctx.d2d->DrawRoundedRectangle(rrOuter, brush, g.T + 3.5f);
      ID2D1LinearGradientBrush* rimBrush = GetOrUpdateRimBrush(ctx.d2d, g, ctx.nowSec);
      if (rimBrush) {
        ctx.d2d->DrawRoundedRectangle(rrOuter, rimBrush, g.T);
      }
    } else {
      if (g.effGlow > 0.0f) {
        brush->SetColor(ToD2D(g.effC2, 0.10f * g.effGlow));
        ctx.d2d->DrawGeometry(outerGeo_.Get(), brush, g.T + 22.0f * g.effGlow + 4.0f, roundStroke_.Get());
        brush->SetColor(ToD2D(g.effC1, 0.28f * g.effGlow));
        ctx.d2d->DrawGeometry(outerGeo_.Get(), brush, g.T + 10.5f * g.effGlow + 2.6f, roundStroke_.Get());
        brush->SetColor(ToD2D(hotGlowCol, 0.48f * g.effGlow));
        ctx.d2d->DrawGeometry(outerGeo_.Get(), brush, g.T + 3.6f * g.effGlow + 1.2f, roundStroke_.Get());
      }
      brush->SetColor(D2D1::ColorF(9.0f / 255.0f, 11.0f / 255.0f, 16.0f / 255.0f, 0.88f));
      ctx.d2d->DrawGeometry(outerGeo_.Get(), brush, g.T + 3.5f, roundStroke_.Get());

      ID2D1LinearGradientBrush* rimBrush = GetOrUpdateRimBrush(ctx.d2d, g, ctx.nowSec);
      if (rimBrush) {
        ctx.d2d->DrawGeometry(outerGeo_.Get(), rimBrush, g.T, roundStroke_.Get());
      }
    }

    if (innerGeo_ && model_.Config().corner != "round") {
      brush->SetColor(D2D1::ColorF(1, 1, 1, 0.24f + 0.16f * flare));
      ctx.d2d->DrawGeometry(innerGeo_.Get(), brush, 1.0f);
    }

    if (g.showBrackets) {
      float midX = g.pad + g.fw * 0.5f;
      float maxTravel = std::min(g.fw * 0.15f, std::max(0.0f, g.fw * 0.5f - g.sheenHalf - g.cs - 6.0f));
      float runnerShift = std::sin(static_cast<float>(ctx.nowSec * (g.hrActive ? 2.4 : 1.1))) * maxTravel;
      float sx0 = midX + runnerShift - g.sheenHalf;
      float sx1 = midX + runnerShift + g.sheenHalf;
      brush->SetColor(ToD2D(g.effC2, 0.30f + 0.28f * flare));
      ctx.d2d->DrawLine(D2D1::Point2F(sx0, g.pad), D2D1::Point2F(sx1, g.pad),
                        brush, g.sheenW + 4.4f, roundStroke_.Get());
      brush->SetColor(D2D1::ColorF(1, 1, 1, 0.68f + 0.25f * flare));
      ctx.d2d->DrawLine(D2D1::Point2F(sx0, g.pad), D2D1::Point2F(sx1, g.pad),
                        brush, g.sheenW, roundStroke_.Get());

      brush->SetColor(D2D1::ColorF(0.97f, 0.98f, 0.99f, 0.94f));
      for (const auto& bGeo : bracketGeos_) {
        if (bGeo) ctx.d2d->DrawGeometry(bGeo.Get(), brush, g.bracketThick, bracketStroke_.Get());
      }
      for (size_t i = 0; i < accentGeos_.size(); ++i) {
        if (accentGeos_[i]) {
          const Rgba& aCol = (i == 0 ? g.effC1 : g.effC2);
          brush->SetColor(ToD2D(aCol, 0.26f + 0.34f * flare));
          ctx.d2d->DrawGeometry(accentGeos_[i].Get(), brush, 6.2f, bracketStroke_.Get());
          brush->SetColor(ToD2D(MixColor(aCol, Rgba{1.0f, 1.0f, 1.0f, 1.0f}, 0.32f * flare)));
          ctx.d2d->DrawGeometry(accentGeos_[i].Get(), brush, 2.0f, bracketStroke_.Get());
        }
      }
    }

    if (g.showLive) {
      D2D1_ROUNDED_RECT pill = D2D1::RoundedRect(
          D2D1::RectF(g.livePill.x, g.livePill.y, g.livePill.x + g.livePill.w, g.livePill.y + g.livePill.h),
          6.0f, 6.0f);
      brush->SetColor(ToD2D(g.effC1));
      ctx.d2d->FillRoundedRectangle(pill, brush);
      brush->SetColor(D2D1::ColorF(15.0f / 255.0f, 17.0f / 255.0f, 24.0f / 255.0f, 1.0f));
      ctx.d2d->DrawRoundedRectangle(pill, brush, 2.0f);

      double sonarRate = g.hrActive ? (1.0 / std::max(0.28f, g.beatSec)) : 0.85;
      float sp = static_cast<float>(std::fmod(ctx.nowSec * sonarRate, 1.0));
      float sr = 3.4f + sp * 6.4f;
      float sa = 0.68f * (1.0f - sp) * (1.0f - sp);
      brush->SetColor(D2D1::ColorF(1, 1, 1, sa));
      ctx.d2d->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(g.liveDotCenter.x, g.liveDotCenter.y), sr, sr), brush, 1.3f);

      double dotSpeed = g.hrActive ? (6.28318 / std::max(0.25f, g.beatSec)) : 4.6;
      float dotPulse = 0.55f + 0.45f * std::sin(static_cast<float>(ctx.nowSec * dotSpeed));
      brush->SetColor(D2D1::ColorF(1, 1, 1, dotPulse));
      ctx.d2d->FillEllipse(D2D1::Ellipse(D2D1::Point2F(g.liveDotCenter.x, g.liveDotCenter.y), 3.6f, 3.6f), brush);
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
      brush->SetColor(ToD2D(g.effC1));
      ctx.d2d->FillRoundedRectangle(fillR, brush);

      brush->SetColor(ToD2D(g.effC1, 0.34f + 0.24f * g.hrBeat));
      ctx.d2d->FillEllipse(
          D2D1::Ellipse(D2D1::Point2F(g.barKnobCenter.x, g.barKnobCenter.y), g.barKnobR + 3.6f, g.barKnobR + 3.6f),
          brush);
      brush->SetColor(ToD2D(g.effC1));
      ctx.d2d->FillEllipse(D2D1::Ellipse(D2D1::Point2F(g.barKnobCenter.x, g.barKnobCenter.y), g.barKnobR, g.barKnobR), brush);
      brush->SetColor(D2D1::ColorF(1, 1, 1, 1));
      ctx.d2d->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(g.barKnobCenter.x, g.barKnobCenter.y), g.barKnobR, g.barKnobR), brush, 1.8f);
      brush->SetColor(D2D1::ColorF(1, 1, 1, 0.90f));
      ctx.d2d->FillEllipse(
          D2D1::Ellipse(D2D1::Point2F(g.barKnobCenter.x - 1.2f, g.barKnobCenter.y - 1.2f), 1.6f, 1.6f), brush);
    }

    if (!g.displayTag.empty() && tagPlateGeo_) {
      float tx = g.tagPlate.x, ty = g.tagPlate.y, th = g.tagPlate.h;
      brush->SetColor(D2D1::ColorF(17.0f / 255.0f, 19.0f / 255.0f, 26.0f / 255.0f, 0.95f));
      ctx.d2d->FillGeometry(tagPlateGeo_.Get(), brush);
      brush->SetColor(ToD2D(g.effC1));
      ctx.d2d->DrawGeometry(tagPlateGeo_.Get(), brush, 1.8f);
      ctx.d2d->FillRoundedRectangle(
          D2D1::RoundedRect(D2D1::RectF(tx + 8, ty + 6, tx + 11, ty + th - 6), 1.5f, 1.5f), brush);
      if (tagLayout_) {
        brush->SetColor(D2D1::ColorF(0.97f, 0.98f, 0.99f, 1.0f));
        ctx.d2d->DrawTextLayout(
            D2D1::Point2F(tx + 12.0f, ty),
            tagLayout_.Get(), brush, D2D1_DRAW_TEXT_OPTIONS_NONE);
      }
    }
  }

  const CamSlotConfig& Config() const { return model_.Config(); }
  const std::string& Slot() const { return slot_; }
  void SetSize(int w, int h) { model_.SetSize(w, h); }

  void ReleaseGpuResources() override {
    solidBrush_.Reset();
    rimGradBrush_.Reset();
    outerGeo_.Reset();
    innerGeo_.Reset();
    bracketGeos_.clear();
    accentGeos_.clear();
    tagPlateGeo_.Reset();
    roundStroke_.Reset();
    bracketStroke_.Reset();
    liveLayout_.Reset();
    tagLayout_.Reset();
    liveFmt_.Reset();
    tagFmt_.Reset();
    cachedGeoW_ = -1;
    cachedGeoH_ = -1;
    cachedGeoThick_ = -1.0f;
    cachedGeoCs_ = -1;
    cachedGeoCorner_.clear();
    cachedGeoBadgePos_.clear();
    cachedGeoRawTag_.clear();
    cachedGeoLiveBpm_ = -999;
    cachedRimColorKey_ = 0;
  }

 private:
  static uint32_t PackRgb(const Rgba& c) {
    auto b = [](float v) -> uint32_t { return static_cast<uint32_t>(std::clamp(static_cast<int>(std::round(v * 255.0f)), 0, 255)); };
    return (b(c.r) << 16) | (b(c.g) << 8) | b(c.b);
  }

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
    uint64_t colKey = (static_cast<uint64_t>(PackRgb(g.effC1)) << 32) | static_cast<uint64_t>(PackRgb(g.effC2));
    if (!rimGradBrush_ || colKey != cachedRimColorKey_) {
      cachedRimColorKey_ = colKey;
      rimGradBrush_.Reset();
      Rgba hotCore = MixColor(g.effC2, Rgba{1.0f, 1.0f, 1.0f, 1.0f}, 0.60f);
      D2D1_GRADIENT_STOP stops[5] = {
          {0.00f, ToD2D(g.effC1)},
          {0.28f, ToD2D(g.effC2)},
          {0.50f, ToD2D(hotCore)},
          {0.72f, ToD2D(g.effC2)},
          {1.00f, ToD2D(g.effC1)},
      };
      Microsoft::WRL::ComPtr<ID2D1GradientStopCollection> sc;
      if (SUCCEEDED(d2d->CreateGradientStopCollection(stops, 5, &sc))) {
        d2d->CreateLinearGradientBrush(
            D2D1::LinearGradientBrushProperties(D2D1::Point2F(0.0f, 0.0f), D2D1::Point2F(g.W, g.H)),
            sc.Get(), &rimGradBrush_);
      }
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

  void EnsureResources(ID2D1DeviceContext* d2d, ID2D1Factory* factory, IDWriteFactory* dw) {
    if (d2d && !solidBrush_) {
      d2d->CreateSolidColorBrush(D2D1::ColorF(1, 1, 1, 1), &solidBrush_);
    }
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
  int cachedGeoW_ = -1;
  int cachedGeoH_ = -1;
  float cachedGeoThick_ = -1.0f;
  int cachedGeoCs_ = -1;
  std::string cachedGeoCorner_;
  bool cachedGeoShowBrackets_ = true;
  bool cachedGeoShowLive_ = true;
  std::string cachedGeoBadgePos_;
  std::string cachedGeoRawTag_;
  bool cachedGeoBpmSync_ = false;
  int cachedGeoLiveBpm_ = -999;
  std::wstring cachedTagW_;
  uint64_t cachedRimColorKey_ = 0;
  Microsoft::WRL::ComPtr<ID2D1SolidColorBrush> solidBrush_;
  Microsoft::WRL::ComPtr<ID2D1LinearGradientBrush> rimGradBrush_;
  Microsoft::WRL::ComPtr<ID2D1PathGeometry> outerGeo_;
  Microsoft::WRL::ComPtr<ID2D1PathGeometry> innerGeo_;
  std::vector<Microsoft::WRL::ComPtr<ID2D1PathGeometry>> bracketGeos_;
  std::vector<Microsoft::WRL::ComPtr<ID2D1PathGeometry>> accentGeos_;
  Microsoft::WRL::ComPtr<ID2D1PathGeometry> tagPlateGeo_;
  Microsoft::WRL::ComPtr<ID2D1StrokeStyle> roundStroke_;
  Microsoft::WRL::ComPtr<ID2D1StrokeStyle> bracketStroke_;
  Microsoft::WRL::ComPtr<IDWriteTextLayout> liveLayout_;
  Microsoft::WRL::ComPtr<IDWriteTextLayout> tagLayout_;
  Microsoft::WRL::ComPtr<IDWriteTextFormat> liveFmt_;
  Microsoft::WRL::ComPtr<IDWriteTextFormat> tagFmt_;
};

}  // namespace suite::native
