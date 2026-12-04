#pragma once

#include <algorithm>
#include <cmath>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

#include "module_interface.hpp"
#include "modules/cam_frame_module.hpp"
#include "modules/gear_carousel_module.hpp"
#include "modules/input_hud_module.hpp"
#include "modules/pulse_heart_module.hpp"
#include "suite/stage_model.hpp"

namespace suite::native {

class CompositeStageModule : public IOverlayModule {
 public:
  CompositeStageModule() {
    children_["pulse"] = std::make_unique<PulseHeartModule>();
    children_["input"] = std::make_unique<InputHudModule>();
    children_["cam-main"] = std::make_unique<CamFrameModule>("main");
    children_["cam-hand"] = std::make_unique<CamFrameModule>("hand");
    children_["gear"] = std::make_unique<GearCarouselModule>();
  }

  const char* Name() const override { return "composite"; }

  void OnMessage(const JsonValue& msg, double nowSec) override {
    if (msg.GetString("type") == "stage_config") {
      bool prevEdit = stage_.Config().editMode;
      if (!dragging_) {
        stage_.ApplyConfigJson(msg);
      } else {
        // Keep active drag position; sync metadata flags
        bool nextEdit = msg.Find("config") ? msg.Find("config")->GetBool("editMode", prevEdit) : prevEdit;
        stage_.MutableConfig().editMode = nextEdit;
      }
      if (stage_.Config().editMode != prevEdit) {
        pendingEditReq_ = true;
        pendingEditVal_ = stage_.Config().editMode;
      }
    }
    for (auto& kv : children_) {
      kv.second->OnMessage(msg, nowSec);
    }
  }

  void EnableDemo(double nowSec) override {
    for (auto& kv : children_) {
      kv.second->EnableDemo(nowSec);
    }
  }

  void ReleaseGpuResources() override {
    for (auto& kv : children_) {
      kv.second->ReleaseGpuResources();
    }
    dashedStroke_.Reset();
    tipFmt_.Reset();
  }

  bool Tick(double nowSec) override {
    bool any = stage_.Config().editMode || dragging_;
    for (const auto& slot : stage_.Config().widgets) {
      if (!slot.enabled) continue;
      auto it = children_.find(slot.id);
      if (it != children_.end() && it->second->Tick(nowSec)) {
        any = true;
      }
    }
    return any;
  }

  D2D1_SIZE_F MeasurePreferredSize() const override {
    return D2D1::SizeF(
        static_cast<float>(stage_.Config().canvasW),
        static_cast<float>(stage_.Config().canvasH));
  }

  bool WantsEditMode() const override { return stage_.Config().editMode; }

  bool ConsumeEditModeRequest(bool& outEdit) override {
    if (!pendingEditReq_) return false;
    pendingEditReq_ = false;
    outEdit = pendingEditVal_;
    return true;
  }

  bool OnPointerDown(float x, float y, double /*nowSec*/) override {
    if (!stage_.Config().editMode) return false;
    auto rects = BuildRects();
    std::string hit = StageModel::HitTestWidget(x, y, rects, false);
    if (hit.empty()) return false;
    StageWidgetSlot* slot = stage_.FindWidget(hit);
    if (!slot) return false;
    dragging_ = true;
    dragId_ = hit;
    selectedId_ = hit;
    dragStartX_ = x;
    dragStartY_ = y;
    dragOrigX_ = slot->x;
    dragOrigY_ = slot->y;
    return true;
  }

  bool OnPointerMove(float x, float y, double /*nowSec*/) override {
    if (!dragging_ || dragId_.empty()) return false;
    StageWidgetSlot* slot = stage_.FindWidget(dragId_);
    auto it = children_.find(dragId_);
    if (!slot || it == children_.end()) return false;
    D2D1_SIZE_F sz = it->second->MeasurePreferredSize();
    float w = sz.width * slot->scale;
    float h = sz.height * slot->scale;
    float rawX = dragOrigX_ + (x - dragStartX_);
    float rawY = dragOrigY_ + (y - dragStartY_);
    slot->x = StageModel::SnapCoordinate(rawX, w, static_cast<float>(stage_.Config().canvasW), {40.0f, 960.0f, 1880.0f});
    slot->y = StageModel::SnapCoordinate(rawY, h, static_cast<float>(stage_.Config().canvasH), {40.0f, 540.0f, 1040.0f});
    StageModel::ClampWidget(*slot, w, h, stage_.Config().canvasW, stage_.Config().canvasH);
    return true;
  }

  std::string OnPointerUp(float x, float y, double nowSec) override {
    if (!dragging_) return {};
    OnPointerMove(x, y, nowSec);
    dragging_ = false;
    dragId_.clear();
    return stage_.SerializeStageConfigMessage("native-overlay");
  }

  void Render(const RenderContext& ctx) override {
    std::vector<StageWidgetSlot> ordered = stage_.Config().widgets;
    std::sort(ordered.begin(), ordered.end(), [](const StageWidgetSlot& a, const StageWidgetSlot& b) {
      return a.zIndex < b.zIndex;
    });

    D2D1_MATRIX_3X2_F baseXform{};
    ctx.d2d->GetTransform(&baseXform);

    for (const auto& slot : ordered) {
      if (!slot.enabled) continue;
      auto it = children_.find(slot.id);
      if (it == children_.end()) continue;

      D2D1_MATRIX_3X2_F childMat =
          D2D1::Matrix3x2F::Scale(slot.scale, slot.scale) *
          D2D1::Matrix3x2F::Translation(slot.x, slot.y) *
          baseXform;
      ctx.d2d->SetTransform(childMat);
      it->second->Render(ctx);
    }

    ctx.d2d->SetTransform(baseXform);

    if (ctx.editMode) {
      RenderEditChrome(ctx);
    }
  }

 private:
  std::vector<StageWidgetRect> BuildRects() const {
    std::vector<StageWidgetRect> out;
    for (const auto& slot : stage_.Config().widgets) {
      auto it = children_.find(slot.id);
      if (it == children_.end()) continue;
      D2D1_SIZE_F sz = it->second->MeasurePreferredSize();
      out.push_back(StageWidgetRect{
          slot.id,
          slot.x,
          slot.y,
          sz.width * slot.scale,
          sz.height * slot.scale,
          slot.zIndex,
          slot.enabled,
          slot.locked,
      });
    }
    return out;
  }

  void RenderEditChrome(const RenderContext& ctx) {
    EnsureEditResources(ctx.d2dFactory, ctx.dwrite);
    Microsoft::WRL::ComPtr<ID2D1SolidColorBrush> brush;
    ctx.d2d->CreateSolidColorBrush(D2D1::ColorF(1, 1, 1, 1), &brush);
    if (!brush) return;

    float cw = static_cast<float>(stage_.Config().canvasW);
    float ch = static_cast<float>(stage_.Config().canvasH);

    // Subtle edit frame + banner
    brush->SetColor(D2D1::ColorF(0.22f, 0.74f, 0.97f, 0.72f));
    ctx.d2d->DrawRectangle(D2D1::RectF(2, 2, cw - 2, ch - 2), brush.Get(), 3.0f);

    if (stage_.Config().showSafeZones) {
      brush->SetColor(D2D1::ColorF(0.98f, 0.75f, 0.14f, 0.10f));
      D2D1_RECT_F chatZone = D2D1::RectF(cw * 0.015f, ch * 0.71f, cw * 0.255f, ch * 0.97f);
      D2D1_RECT_F shopZone = D2D1::RectF(cw * 0.805f, ch * 0.75f, cw * 0.985f, ch * 0.97f);
      ctx.d2d->FillRectangle(chatZone, brush.Get());
      ctx.d2d->FillRectangle(shopZone, brush.Get());
      brush->SetColor(D2D1::ColorF(0.98f, 0.75f, 0.14f, 0.75f));
      ctx.d2d->DrawRectangle(chatZone, brush.Get(), 1.5f, dashedStroke_.Get());
      ctx.d2d->DrawRectangle(shopZone, brush.Get(), 1.5f, dashedStroke_.Get());
    }

    for (const auto& r : BuildRects()) {
      if (!r.enabled) continue;
      bool sel = (r.id == selectedId_);
      brush->SetColor(sel ? D2D1::ColorF(0.91f, 0.47f, 0.98f, 0.92f)
                          : D2D1::ColorF(0.22f, 0.74f, 0.97f, 0.65f));
      ctx.d2d->DrawRectangle(D2D1::RectF(r.x, r.y, r.x + r.w, r.y + r.h), brush.Get(), sel ? 2.2f : 1.4f, dashedStroke_.Get());
    }

    // Floating tip bar at top-center
    brush->SetColor(D2D1::ColorF(0.04f, 0.07f, 0.13f, 0.88f));
    D2D1_ROUNDED_RECT banner = D2D1::RoundedRect(D2D1::RectF(cw * 0.5f - 230, 12, cw * 0.5f + 230, 42), 15, 15);
    ctx.d2d->FillRoundedRectangle(banner, brush.Get());
    brush->SetColor(D2D1::ColorF(0.22f, 0.74f, 0.97f, 0.85f));
    ctx.d2d->DrawRoundedRectangle(banner, brush.Get(), 1.2f);
    if (tipFmt_) {
      const wchar_t* msg = L"拖拽任意挂件调整位置 · Ctrl + Alt + F9 锁定穿透";
      brush->SetColor(D2D1::ColorF(0.95f, 0.98f, 1.0f, 1.0f));
      ctx.d2d->DrawText(msg, static_cast<UINT32>(wcslen(msg)), tipFmt_.Get(),
                        D2D1::RectF(cw * 0.5f - 220, 14, cw * 0.5f + 220, 40), brush.Get());
    }
  }

  void EnsureEditResources(ID2D1Factory* factory, IDWriteFactory* dw) {
    if (factory && !dashedStroke_) {
      float dashes[2] = {6.0f, 4.0f};
      D2D1_STROKE_STYLE_PROPERTIES props = D2D1::StrokeStyleProperties(
          D2D1_CAP_STYLE_FLAT, D2D1_CAP_STYLE_FLAT, D2D1_CAP_STYLE_FLAT, D2D1_LINE_JOIN_MITER,
          10.0f, D2D1_DASH_STYLE_CUSTOM, 0.0f);
      factory->CreateStrokeStyle(props, dashes, 2, &dashedStroke_);
    }
    if (dw && !tipFmt_) {
      dw->CreateTextFormat(L"Microsoft YaHei UI", nullptr, DWRITE_FONT_WEIGHT_BOLD, DWRITE_FONT_STYLE_NORMAL,
                           DWRITE_FONT_STRETCH_NORMAL, 13.0f, L"zh-CN", &tipFmt_);
      if (tipFmt_) {
        tipFmt_->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
        tipFmt_->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
      }
    }
  }

  StageModel stage_;
  std::unordered_map<std::string, std::unique_ptr<IOverlayModule>> children_;
  bool dragging_ = false;
  std::string dragId_;
  std::string selectedId_;
  float dragStartX_ = 0.0f;
  float dragStartY_ = 0.0f;
  float dragOrigX_ = 0.0f;
  float dragOrigY_ = 0.0f;
  bool pendingEditReq_ = false;
  bool pendingEditVal_ = false;
  Microsoft::WRL::ComPtr<ID2D1StrokeStyle> dashedStroke_;
  Microsoft::WRL::ComPtr<IDWriteTextFormat> tipFmt_;
};

}  // namespace suite::native
