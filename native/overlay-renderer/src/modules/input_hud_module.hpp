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
    float glowWidth = gf > 0.0f ? (3.0f + gf * 7.8f) : 0.0f;
    float glowOp = gf > 0.0f ? (0.46f + gf * 0.49f) : 0.0f;
    float glowFarOp = gf > 0.0f ? (0.14f + gf * 0.24f) : 0.0f;
    float bloomOp = gf > 0.0f ? (0.38f + gf * 0.54f) : 0.0f;
    float idleFillAlpha = static_cast<float>(cfg.idleFill) / 100.0f;

    float beatMult = 1.0f;
    if (hrActive && gf > 0.0f && hr.beatSec > 0.05f) {
      float pulse = ComputeBeatPulse(ctx.nowSec, hr.beatSec);
      beatMult = 0.72f + 0.34f * std::min(1.0f, pulse);
    }

    EnsureResources(ctx.d2d, ctx.dwrite);
    EnsureGeometryCache(ctx.d2dFactory, g, cfg);
    EnsureBloomBrush(ctx.d2d, accent);
    ID2D1SolidColorBrush* brush = solidBrush_.Get();
    if (!brush) return;

    D2D1_MATRIX_3X2_F savedXform{};
    ctx.d2d->GetTransform(&savedXform);

    // Master vector scale
    D2D1_MATRIX_3X2_F totalMat = D2D1::Matrix3x2F::Scale(g.totalScale, g.totalScale) * savedXform;

    auto drawBloom = [&](float cx, float cy, float rx, float ry, float op) {
      if (op <= 0.005f || glowStrength <= 0.0f || !bloomBrush_) return;
      bloomBrush_->SetCenter(D2D1::Point2F(cx, cy));
      bloomBrush_->SetRadiusX(rx);
      bloomBrush_->SetRadiusY(ry);
      bloomBrush_->SetOpacity(op);
      ctx.d2d->FillEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), rx, ry), bloomBrush_.Get());
    };

    auto effectiveElementOpacity = [&](std::string_view code) -> float {
      float elemOp = model_.ComputeElementOpacity(code, ctx.nowSec);
      if (ctx.editMode && cfg.idleOpacity == 0) {
        float floor = (code == "MOUSE_BODY")
                          ? std::min(0.28f, static_cast<float>(cfg.mouseBodyOpacity) / 100.0f)
                          : 0.42f;
        elemOp = std::max(elemOp, floor * (static_cast<float>(cfg.overallOpacity) / 100.0f));
      }
      return elemOp;
    };

    auto drawCachedPolygon = [&](ID2D1PathGeometry* geo,
                                 const std::string& code,
                                 float bloomCx,
                                 float bloomCy,
                                 float bloomRx,
                                 float bloomRy) {
      if (!geo) return;
      float elemOp = effectiveElementOpacity(code);
      if (elemOp <= 0.005f) return;
      float flash = (code == "MOUSE_BODY") ? 0.0f : model_.PressFlash(code, ctx.nowSec);
      float localBloom = elemOp * ((flash > 0.05f ? bloomOp : bloomOp * 0.22f) * beatMult);
      drawBloom(bloomCx, bloomCy, bloomRx, bloomRy, localBloom);

      if (glowStrength > 0.0f) {
        float haloFactor = flash > 0.05f ? (0.4f + 0.6f * flash) : 0.28f;
        brush->SetColor(ToD2D(accent, glowFarOp * elemOp * haloFactor * beatMult));
        ctx.d2d->DrawGeometry(geo, brush, glowWidth * 2.2f);
        brush->SetColor(ToD2D(accent, glowOp * elemOp * haloFactor * beatMult));
        ctx.d2d->DrawGeometry(geo, brush, glowWidth);
      }

      // Dark backing casing
      brush->SetColor(D2D1::ColorF(4.0f / 255.0f, 8.0f / 255.0f, 16.0f / 255.0f, 0.85f * elemOp));
      ctx.d2d->DrawGeometry(geo, brush, cfg.borderWidth + 2.4f);

      Rgba fillCol = MixColor(idleBg.WithAlpha(idleFillAlpha), pressBg.WithAlpha(1.0f), flash);
      brush->SetColor(ToD2D(fillCol, elemOp));
      ctx.d2d->FillGeometry(geo, brush);

      Rgba strokeCol = MixColor(idleStroke, pressStroke, flash);
      brush->SetColor(ToD2D(strokeCol, elemOp));
      ctx.d2d->DrawGeometry(geo, brush, cfg.borderWidth);
    };

    // 1. Keyboard group (center-anchored scaling + zero-allocation cached key geometries)
    if (g.showKeyboard) {
      D2D1_MATRIX_3X2_F kbdMat =
          D2D1::Matrix3x2F::Translation(-g.kbdW * 0.5f, -g.kbdH * 0.5f) *
          D2D1::Matrix3x2F::Scale(g.ks, g.ks) *
          D2D1::Matrix3x2F::Translation(g.kbdCx, g.midY) *
          totalMat;
      ctx.d2d->SetTransform(kbdMat);

      float slantDeg = -static_cast<float>(cfg.slant);
      for (const auto& k : cachedKeys_) {
        drawCachedPolygon(k.geo.Get(), k.code, k.cx, k.cy, k.bloomRx, k.bloomRy);
        float elemOp = effectiveElementOpacity(k.code);
        if (elemOp > 0.005f) {
          float flash = model_.PressFlash(k.code, ctx.nowSec);
          Rgba fgCol = MixColor(idleFg, pressFg, flash);
          brush->SetColor(ToD2D(fgCol, elemOp));
          if (k.isSpace) {
            D2D1_MATRIX_3X2_F skewText = D2D1::Matrix3x2F::Skew(slantDeg, 0.0f, D2D1::Point2F(k.cx, k.cy)) * kbdMat;
            ctx.d2d->SetTransform(skewText);
            ctx.d2d->FillRoundedRectangle(
                D2D1::RoundedRect(D2D1::RectF(k.cx - 20.0f, k.cy - 1.1f, k.cx + 20.0f, k.cy + 1.1f), 1.1f, 1.1f),
                brush);
            ctx.d2d->SetTransform(kbdMat);
          } else {
            D2D1_MATRIX_3X2_F skewText = D2D1::Matrix3x2F::Skew(slantDeg, 0.0f, D2D1::Point2F(k.cx, k.cy)) * kbdMat;
            ctx.d2d->SetTransform(skewText);
            IDWriteTextFormat* fmt = k.isSmall ? keySmallFmt_.Get() : keyFmt_.Get();
            if (fmt) {
              ctx.d2d->DrawText(
                  k.wlabel.c_str(), static_cast<UINT32>(k.wlabel.size()), fmt,
                  D2D1::RectF(k.cx - k.w * 0.48f, k.cy - 12.0f, k.cx + k.w * 0.48f, k.cy + 12.0f),
                  brush);
            }
            ctx.d2d->SetTransform(kbdMat);
          }
        }
      }
    }

    // 2. Mouse group (center-anchored scaling + zero-allocation cached mouse geometries)
    if (g.showMouse) {
      D2D1_MATRIX_3X2_F mouseMat =
          D2D1::Matrix3x2F::Translation(-56.0f, -80.0f) *
          D2D1::Matrix3x2F::Scale(g.mouseScale, g.mouseScale) *
          D2D1::Matrix3x2F::Translation(g.mouseCx, g.midY) *
          totalMat;
      ctx.d2d->SetTransform(mouseMat);

      drawCachedPolygon(mouseGeos_[0].Get(), "MOUSE5", 12.5f, 69.0f, 18.0f, 22.0f);
      drawCachedPolygon(mouseGeos_[1].Get(), "MOUSE4", 12.5f, 94.5f, 18.0f, 22.0f);
      drawCachedPolygon(mouseGeos_[2].Get(), "MOUSE1", 35.5f, 32.0f, 30.0f, 38.0f);
      drawCachedPolygon(mouseGeos_[3].Get(), "MOUSE2", 78.5f, 32.0f, 30.0f, 38.0f);

      // Middle click wheel capsule (MOUSE3)
      {
        float m3Op = effectiveElementOpacity("MOUSE3");
        if (m3Op > 0.005f) {
          float flash = model_.PressFlash("MOUSE3", ctx.nowSec);
          drawBloom(57.0f, 33.5f, 17.0f, 27.0f, m3Op * (flash > 0.05f ? bloomOp : bloomOp * 0.22f) * beatMult);
          D2D1_ROUNDED_RECT rr = D2D1::RoundedRect(D2D1::RectF(52.5f, 19.0f, 61.5f, 48.0f), 4.5f, 4.5f);
          if (glowStrength > 0.0f) {
            float hf = flash > 0.05f ? 0.9f : 0.25f;
            brush->SetColor(ToD2D(accent, glowOp * m3Op * hf));
            ctx.d2d->DrawRoundedRectangle(rr, brush, glowWidth);
          }
          brush->SetColor(ToD2D(MixColor(idleBg.WithAlpha(idleFillAlpha), pressBg, flash), m3Op));
          ctx.d2d->FillRoundedRectangle(rr, brush);
          brush->SetColor(ToD2D(MixColor(idleStroke, pressStroke, flash), m3Op));
          ctx.d2d->DrawRoundedRectangle(rr, brush, cfg.borderWidth);
          ctx.d2d->DrawLine(D2D1::Point2F(57.0f, 25.0f), D2D1::Point2F(57.0f, 42.0f), brush, 1.2f);
        }
      }

      if (model_.IsWheelUpActive(ctx.nowSec) && wheelUpGeo_) {
        brush->SetColor(ToD2D(accent, 0.96f));
        ctx.d2d->FillGeometry(wheelUpGeo_.Get(), brush);
      }
      if (model_.IsWheelDownActive(ctx.nowSec) && wheelDownGeo_) {
        brush->SetColor(ToD2D(accent, 0.96f));
        ctx.d2d->FillGeometry(wheelDownGeo_.Get(), brush);
      }

      // Mouse body (hard capped at mouseBodyOpacity <= 50%)
      drawCachedPolygon(mouseGeos_[4].Get(), "MOUSE_BODY", 57.0f, 108.0f, 58.0f, 66.0f);
      float bodyOp = effectiveElementOpacity("MOUSE_BODY");
      if (bodyOp > 0.005f) {
        brush->SetColor(ToD2D(idleStroke, 0.45f * bodyOp));
        ctx.d2d->DrawLine(D2D1::Point2F(27, 78), D2D1::Point2F(57, 96), brush, 1.2f);
        ctx.d2d->DrawLine(D2D1::Point2F(57, 96), D2D1::Point2F(87, 78), brush, 1.2f);
      }

      if (cfg.showMove) {
        brush->SetColor(ToD2D(accent, 0.48f));
        ctx.d2d->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(57.0f, 116.0f), 14.0f, 14.0f), brush, 1.2f);
        brush->SetColor(D2D1::ColorF(1, 1, 1, 0.95f));
        ctx.d2d->FillEllipse(
            D2D1::Ellipse(D2D1::Point2F(57.0f + model_.MoveDotX(), 116.0f + model_.MoveDotY()), 4.0f, 4.0f),
            brush);
      }
    }

    // 3. Optional KPS / APM pill
    if (cfg.showApm && part_ != InputHudPart::MouseOnly) {
      ctx.d2d->SetTransform(savedXform);
      float py = g.vh * g.totalScale + 4.0f;
      D2D1_ROUNDED_RECT pill = D2D1::RoundedRect(D2D1::RectF(12.0f, py, 168.0f, py + 24.0f), 12.0f, 12.0f);
      brush->SetColor(D2D1::ColorF(8.0f / 255.0f, 13.0f / 255.0f, 24.0f / 255.0f, 0.86f));
      ctx.d2d->FillRoundedRectangle(pill, brush);
      brush->SetColor(ToD2D(accent, 0.55f));
      ctx.d2d->DrawRoundedRectangle(pill, brush, 1.2f);
      char txt[64];
      std::snprintf(txt, sizeof(txt), "KPS %d · APM %d", model_.Kps(), model_.Apm());
      std::wstring wtxt = Utf8ToWide(txt);
      brush->SetColor(D2D1::ColorF(0.95f, 0.97f, 1.0f, 1.0f));
      if (apmFmt_) {
        ctx.d2d->DrawText(wtxt.c_str(), static_cast<UINT32>(wtxt.size()), apmFmt_.Get(),
                          D2D1::RectF(18.0f, py + 2.0f, 162.0f, py + 22.0f), brush);
      }
    }

    ctx.d2d->SetTransform(savedXform);
  }

  const InputHudModel& Model() const { return model_; }

  void ReleaseGpuResources() override {
    solidBrush_.Reset();
    bloomBrush_.Reset();
    cachedKeys_.clear();
    cachedKbdKey_.clear();
    for (auto& g : mouseGeos_) g.Reset();
    wheelUpGeo_.Reset();
    wheelDownGeo_.Reset();
    mouseCached_ = false;
    cachedBloomRgb_ = 0;
    keyFmt_.Reset();
    keySmallFmt_.Reset();
    apmFmt_.Reset();
  }

 private:
  struct CachedKeyGeo {
    std::string code;
    std::wstring wlabel;
    float w = 42.0f;
    float cx = 0.0f;
    float cy = 0.0f;
    float bloomRx = 40.0f;
    float bloomRy = 40.0f;
    bool isSpace = false;
    bool isSmall = false;
    Microsoft::WRL::ComPtr<ID2D1PathGeometry> geo;
  };

  static uint32_t PackRgb(const Rgba& c) {
    auto b = [](float v) -> uint32_t { return static_cast<uint32_t>(std::clamp(static_cast<int>(std::round(v * 255.0f)), 0, 255)); };
    return (b(c.r) << 16) | (b(c.g) << 8) | b(c.b);
  }

  void EnsureBloomBrush(ID2D1DeviceContext* d2d, const Rgba& accent) {
    uint32_t key = PackRgb(accent) | 0xFF000000u;
    if (bloomBrush_ && key == cachedBloomRgb_) return;
    cachedBloomRgb_ = key;
    bloomBrush_.Reset();
    D2D1_GRADIENT_STOP stops[4] = {
        {0.00f, ToD2D(accent, 0.95f)},
        {0.38f, ToD2D(accent, 0.52f)},
        {0.72f, ToD2D(accent, 0.18f)},
        {1.00f, ToD2D(accent, 0.00f)},
    };
    Microsoft::WRL::ComPtr<ID2D1GradientStopCollection> stopCol;
    if (SUCCEEDED(d2d->CreateGradientStopCollection(stops, 4, &stopCol))) {
      d2d->CreateRadialGradientBrush(
          D2D1::RadialGradientBrushProperties(D2D1::Point2F(0, 0), D2D1::Point2F(0, 0), 32.0f, 32.0f),
          stopCol.Get(), &bloomBrush_);
    }
  }

  void EnsureGeometryCache(ID2D1Factory* factory, const HudGeometry& g, const InputHudConfig& cfg) {
    if (!factory) return;
    if (g.showKeyboard) {
      std::string kKey = cfg.layout + "|" + std::to_string(cfg.slant);
      if (kKey != cachedKbdKey_) {
        cachedKbdKey_ = kKey;
        cachedKeys_.clear();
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
            ck.w = cell.w;
            ck.cx = x + cell.w * 0.5f;
            ck.cy = y + InputHudModel::kKeyH * 0.5f;
            ck.bloomRx = cell.w * 0.78f + 16.0f;
            ck.bloomRy = InputHudModel::kKeyH * 0.88f + 16.0f;
            ck.isSpace = cell.isSpace;
            ck.isSmall = (cell.fontSize < 12.5f);
            std::vector<D2D1_POINT_2F> pts = {
                {x + g.halfSkew, y},
                {x + cell.w + g.halfSkew, y},
                {x + cell.w - g.halfSkew, y + InputHudModel::kKeyH},
                {x - g.halfSkew, y + InputHudModel::kKeyH},
            };
            CreatePolygonGeometry(factory, pts, true, ck.geo);
            cachedKeys_.push_back(std::move(ck));
            x += cell.w + InputHudModel::kKeyGap;
          }
        }
      }
    }
    if (g.showMouse && !mouseCached_) {
      mouseCached_ = true;
      CreatePolygonGeometry(factory, {{11, 58}, {16, 58}, {16, 80}, {10, 80}, {9, 61}}, true, mouseGeos_[0]);
      CreatePolygonGeometry(factory, {{10, 84}, {16, 84}, {16, 105}, {11, 105}, {9, 87}}, true, mouseGeos_[1]);
      CreatePolygonGeometry(factory, {{19, 58}, {24, 14}, {38, 6}, {52, 6}, {52, 22}, {49, 35}, {52, 48}, {52, 58}}, true, mouseGeos_[2]);
      CreatePolygonGeometry(factory, {{62, 6}, {76, 6}, {90, 14}, {95, 58}, {62, 58}, {62, 48}, {65, 35}, {62, 22}}, true, mouseGeos_[3]);
      CreatePolygonGeometry(factory, {{19, 62}, {95, 62}, {97, 94}, {91, 142}, {77, 154}, {37, 154}, {23, 142}, {17, 94}}, true, mouseGeos_[4]);
      CreatePolygonGeometry(factory, {{57, 9}, {53, 15}, {61, 15}}, true, wheelUpGeo_);
      CreatePolygonGeometry(factory, {{57, 57}, {53, 51}, {61, 51}}, true, wheelDownGeo_);
    }
  }

  void EnsureResources(ID2D1DeviceContext* d2d, IDWriteFactory* dw) {
    if (d2d && !solidBrush_) {
      d2d->CreateSolidColorBrush(D2D1::ColorF(1, 1, 1, 1), &solidBrush_);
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
                           DWRITE_FONT_STRETCH_NORMAL, 11.2f, L"zh-CN", &keySmallFmt_);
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

  InputHudPart part_ = InputHudPart::Both;
  InputHudModel model_;
  std::string cachedKbdKey_;
  std::vector<CachedKeyGeo> cachedKeys_;
  bool mouseCached_ = false;
  uint32_t cachedBloomRgb_ = 0;
  Microsoft::WRL::ComPtr<ID2D1SolidColorBrush> solidBrush_;
  Microsoft::WRL::ComPtr<ID2D1RadialGradientBrush> bloomBrush_;
  Microsoft::WRL::ComPtr<ID2D1PathGeometry> mouseGeos_[5];
  Microsoft::WRL::ComPtr<ID2D1PathGeometry> wheelUpGeo_;
  Microsoft::WRL::ComPtr<ID2D1PathGeometry> wheelDownGeo_;
  Microsoft::WRL::ComPtr<IDWriteTextFormat> keyFmt_;
  Microsoft::WRL::ComPtr<IDWriteTextFormat> keySmallFmt_;
  Microsoft::WRL::ComPtr<IDWriteTextFormat> apmFmt_;
};

}  // namespace suite::native
