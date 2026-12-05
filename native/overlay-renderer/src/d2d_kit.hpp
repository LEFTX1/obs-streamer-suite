#pragma once

#include <d2d1_1.h>
#include <dwrite.h>
#include <wrl/client.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <initializer_list>

#include "module_interface.hpp"
#include "suite/design_tokens.hpp"

namespace suite::native::d2dkit {

inline uint32_t PackRgb(const Rgba& c) {
  auto ch = [](float v) -> uint32_t {
    return static_cast<uint32_t>(std::clamp(static_cast<int>(std::round(v * 255.0f)), 0, 255));
  };
  return (ch(c.r) << 16) | (ch(c.g) << 8) | ch(c.b);
}

inline D2D1_COLOR_F DesignColor(const float rgba[4], float alpha = 1.0f) {
  return D2D1::ColorF(rgba[0], rgba[1], rgba[2], alpha);
}

inline bool MakeLinearGrad(
    ID2D1DeviceContext* d2d,
    D2D1_POINT_2F p0,
    D2D1_POINT_2F p1,
    std::initializer_list<D2D1_GRADIENT_STOP> stops,
    Microsoft::WRL::ComPtr<ID2D1LinearGradientBrush>& outBrush) {
  outBrush.Reset();
  if (!d2d || stops.size() == 0) return false;
  Microsoft::WRL::ComPtr<ID2D1GradientStopCollection> sc;
  if (FAILED(d2d->CreateGradientStopCollection(stops.begin(), static_cast<UINT32>(stops.size()), &sc))) {
    return false;
  }
  return SUCCEEDED(d2d->CreateLinearGradientBrush(D2D1::LinearGradientBrushProperties(p0, p1), sc.Get(), &outBrush));
}

inline bool MakeRadialGrad(
    ID2D1DeviceContext* d2d,
    D2D1_POINT_2F center,
    float rx,
    float ry,
    std::initializer_list<D2D1_GRADIENT_STOP> stops,
    Microsoft::WRL::ComPtr<ID2D1RadialGradientBrush>& outBrush) {
  outBrush.Reset();
  if (!d2d || stops.size() == 0) return false;
  Microsoft::WRL::ComPtr<ID2D1GradientStopCollection> sc;
  if (FAILED(d2d->CreateGradientStopCollection(stops.begin(), static_cast<UINT32>(stops.size()), &sc))) {
    return false;
  }
  return SUCCEEDED(d2d->CreateRadialGradientBrush(
      D2D1::RadialGradientBrushProperties(center, D2D1::Point2F(0.0f, 0.0f), rx, ry), sc.Get(), &outBrush));
}

inline bool MakeStrokeStyle(
    ID2D1Factory* factory,
    D2D1_CAP_STYLE cap,
    D2D1_LINE_JOIN join,
    const float* dashes,
    UINT32 dashCount,
    Microsoft::WRL::ComPtr<ID2D1StrokeStyle>& outStyle) {
  outStyle.Reset();
  if (!factory) return false;
  D2D1_STROKE_STYLE_PROPERTIES props = D2D1::StrokeStyleProperties(
      cap, cap, cap, join, 10.0f,
      (dashes && dashCount > 0) ? D2D1_DASH_STYLE_CUSTOM : D2D1_DASH_STYLE_SOLID, 0.0f);
  return SUCCEEDED(factory->CreateStrokeStyle(props, dashes, dashCount, &outStyle));
}

inline bool EnsureTargetBitmap(
    ID2D1DeviceContext* d2d,
    UINT32 pxW,
    UINT32 pxH,
    UINT32& cachedW,
    UINT32& cachedH,
    Microsoft::WRL::ComPtr<ID2D1Bitmap1>& bmp) {
  if (!d2d || pxW == 0 || pxH == 0) return false;
  if (bmp && cachedW == pxW && cachedH == pxH) return true;
  bmp.Reset();
  D2D1_BITMAP_PROPERTIES1 bp = D2D1::BitmapProperties1(
      D2D1_BITMAP_OPTIONS_TARGET,
      D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED));
  if (FAILED(d2d->CreateBitmap(D2D1::SizeU(pxW, pxH), nullptr, 0, bp, &bmp))) {
    cachedW = 0;
    cachedH = 0;
    return false;
  }
  cachedW = pxW;
  cachedH = pxH;
  return true;
}

inline void DrawExtrudedTextLayout(
    ID2D1DeviceContext* d2d,
    ID2D1SolidColorBrush* solidBrush,
    IDWriteTextLayout* layout,
    float originX,
    float originY,
    ID2D1Brush* fillBrush,
    float contourRadius,
    float alpha,
    const Rgba* neonGlowOpt = nullptr) {
  if (!d2d || !solidBrush || !layout || alpha <= 0.005f) return;

  if (neonGlowOpt) {
    solidBrush->SetColor(ToD2D(*neonGlowOpt, 0.28f * alpha));
    const float gx[4] = {-1.4f, 1.4f, 0.0f, 0.0f};
    const float gy[4] = {0.0f, 0.0f, -1.4f, 1.4f};
    for (int i = 0; i < 4; ++i) {
      d2d->DrawTextLayout(D2D1::Point2F(originX + gx[i], originY + gy[i]), layout, solidBrush,
                          D2D1_DRAW_TEXT_OPTIONS_NONE);
    }
  }

  solidBrush->SetColor(DesignColor(design::kShadowRgb, 0.34f * alpha));
  d2d->DrawTextLayout(D2D1::Point2F(originX, originY + 1.8f), layout, solidBrush, D2D1_DRAW_TEXT_OPTIONS_NONE);
  solidBrush->SetColor(DesignColor(design::kShadowRgb, 0.52f * alpha));
  d2d->DrawTextLayout(D2D1::Point2F(originX + 1.5f, originY + 2.4f), layout, solidBrush, D2D1_DRAW_TEXT_OPTIONS_NONE);

  const float cx[4] = {-contourRadius, contourRadius, 0.0f, 0.0f};
  const float cy[4] = {0.0f, 0.0f, -contourRadius, contourRadius};
  solidBrush->SetColor(DesignColor(design::kCasingRgb, 0.90f * alpha));
  for (int i = 0; i < 4; ++i) {
    d2d->DrawTextLayout(D2D1::Point2F(originX + cx[i], originY + cy[i]), layout, solidBrush,
                        D2D1_DRAW_TEXT_OPTIONS_NONE);
  }

  d2d->DrawTextLayout(D2D1::Point2F(originX, originY), layout, fillBrush, D2D1_DRAW_TEXT_OPTIONS_NONE);
}

}  // namespace suite::native::d2dkit
