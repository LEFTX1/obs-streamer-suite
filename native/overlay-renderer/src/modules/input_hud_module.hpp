#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <string>
#include <vector>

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
        float drag = std::max(0.0f, 1.0f - dt * 4.5f);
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
    } else if (cfg.theme == "neon-purple" || cfg.theme == "yt-red" || cfg.theme == "val-cyan") {
      if (cfg.theme == "neon-purple") {
        idleBg = Rgba{22.0f / 255.0f, 10.0f / 255.0f, 42.0f / 255.0f, 1.0f};
        idleFg = ParseHexColor("#f3e8ff");
      } else if (cfg.theme == "yt-red") {
        idleBg = Rgba{22.0f / 255.0f, 8.0f / 255.0f, 12.0f / 255.0f, 1.0f};
        idleFg = ParseHexColor("#fff1f2");
      } else {
        idleBg = Rgba{6.0f / 255.0f, 20.0f / 255.0f, 32.0f / 255.0f, 1.0f};
        idleFg = ParseHexColor("#e0f2fe");
      }
      idleStroke = MixColor(accent, Rgba{1, 1, 1, 1}, 0.16f);
    }

    float gf = std::clamp(glowStrength / 100.0f, 0.0f, 1.0f);
    float glowOp = gf > 0.0f ? (0.36f + gf * 0.48f) : 0.0f;
    float bloomOp = gf > 0.0f ? (0.30f + gf * 0.44f) : 0.0f;
    float idleFillAlpha = static_cast<float>(cfg.idleFill) / 100.0f;
    float glassAlpha = (cfg.idleFill == 0) ? 0.24f : std::clamp(idleFillAlpha + 0.42f, 0.46f, 0.92f);

    float beatMult = 1.0f;
    if (hrActive && gf > 0.0f && hr.beatSec > 0.05f) {
      float pulse = ComputeBeatPulse(ctx.nowSec, hr.beatSec);
      beatMult = 0.76f + 0.28f * std::min(1.0f, pulse);
    }

    EnsureResources(ctx.d2d, ctx.dwrite);
    EnsureGeometryCache(ctx.d2dFactory, ctx.dwrite, g, cfg);
    EnsureBloomBrush(ctx.d2d, accent);
    EnsureSurfaceBrushes(ctx.d2d, idleBg, pressBg, hrActive);
    ID2D1SolidColorBrush* brush = solidBrush_.Get();
    if (!brush) return;

    D2D1_MATRIX_3X2_F savedXform{};
    ctx.d2d->GetTransform(&savedXform);

    // Master vector scale in module-local space + final transform with parent slot
    D2D1_MATRIX_3X2_F masterScale = D2D1::Matrix3x2F::Scale(g.totalScale, g.totalScale);
    D2D1_MATRIX_3X2_F totalMat = masterScale * savedXform;

    auto drawBloom = [&](float cx, float cy, float rx, float ry, float op) {
      if (op <= 0.005f || glowStrength <= 0.0f || !bloomBrush_) return;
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
      out.impact = -1.0f;
      out.itemMat = groupMat;
      out.skirtMat = groupMat;
      float elemOp = effectiveElementOpacity(code);
      if (elemOp <= 0.005f) return;
      out.visible = true;
      out.elemOp = elemOp;
      bool isBody = (code == kCodeBody);
      float flash = isBody ? 0.0f : model_.PressFlash(code, ctx.nowSec);
      out.flash = flash;
      out.impact = (allowPressFx && !isBody) ? model_.PressImpact(code, ctx.nowSec) : -1.0f;
      if (allowPressFx) {
        float pressDown = model_.IsActive(code) ? 1.0f : flash * 0.75f;
        float rebound = model_.ReleaseRebound(code, ctx.nowSec);
        float reboundBump = (rebound >= 0.0f && rebound < 1.0f)
                                ? (std::sin(rebound * 3.14159265f) * (1.0f - rebound))
                                : 0.0f;
        float keyScale = 1.0f - 0.048f * pressDown + 0.026f * reboundBump;
        D2D1_MATRIX_3X2_F scaleM =
            D2D1::Matrix3x2F::Scale(keyScale, keyScale, D2D1::Point2F(centerX, centerY)) * groupMat;
        out.skirtMat = scaleM;
        out.itemMat = D2D1::Matrix3x2F::Scale(keyScale, keyScale, D2D1::Point2F(centerX, centerY)) *
                      D2D1::Matrix3x2F::Translation(0.0f, pressDyMag * pressDown) * groupMat;
      }
    };

    bool anyAddPass1 = false;
    bool anyVisibleKeys = false;
    if (g.showKeyboard) {
      evalKeys_.resize(cachedKeys_.size());
      uint32_t keyIdx = 0;
      for (size_t ki = 0; ki < cachedKeys_.size(); ++ki) {
        ++keyIdx;
        auto& k = cachedKeys_[ki];
        double pat = model_.PressedAt(k.code);
        if (pat > k.lastSparkPressSec && (ctx.nowSec - pat) >= 0.0 && (ctx.nowSec - pat) < 0.16 && glowStrength > 0.0f) {
          k.lastSparkPressSec = pat;
          D2D1_POINT_2F pLoc = D2D1::Matrix3x2F::ReinterpretBaseType(&kbdLocalMat)->TransformPoint(D2D1::Point2F(k.cx, k.cy));
          EmitSparks(pLoc.x, pLoc.y, k.w * g.ks * g.totalScale * 0.45f,
                     InputHudModel::kKeyH * g.ks * g.totalScale * 0.45f, 6, keyIdx * 2654435761u);
        }
        evalElement(k.code, kbdMat, k.cx, k.cy, true, 2.2f, evalKeys_[ki]);
        if (evalKeys_[ki].visible && k.geo) {
          anyVisibleKeys = true;
          if (evalKeys_[ki].flash > 0.02f || evalKeys_[ki].impact >= 0.0f) anyAddPass1 = true;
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
    EvalItem mEval[5]{};
    EvalItem bodyEval{};
    D2D1_ROUNDED_RECT wheelWellRr = D2D1::RoundedRect(D2D1::RectF(50.4f, 18.0f, 61.6f, 50.0f), 5.6f, 5.6f);
    D2D1_ROUNDED_RECT wheelRr = D2D1::RoundedRect(D2D1::RectF(52.0f, 20.0f, 60.0f, 48.0f), 4.0f, 4.0f);
    float maxMouseOp = 0.0f;
    bool wheelDirActive = false;
    bool anyLitMouse = false;
    if (g.showMouse) {
      for (int mi = 0; mi < 4; ++mi) {
        double pat = model_.PressedAt(*mCodes[mi]);
        if (pat > mouseSparkPressSec_[mi] && (ctx.nowSec - pat) >= 0.0 && (ctx.nowSec - pat) < 0.16 && glowStrength > 0.0f) {
          mouseSparkPressSec_[mi] = pat;
          D2D1_POINT_2F pLoc = D2D1::Matrix3x2F::ReinterpretBaseType(&mouseLocalMat)->TransformPoint(D2D1::Point2F(mCoords[mi][0], mCoords[mi][1]));
          EmitSparks(pLoc.x, pLoc.y, 12.0f * g.totalScale, 16.0f * g.totalScale, 6, 97u + static_cast<uint32_t>(mi));
        }
        evalElement(*mCodes[mi], mouseMat, mCoords[mi][0], mCoords[mi][1], true, 1.4f, mEval[mi]);
        maxMouseOp = std::max(maxMouseOp, mEval[mi].elemOp);
        if (mEval[mi].visible && mouseGeos_[mi] && (mEval[mi].flash > 0.02f || mEval[mi].impact >= 0.0f)) {
          anyAddPass1 = true;
          anyLitMouse = true;
        }
      }
      evalElement(kCodeMouse3, mouseMat, 56.0f, 34.0f, true, 1.2f, mEval[4]);
      maxMouseOp = std::max(maxMouseOp, mEval[4].elemOp);
      if (mEval[4].visible && (mEval[4].flash > 0.02f || mEval[4].impact >= 0.0f)) {
        anyAddPass1 = true;
      }
      wheelDirActive = model_.IsWheelUpActive(ctx.nowSec) || model_.IsWheelDownActive(ctx.nowSec);
      if (wheelDirActive) {
        maxMouseOp = std::max(maxMouseOp, static_cast<float>(cfg.overallOpacity) / 100.0f);
      }
      evalElement(kCodeBody, mouseMat, 56.0f, 114.0f, false, 0.0f, bodyEval);

      // Cohesive Mouse Silhouette Floor: clicking RMB or LMB alone reveals a sleek dark ghost chassis
      if (maxMouseOp > 0.02f) {
        bodyEval.elemOp = std::max(bodyEval.elemOp, maxMouseOp * 0.46f);
        bodyEval.visible = true;
        for (int mi = 0; mi < 5; ++mi) {
          if (mEval[mi].elemOp < maxMouseOp * 0.36f) {
            mEval[mi].elemOp = maxMouseOp * 0.36f;
            mEval[mi].visible = true;
          }
        }
      }
    }

    bool anySparks = false;
    if (glowStrength > 0.0f) {
      for (const auto& sp : sparks_) {
        if (sp.active) {
          anySparks = true;
          break;
        }
      }
    }

    ID2D1StrokeStyle* strokeStyle = crispStroke_.Get();

    auto drawLitPolyHalos = [&](ID2D1PathGeometry* geo,
                                const D2D1_MATRIX_3X2_F& groupMat,
                                float cx,
                                float cy,
                                float bloomRx,
                                float bloomRy,
                                const EvalItem& ev) {
      if (ev.impact >= 0.0f && ev.impact < 1.0f && glowStrength > 0.0f) {
        float e = 1.0f - (1.0f - ev.impact) * (1.0f - ev.impact);
        float swScale = 1.0f + 0.24f * e;
        float swAlpha = 0.80f * (1.0f - ev.impact) * (1.0f - ev.impact) * ev.elemOp;
        ctx.d2d->SetTransform(D2D1::Matrix3x2F::Scale(swScale, swScale, D2D1::Point2F(cx, cy)) * groupMat);
        brush->SetColor(ToD2D(MixColor(accent, Rgba{1.0f, 1.0f, 1.0f, 1.0f}, 0.42f), swAlpha));
        ctx.d2d->DrawGeometry(geo, brush, 1.8f * (1.0f - 0.35f * ev.impact), strokeStyle);

        if (ev.impact > 0.14f) {
          float t2 = (ev.impact - 0.14f) / 0.86f;
          float e2 = 1.0f - (1.0f - t2) * (1.0f - t2);
          float sw2Scale = 1.0f + 0.38f * e2;
          float sw2Alpha = 0.40f * (1.0f - t2) * (1.0f - t2) * ev.elemOp;
          ctx.d2d->SetTransform(D2D1::Matrix3x2F::Scale(sw2Scale, sw2Scale, D2D1::Point2F(cx, cy)) * groupMat);
          brush->SetColor(ToD2D(accent, sw2Alpha));
          ctx.d2d->DrawGeometry(geo, brush, 1.2f * (1.0f - 0.25f * t2), strokeStyle);
        }
      }
      ctx.d2d->SetTransform(ev.itemMat);
      drawBloom(cx, cy, bloomRx, bloomRy, ev.elemOp * bloomOp * std::max(0.22f, ev.flash) * beatMult);
      if (glowStrength > 0.0f && ev.flash > 0.02f) {
        brush->SetColor(ToD2D(accent, 0.34f * glowOp * ev.flash * ev.elemOp * beatMult));
        ctx.d2d->DrawGeometry(geo, brush, 3.2f, strokeStyle);
      }
    };

    // Pass 1 (ADD): Clean optical LED underglow, crisp chamfered shockwaves & tight rim radiance (NO blurry wide halos)
    if (anyAddPass1) {
      ctx.d2d->SetPrimitiveBlend(D2D1_PRIMITIVE_BLEND_ADD);
      if (g.showKeyboard) {
        for (size_t ki = 0; ki < cachedKeys_.size(); ++ki) {
          const auto& k = cachedKeys_[ki];
          const auto& ev = evalKeys_[ki];
          if (!ev.visible || !k.geo || (ev.flash <= 0.02f && ev.impact < 0.0f)) continue;
          drawLitPolyHalos(k.geo.Get(), kbdMat, k.cx, k.cy, k.bloomRx, k.bloomRy, ev);
        }
      }
      if (g.showMouse) {
        for (int mi = 0; mi < 4; ++mi) {
          const auto& ev = mEval[mi];
          if (!ev.visible || !mouseGeos_[mi] || (ev.flash <= 0.02f && ev.impact < 0.0f)) continue;
          drawLitPolyHalos(mouseGeos_[mi].Get(), mouseMat, mCoords[mi][0], mCoords[mi][1],
                           mCoords[mi][2], mCoords[mi][3], ev);
        }
        const auto& wEv = mEval[4];
        if (wEv.visible && (wEv.flash > 0.02f || wEv.impact >= 0.0f)) {
          if (wEv.impact >= 0.0f && wEv.impact < 1.0f && glowStrength > 0.0f) {
            float e = 1.0f - (1.0f - wEv.impact) * (1.0f - wEv.impact);
            float swScale = 1.0f + 0.24f * e;
            float swAlpha = 0.78f * (1.0f - wEv.impact) * (1.0f - wEv.impact) * wEv.elemOp;
            ctx.d2d->SetTransform(D2D1::Matrix3x2F::Scale(swScale, swScale, D2D1::Point2F(56.0f, 34.0f)) * mouseMat);
            brush->SetColor(ToD2D(MixColor(accent, Rgba{1.0f, 1.0f, 1.0f, 1.0f}, 0.40f), swAlpha));
            ctx.d2d->DrawRoundedRectangle(wheelRr, brush, 1.8f * (1.0f - 0.35f * wEv.impact));
          }
          ctx.d2d->SetTransform(wEv.itemMat);
          drawBloom(56.0f, 34.0f, 16.0f, 26.0f, wEv.elemOp * bloomOp * std::max(0.22f, wEv.flash) * beatMult);
          if (glowStrength > 0.0f && wEv.flash > 0.02f) {
            brush->SetColor(ToD2D(accent, 0.34f * glowOp * wEv.flash * wEv.elemOp * beatMult));
            ctx.d2d->DrawRoundedRectangle(wheelRr, brush, 3.0f);
          }
        }
      }
      ctx.d2d->SetPrimitiveBlend(D2D1_PRIMITIVE_BLEND_SOURCE_OVER);
    }

    // Pass 2 (SOURCE_OVER): 3D Sculpted Obsidian Glass Keycaps + True Vector Outlines + Pro Bezier Mouse
    if (g.showKeyboard) {
      float slantDeg = -static_cast<float>(cfg.slant);
      Rgba activeSkirtCol = MixColor(pressBg, Rgba{5.0f / 255.0f, 8.0f / 255.0f, 20.0f / 255.0f, 1.0f}, 0.62f);
      Rgba activeRimCol = MixColor(accent, Rgba{1.0f, 1.0f, 1.0f, 1.0f}, 0.68f);

      for (size_t ki = 0; ki < cachedKeys_.size(); ++ki) {
        const auto& k = cachedKeys_[ki];
        const auto& ev = evalKeys_[ki];
        if (!ev.visible || !k.geo) continue;

        // 2a. Grounded drop shadow & anchored 3D mechanical keycap skirt
        if (k.skirtGeo) {
          ctx.d2d->SetTransform(D2D1::Matrix3x2F::Translation(0.0f, 3.6f) * ev.skirtMat);
          brush->SetColor(D2D1::ColorF(2.0f / 255.0f, 5.0f / 255.0f, 12.0f / 255.0f, 0.42f * ev.elemOp));
          ctx.d2d->FillGeometry(k.skirtGeo.Get(), brush);

          ctx.d2d->SetTransform(ev.skirtMat);
          Rgba skirtFill = MixColor(Rgba{5.0f / 255.0f, 9.0f / 255.0f, 20.0f / 255.0f, 1.0f}, activeSkirtCol, ev.flash);
          brush->SetColor(ToD2D(skirtFill, 0.88f * ev.elemOp));
          ctx.d2d->FillGeometry(k.skirtGeo.Get(), brush);
          brush->SetColor(D2D1::ColorF(2.0f / 255.0f, 4.0f / 255.0f, 10.0f / 255.0f, 0.85f * ev.elemOp));
          ctx.d2d->DrawGeometry(k.skirtGeo.Get(), brush, 0.9f, strokeStyle);
        }

        // 2b. Depressing keycap face with smoked obsidian / anodized crystal vertical gradients
        ctx.d2d->SetTransform(ev.itemMat);
        if (idleGradBrush_) {
          idleGradBrush_->SetStartPoint(D2D1::Point2F(0.0f, k.y));
          idleGradBrush_->SetEndPoint(D2D1::Point2F(0.0f, k.y + InputHudModel::kKeyH));
          idleGradBrush_->SetOpacity(glassAlpha * ev.elemOp);
          ctx.d2d->FillGeometry(k.geo.Get(), idleGradBrush_.Get());
        } else {
          brush->SetColor(ToD2D(idleBg, glassAlpha * ev.elemOp));
          ctx.d2d->FillGeometry(k.geo.Get(), brush);
        }
        if (ev.flash > 0.01f) {
          if (pressGradBrush_) {
            pressGradBrush_->SetStartPoint(D2D1::Point2F(0.0f, k.y));
            pressGradBrush_->SetEndPoint(D2D1::Point2F(0.0f, k.y + InputHudModel::kKeyH));
            pressGradBrush_->SetOpacity(ev.flash * ev.elemOp);
            ctx.d2d->FillGeometry(k.geo.Get(), pressGradBrush_.Get());
          } else {
            brush->SetColor(ToD2D(pressBg, ev.flash * ev.elemOp));
            ctx.d2d->FillGeometry(k.geo.Get(), brush);
          }
        }

        // 2c. Inner machined glass bevel highlight
        if (k.innerGeo) {
          brush->SetColor(D2D1::ColorF(1.0f, 1.0f, 1.0f, (0.14f + 0.44f * ev.flash) * ev.elemOp));
          ctx.d2d->DrawGeometry(k.innerGeo.Get(), brush, 0.95f, strokeStyle);
        }

        // 2d. Tight 1.1px dark keyline contrast + crisp primary rim stroke + top-left accent tick
        brush->SetColor(D2D1::ColorF(3.0f / 255.0f, 6.0f / 255.0f, 14.0f / 255.0f, 0.78f * ev.elemOp));
        ctx.d2d->DrawGeometry(k.geo.Get(), brush, cfg.borderWidth + 1.1f, strokeStyle);

        Rgba strokeCol = MixColor(idleStroke, activeRimCol, ev.flash);
        brush->SetColor(ToD2D(strokeCol, ev.elemOp));
        ctx.d2d->DrawGeometry(k.geo.Get(), brush, cfg.borderWidth, strokeStyle);

        float tickX = k.x + g.halfSkew + 5.8f;
        float tickY = k.y + 2.5f;
        brush->SetColor(ToD2D(accent, (0.55f + 0.45f * ev.flash) * ev.elemOp));
        ctx.d2d->DrawLine(D2D1::Point2F(tickX, tickY), D2D1::Point2F(tickX + 3.4f, tickY), brush, 1.25f, strokeStyle);

        // 2e. True mathematical vector glyph outline (zero bitmap blur under skew/stage stretch!)
        Rgba fgCol = MixColor(idleFg, pressFg, ev.flash);
        D2D1_MATRIX_3X2_F skewText = D2D1::Matrix3x2F::Skew(slantDeg, 0.0f, D2D1::Point2F(k.cx, k.cy)) * ev.itemMat;
        if (k.isSpace) {
          ctx.d2d->SetTransform(skewText);
          brush->SetColor(D2D1::ColorF(2.0f / 255.0f, 5.0f / 255.0f, 12.0f / 255.0f, 0.72f * (1.0f - ev.flash) * ev.elemOp));
          ctx.d2d->FillRoundedRectangle(
              D2D1::RoundedRect(D2D1::RectF(k.cx - 20.0f, k.cy - 0.2f, k.cx + 20.0f, k.cy + 2.0f), 1.1f, 1.1f),
              brush);
          brush->SetColor(ToD2D(fgCol, ev.elemOp));
          ctx.d2d->FillRoundedRectangle(
              D2D1::RoundedRect(D2D1::RectF(k.cx - 20.0f, k.cy - 1.1f, k.cx + 20.0f, k.cy + 1.1f), 1.1f, 1.1f),
              brush);
        } else if (k.labelGeo) {
          D2D1_MATRIX_3X2_F glyphMat =
              D2D1::Matrix3x2F::Translation(k.cx - k.labelCenterX, k.cy - k.labelCenterY) * skewText;
          if (ev.flash < 0.72f) {
            ctx.d2d->SetTransform(D2D1::Matrix3x2F::Translation(0.0f, 0.9f) * glyphMat);
            brush->SetColor(D2D1::ColorF(2.0f / 255.0f, 5.0f / 255.0f, 12.0f / 255.0f, 0.72f * (1.0f - ev.flash) * ev.elemOp));
            ctx.d2d->FillGeometry(k.labelGeo.Get(), brush);
          } else {
            ctx.d2d->SetTransform(D2D1::Matrix3x2F::Translation(0.0f, -0.6f) * glyphMat);
            brush->SetColor(D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.25f * ev.flash * ev.elemOp));
            ctx.d2d->FillGeometry(k.labelGeo.Get(), brush);
          }
          ctx.d2d->SetTransform(glyphMat);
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
      float shellOp = std::max(maxMouseOp * 0.70f, bodyEval.visible ? bodyEval.elemOp : 0.0f);
      if (mouseShellGeo_ && shellOp > 0.01f) {
        ctx.d2d->SetTransform(D2D1::Matrix3x2F::Translation(0.0f, 3.0f) * mouseMat);
        brush->SetColor(D2D1::ColorF(2.0f / 255.0f, 5.0f / 255.0f, 12.0f / 255.0f, 0.38f * shellOp));
        ctx.d2d->FillGeometry(mouseShellGeo_.Get(), brush);

        ctx.d2d->SetTransform(mouseMat);
        if (idleGradBrush_) {
          idleGradBrush_->SetStartPoint(D2D1::Point2F(0.0f, 6.0f));
          idleGradBrush_->SetEndPoint(D2D1::Point2F(0.0f, 155.0f));
          idleGradBrush_->SetOpacity(0.50f * shellOp);
          ctx.d2d->FillGeometry(mouseShellGeo_.Get(), idleGradBrush_.Get());
        } else {
          brush->SetColor(ToD2D(idleBg, 0.50f * shellOp));
          ctx.d2d->FillGeometry(mouseShellGeo_.Get(), brush);
        }
        brush->SetColor(D2D1::ColorF(3.0f / 255.0f, 6.0f / 255.0f, 14.0f / 255.0f, 0.72f * shellOp));
        ctx.d2d->DrawGeometry(mouseShellGeo_.Get(), brush, 1.0f, strokeStyle);
        brush->SetColor(ToD2D(idleStroke, 0.45f * shellOp));
        ctx.d2d->DrawGeometry(mouseShellGeo_.Get(), brush, 1.1f, strokeStyle);
      }

      const float mBtnYRange[4][2] = {{60.0f, 82.5f}, {86.0f, 108.5f}, {8.5f, 59.5f}, {8.5f, 59.5f}};
      Rgba activeMouseRim = MixColor(accent, Rgba{1.0f, 1.0f, 1.0f, 1.0f}, 0.68f);
      for (int mi = 0; mi < 4; ++mi) {
        const auto& ev = mEval[mi];
        if (!ev.visible || !mouseGeos_[mi]) continue;
        ctx.d2d->SetTransform(ev.itemMat);
        if (idleGradBrush_) {
          idleGradBrush_->SetStartPoint(D2D1::Point2F(0.0f, mBtnYRange[mi][0]));
          idleGradBrush_->SetEndPoint(D2D1::Point2F(0.0f, mBtnYRange[mi][1]));
          idleGradBrush_->SetOpacity(glassAlpha * ev.elemOp);
          ctx.d2d->FillGeometry(mouseGeos_[mi].Get(), idleGradBrush_.Get());
        } else {
          brush->SetColor(ToD2D(idleBg, glassAlpha * ev.elemOp));
          ctx.d2d->FillGeometry(mouseGeos_[mi].Get(), brush);
        }
        if (ev.flash > 0.01f) {
          if (pressGradBrush_) {
            pressGradBrush_->SetStartPoint(D2D1::Point2F(0.0f, mBtnYRange[mi][0]));
            pressGradBrush_->SetEndPoint(D2D1::Point2F(0.0f, mBtnYRange[mi][1]));
            pressGradBrush_->SetOpacity(ev.flash * ev.elemOp);
            ctx.d2d->FillGeometry(mouseGeos_[mi].Get(), pressGradBrush_.Get());
          } else {
            brush->SetColor(ToD2D(pressBg, ev.flash * ev.elemOp));
            ctx.d2d->FillGeometry(mouseGeos_[mi].Get(), brush);
          }
        }
        brush->SetColor(D2D1::ColorF(3.0f / 255.0f, 6.0f / 255.0f, 14.0f / 255.0f, 0.78f * ev.elemOp));
        ctx.d2d->DrawGeometry(mouseGeos_[mi].Get(), brush, cfg.borderWidth + 0.9f, strokeStyle);

        Rgba strokeCol = MixColor(idleStroke, activeMouseRim, ev.flash);
        brush->SetColor(ToD2D(strokeCol, ev.elemOp));
        ctx.d2d->DrawGeometry(mouseGeos_[mi].Get(), brush, cfg.borderWidth, strokeStyle);
      }

      if (bodyEval.visible && mouseGeos_[4]) {
        ctx.d2d->SetTransform(mouseMat);
        if (idleGradBrush_) {
          idleGradBrush_->SetStartPoint(D2D1::Point2F(0.0f, 62.5f));
          idleGradBrush_->SetEndPoint(D2D1::Point2F(0.0f, 152.5f));
          idleGradBrush_->SetOpacity(glassAlpha * bodyEval.elemOp);
          ctx.d2d->FillGeometry(mouseGeos_[4].Get(), idleGradBrush_.Get());
        } else {
          brush->SetColor(ToD2D(idleBg, glassAlpha * bodyEval.elemOp));
          ctx.d2d->FillGeometry(mouseGeos_[4].Get(), brush);
        }
        brush->SetColor(D2D1::ColorF(3.0f / 255.0f, 6.0f / 255.0f, 14.0f / 255.0f, 0.70f * bodyEval.elemOp));
        ctx.d2d->DrawGeometry(mouseGeos_[4].Get(), brush, cfg.borderWidth + 0.8f, strokeStyle);
        brush->SetColor(ToD2D(idleStroke, 0.72f * bodyEval.elemOp));
        ctx.d2d->DrawGeometry(mouseGeos_[4].Get(), brush, cfg.borderWidth * 0.9f, strokeStyle);
        if (mouseSpineGeo_) {
          brush->SetColor(ToD2D(MixColor(idleStroke, accent, 0.35f), 0.58f * bodyEval.elemOp));
          ctx.d2d->DrawGeometry(mouseSpineGeo_.Get(), brush, 1.1f, strokeStyle);
        }
        if (!cfg.showMove && mouseEmblemGeo_) {
          brush->SetColor(ToD2D(accent, 0.65f * bodyEval.elemOp));
          ctx.d2d->FillGeometry(mouseEmblemGeo_.Get(), brush);
        }
      }

      // Recessed scroll wheel well + knurled MOUSE3 capsule
      if (mEval[4].visible) {
        const auto& wEv = mEval[4];
        ctx.d2d->SetTransform(mouseMat);
        brush->SetColor(D2D1::ColorF(3.0f / 255.0f, 6.0f / 255.0f, 14.0f / 255.0f, 0.85f * wEv.elemOp));
        ctx.d2d->FillRoundedRectangle(wheelWellRr, brush);

        ctx.d2d->SetTransform(wEv.itemMat);
        if (idleGradBrush_) {
          idleGradBrush_->SetStartPoint(D2D1::Point2F(0.0f, 20.0f));
          idleGradBrush_->SetEndPoint(D2D1::Point2F(0.0f, 48.0f));
          idleGradBrush_->SetOpacity(0.85f * wEv.elemOp);
          ctx.d2d->FillRoundedRectangle(wheelRr, idleGradBrush_.Get());
        } else {
          brush->SetColor(ToD2D(idleBg, 0.85f * wEv.elemOp));
          ctx.d2d->FillRoundedRectangle(wheelRr, brush);
        }
        if (wEv.flash > 0.01f && pressGradBrush_) {
          pressGradBrush_->SetStartPoint(D2D1::Point2F(0.0f, 20.0f));
          pressGradBrush_->SetEndPoint(D2D1::Point2F(0.0f, 48.0f));
          pressGradBrush_->SetOpacity(wEv.flash * wEv.elemOp);
          ctx.d2d->FillRoundedRectangle(wheelRr, pressGradBrush_.Get());
        }
        Rgba wStroke = MixColor(idleStroke, activeMouseRim, wEv.flash);
        brush->SetColor(ToD2D(wStroke, wEv.elemOp));
        ctx.d2d->DrawRoundedRectangle(wheelRr, brush, cfg.borderWidth);
        brush->SetColor(ToD2D(MixColor(wStroke, Rgba{1.0f, 1.0f, 1.0f, 1.0f}, 0.35f), 0.72f * wEv.elemOp));
        const float knurlY[3] = {27.5f, 34.0f, 40.5f};
        for (float ky : knurlY) {
          ctx.d2d->DrawLine(D2D1::Point2F(53.6f, ky), D2D1::Point2F(58.4f, ky), brush, 1.0f, strokeStyle);
        }
      }

      ctx.d2d->SetTransform(mouseMat);
      if (model_.IsWheelUpActive(ctx.nowSec) && wheelUpGeo_) {
        brush->SetColor(ToD2D(accent, 0.96f));
        ctx.d2d->FillGeometry(wheelUpGeo_.Get(), brush);
      }
      if (model_.IsWheelDownActive(ctx.nowSec) && wheelDownGeo_) {
        brush->SetColor(ToD2D(accent, 0.96f));
        ctx.d2d->FillGeometry(wheelDownGeo_.Get(), brush);
      }

      if (cfg.showMove) {
        brush->SetColor(ToD2D(accent, 0.42f));
        ctx.d2d->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(56.0f, 114.0f), 14.0f, 14.0f), brush, 1.2f);
        brush->SetColor(ToD2D(accent, 0.22f));
        ctx.d2d->DrawLine(D2D1::Point2F(44.0f, 114.0f), D2D1::Point2F(68.0f, 114.0f), brush, 0.9f);
        brush->SetColor(ToD2D(accent, 0.22f));
        ctx.d2d->DrawLine(D2D1::Point2F(56.0f, 102.0f), D2D1::Point2F(56.0f, 126.0f), brush, 0.9f);
      }
    }

    // Pass 3 (ADD): Crisp glass top-edge specular catch-lights, mouse shoulder glints, radar comet & burst sparks
    bool anyAddPass3 = anyVisibleKeys || anyLitMouse || (g.showMouse && cfg.showMove) || (glowStrength > 0.0f && anySparks);
    if (anyAddPass3) {
      ctx.d2d->SetPrimitiveBlend(D2D1_PRIMITIVE_BLEND_ADD);
      if (g.showKeyboard && anyVisibleKeys) {
        for (size_t ki = 0; ki < cachedKeys_.size(); ++ki) {
          const auto& ev = evalKeys_[ki];
          if (!ev.visible) continue;
          const auto& k = cachedKeys_[ki];
          ctx.d2d->SetTransform(ev.itemMat);
          float specAlpha = (0.22f + 0.68f * ev.flash) * ev.elemOp;
          brush->SetColor(D2D1::ColorF(1.0f, 1.0f, 1.0f, specAlpha));
          ctx.d2d->DrawLine(
              D2D1::Point2F(k.x + g.halfSkew + 5.0f, k.y + 1.2f),
              D2D1::Point2F(k.x + k.w + g.halfSkew - 5.0f, k.y + 1.2f),
              brush, 1.1f, strokeStyle);
        }
      }
      if (g.showMouse && anyLitMouse) {
        if (mEval[2].visible && mEval[2].flash > 0.08f) {
          ctx.d2d->SetTransform(mEval[2].itemMat);
          brush->SetColor(D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.72f * mEval[2].flash * mEval[2].elemOp));
          ctx.d2d->DrawLine(D2D1::Point2F(26.0f, 16.0f), D2D1::Point2F(46.0f, 11.0f), brush, 1.15f, strokeStyle);
        }
        if (mEval[3].visible && mEval[3].flash > 0.08f) {
          ctx.d2d->SetTransform(mEval[3].itemMat);
          brush->SetColor(D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.72f * mEval[3].flash * mEval[3].elemOp));
          ctx.d2d->DrawLine(D2D1::Point2F(66.0f, 11.0f), D2D1::Point2F(86.0f, 16.0f), brush, 1.15f, strokeStyle);
        }
      }
      if (g.showMouse && cfg.showMove) {
        ctx.d2d->SetTransform(mouseMat);
        size_t trailCnt = model_.MoveTrailCount();
        for (size_t ti = 0; ti < trailCnt; ++ti) {
          float frac = static_cast<float>(ti + 1) / static_cast<float>(trailCnt + 1);
          float tx = 56.0f + model_.MoveTrailX(ti);
          float ty = 114.0f + model_.MoveTrailY(ti);
          if (ti > 0) {
            float px = 56.0f + model_.MoveTrailX(ti - 1);
            float py = 114.0f + model_.MoveTrailY(ti - 1);
            brush->SetColor(ToD2D(accent, 0.45f * frac));
            ctx.d2d->DrawLine(D2D1::Point2F(px, py), D2D1::Point2F(tx, ty), brush, 1.2f + 1.6f * frac);
          }
          brush->SetColor(ToD2D(accent, 0.18f + 0.48f * frac));
          ctx.d2d->FillEllipse(D2D1::Ellipse(D2D1::Point2F(tx, ty), 1.4f + 1.6f * frac, 1.4f + 1.6f * frac), brush);
        }
        float mx = 56.0f + model_.MoveDotX();
        float my = 114.0f + model_.MoveDotY();
        brush->SetColor(ToD2D(accent, 0.52f));
        ctx.d2d->FillEllipse(D2D1::Ellipse(D2D1::Point2F(mx, my), 6.5f, 6.5f), brush);
      }
      if (glowStrength > 0.0f && anySparks) {
        ctx.d2d->SetTransform(savedXform);
        float masterOp = static_cast<float>(cfg.overallOpacity) / 100.0f;
        for (const auto& sp : sparks_) {
          if (!sp.active) continue;
          float t = std::clamp(sp.age / std::max(0.05f, sp.life), 0.0f, 1.0f);
          float a = (1.0f - t) * (1.0f - t) * masterOp;
          float tx = sp.x - sp.vx * 0.032f;
          float ty = sp.y - sp.vy * 0.032f;
          brush->SetColor(ToD2D(MixColor(accent, Rgba{1.0f, 1.0f, 1.0f, 1.0f}, 0.55f * (1.0f - t)), 0.88f * a));
          ctx.d2d->DrawLine(D2D1::Point2F(tx, ty), D2D1::Point2F(sp.x, sp.y), brush, 2.2f * (1.0f - 0.5f * t));
          brush->SetColor(D2D1::ColorF(1, 1, 1, 0.95f * a));
          ctx.d2d->FillEllipse(D2D1::Ellipse(D2D1::Point2F(sp.x, sp.y), 1.6f * (1.0f - 0.4f * t), 1.6f * (1.0f - 0.4f * t)), brush);
        }
      }
      ctx.d2d->SetPrimitiveBlend(D2D1_PRIMITIVE_BLEND_SOURCE_OVER);
    }

    if (g.showMouse && cfg.showMove) {
      ctx.d2d->SetTransform(mouseMat);
      float mx = 56.0f + model_.MoveDotX();
      float my = 114.0f + model_.MoveDotY();
      brush->SetColor(D2D1::ColorF(1, 1, 1, 0.96f));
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
    idleGradBrush_.Reset();
    pressGradBrush_.Reset();
    crispStroke_.Reset();
    cachedKeys_.clear();
    evalKeys_.clear();
    cachedKbdKey_.clear();
    mouseShellGeo_.Reset();
    mouseSpineGeo_.Reset();
    mouseEmblemGeo_.Reset();
    for (auto& g : mouseGeos_) g.Reset();
    wheelUpGeo_.Reset();
    wheelDownGeo_.Reset();
    apmLayout_.Reset();
    cachedApmKps_ = -1;
    cachedApmApm_ = -1;
    mouseCached_ = false;
    cachedBloomRgb_ = 0;
    cachedIdleGradKey_ = 0;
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
    float life = 0.25f;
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
    Microsoft::WRL::ComPtr<ID2D1PathGeometry> innerGeo;
    Microsoft::WRL::ComPtr<ID2D1PathGeometry> skirtGeo;
    Microsoft::WRL::ComPtr<ID2D1PathGeometry> labelGeo;
    Microsoft::WRL::ComPtr<IDWriteTextLayout> layout;
  };

  void EmitSparks(float cx, float cy, float halfW, float halfH, int count, uint32_t seed) {
    uint32_t h = seed ^ (seed >> 16);
    for (int i = 0; i < count; ++i) {
      h = h * 1664525u + 1013904223u;
      float baseAng = (static_cast<float>(i) / static_cast<float>(count)) * 6.2831853f;
      float jitter = (static_cast<float>(h & 0xFFu) / 255.0f - 0.5f) * 0.72f;
      float ang = baseAng + jitter;
      h = h * 1664525u + 1013904223u;
      float spd = 85.0f + (static_cast<float>(h & 0xFFu) / 255.0f) * 115.0f;
      Spark& sp = sparks_[sparkCursor_];
      sparkCursor_ = (sparkCursor_ + 1) % sparks_.size();
      float cs = std::cos(ang);
      float sn = std::sin(ang);
      sp.x = cx + cs * halfW * 0.85f;
      sp.y = cy + sn * halfH * 0.85f;
      sp.vx = cs * spd;
      sp.vy = sn * spd;
      sp.age = 0.0f;
      sp.life = 0.24f;
      sp.active = true;
    }
  }

  static uint32_t PackRgb(const Rgba& c) {
    auto b = [](float v) -> uint32_t { return static_cast<uint32_t>(std::clamp(static_cast<int>(std::round(v * 255.0f)), 0, 255)); };
    return (b(c.r) << 16) | (b(c.g) << 8) | b(c.b);
  }

  void EnsureBloomBrush(ID2D1DeviceContext* d2d, const Rgba& accent) {
    uint32_t key = PackRgb(accent) | 0xFF000000u;
    if (bloomBrush_ && key == cachedBloomRgb_) return;
    cachedBloomRgb_ = key;
    bloomBrush_.Reset();
    Rgba hotCore = MixColor(accent, Rgba{1.0f, 1.0f, 1.0f, 1.0f}, 0.42f);
    D2D1_GRADIENT_STOP stops[4] = {
        {0.00f, ToD2D(hotCore, 0.62f)},
        {0.30f, ToD2D(accent, 0.36f)},
        {0.62f, ToD2D(accent, 0.12f)},
        {1.00f, ToD2D(accent, 0.00f)},
    };
    Microsoft::WRL::ComPtr<ID2D1GradientStopCollection> stopCol;
    if (SUCCEEDED(d2d->CreateGradientStopCollection(stops, 4, &stopCol))) {
      d2d->CreateRadialGradientBrush(
          D2D1::RadialGradientBrushProperties(D2D1::Point2F(0, 0), D2D1::Point2F(0, 0), 32.0f, 32.0f),
          stopCol.Get(), &bloomBrush_);
    }
  }

  void EnsureSurfaceBrushes(ID2D1DeviceContext* d2d, const Rgba& idleBg, const Rgba& pressBg, bool hrActive) {
    if (!d2d) return;
    uint32_t idleKey = PackRgb(idleBg) | 0xFF000000u;
    if (!idleGradBrush_ || idleKey != cachedIdleGradKey_) {
      cachedIdleGradKey_ = idleKey;
      idleGradBrush_.Reset();
      Rgba topCol = MixColor(idleBg, ParseHexColor("#1e293b"), 0.35f);
      Rgba botCol = ParseHexColor("#04070f");
      D2D1_GRADIENT_STOP stops[3] = {
          {0.00f, ToD2D(topCol, 1.0f)},
          {0.50f, ToD2D(idleBg, 1.0f)},
          {1.00f, ToD2D(botCol, 1.0f)},
      };
      Microsoft::WRL::ComPtr<ID2D1GradientStopCollection> sc;
      if (SUCCEEDED(d2d->CreateGradientStopCollection(stops, 3, &sc))) {
        d2d->CreateLinearGradientBrush(
            D2D1::LinearGradientBrushProperties(D2D1::Point2F(0, 0), D2D1::Point2F(0, 40)),
            sc.Get(), &idleGradBrush_);
      }
    }

    uint32_t pressKey = PackRgb(pressBg) | (hrActive ? 0xFE000000u : 0xFF000000u);
    if (!pressGradBrush_ || pressKey != cachedPressGradKey_) {
      cachedPressGradKey_ = pressKey;
      pressGradBrush_.Reset();
      bool nearWhite = (!hrActive && pressBg.r > 0.92f && pressBg.g > 0.92f && pressBg.b > 0.92f);
      D2D1_GRADIENT_STOP pStops[4]{};
      if (nearWhite) {
        pStops[0] = {0.00f, ToD2D(ParseHexColor("#ffffff"), 1.0f)};
        pStops[1] = {0.22f, ToD2D(ParseHexColor("#f1f5f9"), 1.0f)};
        pStops[2] = {0.78f, ToD2D(ParseHexColor("#cbd5e1"), 1.0f)};
        pStops[3] = {1.00f, ToD2D(ParseHexColor("#94a3b8"), 1.0f)};
      } else {
        Rgba darkEdge = ParseHexColor("#070b18");
        pStops[0] = {0.00f, ToD2D(MixColor(pressBg, Rgba{1.0f, 1.0f, 1.0f, 1.0f}, 0.46f), 1.0f)};
        pStops[1] = {0.22f, ToD2D(MixColor(pressBg, Rgba{1.0f, 1.0f, 1.0f, 1.0f}, 0.14f), 1.0f)};
        pStops[2] = {0.78f, ToD2D(pressBg, 1.0f)};
        pStops[3] = {1.00f, ToD2D(MixColor(pressBg, darkEdge, 0.36f), 1.0f)};
      }
      Microsoft::WRL::ComPtr<ID2D1GradientStopCollection> psc;
      if (SUCCEEDED(d2d->CreateGradientStopCollection(pStops, 4, &psc))) {
        d2d->CreateLinearGradientBrush(
            D2D1::LinearGradientBrushProperties(D2D1::Point2F(0, 0), D2D1::Point2F(0, 40)),
            psc.Get(), &pressGradBrush_);
      }
    }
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
            ck.bloomRx = cell.w * 0.72f + 16.0f;
            ck.bloomRy = InputHudModel::kKeyH * 0.85f + 16.0f;
            ck.isSpace = cell.isSpace;
            ck.isSmall = (cell.fontSize < 12.5f);
            BuildChamferedSkewKey(factory, x, y, cell.w, InputHudModel::kKeyH, g.halfSkew, 3.8f, ck.geo);
            BuildChamferedSkewKey(factory, x + 2.2f, y + 2.2f, cell.w - 4.4f, InputHudModel::kKeyH - 4.4f,
                                  g.halfSkew * ((InputHudModel::kKeyH - 4.4f) / InputHudModel::kKeyH), 2.6f, ck.innerGeo);
            BuildChamferedSkewKey(factory, x, y + 3.2f, cell.w, InputHudModel::kKeyH, g.halfSkew, 3.8f, ck.skirtGeo);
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

      // Full Pro Superlight silhouette shell (symmetric around x=56)
      openClosed(mouseShellGeo_, [](ID2D1GeometrySink* s) {
        s->BeginFigure(D2D1::Point2F(56.0f, 6.0f), D2D1_FIGURE_BEGIN_FILLED);
        s->AddBezier(D2D1::BezierSegment(D2D1::Point2F(78.0f, 6.0f), D2D1::Point2F(94.0f, 16.0f), D2D1::Point2F(95.0f, 48.0f)));
        s->AddBezier(D2D1::BezierSegment(D2D1::Point2F(96.0f, 82.0f), D2D1::Point2F(96.0f, 114.0f), D2D1::Point2F(89.0f, 138.0f)));
        s->AddBezier(D2D1::BezierSegment(D2D1::Point2F(83.0f, 151.0f), D2D1::Point2F(71.0f, 155.0f), D2D1::Point2F(56.0f, 155.0f)));
        s->AddBezier(D2D1::BezierSegment(D2D1::Point2F(41.0f, 155.0f), D2D1::Point2F(29.0f, 151.0f), D2D1::Point2F(23.0f, 138.0f)));
        s->AddBezier(D2D1::BezierSegment(D2D1::Point2F(16.0f, 114.0f), D2D1::Point2F(16.0f, 82.0f), D2D1::Point2F(17.0f, 48.0f)));
        s->AddBezier(D2D1::BezierSegment(D2D1::Point2F(18.0f, 16.0f), D2D1::Point2F(34.0f, 6.0f), D2D1::Point2F(56.0f, 6.0f)));
        s->EndFigure(D2D1_FIGURE_END_CLOSED);
      });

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

      CreatePolygonGeometry(factory, {{56.0f, 109.5f}, {60.2f, 114.0f}, {56.0f, 118.5f}, {51.8f, 114.0f}}, true, mouseEmblemGeo_);
      CreatePolygonGeometry(factory, {{56.0f, 10.5f}, {52.8f, 15.2f}, {59.2f, 15.2f}}, true, wheelUpGeo_);
      CreatePolygonGeometry(factory, {{56.0f, 57.5f}, {52.8f, 52.8f}, {59.2f, 52.8f}}, true, wheelDownGeo_);
    }
  }

  void EnsureResources(ID2D1DeviceContext* d2d, IDWriteFactory* dw) {
    if (d2d && !solidBrush_) {
      d2d->CreateSolidColorBrush(D2D1::ColorF(1, 1, 1, 1), &solidBrush_);
    }
    if (d2d && !crispStroke_) {
      Microsoft::WRL::ComPtr<ID2D1Factory> factory;
      d2d->GetFactory(&factory);
      if (factory) {
        D2D1_STROKE_STYLE_PROPERTIES props = D2D1::StrokeStyleProperties(
            D2D1_CAP_STYLE_FLAT, D2D1_CAP_STYLE_FLAT, D2D1_CAP_STYLE_FLAT, D2D1_LINE_JOIN_BEVEL);
        factory->CreateStrokeStyle(props, nullptr, 0, &crispStroke_);
      }
    }
    if (!dw) return;
    if (!keyFmt_) {
      dw->CreateTextFormat(L"Bahnschrift", nullptr, DWRITE_FONT_WEIGHT_BOLD, DWRITE_FONT_STYLE_NORMAL,
                           DWRITE_FONT_STRETCH_NORMAL, 15.0f, L"zh-CN", &keyFmt_);
      if (keyFmt_) {
        keyFmt_->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
        keyFmt_->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
      }
    }
    if (!keySmallFmt_) {
      dw->CreateTextFormat(L"Bahnschrift", nullptr, DWRITE_FONT_WEIGHT_BOLD, DWRITE_FONT_STYLE_NORMAL,
                           DWRITE_FONT_STRETCH_NORMAL, 11.0f, L"zh-CN", &keySmallFmt_);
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
    D2D1_MATRIX_3X2_F skirtMat{};
    float elemOp = 0.0f;
    float flash = 0.0f;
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
  uint32_t cachedIdleGradKey_ = 0;
  uint32_t cachedPressGradKey_ = 0;
  int cachedApmKps_ = -1;
  int cachedApmApm_ = -1;
  std::array<Spark, 40> sparks_{};
  size_t sparkCursor_ = 0;
  double lastSparkTickSec_ = -1.0;
  double mouseSparkPressSec_[5] = {-1.0, -1.0, -1.0, -1.0, -1.0};
  Microsoft::WRL::ComPtr<ID2D1SolidColorBrush> solidBrush_;
  Microsoft::WRL::ComPtr<ID2D1RadialGradientBrush> bloomBrush_;
  Microsoft::WRL::ComPtr<ID2D1LinearGradientBrush> idleGradBrush_;
  Microsoft::WRL::ComPtr<ID2D1LinearGradientBrush> pressGradBrush_;
  Microsoft::WRL::ComPtr<ID2D1StrokeStyle> crispStroke_;
  Microsoft::WRL::ComPtr<ID2D1PathGeometry> mouseShellGeo_;
  Microsoft::WRL::ComPtr<ID2D1PathGeometry> mouseSpineGeo_;
  Microsoft::WRL::ComPtr<ID2D1PathGeometry> mouseEmblemGeo_;
  Microsoft::WRL::ComPtr<ID2D1PathGeometry> mouseGeos_[5];
  Microsoft::WRL::ComPtr<ID2D1PathGeometry> wheelUpGeo_;
  Microsoft::WRL::ComPtr<ID2D1PathGeometry> wheelDownGeo_;
  Microsoft::WRL::ComPtr<IDWriteTextLayout> apmLayout_;
  Microsoft::WRL::ComPtr<IDWriteTextFormat> keyFmt_;
  Microsoft::WRL::ComPtr<IDWriteTextFormat> keySmallFmt_;
  Microsoft::WRL::ComPtr<IDWriteTextFormat> apmFmt_;
};

}  // namespace suite::native
