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
    EnsureGeometryCache(ctx.d2dFactory, ctx.dwrite, g, cfg);
    EnsureBloomBrush(ctx.d2d, accent);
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
        float keyScale = 1.0f - 0.052f * pressDown + 0.030f * reboundBump;
        out.itemMat = D2D1::Matrix3x2F::Scale(keyScale, keyScale, D2D1::Point2F(centerX, centerY)) *
                      D2D1::Matrix3x2F::Translation(0.0f, pressDyMag * pressDown) * groupMat;
      } else {
        out.itemMat = groupMat;
      }
    };

    bool anyAddPass1 = false;
    bool anyKeySpecular = false;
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
        evalElement(k.code, kbdMat, k.cx, k.cy, true, 1.4f, evalKeys_[ki]);
        if (evalKeys_[ki].visible && k.geo) {
          if (evalKeys_[ki].flash > 0.02f || evalKeys_[ki].impact >= 0.0f) anyAddPass1 = true;
          if (evalKeys_[ki].flash > 0.08f) anyKeySpecular = true;
        }
      }
    } else {
      evalKeys_.clear();
    }

    const std::string* mCodes[4] = {&kCodeMouse5, &kCodeMouse4, &kCodeMouse1, &kCodeMouse2};
    const float mCoords[4][4] = {
        {12.5f, 69.0f, 18.0f, 22.0f},
        {12.5f, 94.5f, 18.0f, 22.0f},
        {35.5f, 32.0f, 30.0f, 38.0f},
        {78.5f, 32.0f, 30.0f, 38.0f},
    };
    EvalItem mEval[5]{};
    EvalItem bodyEval{};
    D2D1_ROUNDED_RECT wheelRr = D2D1::RoundedRect(D2D1::RectF(52.5f, 19.0f, 61.5f, 48.0f), 4.5f, 4.5f);
    if (g.showMouse) {
      for (int mi = 0; mi < 4; ++mi) {
        double pat = model_.PressedAt(*mCodes[mi]);
        if (pat > mouseSparkPressSec_[mi] && (ctx.nowSec - pat) >= 0.0 && (ctx.nowSec - pat) < 0.16 && glowStrength > 0.0f) {
          mouseSparkPressSec_[mi] = pat;
          D2D1_POINT_2F pLoc = D2D1::Matrix3x2F::ReinterpretBaseType(&mouseLocalMat)->TransformPoint(D2D1::Point2F(mCoords[mi][0], mCoords[mi][1]));
          EmitSparks(pLoc.x, pLoc.y, 12.0f * g.totalScale, 16.0f * g.totalScale, 6, 97u + static_cast<uint32_t>(mi));
        }
        evalElement(*mCodes[mi], mouseMat, mCoords[mi][0], mCoords[mi][1], true, 1.4f, mEval[mi]);
        if (mEval[mi].visible && mouseGeos_[mi] && (mEval[mi].flash > 0.02f || mEval[mi].impact >= 0.0f)) {
          anyAddPass1 = true;
        }
      }
      evalElement(kCodeMouse3, mouseMat, 57.0f, 33.5f, true, 1.2f, mEval[4]);
      if (mEval[4].visible && (mEval[4].flash > 0.02f || mEval[4].impact >= 0.0f)) {
        anyAddPass1 = true;
      }
      evalElement(kCodeBody, mouseMat, 57.0f, 108.0f, false, 0.0f, bodyEval);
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

    auto drawLitPolyHalos = [&](ID2D1PathGeometry* geo,
                                const D2D1_MATRIX_3X2_F& groupMat,
                                float cx,
                                float cy,
                                float bloomRx,
                                float bloomRy,
                                const EvalItem& ev) {
      if (ev.impact >= 0.0f && ev.impact < 1.0f && glowStrength > 0.0f) {
        float e = 1.0f - (1.0f - ev.impact) * (1.0f - ev.impact);
        float swScale = 1.0f + 0.26f * e;
        float swAlpha = 0.85f * (1.0f - ev.impact) * (1.0f - ev.impact) * ev.elemOp;
        ctx.d2d->SetTransform(D2D1::Matrix3x2F::Scale(swScale, swScale, D2D1::Point2F(cx, cy)) * groupMat);
        brush->SetColor(ToD2D(MixColor(accent, Rgba{1.0f, 1.0f, 1.0f, 1.0f}, 0.40f), swAlpha));
        ctx.d2d->DrawGeometry(geo, brush, 2.5f * (1.0f - 0.45f * ev.impact));

        if (ev.impact > 0.14f) {
          float t2 = (ev.impact - 0.14f) / 0.86f;
          float e2 = 1.0f - (1.0f - t2) * (1.0f - t2);
          float sw2Scale = 1.0f + 0.40f * e2;
          float sw2Alpha = 0.46f * (1.0f - t2) * (1.0f - t2) * ev.elemOp;
          ctx.d2d->SetTransform(D2D1::Matrix3x2F::Scale(sw2Scale, sw2Scale, D2D1::Point2F(cx, cy)) * groupMat);
          brush->SetColor(ToD2D(accent, sw2Alpha));
          ctx.d2d->DrawGeometry(geo, brush, 1.7f * (1.0f - 0.35f * t2));
        }
      }
      ctx.d2d->SetTransform(ev.itemMat);
      drawBloom(cx, cy, bloomRx, bloomRy, ev.elemOp * bloomOp * std::max(0.25f, ev.flash) * beatMult);
      if (glowStrength > 0.0f) {
        float haloFactor = 0.42f + 0.58f * ev.flash;
        brush->SetColor(ToD2D(accent, glowFarOp * ev.elemOp * haloFactor * beatMult));
        ctx.d2d->DrawGeometry(geo, brush, glowWidth * 2.3f);
        brush->SetColor(ToD2D(accent, glowOp * ev.elemOp * haloFactor * beatMult));
        ctx.d2d->DrawGeometry(geo, brush, glowWidth * 1.05f);
      }
    };

    // Pass 1 (ADD): All lit key & mouse shockwaves, blooms, and wide neon halos in ONE batch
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
            float swAlpha = 0.80f * (1.0f - wEv.impact) * (1.0f - wEv.impact) * wEv.elemOp;
            ctx.d2d->SetTransform(D2D1::Matrix3x2F::Scale(swScale, swScale, D2D1::Point2F(57.0f, 33.5f)) * mouseMat);
            brush->SetColor(ToD2D(MixColor(accent, Rgba{1.0f, 1.0f, 1.0f, 1.0f}, 0.35f), swAlpha));
            ctx.d2d->DrawRoundedRectangle(wheelRr, brush, 2.2f * (1.0f - 0.45f * wEv.impact));
          }
          ctx.d2d->SetTransform(wEv.itemMat);
          drawBloom(57.0f, 33.5f, 17.0f, 27.0f, wEv.elemOp * bloomOp * std::max(0.25f, wEv.flash) * beatMult);
          if (glowStrength > 0.0f) {
            brush->SetColor(ToD2D(accent, glowOp * wEv.elemOp * (0.42f + 0.58f * wEv.flash)));
            ctx.d2d->DrawRoundedRectangle(wheelRr, brush, glowWidth);
          }
        }
      }
      ctx.d2d->SetPrimitiveBlend(D2D1_PRIMITIVE_BLEND_SOURCE_OVER);
    }

    // Pass 2 (SOURCE_OVER): Idle soft glow, casings, fills, borders, keycap labels, mouse body, radar base
    if (g.showKeyboard) {
      float slantDeg = -static_cast<float>(cfg.slant);
      for (size_t ki = 0; ki < cachedKeys_.size(); ++ki) {
        const auto& k = cachedKeys_[ki];
        const auto& ev = evalKeys_[ki];
        if (!ev.visible || !k.geo) continue;

        ctx.d2d->SetTransform(ev.itemMat);
        if (ev.flash <= 0.02f && ev.impact < 0.0f && glowStrength > 0.0f) {
          brush->SetColor(ToD2D(accent, glowOp * 0.16f * ev.elemOp * beatMult));
          ctx.d2d->DrawGeometry(k.geo.Get(), brush, std::max(2.0f, glowWidth * 0.65f));
        }
        brush->SetColor(D2D1::ColorF(4.0f / 255.0f, 8.0f / 255.0f, 16.0f / 255.0f, 0.85f * ev.elemOp));
        ctx.d2d->DrawGeometry(k.geo.Get(), brush, cfg.borderWidth + 2.4f);

        Rgba fillCol = MixColor(idleBg.WithAlpha(idleFillAlpha), pressBg.WithAlpha(1.0f), ev.flash);
        brush->SetColor(ToD2D(fillCol, ev.elemOp));
        ctx.d2d->FillGeometry(k.geo.Get(), brush);

        Rgba strokeCol = MixColor(idleStroke, pressStroke, ev.flash);
        brush->SetColor(ToD2D(strokeCol, ev.elemOp));
        ctx.d2d->DrawGeometry(k.geo.Get(), brush, cfg.borderWidth);

        Rgba fgCol = MixColor(idleFg, pressFg, ev.flash);
        brush->SetColor(ToD2D(fgCol, ev.elemOp));
        D2D1_MATRIX_3X2_F skewText = D2D1::Matrix3x2F::Skew(slantDeg, 0.0f, D2D1::Point2F(k.cx, k.cy)) * ev.itemMat;
        ctx.d2d->SetTransform(skewText);
        if (k.isSpace) {
          ctx.d2d->FillRoundedRectangle(
              D2D1::RoundedRect(D2D1::RectF(k.cx - 20.0f, k.cy - 1.1f, k.cx + 20.0f, k.cy + 1.1f), 1.1f, 1.1f),
              brush);
        } else if (k.layout) {
          ctx.d2d->DrawTextLayout(
              D2D1::Point2F(k.cx - k.w * 0.48f, k.cy - 12.0f),
              k.layout.Get(), brush, D2D1_DRAW_TEXT_OPTIONS_NONE);
        }
      }
    }

    if (g.showMouse) {
      for (int mi = 0; mi < 4; ++mi) {
        const auto& ev = mEval[mi];
        if (!ev.visible || !mouseGeos_[mi]) continue;
        ctx.d2d->SetTransform(ev.itemMat);
        if (ev.flash <= 0.02f && ev.impact < 0.0f && glowStrength > 0.0f) {
          brush->SetColor(ToD2D(accent, glowOp * 0.16f * ev.elemOp * beatMult));
          ctx.d2d->DrawGeometry(mouseGeos_[mi].Get(), brush, std::max(2.0f, glowWidth * 0.65f));
        }
        brush->SetColor(D2D1::ColorF(4.0f / 255.0f, 8.0f / 255.0f, 16.0f / 255.0f, 0.85f * ev.elemOp));
        ctx.d2d->DrawGeometry(mouseGeos_[mi].Get(), brush, cfg.borderWidth + 2.4f);

        Rgba fillCol = MixColor(idleBg.WithAlpha(idleFillAlpha), pressBg.WithAlpha(1.0f), ev.flash);
        brush->SetColor(ToD2D(fillCol, ev.elemOp));
        ctx.d2d->FillGeometry(mouseGeos_[mi].Get(), brush);

        Rgba strokeCol = MixColor(idleStroke, pressStroke, ev.flash);
        brush->SetColor(ToD2D(strokeCol, ev.elemOp));
        ctx.d2d->DrawGeometry(mouseGeos_[mi].Get(), brush, cfg.borderWidth);
      }

      if (mEval[4].visible) {
        const auto& wEv = mEval[4];
        ctx.d2d->SetTransform(wEv.itemMat);
        brush->SetColor(ToD2D(MixColor(idleBg.WithAlpha(idleFillAlpha), pressBg, wEv.flash), wEv.elemOp));
        ctx.d2d->FillRoundedRectangle(wheelRr, brush);
        brush->SetColor(ToD2D(MixColor(idleStroke, pressStroke, wEv.flash), wEv.elemOp));
        ctx.d2d->DrawRoundedRectangle(wheelRr, brush, cfg.borderWidth);
        ctx.d2d->DrawLine(D2D1::Point2F(57.0f, 25.0f), D2D1::Point2F(57.0f, 42.0f), brush, 1.2f);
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

      if (bodyEval.visible && mouseGeos_[4]) {
        if (glowStrength > 0.0f) {
          brush->SetColor(ToD2D(accent, glowOp * 0.16f * bodyEval.elemOp * beatMult));
          ctx.d2d->DrawGeometry(mouseGeos_[4].Get(), brush, std::max(2.0f, glowWidth * 0.65f));
        }
        brush->SetColor(D2D1::ColorF(4.0f / 255.0f, 8.0f / 255.0f, 16.0f / 255.0f, 0.85f * bodyEval.elemOp));
        ctx.d2d->DrawGeometry(mouseGeos_[4].Get(), brush, cfg.borderWidth + 2.4f);
        brush->SetColor(ToD2D(idleBg.WithAlpha(idleFillAlpha), bodyEval.elemOp));
        ctx.d2d->FillGeometry(mouseGeos_[4].Get(), brush);
        brush->SetColor(ToD2D(idleStroke, bodyEval.elemOp));
        ctx.d2d->DrawGeometry(mouseGeos_[4].Get(), brush, cfg.borderWidth);
        brush->SetColor(ToD2D(idleStroke, 0.45f * bodyEval.elemOp));
        ctx.d2d->DrawLine(D2D1::Point2F(27, 78), D2D1::Point2F(57, 96), brush, 1.2f);
        ctx.d2d->DrawLine(D2D1::Point2F(57, 96), D2D1::Point2F(87, 78), brush, 1.2f);
      }

      if (cfg.showMove) {
        brush->SetColor(ToD2D(accent, 0.42f));
        ctx.d2d->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(57.0f, 116.0f), 14.0f, 14.0f), brush, 1.2f);
        brush->SetColor(ToD2D(accent, 0.22f));
        ctx.d2d->DrawLine(D2D1::Point2F(45.0f, 116.0f), D2D1::Point2F(69.0f, 116.0f), brush, 0.9f);
        brush->SetColor(ToD2D(accent, 0.22f));
        ctx.d2d->DrawLine(D2D1::Point2F(57.0f, 104.0f), D2D1::Point2F(57.0f, 128.0f), brush, 0.9f);
      }
    }

    // Pass 3 (ADD): Lit key top specular edge glints, mouse radar comet trail & halo, and burst sparks
    bool anyAddPass3 = anyKeySpecular || (g.showMouse && cfg.showMove) || (glowStrength > 0.0f && anySparks);
    if (anyAddPass3) {
      ctx.d2d->SetPrimitiveBlend(D2D1_PRIMITIVE_BLEND_ADD);
      if (g.showKeyboard && anyKeySpecular) {
        for (size_t ki = 0; ki < cachedKeys_.size(); ++ki) {
          const auto& ev = evalKeys_[ki];
          if (!ev.visible || ev.flash <= 0.08f) continue;
          const auto& k = cachedKeys_[ki];
          ctx.d2d->SetTransform(ev.itemMat);
          brush->SetColor(D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.78f * ev.flash * ev.elemOp));
          ctx.d2d->DrawLine(
              D2D1::Point2F(k.x + g.halfSkew + 4.0f, k.y + 1.4f),
              D2D1::Point2F(k.x + k.w + g.halfSkew - 4.0f, k.y + 1.4f),
              brush, 1.35f);
        }
      }
      if (g.showMouse && cfg.showMove) {
        ctx.d2d->SetTransform(mouseMat);
        size_t trailCnt = model_.MoveTrailCount();
        for (size_t ti = 0; ti < trailCnt; ++ti) {
          float frac = static_cast<float>(ti + 1) / static_cast<float>(trailCnt + 1);
          float tx = 57.0f + model_.MoveTrailX(ti);
          float ty = 116.0f + model_.MoveTrailY(ti);
          if (ti > 0) {
            float px = 57.0f + model_.MoveTrailX(ti - 1);
            float py = 116.0f + model_.MoveTrailY(ti - 1);
            brush->SetColor(ToD2D(accent, 0.45f * frac));
            ctx.d2d->DrawLine(D2D1::Point2F(px, py), D2D1::Point2F(tx, ty), brush, 1.2f + 1.6f * frac);
          }
          brush->SetColor(ToD2D(accent, 0.18f + 0.48f * frac));
          ctx.d2d->FillEllipse(D2D1::Ellipse(D2D1::Point2F(tx, ty), 1.4f + 1.6f * frac, 1.4f + 1.6f * frac), brush);
        }
        float mx = 57.0f + model_.MoveDotX();
        float my = 116.0f + model_.MoveDotY();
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
      float mx = 57.0f + model_.MoveDotX();
      float my = 116.0f + model_.MoveDotY();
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
    cachedKeys_.clear();
    evalKeys_.clear();
    cachedKbdKey_.clear();
    for (auto& g : mouseGeos_) g.Reset();
    wheelUpGeo_.Reset();
    wheelDownGeo_.Reset();
    apmLayout_.Reset();
    cachedApmKps_ = -1;
    cachedApmApm_ = -1;
    mouseCached_ = false;
    cachedBloomRgb_ = 0;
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
    double lastSparkPressSec = -1.0;
    bool isSpace = false;
    bool isSmall = false;
    Microsoft::WRL::ComPtr<ID2D1PathGeometry> geo;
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
    Rgba hotCore = MixColor(accent, Rgba{1.0f, 1.0f, 1.0f, 1.0f}, 0.46f);
    D2D1_GRADIENT_STOP stops[4] = {
        {0.00f, ToD2D(hotCore, 0.96f)},
        {0.26f, ToD2D(accent, 0.66f)},
        {0.60f, ToD2D(accent, 0.22f)},
        {1.00f, ToD2D(accent, 0.00f)},
    };
    Microsoft::WRL::ComPtr<ID2D1GradientStopCollection> stopCol;
    if (SUCCEEDED(d2d->CreateGradientStopCollection(stops, 4, &stopCol))) {
      d2d->CreateRadialGradientBrush(
          D2D1::RadialGradientBrushProperties(D2D1::Point2F(0, 0), D2D1::Point2F(0, 0), 32.0f, 32.0f),
          stopCol.Get(), &bloomBrush_);
    }
  }

  void EnsureGeometryCache(ID2D1Factory* factory, IDWriteFactory* dw, const HudGeometry& g, const InputHudConfig& cfg) {
    if (!factory) return;
    if (g.showKeyboard) {
      std::string kKey = cfg.layout + "|" + std::to_string(cfg.slant);
      bool needLayouts = (dw && !cachedKeys_.empty() && !cachedKeys_[0].isSpace && !cachedKeys_[0].layout);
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
            ck.bloomRx = cell.w * 0.82f + 18.0f;
            ck.bloomRy = InputHudModel::kKeyH * 0.94f + 18.0f;
            ck.isSpace = cell.isSpace;
            ck.isSmall = (cell.fontSize < 12.5f);
            std::vector<D2D1_POINT_2F> pts = {
                {x + g.halfSkew, y},
                {x + cell.w + g.halfSkew, y},
                {x + cell.w - g.halfSkew, y + InputHudModel::kKeyH},
                {x - g.halfSkew, y + InputHudModel::kKeyH},
            };
            CreatePolygonGeometry(factory, pts, true, ck.geo);
            if (!ck.isSpace && dw) {
              IDWriteTextFormat* fmt = ck.isSmall ? keySmallFmt_.Get() : keyFmt_.Get();
              if (fmt) {
                dw->CreateTextLayout(ck.wlabel.c_str(), static_cast<UINT32>(ck.wlabel.size()),
                                     fmt, ck.w * 0.96f, 24.0f, &ck.layout);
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

  struct EvalItem {
    D2D1_MATRIX_3X2_F itemMat{};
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
  int cachedApmKps_ = -1;
  int cachedApmApm_ = -1;
  std::array<Spark, 40> sparks_{};
  size_t sparkCursor_ = 0;
  double lastSparkTickSec_ = -1.0;
  double mouseSparkPressSec_[5] = {-1.0, -1.0, -1.0, -1.0, -1.0};
  Microsoft::WRL::ComPtr<ID2D1SolidColorBrush> solidBrush_;
  Microsoft::WRL::ComPtr<ID2D1RadialGradientBrush> bloomBrush_;
  Microsoft::WRL::ComPtr<ID2D1PathGeometry> mouseGeos_[5];
  Microsoft::WRL::ComPtr<ID2D1PathGeometry> wheelUpGeo_;
  Microsoft::WRL::ComPtr<ID2D1PathGeometry> wheelDownGeo_;
  Microsoft::WRL::ComPtr<IDWriteTextLayout> apmLayout_;
  Microsoft::WRL::ComPtr<IDWriteTextFormat> keyFmt_;
  Microsoft::WRL::ComPtr<IDWriteTextFormat> keySmallFmt_;
  Microsoft::WRL::ComPtr<IDWriteTextFormat> apmFmt_;
};

}  // namespace suite::native
