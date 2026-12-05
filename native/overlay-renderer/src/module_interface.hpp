#pragma once

#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <d2d1_1.h>
#include <dwrite.h>
#include <wincodec.h>
#include <wrl/client.h>

#include <functional>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

#include "suite/json_lite.hpp"
#include "suite/theme_palette.hpp"

namespace suite::native {

inline std::wstring Utf8ToWide(std::string_view utf8) {
  if (utf8.empty()) return {};
  int len = MultiByteToWideChar(CP_UTF8, 0, utf8.data(), static_cast<int>(utf8.size()), nullptr, 0);
  if (len <= 0) return {};
  std::wstring out(static_cast<size_t>(len), L'\0');
  MultiByteToWideChar(CP_UTF8, 0, utf8.data(), static_cast<int>(utf8.size()), out.data(), len);
  return out;
}

inline D2D1_COLOR_F ToD2D(const Rgba& c, float extraAlpha = 1.0f) {
  return D2D1::ColorF(c.r, c.g, c.b, c.a * extraAlpha);
}

inline HRESULT CreatePolygonGeometry(
    ID2D1Factory* factory,
    const std::vector<D2D1_POINT_2F>& pts,
    bool closed,
    Microsoft::WRL::ComPtr<ID2D1PathGeometry>& outGeo) {
  if (!factory || pts.empty()) return E_INVALIDARG;
  HRESULT hr = factory->CreatePathGeometry(&outGeo);
  if (FAILED(hr)) return hr;
  Microsoft::WRL::ComPtr<ID2D1GeometrySink> sink;
  hr = outGeo->Open(&sink);
  if (FAILED(hr)) return hr;
  sink->BeginFigure(pts[0], closed ? D2D1_FIGURE_BEGIN_FILLED : D2D1_FIGURE_BEGIN_HOLLOW);
  if (pts.size() > 1) {
    sink->AddLines(&pts[1], static_cast<UINT32>(pts.size() - 1));
  }
  sink->EndFigure(closed ? D2D1_FIGURE_END_CLOSED : D2D1_FIGURE_END_OPEN);
  return sink->Close();
}

struct SharedPulseClock {
  int bpm = 0;
  int midBpm = 92;
  int highBpm = 105;
  bool stale = true;
  bool zoneColor = true;
  std::string customColor = "#ff3b6b";
};

struct RenderContext {
  ID2D1DeviceContext* d2d = nullptr;
  ID2D1Factory* d2dFactory = nullptr;
  IDWriteFactory* dwrite = nullptr;
  IWICImagingFactory* wic = nullptr;
  float width = 1920.0f;
  float height = 1080.0f;
  double nowSec = 0.0;
  std::wstring assetsDir;
  bool editMode = false;
  SharedPulseClock pulse;
};

class IOverlayModule {
 public:
  virtual ~IOverlayModule() = default;
  virtual const char* Name() const = 0;
  virtual void OnMessage(const JsonValue& msg, double nowSec) = 0;
  virtual bool Tick(double nowSec) = 0;
  virtual D2D1_SIZE_F MeasurePreferredSize() const = 0;
  virtual void PrepareFrame(const RenderContext& /*ctx*/) {}
  virtual void Render(const RenderContext& ctx) = 0;

  virtual void EnableDemo(double /*nowSec*/) {}
  virtual void ReleaseGpuResources() {}
  virtual bool OnPointerDown(float /*x*/, float /*y*/, double /*nowSec*/) { return false; }
  virtual bool OnPointerMove(float /*x*/, float /*y*/, double /*nowSec*/) { return false; }
  virtual std::string OnPointerUp(float /*x*/, float /*y*/, double /*nowSec*/) { return {}; }
  virtual std::vector<std::string> ConsumeLiveOutboundPayloads() { return {}; }
  virtual LPCWSTR QueryCursor(float /*x*/, float /*y*/) const { return IDC_ARROW; }
  virtual bool WantsEditMode() const { return false; }
  virtual bool ConsumeEditModeRequest(bool& /*outEdit*/) { return false; }
};

using ModuleFactoryFn = std::function<std::unique_ptr<IOverlayModule>(const std::string& slot)>;

}  // namespace suite::native
