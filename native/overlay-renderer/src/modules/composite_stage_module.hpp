#pragma once

#include <algorithm>
#include <cmath>
#include <cstdio>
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
    children_["input-kbd"] = std::make_unique<InputHudModule>(InputHudPart::KeyboardOnly);
    children_["input-mouse"] = std::make_unique<InputHudModule>(InputHudPart::MouseOnly);
    auto cm = std::make_unique<CamFrameModule>("main");
    camMain_ = cm.get();
    children_["cam-main"] = std::move(cm);
    auto ch = std::make_unique<CamFrameModule>("hand");
    camHand_ = ch.get();
    children_["cam-hand"] = std::move(ch);
    children_["gear"] = std::make_unique<GearCarouselModule>();
    RebuildRenderOrder();
  }

  const char* Name() const override { return "composite"; }

  void OnMessage(const JsonValue& msg, double nowSec) override {
    std::string t = msg.GetString("type");
    if (t == "stage_config") {
      bool prevEdit = stage_.Config().editMode;
      if (!dragging_) {
        stage_.ApplyConfigJson(msg);
        RebuildRenderOrder();
      } else {
        bool nextEdit = msg.Find("config") ? msg.Find("config")->GetBool("editMode", prevEdit) : prevEdit;
        stage_.MutableConfig().editMode = nextEdit;
      }
      if (stage_.Config().editMode != prevEdit) {
        pendingEditReq_ = true;
        pendingEditVal_ = stage_.Config().editMode;
      }
    }
    for (auto& kv : children_) {
      if (t == "cam_config" && dragKind_ != DragKind::None && dragKind_ != DragKind::Move) {
        std::string msgSlot = msg.GetString("slot", "main");
        if ((dragId_ == "cam-main" && msgSlot == "main" && kv.first == "cam-main") ||
            (dragId_ == "cam-hand" && msgSlot == "hand" && kv.first == "cam-hand")) {
          continue;
        }
      }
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
    editBrush_.Reset();
    dashedStroke_.Reset();
    tipFmt_.Reset();
    dimFmt_.Reset();
  }

  bool Tick(double nowSec) override {
    bool any = stage_.Config().editMode || dragging_;
    const auto& widgets = stage_.Config().widgets;
    for (const auto& bs : renderOrder_) {
      if (bs.index >= widgets.size() || !widgets[bs.index].enabled) continue;
      if (bs.mod && bs.mod->Tick(nowSec)) {
        any = true;
      }
    }
    return any;
  }

  void PrepareFrame(const RenderContext& ctx) override {
    const auto& widgets = stage_.Config().widgets;
    for (const auto& bs : renderOrder_) {
      if (bs.index >= widgets.size() || !widgets[bs.index].enabled) continue;
      if (bs.mod) bs.mod->PrepareFrame(ctx);
    }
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

  std::vector<std::string> ConsumeLiveOutboundPayloads() override {
    std::vector<std::string> out;
    out.swap(outboundPayloads_);
    return out;
  }

  LPCWSTR QueryCursor(float x, float y) const override {
    if (!stage_.Config().editMode) return IDC_ARROW;
    DragKind activeKind = (dragging_ && dragKind_ != DragKind::None) ? dragKind_ : DragKind::None;
    if (activeKind == DragKind::None) {
      auto rects = BuildRects();
      std::sort(rects.begin(), rects.end(), [](const StageWidgetRect& a, const StageWidgetRect& b) {
        return a.zIndex > b.zIndex;
      });
      for (const auto& r : rects) {
        DragKind hk = HitTestResizeHandle(x, y, r);
        if (hk != DragKind::None) {
          activeKind = hk;
          break;
        }
      }
    }
    switch (activeKind) {
      case DragKind::NW:
      case DragKind::SE:
        return IDC_SIZENWSE;
      case DragKind::NE:
      case DragKind::SW:
        return IDC_SIZENESW;
      case DragKind::E:
      case DragKind::W:
        return IDC_SIZEWE;
      case DragKind::N:
      case DragKind::S:
        return IDC_SIZENS;
      case DragKind::Move:
        return IDC_SIZEALL;
      case DragKind::None:
      default:
        break;
    }
    std::string hit = StageModel::HitTestWidget(x, y, BuildRects(), false);
    return hit.empty() ? IDC_ARROW : IDC_SIZEALL;
  }

  bool OnPointerDown(float x, float y, double nowSec) override {
    if (!stage_.Config().editMode) return false;
    auto rects = BuildRects();
    std::sort(rects.begin(), rects.end(), [](const StageWidgetRect& a, const StageWidgetRect& b) {
      return a.zIndex > b.zIndex;
    });
    for (const auto& r : rects) {
      DragKind hk = HitTestResizeHandle(x, y, r);
      if (hk != DragKind::None) {
        StageWidgetSlot* slot = stage_.FindWidget(r.id);
        auto childIt = children_.find(r.id);
        if (slot && childIt != children_.end()) {
          D2D1_SIZE_F baseSz = childIt->second->MeasurePreferredSize();
          dragging_ = true;
          dragKind_ = hk;
          dragId_ = r.id;
          selectedId_ = r.id;
          dragStartX_ = x;
          dragStartY_ = y;
          dragOrigX_ = slot->x;
          dragOrigY_ = slot->y;
          dragBaseW_ = std::max(32.0f, baseSz.width);
          dragBaseH_ = std::max(24.0f, baseSz.height);
          dragOrigScaleX_ = slot->scaleX;
          dragOrigScaleY_ = slot->scaleY;
          if (CamFrameModule* camMod = CamModuleForId(r.id)) {
            float cw = static_cast<float>(stage_.Config().canvasW);
            float ch = static_cast<float>(stage_.Config().canvasH);
            dragOrigW_ = std::clamp(std::round(r.w), 120.0f, cw);
            dragOrigH_ = std::clamp(std::round(r.h), 90.0f, ch);
            slot->scale = 1.0f;
            slot->scaleX = 1.0f;
            slot->scaleY = 1.0f;
            camMod->SetSize(static_cast<int>(dragOrigW_), static_cast<int>(dragOrigH_));
          } else {
            dragOrigW_ = std::max(48.0f, r.w);
            dragOrigH_ = std::max(24.0f, r.h);
          }
          lastLivePushSec_ = nowSec;
          return true;
        }
      }
    }

    std::string hit = StageModel::HitTestWidget(x, y, rects, false);
    if (hit.empty()) return false;
    StageWidgetSlot* slot = stage_.FindWidget(hit);
    if (!slot) return false;
    dragging_ = true;
    dragKind_ = DragKind::Move;
    dragId_ = hit;
    selectedId_ = hit;
    dragStartX_ = x;
    dragStartY_ = y;
    dragOrigX_ = slot->x;
    dragOrigY_ = slot->y;
    lastLivePushSec_ = nowSec;
    return true;
  }

  bool OnPointerMove(float x, float y, double nowSec) override {
    if (!dragging_ || dragId_.empty()) return false;
    StageWidgetSlot* slot = stage_.FindWidget(dragId_);
    auto it = children_.find(dragId_);
    if (!slot || it == children_.end()) return false;

    float cw = static_cast<float>(stage_.Config().canvasW);
    float ch = static_cast<float>(stage_.Config().canvasH);
    if (dragKind_ == DragKind::Move) {
      D2D1_SIZE_F sz = it->second->MeasurePreferredSize();
      float w = sz.width * slot->scaleX;
      float h = sz.height * slot->scaleY;
      float rawX = dragOrigX_ + (x - dragStartX_);
      float rawY = dragOrigY_ + (y - dragStartY_);
      slot->x = StageModel::SnapCoordinate(rawX, w, cw, {40.0f, 960.0f, 1880.0f});
      slot->y = StageModel::SnapCoordinate(rawY, h, ch, {40.0f, 540.0f, 1040.0f});
      StageModel::ClampWidget(*slot, w, h, stage_.Config().canvasW, stage_.Config().canvasH);
      return true;
    }

    CamFrameModule* camMod = CamModuleForId(dragId_);
    float minW = camMod ? 120.0f : std::max(48.0f, dragBaseW_ * 0.25f);
    float minH = camMod ? 90.0f : std::max(24.0f, dragBaseH_ * 0.25f);
    float maxWBound = camMod ? cw : (dragBaseW_ * 3.0f);
    float maxHBound = camMod ? ch : (dragBaseH_ * 3.0f);

    float dx = x - dragStartX_;
    float dy = y - dragStartY_;
    float nx = dragOrigX_;
    float ny = dragOrigY_;
    float nw = dragOrigW_;
    float nh = dragOrigH_;

    bool fromEast = (dragKind_ == DragKind::E || dragKind_ == DragKind::NE || dragKind_ == DragKind::SE);
    bool fromWest = (dragKind_ == DragKind::W || dragKind_ == DragKind::NW || dragKind_ == DragKind::SW);
    bool fromSouth = (dragKind_ == DragKind::S || dragKind_ == DragKind::SE || dragKind_ == DragKind::SW);
    bool fromNorth = (dragKind_ == DragKind::N || dragKind_ == DragKind::NE || dragKind_ == DragKind::NW);

    if (fromEast) {
      nw = std::clamp(dragOrigW_ + dx, minW, std::min(maxWBound, cw + StageModel::kEdgeBleed - dragOrigX_));
    } else if (fromWest) {
      float right = dragOrigX_ + dragOrigW_;
      float minNx = std::max(-StageModel::kEdgeBleed, right - maxWBound);
      nx = std::clamp(dragOrigX_ + dx, minNx, right - minW);
      nw = right - nx;
    }
    if (fromSouth) {
      nh = std::clamp(dragOrigH_ + dy, minH, std::min(maxHBound, ch + StageModel::kEdgeBleed - dragOrigY_));
    } else if (fromNorth) {
      float bottom = dragOrigY_ + dragOrigH_;
      float minNy = std::max(-StageModel::kEdgeBleed, bottom - maxHBound);
      ny = std::clamp(dragOrigY_ + dy, minNy, bottom - minH);
      nh = bottom - ny;
    }

    // Hold Shift while dragging a corner to lock original aspect ratio
    bool isCorner = (fromEast || fromWest) && (fromNorth || fromSouth);
    if (isCorner && (GetKeyState(VK_SHIFT) & 0x8000) != 0 && dragOrigW_ > 0.0f && dragOrigH_ > 0.0f) {
      float ratio = dragOrigW_ / dragOrigH_;
      float availW = fromWest ? ((dragOrigX_ + dragOrigW_) + StageModel::kEdgeBleed) : (cw + StageModel::kEdgeBleed - dragOrigX_);
      float availH = fromNorth ? ((dragOrigY_ + dragOrigH_) + StageModel::kEdgeBleed) : (ch + StageModel::kEdgeBleed - dragOrigY_);
      availW = std::min(maxWBound, availW);
      availH = std::min(maxHBound, availH);
      float scaleFromW = nw / dragOrigW_;
      float scaleFromH = nh / dragOrigH_;
      float k = (std::fabs(scaleFromW - 1.0f) >= std::fabs(scaleFromH - 1.0f)) ? scaleFromW : scaleFromH;
      nw = std::clamp(dragOrigW_ * k, minW, availW);
      nh = std::clamp(nw / ratio, minH, availH);
      nw = std::clamp(nh * ratio, minW, availW);
      if (fromWest) nx = (dragOrigX_ + dragOrigW_) - nw;
      if (fromNorth) ny = (dragOrigY_ + dragOrigH_) - nh;
    }

    slot->x = std::round(nx);
    slot->y = std::round(ny);
    if (camMod) {
      int finalW = std::clamp(static_cast<int>(std::round(nw)), 120, static_cast<int>(cw));
      int finalH = std::clamp(static_cast<int>(std::round(nh)), 90, static_cast<int>(ch));
      slot->scale = 1.0f;
      slot->scaleX = 1.0f;
      slot->scaleY = 1.0f;
      camMod->SetSize(finalW, finalH);
      if (nowSec - lastLivePushSec_ >= 0.05) {
        lastLivePushSec_ = nowSec;
        outboundPayloads_.push_back(SerializeCamSizeMessage(camMod->Slot(), finalW, finalH));
        outboundPayloads_.push_back(stage_.SerializeStageConfigMessage("native-overlay"));
      }
    } else {
      slot->scaleX = std::clamp(nw / dragBaseW_, 0.25f, 3.0f);
      slot->scaleY = std::clamp(nh / dragBaseH_, 0.25f, 3.0f);
      slot->scale = 0.5f * (slot->scaleX + slot->scaleY);
      if (nowSec - lastLivePushSec_ >= 0.05) {
        lastLivePushSec_ = nowSec;
        outboundPayloads_.push_back(stage_.SerializeStageConfigMessage("native-overlay"));
      }
    }
    return true;
  }

  std::string OnPointerUp(float x, float y, double nowSec) override {
    if (!dragging_) return {};
    OnPointerMove(x, y, nowSec);
    if (dragKind_ != DragKind::Move && dragKind_ != DragKind::None) {
      if (CamFrameModule* camMod = CamModuleForId(dragId_)) {
        outboundPayloads_.push_back(
            SerializeCamSizeMessage(camMod->Slot(), camMod->Config().w, camMod->Config().h));
      }
    }
    dragging_ = false;
    dragKind_ = DragKind::None;
    dragId_.clear();
    return stage_.SerializeStageConfigMessage("native-overlay");
  }

  void Render(const RenderContext& ctx) override {
    const auto& widgets = stage_.Config().widgets;
    D2D1_MATRIX_3X2_F baseXform{};
    ctx.d2d->GetTransform(&baseXform);

    for (const auto& bs : renderOrder_) {
      if (bs.index >= widgets.size()) continue;
      const auto& slot = widgets[bs.index];
      if (!slot.enabled || !bs.mod) continue;

      D2D1_MATRIX_3X2_F childMat =
          D2D1::Matrix3x2F::Scale(slot.scaleX, slot.scaleY) *
          D2D1::Matrix3x2F::Translation(slot.x, slot.y) *
          baseXform;
      ctx.d2d->SetTransform(childMat);
      bs.mod->Render(ctx);
      ctx.d2d->SetPrimitiveBlend(D2D1_PRIMITIVE_BLEND_SOURCE_OVER);
    }

    ctx.d2d->SetTransform(baseXform);

    if (ctx.editMode) {
      RenderEditChrome(ctx);
    }
  }

 private:
  struct BoundSlot {
    size_t index = 0;
    IOverlayModule* mod = nullptr;
  };

  void RebuildRenderOrder() {
    renderOrder_.clear();
    const auto& widgets = stage_.Config().widgets;
    renderOrder_.reserve(widgets.size());
    for (size_t i = 0; i < widgets.size(); ++i) {
      auto it = children_.find(widgets[i].id);
      if (it != children_.end()) {
        renderOrder_.push_back(BoundSlot{i, it->second.get()});
      }
    }
    std::stable_sort(renderOrder_.begin(), renderOrder_.end(), [&](const BoundSlot& a, const BoundSlot& b) {
      return widgets[a.index].zIndex < widgets[b.index].zIndex;
    });
  }

  enum class DragKind { None, Move, N, S, E, W, NW, NE, SW, SE };

  CamFrameModule* CamModuleForId(const std::string& id) const {
    if (id == "cam-main") return camMain_;
    if (id == "cam-hand") return camHand_;
    return nullptr;
  }

  static DragKind HitTestResizeHandle(float x, float y, const StageWidgetRect& r) {
    if (!r.enabled || r.locked) {
      return DragKind::None;
    }
    const float cornerR = 14.0f;
    const float edgeR = 10.0f;
    float x1 = r.x;
    float y1 = r.y;
    float x2 = r.x + r.w;
    float y2 = r.y + r.h;
    auto nearPt = [&](float px, float py) {
      return std::fabs(x - px) <= cornerR && std::fabs(y - py) <= cornerR;
    };
    if (nearPt(x1, y1)) return DragKind::NW;
    if (nearPt(x2, y1)) return DragKind::NE;
    if (nearPt(x1, y2)) return DragKind::SW;
    if (nearPt(x2, y2)) return DragKind::SE;
    if (x >= x1 && x <= x2) {
      if (std::fabs(y - y1) <= edgeR) return DragKind::N;
      if (std::fabs(y - y2) <= edgeR) return DragKind::S;
    }
    if (y >= y1 && y <= y2) {
      if (std::fabs(x - x1) <= edgeR) return DragKind::W;
      if (std::fabs(x - x2) <= edgeR) return DragKind::E;
    }
    return DragKind::None;
  }

  static std::string SerializeCamSizeMessage(const std::string& slot, int w, int h) {
    char buf[192];
    std::snprintf(
        buf, sizeof(buf),
        "{\"type\":\"cam_config\",\"slot\":\"%s\",\"config\":{\"w\":%d,\"h\":%d,\"lockRatio\":false,\"editorId\":\"native-overlay\"}}",
        slot.c_str(), w, h);
    return buf;
  }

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
          sz.width * slot.scaleX,
          sz.height * slot.scaleY,
          slot.zIndex,
          slot.enabled,
          slot.locked,
      });
    }
    return out;
  }

  void RenderEditChrome(const RenderContext& ctx) {
    EnsureEditResources(ctx.d2d, ctx.d2dFactory, ctx.dwrite);
    ID2D1SolidColorBrush* brush = editBrush_.Get();
    if (!brush) return;

    float cw = static_cast<float>(stage_.Config().canvasW);
    float ch = static_cast<float>(stage_.Config().canvasH);

    // Subtle edit frame
    brush->SetColor(D2D1::ColorF(0.22f, 0.74f, 0.97f, 0.72f));
    ctx.d2d->DrawRectangle(D2D1::RectF(2, 2, cw - 2, ch - 2), brush, 3.0f);

    if (stage_.Config().showSafeZones) {
      brush->SetColor(D2D1::ColorF(0.98f, 0.75f, 0.14f, 0.10f));
      D2D1_RECT_F chatZone = D2D1::RectF(cw * 0.015f, ch * 0.71f, cw * 0.255f, ch * 0.97f);
      D2D1_RECT_F shopZone = D2D1::RectF(cw * 0.805f, ch * 0.75f, cw * 0.985f, ch * 0.97f);
      ctx.d2d->FillRectangle(chatZone, brush);
      ctx.d2d->FillRectangle(shopZone, brush);
      brush->SetColor(D2D1::ColorF(0.98f, 0.75f, 0.14f, 0.75f));
      ctx.d2d->DrawRectangle(chatZone, brush, 1.5f, dashedStroke_.Get());
      ctx.d2d->DrawRectangle(shopZone, brush, 1.5f, dashedStroke_.Get());
    }

    for (const auto& r : BuildRects()) {
      if (!r.enabled) continue;
      bool sel = (r.id == selectedId_ || r.id == dragId_);
      brush->SetColor(sel ? D2D1::ColorF(0.91f, 0.47f, 0.98f, 0.92f)
                          : D2D1::ColorF(0.22f, 0.74f, 0.97f, 0.65f));
      ctx.d2d->DrawRectangle(D2D1::RectF(r.x, r.y, r.x + r.w, r.y + r.h), brush, sel ? 2.2f : 1.4f, dashedStroke_.Get());

      if (!r.locked) {
        const float hx[8] = {r.x, r.x + r.w * 0.5f, r.x + r.w, r.x + r.w, r.x + r.w, r.x + r.w * 0.5f, r.x, r.x};
        const float hy[8] = {r.y, r.y, r.y, r.y + r.h * 0.5f, r.y + r.h, r.y + r.h, r.y + r.h, r.y + r.h * 0.5f};
        for (int i = 0; i < 8; ++i) {
          D2D1_RECT_F hRc = D2D1::RectF(hx[i] - 4.0f, hy[i] - 4.0f, hx[i] + 4.0f, hy[i] + 4.0f);
          brush->SetColor(D2D1::ColorF(0.03f, 0.05f, 0.10f, 0.95f));
          ctx.d2d->FillRectangle(hRc, brush);
          brush->SetColor(sel ? D2D1::ColorF(0.91f, 0.47f, 0.98f, 1.0f)
                              : D2D1::ColorF(0.22f, 0.74f, 0.97f, 1.0f));
          ctx.d2d->DrawRectangle(hRc, brush, 1.6f);
        }
        if (sel && dimFmt_) {
          wchar_t dimBuf[40];
          std::swprintf(dimBuf, 40, L"%d × %d", static_cast<int>(std::round(r.w)), static_cast<int>(std::round(r.h)));
          float cx = r.x + r.w * 0.5f;
          float py = std::max(4.0f, r.y - 24.0f);
          D2D1_ROUNDED_RECT dimPill = D2D1::RoundedRect(D2D1::RectF(cx - 48.0f, py, cx + 48.0f, py + 20.0f), 6.0f, 6.0f);
          brush->SetColor(D2D1::ColorF(0.03f, 0.05f, 0.11f, 0.90f));
          ctx.d2d->FillRoundedRectangle(dimPill, brush);
          brush->SetColor(D2D1::ColorF(0.22f, 0.74f, 0.97f, 0.85f));
          ctx.d2d->DrawRoundedRectangle(dimPill, brush, 1.0f);
          brush->SetColor(D2D1::ColorF(0.96f, 0.98f, 1.0f, 1.0f));
          ctx.d2d->DrawText(dimBuf, static_cast<UINT32>(wcslen(dimBuf)), dimFmt_.Get(),
                            D2D1::RectF(cx - 46.0f, py, cx + 46.0f, py + 20.0f), brush);
        }
      }
    }

    // Floating tip bar at top-center
    brush->SetColor(D2D1::ColorF(0.04f, 0.07f, 0.13f, 0.88f));
    D2D1_ROUNDED_RECT banner = D2D1::RoundedRect(D2D1::RectF(cw * 0.5f - 310, 12, cw * 0.5f + 310, 42), 15, 15);
    ctx.d2d->FillRoundedRectangle(banner, brush);
    brush->SetColor(D2D1::ColorF(0.22f, 0.74f, 0.97f, 0.85f));
    ctx.d2d->DrawRoundedRectangle(banner, brush, 1.2f);
    if (tipFmt_) {
      const wchar_t* msg = L"拖拽移动任意挂件 · 拖四边/四角自由拉伸(按住Shift等比) · Ctrl + Alt + F9 锁定穿透";
      brush->SetColor(D2D1::ColorF(0.95f, 0.98f, 1.0f, 1.0f));
      ctx.d2d->DrawText(msg, static_cast<UINT32>(wcslen(msg)), tipFmt_.Get(),
                        D2D1::RectF(cw * 0.5f - 300, 14, cw * 0.5f + 300, 40), brush);
    }
  }

  void EnsureEditResources(ID2D1DeviceContext* d2d, ID2D1Factory* factory, IDWriteFactory* dw) {
    if (d2d && !editBrush_) {
      d2d->CreateSolidColorBrush(D2D1::ColorF(1, 1, 1, 1), &editBrush_);
    }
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
    if (dw && !dimFmt_) {
      dw->CreateTextFormat(L"Bahnschrift", nullptr, DWRITE_FONT_WEIGHT_BOLD, DWRITE_FONT_STYLE_NORMAL,
                           DWRITE_FONT_STRETCH_NORMAL, 11.5f, L"zh-CN", &dimFmt_);
      if (dimFmt_) {
        dimFmt_->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
        dimFmt_->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
      }
    }
  }

  StageModel stage_;
  std::unordered_map<std::string, std::unique_ptr<IOverlayModule>> children_;
  std::vector<BoundSlot> renderOrder_;
  CamFrameModule* camMain_ = nullptr;
  CamFrameModule* camHand_ = nullptr;
  bool dragging_ = false;
  DragKind dragKind_ = DragKind::None;
  std::string dragId_;
  std::string selectedId_;
  float dragStartX_ = 0.0f;
  float dragStartY_ = 0.0f;
  float dragOrigX_ = 0.0f;
  float dragOrigY_ = 0.0f;
  float dragOrigW_ = 0.0f;
  float dragOrigH_ = 0.0f;
  float dragBaseW_ = 100.0f;
  float dragBaseH_ = 100.0f;
  float dragOrigScaleX_ = 1.0f;
  float dragOrigScaleY_ = 1.0f;
  double lastLivePushSec_ = 0.0;
  std::vector<std::string> outboundPayloads_;
  bool pendingEditReq_ = false;
  bool pendingEditVal_ = false;
  Microsoft::WRL::ComPtr<ID2D1SolidColorBrush> editBrush_;
  Microsoft::WRL::ComPtr<ID2D1StrokeStyle> dashedStroke_;
  Microsoft::WRL::ComPtr<IDWriteTextFormat> tipFmt_;
  Microsoft::WRL::ComPtr<IDWriteTextFormat> dimFmt_;
};

}  // namespace suite::native
