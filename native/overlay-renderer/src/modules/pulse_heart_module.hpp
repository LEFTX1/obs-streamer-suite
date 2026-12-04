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
    model_.SetDemo(98, false);
    for (int i = 0; i < 64; ++i) {
      model_.Tick(nowSec + i * 0.02);
    }
  }

  bool Tick(double nowSec) override { return model_.Tick(nowSec); }

  D2D1_SIZE_F MeasurePreferredSize() const override {
    float s = static_cast<float>(model_.Style().scale) / 100.0f;
    return D2D1::SizeF(std::round(360.0f * s), std::round(188.0f * s));
  }

  void Render(const RenderContext& ctx) override {
    const PulseStyleConfig& st = model_.Style();
    HrVisuals hr = model_.Visuals();
    EnsureResources(ctx);

    float s = static_cast<float>(st.scale) / 100.0f;
    D2D1_MATRIX_3X2_F saved{};
    ctx.d2d->GetTransform(&saved);
    ctx.d2d->SetTransform(D2D1::Matrix3x2F::Scale(s, s) * saved);

    Microsoft::WRL::ComPtr<ID2D1SolidColorBrush> brush;
    ctx.d2d->CreateSolidColorBrush(D2D1::ColorF(1, 1, 1, 1), &brush);
    if (!brush) {
      ctx.d2d->SetTransform(saved);
      return;
    }

    Rgba accent = hr.active ? hr.accent : ParseHexColor("#38bdf8");
    if (st.bgAlpha >= 0) {
      float bgOp = static_cast<float>(st.bgAlpha) / 100.0f;
      D2D1_ROUNDED_RECT bg = D2D1::RoundedRect(D2D1::RectF(4, 4, 356, 184), 22, 22);
      brush->SetColor(D2D1::ColorF(7.0f / 255.0f, 11.0f / 255.0f, 22.0f / 255.0f, bgOp));
      ctx.d2d->FillRoundedRectangle(bg, brush.Get());
      brush->SetColor(ToD2D(accent, 0.42f));
      ctx.d2d->DrawRoundedRectangle(bg, brush.Get(), 1.4f);
    }

    float leftOffset = 18.0f;
    if (st.showHeart) {
      float cx = 74.0f, cy = 84.0f;
      // Soft radial neon aura behind Clove
      D2D1_GRADIENT_STOP stops[3] = {
          {0.0f, ToD2D(accent, 0.34f + model_.BeatBounce() * 0.16f)},
          {0.65f, ToD2D(accent, 0.12f)},
          {1.0f, ToD2D(accent, 0.0f)},
      };
      Microsoft::WRL::ComPtr<ID2D1GradientStopCollection> sc;
      Microsoft::WRL::ComPtr<ID2D1RadialGradientBrush> rad;
      if (SUCCEEDED(ctx.d2d->CreateGradientStopCollection(stops, 3, &sc)) &&
          SUCCEEDED(ctx.d2d->CreateRadialGradientBrush(
              D2D1::RadialGradientBrushProperties(D2D1::Point2F(cx, cy), D2D1::Point2F(0, 0), 62, 62),
              sc.Get(), &rad))) {
        ctx.d2d->FillEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), 62, 62), rad.Get());
      }

      size_t tierIdx = hr.tier == HrTier::High ? 2 : (hr.tier == HrTier::Mid ? 1 : 0);
      if (model_.Stale()) tierIdx = 0;
      ID2D1Bitmap* bmp = cloveBitmaps_[tierIdx].Get();
      if (bmp) {
        float bounce = 1.0f + model_.BeatBounce() * 0.06f;
        float half = 56.0f * bounce;
        D2D1_RECT_F dst = D2D1::RectF(cx - half, cy - half, cx + half, cy + half);
        ctx.d2d->DrawBitmap(bmp, dst, 1.0f, D2D1_INTERPOLATION_MODE_HIGH_QUALITY_CUBIC);
      } else {
        brush->SetColor(ToD2D(accent, 0.9f));
        ctx.d2d->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), 42, 42), brush.Get(), 3.0f);
      }
      leftOffset = 144.0f;
    }

    // BPM large numeral with 4-way dark outline + drop shadow for bright/dark game legibility
    std::wstring bpmStr = (!model_.Stale() && model_.Bpm() > 0) ? std::to_wstring(model_.Bpm()) : L"--";
    if (bpmFmt_) {
      brush->SetColor(D2D1::ColorF(0.02f, 0.04f, 0.08f, 0.90f));
      const float outlineDx[5] = {-1.5f, 1.5f, 0.0f, 0.0f, 2.0f};
      const float outlineDy[5] = {0.0f, 0.0f, -1.5f, 1.5f, 2.5f};
      for (int k = 0; k < 5; ++k) {
        ctx.d2d->DrawText(bpmStr.c_str(), static_cast<UINT32>(bpmStr.size()), bpmFmt_.Get(),
                          D2D1::RectF(leftOffset + outlineDx[k], 18.0f + outlineDy[k],
                                      342.0f + outlineDx[k], 108.0f + outlineDy[k]),
                          brush.Get());
      }
      brush->SetColor(D2D1::ColorF(1, 1, 1, 1));
      ctx.d2d->DrawText(bpmStr.c_str(), static_cast<UINT32>(bpmStr.size()), bpmFmt_.Get(),
                        D2D1::RectF(leftOffset, 18, 342, 108), brush.Get());
    }

    if (st.showUnit && unitFmt_) {
      brush->SetColor(ToD2D(accent, 0.96f));
      std::wstring unit = st.showMeta ? L"BPM · LIVE" : L"BPM";
      ctx.d2d->DrawText(unit.c_str(), static_cast<UINT32>(unit.size()), unitFmt_.Get(),
                        D2D1::RectF(leftOffset + 2, 98, 344, 122), brush.Get());
    }

    // Scrolling ECG waveform
    if (st.showEcg) {
      float ecgX = leftOffset;
      float ecgY = 148.0f;
      float ecgW = 342.0f - leftOffset;
      std::vector<D2D1_POINT_2F> pts;
      pts.reserve(PulseModel::kEcgSamples);
      for (size_t i = 0; i < PulseModel::kEcgSamples; ++i) {
        float px = ecgX + (static_cast<float>(i) / static_cast<float>(PulseModel::kEcgSamples - 1)) * ecgW;
        float py = ecgY - model_.EcgSampleAt(i) * 26.0f;
        pts.push_back(D2D1::Point2F(px, py));
      }
      Microsoft::WRL::ComPtr<ID2D1PathGeometry> ecgGeo;
      if (SUCCEEDED(CreatePolygonGeometry(ctx.d2dFactory, pts, false, ecgGeo))) {
        brush->SetColor(ToD2D(accent, 0.28f));
        ctx.d2d->DrawGeometry(ecgGeo.Get(), brush.Get(), 5.5f);
        brush->SetColor(ToD2D(accent, 0.96f));
        ctx.d2d->DrawGeometry(ecgGeo.Get(), brush.Get(), 2.2f);
      }
      if (!pts.empty()) {
        brush->SetColor(D2D1::ColorF(1, 1, 1, 0.98f));
        ctx.d2d->FillEllipse(D2D1::Ellipse(pts.back(), 3.2f, 3.2f), brush.Get());
      }
    }

    ctx.d2d->SetTransform(saved);
  }

  const PulseModel& Model() const { return model_; }

  void ReleaseGpuResources() override {
    for (auto& bmp : cloveBitmaps_) bmp.Reset();
    bpmFmt_.Reset();
    unitFmt_.Reset();
    assetsLoaded_ = false;
  }

 private:
  void EnsureResources(const RenderContext& ctx) {
    if (ctx.dwrite && !bpmFmt_) {
      float fz = std::clamp(static_cast<float>(model_.Style().fontSize), 36.0f, 110.0f);
      ctx.dwrite->CreateTextFormat(L"Bahnschrift", nullptr, DWRITE_FONT_WEIGHT_BLACK, DWRITE_FONT_STYLE_NORMAL,
                                   DWRITE_FONT_STRETCH_NORMAL, fz, L"zh-CN", &bpmFmt_);
      if (bpmFmt_) {
        bpmFmt_->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
      }
    }
    if (ctx.dwrite && !unitFmt_) {
      ctx.dwrite->CreateTextFormat(L"Bahnschrift", nullptr, DWRITE_FONT_WEIGHT_BOLD, DWRITE_FONT_STYLE_NORMAL,
                                   DWRITE_FONT_STRETCH_NORMAL, 13.0f, L"zh-CN", &unitFmt_);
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
  Microsoft::WRL::ComPtr<ID2D1Bitmap> cloveBitmaps_[3];
  Microsoft::WRL::ComPtr<IDWriteTextFormat> bpmFmt_;
  Microsoft::WRL::ComPtr<IDWriteTextFormat> unitFmt_;
};

}  // namespace suite::native
