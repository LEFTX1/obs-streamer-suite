#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <string>
#include <vector>

#include "d2d_kit.hpp"
#include "module_interface.hpp"
#include "suite/input_hud_model.hpp"
#include "suite/theme_palette.hpp"

namespace suite::native {

namespace {

class GlyphOutlineBuilder final : public IDWriteTextRenderer {
 public:
  GlyphOutlineBuilder(ID2D1Factory* factory, ID2D1GeometrySink* sink)
      : factory_(factory), sink_(sink) {}

  HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** ppvObject) override {
    if (!ppvObject) return E_POINTER;
    if (riid == __uuidof(IUnknown) ||
        riid == __uuidof(IDWritePixelSnapping) ||
        riid == __uuidof(IDWriteTextRenderer)) {
      *ppvObject = this;
      AddRef();
      return S_OK;
    }
    *ppvObject = nullptr;
    return E_NOINTERFACE;
  }

  ULONG STDMETHODCALLTYPE AddRef() override {
    return static_cast<ULONG>(InterlockedIncrement(&refCount_));
  }

  ULONG STDMETHODCALLTYPE Release() override {
    return static_cast<ULONG>(InterlockedDecrement(&refCount_));
  }

  HRESULT STDMETHODCALLTYPE IsPixelSnappingDisabled(void* /*clientDrawingContext*/, BOOL* isDisabled) override {
    if (!isDisabled) return E_INVALIDARG;
    *isDisabled = TRUE;
    return S_OK;
  }

  HRESULT STDMETHODCALLTYPE GetCurrentTransform(void* /*clientDrawingContext*/, DWRITE_MATRIX* transform) override {
    if (!transform) return E_INVALIDARG;
    *transform = {1.0f, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f};
    return S_OK;
  }

  HRESULT STDMETHODCALLTYPE GetPixelsPerDip(void* /*clientDrawingContext*/, FLOAT* pixelsPerDip) override {
    if (!pixelsPerDip) return E_INVALIDARG;
    *pixelsPerDip = 1.0f;
    return S_OK;
  }

  HRESULT STDMETHODCALLTYPE DrawGlyphRun(
      void* /*clientDrawingContext*/,
      FLOAT baselineOriginX,
      FLOAT baselineOriginY,
      DWRITE_MEASURING_MODE /*measuringMode*/,
      DWRITE_GLYPH_RUN const* glyphRun,
      DWRITE_GLYPH_RUN_DESCRIPTION const* /*glyphRunDescription*/,
      IUnknown* /*clientDrawingEffect*/) override {
    if (!factory_ || !sink_ || !glyphRun || !glyphRun->fontFace || glyphRun->glyphCount == 0) {
      return S_OK;
    }
    Microsoft::WRL::ComPtr<ID2D1PathGeometry> tmpGeo;
    if (FAILED(factory_->CreatePathGeometry(&tmpGeo))) return E_FAIL;
    Microsoft::WRL::ComPtr<ID2D1GeometrySink> tmpSink;
    if (FAILED(tmpGeo->Open(&tmpSink))) return E_FAIL;
    HRESULT hr = glyphRun->fontFace->GetGlyphRunOutline(
        glyphRun->fontEmSize,
        glyphRun->glyphIndices,
        glyphRun->glyphAdvances,
        glyphRun->glyphOffsets,
        glyphRun->glyphCount,
        glyphRun->isSideways,
        (glyphRun->bidiLevel % 2) != 0,
        tmpSink.Get());
    tmpSink->Close();
    if (FAILED(hr)) return hr;
    return tmpGeo->Simplify(
        D2D1_GEOMETRY_SIMPLIFICATION_OPTION_CUBICS_AND_LINES,
        D2D1::Matrix3x2F::Translation(baselineOriginX, baselineOriginY),
        sink_);
  }

  HRESULT STDMETHODCALLTYPE DrawUnderline(
      void* /*clientDrawingContext*/, FLOAT /*baselineOriginX*/, FLOAT /*baselineOriginY*/,
      DWRITE_UNDERLINE const* /*underline*/, IUnknown* /*clientDrawingEffect*/) override {
    return S_OK;
  }

  HRESULT STDMETHODCALLTYPE DrawStrikethrough(
      void* /*clientDrawingContext*/, FLOAT /*baselineOriginX*/, FLOAT /*baselineOriginY*/,
      DWRITE_STRIKETHROUGH const* /*strikethrough*/, IUnknown* /*clientDrawingEffect*/) override {
    return S_OK;
  }

  HRESULT STDMETHODCALLTYPE DrawInlineObject(
      void* /*clientDrawingContext*/, FLOAT /*originX*/, FLOAT /*originY*/,
      IDWriteInlineObject* /*inlineObject*/, BOOL /*isSideways*/, BOOL /*isRightToLeft*/,
      IUnknown* /*clientDrawingEffect*/) override {
    return S_OK;
  }

 private:
  ID2D1Factory* factory_ = nullptr;
  ID2D1GeometrySink* sink_ = nullptr;
  LONG refCount_ = 1;
};

inline void BuildLabelOutlineGeometry(
    ID2D1Factory* factory,
    IDWriteTextLayout* layout,
    Microsoft::WRL::ComPtr<ID2D1PathGeometry>& outGeo,
    float& outCenterX,
    float& outCenterY) {
  outGeo.Reset();
  outCenterX = 0.0f;
  outCenterY = 0.0f;
  if (!factory || !layout) return;
  Microsoft::WRL::ComPtr<ID2D1PathGeometry> geo;
  if (FAILED(factory->CreatePathGeometry(&geo))) return;
  Microsoft::WRL::ComPtr<ID2D1GeometrySink> sink;
  if (FAILED(geo->Open(&sink))) return;
  sink->SetFillMode(D2D1_FILL_MODE_WINDING);
  GlyphOutlineBuilder renderer(factory, sink.Get());
  HRESULT hr = layout->Draw(nullptr, &renderer, 0.0f, 0.0f);
  HRESULT hrClose = sink->Close();
  if (FAILED(hr) || FAILED(hrClose)) return;
  D2D1_RECT_F bounds{};
  if (FAILED(geo->GetBounds(nullptr, &bounds))) return;
  if (bounds.right <= bounds.left || bounds.bottom <= bounds.top) return;
  outCenterX = (bounds.left + bounds.right) * 0.5f;
  outCenterY = (bounds.top + bounds.bottom) * 0.5f;
  outGeo = std::move(geo);
}

inline HRESULT BuildChamferedSkewKey(
    ID2D1Factory* factory,
    float x,
    float y,
    float w,
    float h,
    float halfSkew,
    float chamfer,
    Microsoft::WRL::ComPtr<ID2D1PathGeometry>& outGeo) {
  outGeo.Reset();
  if (!factory || w <= 2.0f || h <= 2.0f) return E_INVALIDARG;
  float c = std::clamp(chamfer, 0.8f, std::min(w, h) * 0.22f);
  D2D1_POINT_2F p0{x + halfSkew, y};
  D2D1_POINT_2F p1{x + w + halfSkew, y};
  D2D1_POINT_2F p2{x + w - halfSkew, y + h};
  D2D1_POINT_2F p3{x - halfSkew, y + h};
  auto lerpEdge = [](D2D1_POINT_2F a, D2D1_POINT_2F b, float dist) -> D2D1_POINT_2F {
    float dx = b.x - a.x;
    float dy = b.y - a.y;
    float len = std::max(1e-3f, std::hypot(dx, dy));
    float t = std::min(0.45f, dist / len);
    return D2D1::Point2F(a.x + dx * t, a.y + dy * t);
  };
  std::vector<D2D1_POINT_2F> pts = {
      lerpEdge(p0, p1, c),
      lerpEdge(p1, p0, c),
      lerpEdge(p1, p2, c),
      lerpEdge(p2, p1, c),
      lerpEdge(p2, p3, c),
      lerpEdge(p3, p2, c),
      lerpEdge(p3, p0, c),
      lerpEdge(p0, p3, c),
  };
  return CreatePolygonGeometry(factory, pts, true, outGeo);
}

}  // namespace

class InputHudModule : public IOverlayModule {
 public:
  explicit InputHudModule(InputHudPart part = InputHudPart::Both) : part_(part) {}

  const char* Name() const override {
    if (part_ == InputHudPart::KeyboardOnly) return "input-kbd";
    if (part_ == InputHudPart::MouseOnly) return "input-mouse";
    return "input";
  }

  void OnMessage(const JsonValue& msg, double nowSec) override {
    std::string t = msg.GetString("type");
    if (t == "input_config") {
      model_.ApplyConfigJson(msg);
    } else if (t == "input_state" || t == "input_status") {
      model_.ApplyInputStateJson(msg, nowSec);
    } else if (t == "input_event" || t == "input_move" || t == "input_clear" || t == "clear_all") {
      model_.ApplyInputEventJson(msg, nowSec);
    }
  }

  void EnableDemo(double nowSec) override {
    model_.SetActiveForDemo({"W", "LSHIFT", "MOUSE1"}, 7, 148, nowSec);
  }

  bool Tick(double nowSec) override {
    bool anim = model_.Tick(nowSec);
    if (lastSparkTickSec_ < 0.0) {
      lastSparkTickSec_ = nowSec;
    } else {
      float dt = static_cast<float>(std::clamp(nowSec - lastSparkTickSec_, 0.0, 0.08));
      lastSparkTickSec_ = nowSec;
      for (auto& sp : sparks_) {
        if (!sp.active) continue;
        sp.age += dt;
        if (sp.age >= sp.life) {
          sp.active = false;
          continue;
        }
        sp.x += sp.vx * dt;
        sp.y += sp.vy * dt;
        float drag = std::pow(0.92f, dt * 60.0f);
        sp.vx *= drag;
        sp.vy *= drag;
        anim = true;
      }
    }
    if (model_.Config().bpmSync) anim = true;
    return anim;
  }

  D2D1_SIZE_F MeasurePreferredSize() const override {
    HudGeometry g = model_.Measure(part_);
    return D2D1::SizeF(std::max(64.0f, g.scaledW), std::max(64.0f, g.scaledH));
  }

  void Render(const RenderContext& ctx) override {
    const InputHudConfig& cfg = model_.Config();
    HudGeometry g = model_.Measure(part_);

    HrVisuals hr = ResolveHrTier(
        ctx.pulse.bpm, ctx.pulse.midBpm, ctx.pulse.highBpm,
        ctx.pulse.stale || !cfg.bpmSync, ctx.pulse.zoneColor, ctx.pulse.customColor);
    bool hrActive = cfg.bpmSync && hr.active;

    Rgba accent = hrActive ? hr.accent : ParseHexColor(cfg.accent);
    float glowStrength = static_cast<float>(cfg.glow);
    if (hrActive) {
      glowStrength = glowStrength > 0.0f
                         ? std::clamp(glowStrength + hr.glowBonus, 52.0f, 100.0f)
                         : hr.glowBonus * 2.0f;
    }

    Rgba pressBg = hrActive ? MixColor(hr.accent, Rgba{1, 1, 1, 1}, 0.16f) : ParseHexColor(cfg.pressBg);
    Rgba pressFg = hrActive ? PickContrastText(pressBg) : ParseHexColor(cfg.pressColor);
    Rgba pressStroke = hrActive
                           ? MixColor(hr.accent, Rgba{1, 1, 1, 1}, 0.56f)
                           : MixColor(accent, Rgba{1, 1, 1, 1}, 0.64f);

    Rgba idleBg{4.0f / 255.0f, 8.0f / 255.0f, 16.0f / 255.0f, 1.0f};
    Rgba idleStroke{1.0f, 1.0f, 1.0f, 0.96f};
    Rgba idleFg{1.0f, 1.0f, 1.0f, 1.0f};
    if (hrActive) {
      idleBg = MixColor(hr.accent, ParseHexColor("#050914"), 0.82f);
      idleStroke = MixColor(hr.accent, Rgba{1, 1, 1, 1}, 0.28f);
      idleFg = MixColor(hr.accent, Rgba{1, 1, 1, 1}, 0.62f);
    } else if (cfg.theme == "glass-dark") {
      idleBg = Rgba{12.0f / 255.0f, 18.0f / 255.0f, 30.0f / 255.0f, 1.0f};
      idleStroke = Rgba{203.0f / 255.0f, 213.0f / 255.0f, 225.0f / 255.0f, 0.78f};
      idleFg = ParseHexColor("#e2e8f0");
    } else if (cfg.theme == "neon-purple") {
      idleBg = Rgba{22.0f / 255.0f, 10.0f / 255.0f, 42.0f / 255.0f, 1.0f};
      idleStroke = ParseHexColor("#d8b4fe");
      idleFg = ParseHexColor("#f3e8ff");
    } else if (cfg.theme == "yt-red") {
      idleBg = Rgba{22.0f / 255.0f, 8.0f / 255.0f, 12.0f / 255.0f, 1.0f};
      idleStroke = ParseHexColor("#fda4af");
      idleFg = ParseHexColor("#fff1f2");
    } else if (cfg.theme == "val-cyan") {
      idleBg = Rgba{6.0f / 255.0f, 20.0f / 255.0f, 32.0f / 255.0f, 1.0f};
      idleStroke = ParseHexColor("#67e8f9");
      idleFg = ParseHexColor("#e0f2fe");
    }

    float gf = std::clamp(glowStrength / 100.0f, 0.0f, 1.0f);
    bool hasGlow = (glowStrength > 0.0f);
    float glowSpread = hasGlow ? (3.0f + gf * 7.8f) : 0.0f;
    float glowOp = hasGlow ? (0.46f + gf * 0.49f) : 0.0f;
    float glowFarOp = hasGlow ? (0.14f + gf * 0.24f) : 0.0f;
    float idleGlowOp = hasGlow ? (0.14f + gf * 0.26f) : 0.0f;
    float idleHaloFarOp = hasGlow ? (0.04f + gf * 0.11f) : 0.0f;
    float bloomOp = hasGlow ? (0.38f + gf * 0.54f) : 0.0f;
    float idleBloomOp = hasGlow ? (0.08f + gf * 0.18f) : 0.0f;
    float haloFarW = cfg.borderWidth + glowSpread * 0.9f + 1.5f;
    float haloNearW = cfg.borderWidth + glowSpread * 0.45f + 1.0f;
    float idleFillAlpha = static_cast<float>(cfg.idleFill) / 100.0f;
    float masterOp = static_cast<float>(cfg.overallOpacity) / 100.0f;
    float idleFloorOp = (static_cast<float>(cfg.idleOpacity) / 100.0f) * masterOp;

    float beatMult = 1.0f;
    if (hrActive && hasGlow && hr.beatSec > 0.05f) {
      float pulse = ComputeBeatPulse(ctx.nowSec, hr.beatSec);
      beatMult = 0.76f + 0.28f * std::min(1.0f, pulse);
    }

    EnsureResources(ctx.d2d, ctx.dwrite);
    EnsureGeometryCache(ctx.d2dFactory, ctx.dwrite, g, cfg);
    EnsureBloomBrush(ctx.d2d, accent);
    EnsurePressSheenBrush(ctx.d2d, pressBg, accent);
    ID2D1SolidColorBrush* brush = solidBrush_.Get();
    if (!brush) return;

    D2D1_MATRIX_3X2_F savedXform{};
    ctx.d2d->GetTransform(&savedXform);

    // Master vector scale in module-local space + final transform with parent slot
    D2D1_MATRIX_3X2_F masterScale = D2D1::Matrix3x2F::Scale(g.totalScale, g.totalScale);

    auto drawBloom = [&](float cx, float cy, float rx, float ry, float op) {
      if (op <= 0.005f || !hasGlow || !bloomBrush_) return;
      bloomBrush_->SetCenter(D2D1::Point2F(cx, cy));
      bloomBrush_->SetRadiusX(rx);
      bloomBrush_->SetRadiusY(ry);
      bloomBrush_->SetOpacity(op);
      ctx.d2d->FillEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), rx, ry), bloomBrush_.Get());
    };

    static const std::string kCodeBody = "MOUSE_BODY";
    static const std::string kCodeMouse1 = "MOUSE1";
    static const std::string kCodeMouse2 = "MOUSE2";
    static const std::string kCodeMouse3 = "MOUSE3";
    static const std::string kCodeMouse4 = "MOUSE4";
    static const std::string kCodeMouse5 = "MOUSE5";

    auto effectiveElementOpacity = [&](const std::string& code) -> float {
      float elemOp = model_.ComputeElementOpacity(code, ctx.nowSec);
      if (ctx.editMode && cfg.idleOpacity == 0) {
        float floor = (code == kCodeBody)
                          ? std::min(0.28f, static_cast<float>(cfg.mouseBodyOpacity) / 100.0f)
                          : 0.42f;
        elemOp = std::max(elemOp, floor * (static_cast<float>(cfg.overallOpacity) / 100.0f));
      }
      return elemOp;
    };

    // 0. Precompute transforms, active states, and emit sparks once per press (zero heap alloc)
    D2D1_MATRIX_3X2_F kbdLocalMat = D2D1::Matrix3x2F::Identity();
    D2D1_MATRIX_3X2_F kbdMat = savedXform;
    if (g.showKeyboard) {
      kbdLocalMat =
          D2D1::Matrix3x2F::Translation(-g.kbdW * 0.5f, -g.kbdH * 0.5f) *
          D2D1::Matrix3x2F::Scale(g.ks, g.ks) *
          D2D1::Matrix3x2F::Translation(g.kbdCx, g.midY) *
          masterScale;
      kbdMat = kbdLocalMat * savedXform;
    }

    D2D1_MATRIX_3X2_F mouseLocalMat = D2D1::Matrix3x2F::Identity();
    D2D1_MATRIX_3X2_F mouseMat = savedXform;
    if (g.showMouse) {
      mouseLocalMat =
          D2D1::Matrix3x2F::Translation(-56.0f, -80.0f) *
          D2D1::Matrix3x2F::Scale(g.mouseScale, g.mouseScale) *
          D2D1::Matrix3x2F::Translation(g.mouseCx, g.midY) *
          masterScale;
      mouseMat = mouseLocalMat * savedXform;
    }

    auto evalElement = [&](const std::string& code,
                           const D2D1_MATRIX_3X2_F& groupMat,
                           float centerX,
                           float centerY,
                           bool allowPressFx,
                           float pressDyMag,
                           EvalItem& out) {
      out.visible = false;
      out.elemOp = 0.0f;
      out.flash = 0.0f;
      out.holdDepth = 0.0f;
      out.impact = -1.0f;
      out.itemMat = groupMat;
      float elemOp = effectiveElementOpacity(code);
      if (elemOp <= 0.005f) return;
      out.visible = true;
      out.elemOp = elemOp;
      bool isBody = (code == kCodeBody);
      float flash = isBody ? 0.0f : model_.PressFlash(code, ctx.nowSec);
      out.flash = flash;
      out.holdDepth = (isBody || flash <= 0.005f) ? 0.0f : model_.HoldDepth(code, ctx.nowSec);
      out.impact = (allowPressFx && !isBody) ? model_.PressImpact(code, ctx.nowSec) : -1.0f;
      if (allowPressFx) {
        float pressDown = model_.IsActive(code) ? 1.0f : flash * 0.75f;
        float rebound = model_.ReleaseRebound(code, ctx.nowSec);
        float reboundBump = (rebound >= 0.0f && rebound < 1.0f)
                                ? (std::sin(rebound * 3.14159265f) * (1.0f - rebound))
                                : 0.0f;
        float keyScale = 1.0f - 0.048f * pressDown + 0.026f * reboundBump;
        out.itemMat = D2D1::Matrix3x2F::Scale(keyScale, keyScale, D2D1::Point2F(centerX, centerY)) *
                      D2D1::Matrix3x2F::Translation(0.0f, pressDyMag * pressDown) * groupMat;
      }
    };

    bool anyVisibleKeys = false;
    bool anyVisibleMouse = false;
    if (g.showKeyboard) {
      evalKeys_.resize(cachedKeys_.size());
      uint32_t keyIdx = 0;
      for (size_t ki = 0; ki < cachedKeys_.size(); ++ki) {
        ++keyIdx;
        auto& k = cachedKeys_[ki];
        double pat = model_.PressedAt(k.code);
        if (pat > k.lastSparkPressSec && (ctx.nowSec - pat) >= 0.0 && (ctx.nowSec - pat) < 0.16 && hasGlow) {
          k.lastSparkPressSec = pat;
          D2D1_POINT_2F pLoc = D2D1::Matrix3x2F::ReinterpretBaseType(&kbdLocalMat)->TransformPoint(D2D1::Point2F(k.cx, k.cy));
          EmitSparks(pLoc.x, pLoc.y,
                     std::max(24.0f, k.w * g.ks * g.totalScale),
                     std::max(24.0f, InputHudModel::kKeyH * g.ks * g.totalScale),
                     6, keyIdx * 2654435761u);
        }
        evalElement(k.code, kbdMat, k.cx, k.cy, true, design::kPressSinkPx, evalKeys_[ki]);
        if (evalKeys_[ki].visible && k.geo) {
          anyVisibleKeys = true;
        }
      }
    } else {
      evalKeys_.clear();
    }

    const std::string* mCodes[4] = {&kCodeMouse5, &kCodeMouse4, &kCodeMouse1, &kCodeMouse2};
    const float mCoords[4][4] = {
        {13.0f, 71.0f, 18.0f, 24.0f},
        {13.0f, 97.0f, 18.0f, 24.0f},
        {35.0f, 34.0f, 30.0f, 38.0f},
        {77.0f, 34.0f, 30.0f, 38.0f},
    };
    const float mBurstSize[4][2] = {
        {8.0f, 22.0f},
        {8.0f, 22.0f},
        {34.0f, 52.0f},
        {34.0f, 52.0f},
    };
    EvalItem mEval[5]{};
    EvalItem bodyEval{};
    D2D1_ROUNDED_RECT wheelWellRr = D2D1::RoundedRect(D2D1::RectF(50.4f, 18.0f, 61.6f, 50.0f), 5.6f, 5.6f);
    D2D1_ROUNDED_RECT wheelRr = D2D1::RoundedRect(D2D1::RectF(52.0f, 20.0f, 60.0f, 48.0f), 4.0f, 4.0f);
    if (g.showMouse) {
      for (int mi = 0; mi < 4; ++mi) {
        double pat = model_.PressedAt(*mCodes[mi]);
        if (pat > mouseSparkPressSec_[mi] && (ctx.nowSec - pat) >= 0.0 && (ctx.nowSec - pat) < 0.16 && hasGlow) {
          mouseSparkPressSec_[mi] = pat;
          D2D1_POINT_2F pLoc = D2D1::Matrix3x2F::ReinterpretBaseType(&mouseLocalMat)->TransformPoint(D2D1::Point2F(mCoords[mi][0], mCoords[mi][1]));
          EmitSparks(pLoc.x, pLoc.y,
                     std::max(24.0f, mBurstSize[mi][0] * g.mouseScale * g.totalScale),
                     std::max(24.0f, mBurstSize[mi][1] * g.mouseScale * g.totalScale),
                     7, 97u + static_cast<uint32_t>(mi));
        }
        evalElement(*mCodes[mi], mouseMat, mCoords[mi][0], mCoords[mi][1], true, 1.4f, mEval[mi]);
        if (mEval[mi].visible && mouseGeos_[mi]) anyVisibleMouse = true;
      }
      {
        double pat3 = model_.PressedAt(kCodeMouse3);
        if (pat3 > mouseSparkPressSec_[4] && (ctx.nowSec - pat3) >= 0.0 && (ctx.nowSec - pat3) < 0.16 && hasGlow) {
          mouseSparkPressSec_[4] = pat3;
          D2D1_POINT_2F pLoc = D2D1::Matrix3x2F::ReinterpretBaseType(&mouseLocalMat)->TransformPoint(D2D1::Point2F(56.0f, 34.0f));
          EmitSparks(pLoc.x, pLoc.y,
                     std::max(24.0f, 12.0f * g.mouseScale * g.totalScale),
                     std::max(24.0f, 28.0f * g.mouseScale * g.totalScale),
                     7, 101u);
        }
      }
      evalElement(kCodeMouse3, mouseMat, 56.0f, 34.0f, true, 1.2f, mEval[4]);
      if (mEval[4].visible) anyVisibleMouse = true;
      evalElement(kCodeBody, mouseMat, 56.0f, 114.0f, false, 0.0f, bodyEval);
      if (bodyEval.visible && mouseGeos_[4]) anyVisibleMouse = true;
    }

    bool anySparks = false;
    if (hasGlow) {
      for (const auto& sp : sparks_) {
        if (sp.active) {
          anySparks = true;
          break;
        }
      }
    }

    ID2D1StrokeStyle* bevelStroke = crispStroke_.Get();
    ID2D1StrokeStyle* roundStroke = roundStroke_.Get();

    // Hold-duration chromatic deepening helpers (bright tap -> vivid accent -> deep jewel tone)
    auto calcLuminance = [](const Rgba& c) -> float {
      return 0.2126f * c.r + 0.7152f * c.g + 0.0722f * c.b;
    };
    const float basePressLum = calcLuminance(pressBg);
    const bool pressIsNearWhite = (basePressLum > 0.78f);
    const Rgba hueSource = pressIsNearWhite ? accent : pressBg;
    const float hsMax = std::max({hueSource.r, hueSource.g, hueSource.b});
    const float hsMin = std::min({hueSource.r, hueSource.g, hueSource.b});
    const float hsAvg = (hueSource.r + hueSource.g + hueSource.b) / 3.0f;
    Rgba deepPressCol;
    if ((hsMax - hsMin) < 0.14f) {
      // Achromatic theme (e.g. glass-dark): deepen cleanly into dark obsidian steel-blue
      deepPressCol = Rgba{18.0f / 255.0f, 28.0f / 255.0f, 48.0f / 255.0f, 1.0f};
    } else {
      auto deepCh = [&](float ch) -> float {
        float vivid = std::clamp(hsAvg + (ch - hsAvg) * 1.28f, 0.0f, 1.0f);
        return std::pow(vivid, 2.0f) * 0.34f;
      };
      deepPressCol = Rgba{deepCh(hueSource.r), deepCh(hueSource.g), deepCh(hueSource.b), 1.0f};
    }
    const bool basePressFgDark = (calcLuminance(pressFg) < 0.50f);
    const Rgba deepRimCol = MixColor(accent, Rgba{1.0f, 1.0f, 1.0f, 1.0f}, 0.34f);

    auto resolveHoldPressFill = [&](float depth) -> Rgba {
      if (depth <= 0.002f) return pressBg;
      if (pressIsNearWhite) {
        if (depth <= 0.34f) {
          return MixColor(pressBg, accent, depth / 0.34f);
        }
        return MixColor(accent, deepPressCol, (depth - 0.34f) / 0.66f);
      }
      return MixColor(pressBg, deepPressCol, depth);
    };

    auto resolveHoldPressFg = [&](const Rgba& effFill, float& outLightTextBlend) -> Rgba {
      if (!basePressFgDark) {
        outLightTextBlend = 0.0f;
        return pressFg;
      }
      float fillLum = calcLuminance(effFill);
      outLightTextBlend = std::clamp((0.52f - fillLum) / 0.22f, 0.0f, 1.0f);
      return MixColor(pressFg, Rgba{1.0f, 1.0f, 1.0f, 1.0f}, outLightTextBlend);
    };

    // Pass 1 (ADD): Luminous optical LED underglow, dual chamfered shockwaves & additive rim halos (zero dark opacity)
    if (hasGlow && (anyVisibleKeys || anyVisibleMouse)) {
      ctx.d2d->SetPrimitiveBlend(D2D1_PRIMITIVE_BLEND_ADD);
      Rgba hotAccent = MixColor(accent, Rgba{1.0f, 1.0f, 1.0f, 1.0f}, 0.40f);
      float slantDeg = -static_cast<float>(cfg.slant);

      auto drawPolyGlowAndWaves = [&](ID2D1PathGeometry* geo,
                                      const D2D1_MATRIX_3X2_F& groupMat,
                                      float cx,
                                      float cy,
                                      float bloomRx,
                                      float bloomRy,
                                      float bloomSkewDeg,
                                      ID2D1StrokeStyle* waveStroke,
                                      const EvalItem& ev,
                                      bool isBody) {
        float depth = ev.holdDepth;
        float chargeBoost = 1.0f + 0.25f * depth * ev.flash;
        bool isBeat = hrActive && (ev.flash > 0.02f || ev.elemOp > idleFloorOp + 0.02f);
        float bMul = isBeat ? beatMult : 1.0f;

        if (!isBody && ev.impact >= 0.0f && ev.impact < 1.0f) {
          float wt = ev.impact;
          float inv = 1.0f - wt;
          float e = 1.0f - inv * inv;
          float swScale = 1.0f + 0.26f * e;
          float swAlpha = 0.82f * inv * inv * ev.elemOp;
          ctx.d2d->SetTransform(D2D1::Matrix3x2F::Scale(swScale, swScale, D2D1::Point2F(cx, cy)) * groupMat);
          brush->SetColor(ToD2D(hotAccent, swAlpha));
          ctx.d2d->DrawGeometry(geo, brush, 1.9f * (1.0f - 0.35f * wt), waveStroke);

          if (wt > 0.14f) {
            float t2 = (wt - 0.14f) / 0.86f;
            float inv2 = 1.0f - t2;
            float e2 = 1.0f - inv2 * inv2;
            float sw2Scale = 1.0f + 0.40f * e2;
            float sw2Alpha = 0.42f * inv2 * inv2 * ev.elemOp;
            ctx.d2d->SetTransform(D2D1::Matrix3x2F::Scale(sw2Scale, sw2Scale, D2D1::Point2F(cx, cy)) * groupMat);
            brush->SetColor(ToD2D(accent, sw2Alpha));
            ctx.d2d->DrawGeometry(geo, brush, 1.25f * (1.0f - 0.25f * t2), waveStroke);
          }
        }

        if (std::fabs(bloomSkewDeg) > 0.01f) {
          ctx.d2d->SetTransform(D2D1::Matrix3x2F::Skew(bloomSkewDeg, 0.0f, D2D1::Point2F(cx, cy)) * ev.itemMat);
        } else {
          ctx.d2d->SetTransform(ev.itemMat);
        }
        float idleB = idleBloomOp * 0.48f;
        float curBloomOp = std::min(1.0f, (idleB + (bloomOp - idleB) * ev.flash) * chargeBoost) * bMul * ev.elemOp;
        drawBloom(cx, cy, bloomRx, bloomRy, curBloomOp);

        ctx.d2d->SetTransform(ev.itemMat);
        float idleFar = idleHaloFarOp * 0.65f;
        float curFarOp = std::min(1.0f, (idleFar + (glowFarOp * 0.85f - idleFar) * ev.flash) * chargeBoost) * bMul * ev.elemOp;
        if (curFarOp > 0.004f) {
          brush->SetColor(ToD2D(accent, curFarOp));
          ctx.d2d->DrawGeometry(geo, brush, haloFarW, bevelStroke);
        }
        float idleNear = idleGlowOp * 0.60f;
        float curNearOp = std::min(1.0f, (idleNear + (glowOp * 0.68f - idleNear) * ev.flash) * chargeBoost) * bMul * ev.elemOp;
        if (curNearOp > 0.004f) {
          brush->SetColor(ToD2D(accent, curNearOp));
          ctx.d2d->DrawGeometry(geo, brush, haloNearW, bevelStroke);
        }
        if (!isBody && ev.flash > 0.02f) {
          brush->SetColor(ToD2D(hotAccent, std::min(1.0f, 0.36f * glowOp * ev.flash * chargeBoost * bMul) * ev.elemOp));
          ctx.d2d->DrawGeometry(geo, brush, 3.2f, waveStroke);
        }
      };

      if (g.showKeyboard && anyVisibleKeys) {
        for (size_t ki = 0; ki < cachedKeys_.size(); ++ki) {
          const auto& k = cachedKeys_[ki];
          const auto& ev = evalKeys_[ki];
          if (!ev.visible || !k.geo) continue;
          drawPolyGlowAndWaves(k.geo.Get(), kbdMat, k.cx, k.cy, k.bloomRx, k.bloomRy, slantDeg, bevelStroke, ev, false);
        }
      }
      if (g.showMouse && anyVisibleMouse) {
        for (int mi = 0; mi < 4; ++mi) {
          const auto& ev = mEval[mi];
          if (!ev.visible || !mouseGeos_[mi]) continue;
          drawPolyGlowAndWaves(mouseGeos_[mi].Get(), mouseMat, mCoords[mi][0], mCoords[mi][1],
                               mCoords[mi][2], mCoords[mi][3], 0.0f, roundStroke, ev, false);
        }
        const auto& wEv = mEval[4];
        if (wEv.visible) {
          float depth = wEv.holdDepth;
          float chargeBoost = 1.0f + 0.25f * depth * wEv.flash;
          bool isBeat = hrActive && (wEv.flash > 0.02f || wEv.elemOp > idleFloorOp + 0.02f);
          float bMul = isBeat ? beatMult : 1.0f;
          if (wEv.impact >= 0.0f && wEv.impact < 1.0f) {
            float wt = wEv.impact;
            float inv = 1.0f - wt;
            float e = 1.0f - inv * inv;
            float swScale = 1.0f + 0.26f * e;
            float swAlpha = 0.80f * inv * inv * wEv.elemOp;
            ctx.d2d->SetTransform(D2D1::Matrix3x2F::Scale(swScale, swScale, D2D1::Point2F(56.0f, 34.0f)) * mouseMat);
            brush->SetColor(ToD2D(hotAccent, swAlpha));
            ctx.d2d->DrawRoundedRectangle(wheelRr, brush, 1.85f * (1.0f - 0.35f * wt), roundStroke);
            if (wt > 0.14f) {
              float t2 = (wt - 0.14f) / 0.86f;
              float inv2 = 1.0f - t2;
              float e2 = 1.0f - inv2 * inv2;
              ctx.d2d->SetTransform(D2D1::Matrix3x2F::Scale(1.0f + 0.40f * e2, 1.0f + 0.40f * e2, D2D1::Point2F(56.0f, 34.0f)) * mouseMat);
              brush->SetColor(ToD2D(accent, 0.40f * inv2 * inv2 * wEv.elemOp));
              ctx.d2d->DrawRoundedRectangle(wheelRr, brush, 1.2f * (1.0f - 0.25f * t2), roundStroke);
            }
          }
          ctx.d2d->SetTransform(wEv.itemMat);
          float idleB = idleBloomOp * 0.48f;
          float curBloomOp = std::min(1.0f, (idleB + (bloomOp - idleB) * wEv.flash) * chargeBoost) * bMul * wEv.elemOp;
          drawBloom(56.0f, 34.0f, 16.0f, 26.0f, curBloomOp);
          float idleFar = idleHaloFarOp * 0.65f;
          float curFarOp = std::min(1.0f, (idleFar + (glowFarOp * 0.85f - idleFar) * wEv.flash) * chargeBoost) * bMul * wEv.elemOp;
          if (curFarOp > 0.004f) {
            brush->SetColor(ToD2D(accent, curFarOp));
            ctx.d2d->DrawRoundedRectangle(wheelRr, brush, haloFarW, bevelStroke);
          }
          float idleNear = idleGlowOp * 0.60f;
          float curNearOp = std::min(1.0f, (idleNear + (glowOp * 0.68f - idleNear) * wEv.flash) * chargeBoost) * bMul * wEv.elemOp;
          if (curNearOp > 0.004f) {
            brush->SetColor(ToD2D(accent, curNearOp));
            ctx.d2d->DrawRoundedRectangle(wheelRr, brush, haloNearW, bevelStroke);
          }
          if (wEv.flash > 0.02f) {
            brush->SetColor(ToD2D(hotAccent, std::min(1.0f, 0.36f * glowOp * wEv.flash * chargeBoost * bMul) * wEv.elemOp));
            ctx.d2d->DrawRoundedRectangle(wheelRr, brush, 3.0f, roundStroke);
          }
        }
        if (bodyEval.visible && mouseGeos_[4]) {
          float bodyOp = bodyEval.elemOp;
          float bodyIdleFloor = std::min(idleFloorOp, (static_cast<float>(cfg.mouseBodyOpacity) / 100.0f) * masterOp);
          bool bodyBeat = hrActive && (bodyOp > bodyIdleFloor + 0.02f);
          float bMul = bodyBeat ? beatMult : 1.0f;
          ctx.d2d->SetTransform(mouseMat);
          drawBloom(56.0f, 114.0f, 58.0f, 66.0f, idleBloomOp * 0.45f * bMul * bodyOp);
          if (idleHaloFarOp * 0.65f * bodyOp > 0.004f) {
            brush->SetColor(ToD2D(accent, idleHaloFarOp * 0.65f * bMul * bodyOp));
            ctx.d2d->DrawGeometry(mouseGeos_[4].Get(), brush, haloFarW, bevelStroke);
          }
          if (idleGlowOp * 0.60f * bodyOp > 0.004f) {
            brush->SetColor(ToD2D(accent, idleGlowOp * 0.60f * bMul * bodyOp));
            ctx.d2d->DrawGeometry(mouseGeos_[4].Get(), brush, haloNearW, bevelStroke);
          }
        }
      }
      ctx.d2d->SetPrimitiveBlend(D2D1_PRIMITIVE_BLEND_SOURCE_OVER);
    }

    // Pass 2 (SOURCE_OVER): Airy Translucent Glass Keycaps & Pro Bezier Mouse (strictly respects idleFill, ZERO opaque slab)
    if (g.showKeyboard) {
      float slantDeg = -static_cast<float>(cfg.slant);
      for (size_t ki = 0; ki < cachedKeys_.size(); ++ki) {
        const auto& k = cachedKeys_[ki];
        const auto& ev = evalKeys_[ki];
        if (!ev.visible || !k.geo) continue;

        float depth = ev.holdDepth;
        ctx.d2d->SetTransform(ev.itemMat);

        // Crisp thin contrast outline (.v-casing, fill: none — zero interior darkening)
        brush->SetColor(D2D1::ColorF(3.0f / 255.0f, 6.0f / 255.0f, 14.0f / 255.0f, 0.72f * ev.elemOp));
        ctx.d2d->DrawGeometry(k.geo.Get(), brush, cfg.borderWidth + 1.0f, bevelStroke);

        // Interior fill: strictly honors cfg.idleFill when idle (0% = crystal hollow wireframe) + deepened press fill active
        Rgba effPressFill = resolveHoldPressFill(depth);
        if (ev.flash < 0.99f && idleFillAlpha > 0.001f) {
          brush->SetColor(ToD2D(idleBg, idleFillAlpha * (1.0f - ev.flash) * ev.elemOp));
          ctx.d2d->FillGeometry(k.geo.Get(), brush);
        }
        if (ev.flash > 0.01f) {
          brush->SetColor(ToD2D(effPressFill, ev.flash * ev.elemOp));
          ctx.d2d->FillGeometry(k.geo.Get(), brush);
          float sheenOp = 0.38f * std::max(0.0f, 1.0f - 1.35f * depth) * ev.flash * ev.elemOp;
          if (pressGradBrush_ && sheenOp > 0.005f) {
            pressGradBrush_->SetStartPoint(D2D1::Point2F(0.0f, k.y));
            pressGradBrush_->SetEndPoint(D2D1::Point2F(0.0f, k.y + InputHudModel::kKeyH));
            pressGradBrush_->SetOpacity(sheenOp);
            ctx.d2d->FillGeometry(k.geo.Get(), pressGradBrush_.Get());
          }
        }

        // Primary crisp border stroke + subtle top-left accent micro-tick
        Rgba effPressStroke = MixColor(pressStroke, deepRimCol, depth * 0.75f);
        Rgba strokeCol = MixColor(idleStroke, effPressStroke, ev.flash);
        brush->SetColor(ToD2D(strokeCol, ev.elemOp));
        ctx.d2d->DrawGeometry(k.geo.Get(), brush, cfg.borderWidth, bevelStroke);

        float tickX = k.x + g.halfSkew + 5.8f;
        float tickY = k.y + 2.5f;
        brush->SetColor(ToD2D(accent, (0.55f + 0.45f * ev.flash) * ev.elemOp));
        ctx.d2d->DrawLine(D2D1::Point2F(tickX, tickY), D2D1::Point2F(tickX + 3.4f, tickY), brush, 1.25f, roundStroke);

        // True vector glyph label with dark contrast keyline (crystal legible even at 0% idleFill over bright scenes)
        float lightTextBlend = 0.0f;
        Rgba effPressFg = resolveHoldPressFg(effPressFill, lightTextBlend);
        Rgba fgCol = MixColor(idleFg, effPressFg, ev.flash);
        D2D1_MATRIX_3X2_F skewText = D2D1::Matrix3x2F::Skew(slantDeg, 0.0f, D2D1::Point2F(k.cx, k.cy)) * ev.itemMat;
        if (k.isSpace) {
          ctx.d2d->SetTransform(skewText);
          D2D1_ROUNDED_RECT spBar = D2D1::RoundedRect(
              D2D1::RectF(k.cx - 20.0f, k.cy - 1.1f, k.cx + 20.0f, k.cy + 1.1f), 1.1f, 1.1f);
          float barOp = (0.92f + 0.08f * ev.flash) * ev.elemOp;
          float barStrokeA = std::max(0.85f * (1.0f - ev.flash), 0.72f * lightTextBlend * ev.flash);
          if (barStrokeA > 0.01f) {
            brush->SetColor(D2D1::ColorF(0.0f, 0.0f, 0.0f, barStrokeA * barOp));
            ctx.d2d->DrawRoundedRectangle(spBar, brush, 1.5f, roundStroke);
          }
          brush->SetColor(ToD2D(fgCol, barOp));
          ctx.d2d->FillRoundedRectangle(spBar, brush);
        } else if (k.labelGeo) {
          D2D1_MATRIX_3X2_F glyphMat =
              D2D1::Matrix3x2F::Translation(k.cx - k.labelCenterX, k.cy - k.labelCenterY) * skewText;
          ctx.d2d->SetTransform(glyphMat);
          float strokeAlpha = std::max(0.88f * (1.0f - ev.flash), 0.78f * lightTextBlend * ev.flash);
          if (strokeAlpha > 0.01f) {
            float outlineW = (1.0f - ev.flash) * 2.2f + ev.flash * 1.8f;
            brush->SetColor(D2D1::ColorF(0.0f, 0.0f, 0.0f, strokeAlpha * ev.elemOp));
            ctx.d2d->DrawGeometry(k.labelGeo.Get(), brush, outlineW, roundStroke);
          }
          brush->SetColor(ToD2D(fgCol, ev.elemOp));
          ctx.d2d->FillGeometry(k.labelGeo.Get(), brush);
        } else if (k.layout) {
          ctx.d2d->SetTransform(skewText);
          brush->SetColor(ToD2D(fgCol, ev.elemOp));
          ctx.d2d->DrawTextLayout(
              D2D1::Point2F(k.cx - k.w * 0.48f, k.cy - 12.0f),
              k.layout.Get(), brush, D2D1_DRAW_TEXT_OPTIONS_NONE);
        }
      }
    }

    if (g.showMouse) {
      const float mBtnYRange[4][2] = {{60.0f, 82.5f}, {86.0f, 108.5f}, {8.5f, 59.5f}, {8.5f, 59.5f}};
      // M5, M4, M1, M2
      for (int mi = 0; mi < 4; ++mi) {
        const auto& ev = mEval[mi];
        if (!ev.visible || !mouseGeos_[mi]) continue;

        float depth = ev.holdDepth;
        ctx.d2d->SetTransform(ev.itemMat);

        brush->SetColor(D2D1::ColorF(3.0f / 255.0f, 6.0f / 255.0f, 14.0f / 255.0f, 0.72f * ev.elemOp));
        ctx.d2d->DrawGeometry(mouseGeos_[mi].Get(), brush, cfg.borderWidth + 1.0f, roundStroke);

        Rgba effPressFill = resolveHoldPressFill(depth);
        if (ev.flash < 0.99f && idleFillAlpha > 0.001f) {
          brush->SetColor(ToD2D(idleBg, idleFillAlpha * (1.0f - ev.flash) * ev.elemOp));
          ctx.d2d->FillGeometry(mouseGeos_[mi].Get(), brush);
        }
        if (ev.flash > 0.01f) {
          brush->SetColor(ToD2D(effPressFill, ev.flash * ev.elemOp));
          ctx.d2d->FillGeometry(mouseGeos_[mi].Get(), brush);
          float sheenOp = 0.38f * std::max(0.0f, 1.0f - 1.35f * depth) * ev.flash * ev.elemOp;
          if (pressGradBrush_ && sheenOp > 0.005f) {
            pressGradBrush_->SetStartPoint(D2D1::Point2F(0.0f, mBtnYRange[mi][0]));
            pressGradBrush_->SetEndPoint(D2D1::Point2F(0.0f, mBtnYRange[mi][1]));
            pressGradBrush_->SetOpacity(sheenOp);
            ctx.d2d->FillGeometry(mouseGeos_[mi].Get(), pressGradBrush_.Get());
          }
        }

        Rgba effPressStroke = MixColor(pressStroke, deepRimCol, depth * 0.75f);
        Rgba strokeCol = MixColor(idleStroke, effPressStroke, ev.flash);
        brush->SetColor(ToD2D(strokeCol, ev.elemOp));
        ctx.d2d->DrawGeometry(mouseGeos_[mi].Get(), brush, cfg.borderWidth, roundStroke);
      }

      // MOUSE3 scroll wheel (light translucent recessed slot + tactile wheel capsule)
      if (mEval[4].visible) {
        const auto& wEv = mEval[4];
        float depth = wEv.holdDepth;

        ctx.d2d->SetTransform(mouseMat);
        float wellAlpha = std::clamp(idleFillAlpha + 0.14f, 0.14f, 0.42f) * wEv.elemOp;
        brush->SetColor(D2D1::ColorF(3.0f / 255.0f, 6.0f / 255.0f, 14.0f / 255.0f, wellAlpha));
        ctx.d2d->FillRoundedRectangle(wheelWellRr, brush);
        brush->SetColor(D2D1::ColorF(148.0f / 255.0f, 163.0f / 255.0f, 184.0f / 255.0f, 0.22f * wEv.elemOp));
        ctx.d2d->DrawRoundedRectangle(wheelWellRr, brush, 0.9f);

        ctx.d2d->SetTransform(wEv.itemMat);
        brush->SetColor(D2D1::ColorF(3.0f / 255.0f, 6.0f / 255.0f, 14.0f / 255.0f, 0.72f * wEv.elemOp));
        ctx.d2d->DrawRoundedRectangle(wheelRr, brush, cfg.borderWidth + 1.0f, roundStroke);

        Rgba effPressFill = resolveHoldPressFill(depth);
        if (wEv.flash < 0.99f && idleFillAlpha > 0.001f) {
          brush->SetColor(ToD2D(idleBg, idleFillAlpha * (1.0f - wEv.flash) * wEv.elemOp));
          ctx.d2d->FillRoundedRectangle(wheelRr, brush);
        }
        if (wEv.flash > 0.01f) {
          brush->SetColor(ToD2D(effPressFill, wEv.flash * wEv.elemOp));
          ctx.d2d->FillRoundedRectangle(wheelRr, brush);
          float sheenOp = 0.38f * std::max(0.0f, 1.0f - 1.35f * depth) * wEv.flash * wEv.elemOp;
          if (pressGradBrush_ && sheenOp > 0.005f) {
            pressGradBrush_->SetStartPoint(D2D1::Point2F(0.0f, 20.0f));
            pressGradBrush_->SetEndPoint(D2D1::Point2F(0.0f, 48.0f));
            pressGradBrush_->SetOpacity(sheenOp);
            ctx.d2d->FillRoundedRectangle(wheelRr, pressGradBrush_.Get());
          }
        }
        Rgba effPressStroke = MixColor(pressStroke, deepRimCol, depth * 0.75f);
        Rgba wStroke = MixColor(idleStroke, effPressStroke, wEv.flash);
        brush->SetColor(ToD2D(wStroke, wEv.elemOp));
        ctx.d2d->DrawRoundedRectangle(wheelRr, brush, cfg.borderWidth, roundStroke);

        brush->SetColor(ToD2D(idleStroke, 0.34f * wEv.elemOp));
        const float knurlY[3] = {27.5f, 34.0f, 40.5f};
        for (float ky : knurlY) {
          ctx.d2d->DrawLine(D2D1::Point2F(53.6f, ky), D2D1::Point2F(58.4f, ky), brush, 1.0f, roundStroke);
        }
      }

      // Wheel direction triangles
      ctx.d2d->SetTransform(mouseMat);
      if (model_.IsWheelUpActive(ctx.nowSec) && wheelUpGeo_) {
        brush->SetColor(D2D1::ColorF(1.0f, 1.0f, 1.0f, masterOp));
        ctx.d2d->FillGeometry(wheelUpGeo_.Get(), brush);
        brush->SetColor(ToD2D(accent, masterOp));
        ctx.d2d->DrawGeometry(wheelUpGeo_.Get(), brush, 1.4f, roundStroke);
      }
      if (model_.IsWheelDownActive(ctx.nowSec) && wheelDownGeo_) {
        brush->SetColor(D2D1::ColorF(1.0f, 1.0f, 1.0f, masterOp));
        ctx.d2d->FillGeometry(wheelDownGeo_.Get(), brush);
        brush->SetColor(ToD2D(accent, masterOp));
        ctx.d2d->DrawGeometry(wheelDownGeo_.Get(), brush, 1.4f, roundStroke);
      }

      // MOUSE_BODY (strictly honors cfg.mouseBodyOpacity and cfg.idleFill — zero black shadow slab)
      if (bodyEval.visible && mouseGeos_[4]) {
        float bodyOp = bodyEval.elemOp;
        ctx.d2d->SetTransform(mouseMat);
        brush->SetColor(D2D1::ColorF(3.0f / 255.0f, 6.0f / 255.0f, 14.0f / 255.0f, 0.68f * bodyOp));
        ctx.d2d->DrawGeometry(mouseGeos_[4].Get(), brush, cfg.borderWidth + 0.9f, roundStroke);
        if (idleFillAlpha > 0.001f) {
          brush->SetColor(ToD2D(idleBg, idleFillAlpha * bodyOp));
          ctx.d2d->FillGeometry(mouseGeos_[4].Get(), brush);
        }
        brush->SetColor(ToD2D(idleStroke, bodyOp));
        ctx.d2d->DrawGeometry(mouseGeos_[4].Get(), brush, cfg.borderWidth, roundStroke);
        if (mouseSpineGeo_) {
          brush->SetColor(ToD2D(idleStroke, 0.34f * bodyOp));
          ctx.d2d->DrawGeometry(mouseSpineGeo_.Get(), brush, 1.0f, roundStroke);
        }
      }

      // Mouse movement radar ring + center diamond
      if (cfg.showMove) {
        ctx.d2d->SetTransform(mouseMat);
        brush->SetColor(ToD2D(idleStroke, 0.25f * masterOp));
        ctx.d2d->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(56.0f, 114.0f), 14.0f, 14.0f), brush, 1.0f);
        if (mouseMoveDiamondGeo_) {
          brush->SetColor(D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.22f * masterOp));
          ctx.d2d->DrawGeometry(mouseMoveDiamondGeo_.Get(), brush, 0.9f, roundStroke);
        }
      }
    }

    // Pass 3 (ADD): Crisp glass top-edge specular catch-lights, mouse shoulder glints, glowing radar comet & white-hot sparks
    bool hasMoveVis = (g.showMouse && cfg.showMove &&
                       (model_.MoveTrailCount() > 0 || std::fabs(model_.MoveDotX()) > 0.15f || std::fabs(model_.MoveDotY()) > 0.15f));
    bool anyAddPass3 = anyVisibleKeys || (g.showMouse && (mEval[2].visible || mEval[3].visible)) || hasMoveVis || (hasGlow && anySparks);
    if (anyAddPass3) {
      ctx.d2d->SetPrimitiveBlend(D2D1_PRIMITIVE_BLEND_ADD);
      if (g.showKeyboard && anyVisibleKeys) {
        for (size_t ki = 0; ki < cachedKeys_.size(); ++ki) {
          const auto& ev = evalKeys_[ki];
          if (!ev.visible) continue;
          const auto& k = cachedKeys_[ki];
          ctx.d2d->SetTransform(ev.itemMat);
          float specAlpha = (0.20f + 0.66f * ev.flash) * ev.elemOp;
          brush->SetColor(D2D1::ColorF(1.0f, 1.0f, 1.0f, specAlpha));
          ctx.d2d->DrawLine(
              D2D1::Point2F(k.x + g.halfSkew + 5.0f, k.y + 1.2f),
              D2D1::Point2F(k.x + k.w + g.halfSkew - 5.0f, k.y + 1.2f),
              brush, 1.1f, roundStroke);
        }
      }
      if (g.showMouse) {
        if (mEval[2].visible && mEval[2].elemOp > 0.01f) {
          ctx.d2d->SetTransform(mEval[2].itemMat);
          brush->SetColor(D2D1::ColorF(1.0f, 1.0f, 1.0f, (0.20f + 0.62f * mEval[2].flash) * mEval[2].elemOp));
          ctx.d2d->DrawLine(D2D1::Point2F(24.0f, 18.0f), D2D1::Point2F(46.0f, 11.0f), brush, 1.15f, roundStroke);
        }
        if (mEval[3].visible && mEval[3].elemOp > 0.01f) {
          ctx.d2d->SetTransform(mEval[3].itemMat);
          brush->SetColor(D2D1::ColorF(1.0f, 1.0f, 1.0f, (0.20f + 0.62f * mEval[3].flash) * mEval[3].elemOp));
          ctx.d2d->DrawLine(D2D1::Point2F(66.0f, 11.0f), D2D1::Point2F(88.0f, 18.0f), brush, 1.15f, roundStroke);
        }
      }
      if (hasMoveVis) {
        ctx.d2d->SetTransform(mouseMat);
        size_t trailCnt = model_.MoveTrailCount();
        for (size_t ti = 0; ti < trailCnt; ++ti) {
          float frac = static_cast<float>(ti + 1) / static_cast<float>(trailCnt + 1);
          float tx = 56.0f + model_.MoveTrailX(ti);
          float ty = 114.0f + model_.MoveTrailY(ti);
          if (ti > 0) {
            float px = 56.0f + model_.MoveTrailX(ti - 1);
            float py = 114.0f + model_.MoveTrailY(ti - 1);
            brush->SetColor(ToD2D(accent, 0.45f * frac * masterOp));
            ctx.d2d->DrawLine(D2D1::Point2F(px, py), D2D1::Point2F(tx, ty), brush, 1.2f + 1.6f * frac, roundStroke);
          }
          brush->SetColor(ToD2D(accent, (0.18f + 0.48f * frac) * masterOp));
          ctx.d2d->FillEllipse(D2D1::Ellipse(D2D1::Point2F(tx, ty), 1.4f + 1.6f * frac, 1.4f + 1.6f * frac), brush);
        }
        float mx = 56.0f + model_.MoveDotX();
        float my = 114.0f + model_.MoveDotY();
        brush->SetColor(ToD2D(accent, 0.54f * masterOp));
        ctx.d2d->FillEllipse(D2D1::Ellipse(D2D1::Point2F(mx, my), 6.5f, 6.5f), brush);
      }
      if (hasGlow && anySparks) {
        ctx.d2d->SetTransform(savedXform);
        for (const auto& sp : sparks_) {
          if (!sp.active) continue;
          float pt = std::clamp(sp.age / std::max(0.05f, sp.life), 0.0f, 1.0f);
          float pa = (1.0f - pt) * (1.0f - pt) * masterOp;
          float tx = sp.x - sp.vx * 0.032f;
          float ty = sp.y - sp.vy * 0.032f;
          brush->SetColor(ToD2D(MixColor(accent, Rgba{1.0f, 1.0f, 1.0f, 1.0f}, 0.55f * (1.0f - pt)), 0.88f * pa));
          ctx.d2d->DrawLine(D2D1::Point2F(tx, ty), D2D1::Point2F(sp.x, sp.y), brush, 2.2f * (1.0f - 0.5f * pt), roundStroke);
          brush->SetColor(D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.95f * pa));
          float dotR = 1.6f * (1.0f - 0.4f * pt);
          ctx.d2d->FillEllipse(D2D1::Ellipse(D2D1::Point2F(sp.x, sp.y), dotR, dotR), brush);
        }
      }
      ctx.d2d->SetPrimitiveBlend(D2D1_PRIMITIVE_BLEND_SOURCE_OVER);
    }

    if (hasMoveVis) {
      ctx.d2d->SetTransform(mouseMat);
      float mx = 56.0f + model_.MoveDotX();
      float my = 114.0f + model_.MoveDotY();
      brush->SetColor(D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.96f * masterOp));
      ctx.d2d->FillEllipse(D2D1::Ellipse(D2D1::Point2F(mx, my), 3.6f, 3.6f), brush);
    }

    // 3. Optional KPS / APM pill (cached DirectWrite layout)
    if (cfg.showApm && part_ != InputHudPart::MouseOnly) {
      ctx.d2d->SetTransform(savedXform);
      float py = g.vh * g.totalScale + 4.0f;
      D2D1_ROUNDED_RECT pill = D2D1::RoundedRect(D2D1::RectF(12.0f, py, 168.0f, py + 24.0f), 12.0f, 12.0f);
      brush->SetColor(D2D1::ColorF(8.0f / 255.0f, 13.0f / 255.0f, 24.0f / 255.0f, 0.86f));
      ctx.d2d->FillRoundedRectangle(pill, brush);
      brush->SetColor(ToD2D(accent, 0.55f));
      ctx.d2d->DrawRoundedRectangle(pill, brush, 1.2f);
      if (ctx.dwrite && apmFmt_ &&
          (!apmLayout_ || cachedApmKps_ != model_.Kps() || cachedApmApm_ != model_.Apm())) {
        apmLayout_.Reset();
        char txt[64];
        std::snprintf(txt, sizeof(txt), "KPS %d · APM %d", model_.Kps(), model_.Apm());
        std::wstring wtxt = Utf8ToWide(txt);
        ctx.dwrite->CreateTextLayout(wtxt.c_str(), static_cast<UINT32>(wtxt.size()),
                                     apmFmt_.Get(), 144.0f, 20.0f, &apmLayout_);
        cachedApmKps_ = model_.Kps();
        cachedApmApm_ = model_.Apm();
      }
      if (apmLayout_) {
        brush->SetColor(D2D1::ColorF(0.95f, 0.97f, 1.0f, 1.0f));
        ctx.d2d->DrawTextLayout(D2D1::Point2F(18.0f, py + 2.0f), apmLayout_.Get(), brush,
                                D2D1_DRAW_TEXT_OPTIONS_NONE);
      }
    }

    ctx.d2d->SetTransform(savedXform);
  }

  const InputHudModel& Model() const { return model_; }

  void ReleaseGpuResources() override {
    solidBrush_.Reset();
    bloomBrush_.Reset();
    pressGradBrush_.Reset();
    crispStroke_.Reset();
    roundStroke_.Reset();
    cachedKeys_.clear();
    evalKeys_.clear();
    cachedKbdKey_.clear();
    mouseSpineGeo_.Reset();
    mouseMoveDiamondGeo_.Reset();
    for (auto& g : mouseGeos_) g.Reset();
    wheelUpGeo_.Reset();
    wheelDownGeo_.Reset();
    apmLayout_.Reset();
    cachedApmKps_ = -1;
    cachedApmApm_ = -1;
    mouseCached_ = false;
    cachedBloomRgb_ = 0;
    cachedPressGradKey_ = 0;
    for (auto& sp : sparks_) sp = Spark{};
    for (double& mp : mouseSparkPressSec_) mp = -1.0;
    lastSparkTickSec_ = -1.0;
    keyFmt_.Reset();
    keySmallFmt_.Reset();
    apmFmt_.Reset();
  }

 private:
  struct Spark {
    float x = 0.0f;
    float y = 0.0f;
    float vx = 0.0f;
    float vy = 0.0f;
    float age = 0.0f;
    float life = 0.34f;
    bool active = false;
  };

  struct CachedKeyGeo {
    std::string code;
    std::wstring wlabel;
    float x = 0.0f;
    float y = 0.0f;
    float w = 42.0f;
    float cx = 0.0f;
    float cy = 0.0f;
    float bloomRx = 40.0f;
    float bloomRy = 40.0f;
    float labelCenterX = 0.0f;
    float labelCenterY = 0.0f;
    double lastSparkPressSec = -1.0;
    bool isSpace = false;
    bool isSmall = false;
    Microsoft::WRL::ComPtr<ID2D1PathGeometry> geo;
    Microsoft::WRL::ComPtr<ID2D1PathGeometry> labelGeo;
    Microsoft::WRL::ComPtr<IDWriteTextLayout> layout;
  };

  void EmitSparks(float cx, float cy, float boxW, float boxH, int count, uint32_t seed) {
    uint32_t h = seed ^ (seed >> 16);
    auto nextRand = [&]() -> float {
      h = h * 1664525u + 1013904223u;
      return static_cast<float>((h >> 8) & 0xFFFFu) / 65535.0f;
    };
    for (int i = 0; i < count; ++i) {
      float baseAng = (static_cast<float>(i) / static_cast<float>(count)) * 6.2831853f;
      float ang = baseAng + (nextRand() - 0.5f) * 0.55f;
      float spd = 48.0f + nextRand() * 88.0f;
      float ox = (nextRand() - 0.5f) * boxW * 0.25f;
      float oy = (nextRand() - 0.5f) * boxH * 0.25f;
      float life = 0.28f + nextRand() * 0.16f;
      Spark& sp = sparks_[sparkCursor_];
      sparkCursor_ = (sparkCursor_ + 1) % sparks_.size();
      sp.x = cx + ox;
      sp.y = cy + oy;
      sp.vx = std::cos(ang) * spd;
      sp.vy = std::sin(ang) * spd - 12.0f;
      sp.age = 0.0f;
      sp.life = life;
      sp.active = true;
    }
  }

  static uint32_t PackRgb(const Rgba& c) { return d2dkit::PackRgb(c); }

  void EnsureBloomBrush(ID2D1DeviceContext* d2d, const Rgba& accent) {
    uint32_t key = PackRgb(accent) | 0xFF000000u;
    if (bloomBrush_ && key == cachedBloomRgb_) return;
    cachedBloomRgb_ = key;
    // Optical LED additive bloom with hot white-tinted core for punchy volumetric glow
    Rgba hotCore = MixColor(accent, Rgba{1.0f, 1.0f, 1.0f, 1.0f}, 0.42f);
    d2dkit::MakeRadialGrad(
        d2d, D2D1::Point2F(0, 0), 32.0f, 32.0f,
        {{0.00f, ToD2D(hotCore, 0.72f)}, {0.32f, ToD2D(accent, 0.42f)},
         {0.66f, ToD2D(accent, 0.14f)}, {1.00f, ToD2D(accent, 0.00f)}},
        bloomBrush_);
  }

  void EnsurePressSheenBrush(ID2D1DeviceContext* d2d, const Rgba& pressBg, const Rgba& accent) {
    if (!d2d) return;
    uint64_t pressKey = (static_cast<uint64_t>(PackRgb(pressBg)) << 24) |
                        static_cast<uint64_t>(PackRgb(accent)) | 0x0100000000000000ull;
    if (pressGradBrush_ && pressKey == cachedPressGradKey_) return;
    cachedPressGradKey_ = pressKey;
    // 1:1 match to widgets.js #hud-press-grad (pressTop = mix(pressBg,#fff,0.14), pressBot = mix(accent,#fff,0.26)@0.9)
    Rgba pressTop = MixColor(pressBg, Rgba{1.0f, 1.0f, 1.0f, 1.0f}, 0.14f);
    Rgba pressBot = MixColor(accent, Rgba{1.0f, 1.0f, 1.0f, 1.0f}, 0.26f);
    d2dkit::MakeLinearGrad(
        d2d, D2D1::Point2F(0, 0), D2D1::Point2F(0, 40),
        {{0.00f, ToD2D(pressTop, 1.0f)}, {1.00f, ToD2D(pressBot, 0.90f)}},
        pressGradBrush_);
  }

  void EnsureGeometryCache(ID2D1Factory* factory, IDWriteFactory* dw, const HudGeometry& g, const InputHudConfig& cfg) {
    if (!factory) return;
    if (g.showKeyboard) {
      std::string kKey = cfg.layout + "|" + std::to_string(cfg.slant);
      bool needLayouts = (dw && !cachedKeys_.empty() && !cachedKeys_[0].isSpace && !cachedKeys_[0].labelGeo);
      if (kKey != cachedKbdKey_ || needLayouts) {
        cachedKbdKey_ = kKey;
        cachedKeys_.clear();
        evalKeys_.clear();
        const auto& rows = GetHudLayoutRows(cfg.layout);
        for (size_t r = 0; r < rows.size(); ++r) {
          float y = static_cast<float>(r) * (InputHudModel::kKeyH + InputHudModel::kKeyGap);
          float x = 0.0f;
          for (const auto& cell : rows[r]) {
            if (cell.isSpacer) {
              x += cell.w + InputHudModel::kKeyGap;
              continue;
            }
            CachedKeyGeo ck;
            ck.code = cell.code;
            ck.wlabel = Utf8ToWide(cell.label);
            ck.x = x;
            ck.y = y;
            ck.w = cell.w;
            ck.cx = x + cell.w * 0.5f;
            ck.cy = y + InputHudModel::kKeyH * 0.5f;
            ck.bloomRx = cell.w * 0.78f + 16.0f;
            ck.bloomRy = InputHudModel::kKeyH * 0.88f + 16.0f;
            ck.isSpace = cell.isSpace;
            ck.isSmall = (cell.fontSize < 12.5f);
            BuildChamferedSkewKey(factory, x, y, cell.w, InputHudModel::kKeyH, g.halfSkew,
                                  design::kKeyChamferPx, ck.geo);
            if (!ck.isSpace && dw) {
              IDWriteTextFormat* fmt = ck.isSmall ? keySmallFmt_.Get() : keyFmt_.Get();
              if (fmt && SUCCEEDED(dw->CreateTextLayout(ck.wlabel.c_str(), static_cast<UINT32>(ck.wlabel.size()),
                                                        fmt, ck.w * 0.96f, 26.0f, &ck.layout))) {
                BuildLabelOutlineGeometry(factory, ck.layout.Get(), ck.labelGeo, ck.labelCenterX, ck.labelCenterY);
              }
            }
            cachedKeys_.push_back(std::move(ck));
            x += cell.w + InputHudModel::kKeyGap;
          }
        }
      }
    }
    if (g.showMouse && !mouseCached_) {
      mouseCached_ = true;
      auto openClosed = [&](Microsoft::WRL::ComPtr<ID2D1PathGeometry>& outGeo, auto&& fn) {
        outGeo.Reset();
        if (FAILED(factory->CreatePathGeometry(&outGeo))) return;
        Microsoft::WRL::ComPtr<ID2D1GeometrySink> sink;
        if (FAILED(outGeo->Open(&sink))) {
          outGeo.Reset();
          return;
        }
        fn(sink.Get());
        sink->Close();
      };

      // MOUSE5 Forward side pill
      openClosed(mouseGeos_[0], [](ID2D1GeometrySink* s) {
        s->BeginFigure(D2D1::Point2F(14.5f, 60.0f), D2D1_FIGURE_BEGIN_FILLED);
        s->AddBezier(D2D1::BezierSegment(D2D1::Point2F(11.2f, 60.0f), D2D1::Point2F(10.5f, 62.5f), D2D1::Point2F(10.5f, 65.5f)));
        s->AddLine(D2D1::Point2F(10.5f, 79.0f));
        s->AddBezier(D2D1::BezierSegment(D2D1::Point2F(10.5f, 81.5f), D2D1::Point2F(11.8f, 82.5f), D2D1::Point2F(14.5f, 82.5f)));
        s->AddLine(D2D1::Point2F(15.5f, 82.5f));
        s->AddLine(D2D1::Point2F(15.5f, 60.0f));
        s->EndFigure(D2D1_FIGURE_END_CLOSED);
      });

      // MOUSE4 Back side pill
      openClosed(mouseGeos_[1], [](ID2D1GeometrySink* s) {
        s->BeginFigure(D2D1::Point2F(14.5f, 86.0f), D2D1_FIGURE_BEGIN_FILLED);
        s->AddBezier(D2D1::BezierSegment(D2D1::Point2F(11.8f, 86.0f), D2D1::Point2F(10.5f, 87.2f), D2D1::Point2F(10.5f, 89.5f)));
        s->AddLine(D2D1::Point2F(10.5f, 103.5f));
        s->AddBezier(D2D1::BezierSegment(D2D1::Point2F(10.5f, 106.5f), D2D1::Point2F(11.4f, 108.5f), D2D1::Point2F(14.5f, 108.5f)));
        s->AddLine(D2D1::Point2F(15.5f, 108.5f));
        s->AddLine(D2D1::Point2F(15.5f, 86.0f));
        s->EndFigure(D2D1_FIGURE_END_CLOSED);
      });

      // MOUSE1 (LMB) sculpted Bezier wing
      openClosed(mouseGeos_[2], [](ID2D1GeometrySink* s) {
        s->BeginFigure(D2D1::Point2F(18.5f, 58.0f), D2D1_FIGURE_BEGIN_FILLED);
        s->AddBezier(D2D1::BezierSegment(D2D1::Point2F(18.5f, 22.0f), D2D1::Point2F(31.0f, 8.5f), D2D1::Point2F(51.5f, 8.5f)));
        s->AddLine(D2D1::Point2F(51.5f, 17.5f));
        s->AddBezier(D2D1::BezierSegment(D2D1::Point2F(47.5f, 20.0f), D2D1::Point2F(47.5f, 48.0f), D2D1::Point2F(51.5f, 50.5f)));
        s->AddLine(D2D1::Point2F(51.5f, 59.5f));
        s->AddBezier(D2D1::BezierSegment(D2D1::Point2F(40.0f, 59.5f), D2D1::Point2F(27.0f, 59.0f), D2D1::Point2F(18.5f, 58.0f)));
        s->EndFigure(D2D1_FIGURE_END_CLOSED);
      });

      // MOUSE2 (RMB) symmetric sculpted Bezier wing
      openClosed(mouseGeos_[3], [](ID2D1GeometrySink* s) {
        s->BeginFigure(D2D1::Point2F(60.5f, 8.5f), D2D1_FIGURE_BEGIN_FILLED);
        s->AddBezier(D2D1::BezierSegment(D2D1::Point2F(81.0f, 8.5f), D2D1::Point2F(93.5f, 22.0f), D2D1::Point2F(93.5f, 58.0f)));
        s->AddBezier(D2D1::BezierSegment(D2D1::Point2F(85.0f, 59.0f), D2D1::Point2F(72.0f, 59.5f), D2D1::Point2F(60.5f, 59.5f)));
        s->AddLine(D2D1::Point2F(60.5f, 50.5f));
        s->AddBezier(D2D1::BezierSegment(D2D1::Point2F(64.5f, 48.0f), D2D1::Point2F(64.5f, 20.0f), D2D1::Point2F(60.5f, 17.5f)));
        s->AddLine(D2D1::Point2F(60.5f, 8.5f));
        s->EndFigure(D2D1_FIGURE_END_CLOSED);
      });

      // MOUSE_BODY palm shell
      openClosed(mouseGeos_[4], [](ID2D1GeometrySink* s) {
        s->BeginFigure(D2D1::Point2F(18.5f, 62.5f), D2D1_FIGURE_BEGIN_FILLED);
        s->AddBezier(D2D1::BezierSegment(D2D1::Point2F(34.0f, 64.0f), D2D1::Point2F(78.0f, 64.0f), D2D1::Point2F(93.5f, 62.5f)));
        s->AddBezier(D2D1::BezierSegment(D2D1::Point2F(94.5f, 92.0f), D2D1::Point2F(93.5f, 118.0f), D2D1::Point2F(87.0f, 137.0f)));
        s->AddBezier(D2D1::BezierSegment(D2D1::Point2F(81.5f, 149.0f), D2D1::Point2F(70.0f, 152.5f), D2D1::Point2F(56.0f, 152.5f)));
        s->AddBezier(D2D1::BezierSegment(D2D1::Point2F(42.0f, 152.5f), D2D1::Point2F(30.5f, 149.0f), D2D1::Point2F(25.0f, 137.0f)));
        s->AddBezier(D2D1::BezierSegment(D2D1::Point2F(18.5f, 118.0f), D2D1::Point2F(17.5f, 92.0f), D2D1::Point2F(18.5f, 62.5f)));
        s->EndFigure(D2D1_FIGURE_END_CLOSED);
      });

      // Palm ergonomic contour curve (open)
      openClosed(mouseSpineGeo_, [](ID2D1GeometrySink* s) {
        s->BeginFigure(D2D1::Point2F(29.0f, 77.0f), D2D1_FIGURE_BEGIN_HOLLOW);
        s->AddBezier(D2D1::BezierSegment(D2D1::Point2F(42.0f, 85.0f), D2D1::Point2F(70.0f, 85.0f), D2D1::Point2F(83.0f, 77.0f)));
        s->EndFigure(D2D1_FIGURE_END_OPEN);
      });

      CreatePolygonGeometry(factory, {{56.0f, 109.0f}, {61.0f, 114.0f}, {56.0f, 119.0f}, {51.0f, 114.0f}}, true, mouseMoveDiamondGeo_);
      CreatePolygonGeometry(factory, {{56.0f, 10.5f}, {52.8f, 15.2f}, {59.2f, 15.2f}}, true, wheelUpGeo_);
      CreatePolygonGeometry(factory, {{56.0f, 57.5f}, {52.8f, 52.8f}, {59.2f, 52.8f}}, true, wheelDownGeo_);
    }
  }

  void EnsureResources(ID2D1DeviceContext* d2d, IDWriteFactory* dw) {
    if (d2d && !solidBrush_) {
      d2d->CreateSolidColorBrush(D2D1::ColorF(1, 1, 1, 1), &solidBrush_);
    }
    if (d2d && (!crispStroke_ || !roundStroke_)) {
      Microsoft::WRL::ComPtr<ID2D1Factory> factory;
      d2d->GetFactory(&factory);
      if (factory) {
        if (!crispStroke_) {
          D2D1_STROKE_STYLE_PROPERTIES props = D2D1::StrokeStyleProperties(
              D2D1_CAP_STYLE_FLAT, D2D1_CAP_STYLE_FLAT, D2D1_CAP_STYLE_FLAT, D2D1_LINE_JOIN_BEVEL);
          factory->CreateStrokeStyle(props, nullptr, 0, &crispStroke_);
        }
        if (!roundStroke_) {
          D2D1_STROKE_STYLE_PROPERTIES rprops = D2D1::StrokeStyleProperties(
              D2D1_CAP_STYLE_ROUND, D2D1_CAP_STYLE_ROUND, D2D1_CAP_STYLE_ROUND, D2D1_LINE_JOIN_ROUND);
          factory->CreateStrokeStyle(rprops, nullptr, 0, &roundStroke_);
        }
      }
    }
    if (!dw) return;
    if (!keyFmt_) {
      dw->CreateTextFormat(L"Bahnschrift", nullptr, DWRITE_FONT_WEIGHT_BOLD, DWRITE_FONT_STYLE_NORMAL,
                           DWRITE_FONT_STRETCH_NORMAL, 13.5f, L"zh-CN", &keyFmt_);
      if (keyFmt_) {
        keyFmt_->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
        keyFmt_->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
      }
    }
    if (!keySmallFmt_) {
      dw->CreateTextFormat(L"Bahnschrift", nullptr, DWRITE_FONT_WEIGHT_BOLD, DWRITE_FONT_STYLE_NORMAL,
                           DWRITE_FONT_STRETCH_NORMAL, 11.5f, L"zh-CN", &keySmallFmt_);
      if (keySmallFmt_) {
        keySmallFmt_->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
        keySmallFmt_->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
      }
    }
    if (!apmFmt_) {
      dw->CreateTextFormat(L"Bahnschrift", nullptr, DWRITE_FONT_WEIGHT_BOLD, DWRITE_FONT_STYLE_NORMAL,
                           DWRITE_FONT_STRETCH_NORMAL, 12.0f, L"zh-CN", &apmFmt_);
      if (apmFmt_) {
        apmFmt_->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
        apmFmt_->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
      }
    }
  }

  struct EvalItem {
    D2D1_MATRIX_3X2_F itemMat{};
    float elemOp = 0.0f;
    float flash = 0.0f;
    float holdDepth = 0.0f;
    float impact = -1.0f;
    bool visible = false;
  };

  InputHudPart part_ = InputHudPart::Both;
  InputHudModel model_;
  std::string cachedKbdKey_;
  std::vector<CachedKeyGeo> cachedKeys_;
  std::vector<EvalItem> evalKeys_;
  bool mouseCached_ = false;
  uint32_t cachedBloomRgb_ = 0;
  uint64_t cachedPressGradKey_ = 0;
  int cachedApmKps_ = -1;
  int cachedApmApm_ = -1;
  std::array<Spark, 40> sparks_{};
  size_t sparkCursor_ = 0;
  double lastSparkTickSec_ = -1.0;
  double mouseSparkPressSec_[5] = {-1.0, -1.0, -1.0, -1.0, -1.0};
  Microsoft::WRL::ComPtr<ID2D1SolidColorBrush> solidBrush_;
  Microsoft::WRL::ComPtr<ID2D1RadialGradientBrush> bloomBrush_;
  Microsoft::WRL::ComPtr<ID2D1LinearGradientBrush> pressGradBrush_;
  Microsoft::WRL::ComPtr<ID2D1StrokeStyle> crispStroke_;
  Microsoft::WRL::ComPtr<ID2D1StrokeStyle> roundStroke_;
  Microsoft::WRL::ComPtr<ID2D1PathGeometry> mouseSpineGeo_;
  Microsoft::WRL::ComPtr<ID2D1PathGeometry> mouseMoveDiamondGeo_;
  Microsoft::WRL::ComPtr<ID2D1PathGeometry> mouseGeos_[5];
  Microsoft::WRL::ComPtr<ID2D1PathGeometry> wheelUpGeo_;
  Microsoft::WRL::ComPtr<ID2D1PathGeometry> wheelDownGeo_;
  Microsoft::WRL::ComPtr<IDWriteTextLayout> apmLayout_;
  Microsoft::WRL::ComPtr<IDWriteTextFormat> keyFmt_;
  Microsoft::WRL::ComPtr<IDWriteTextFormat> keySmallFmt_;
  Microsoft::WRL::ComPtr<IDWriteTextFormat> apmFmt_;
};

}  // namespace suite::native
