#pragma once

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <sstream>
#include <string>
#include <string_view>
#include <vector>

#include "suite/json_lite.hpp"

namespace suite {

struct StageWidgetSlot {
  std::string id;
  bool enabled = true;
  float x = 40.0f;
  float y = 40.0f;
  float scale = 1.0f;
  float scaleX = 1.0f;
  float scaleY = 1.0f;
  int zIndex = 10;
  bool locked = false;
};

struct StageWidgetRect {
  std::string id;
  float x = 0.0f;
  float y = 0.0f;
  float w = 0.0f;
  float h = 0.0f;
  int zIndex = 0;
  bool enabled = true;
  bool locked = false;
};

struct StageConfig {
  int canvasW = 1920;
  int canvasH = 1080;
  bool editMode = false;
  bool showSafeZones = false;
  bool autoLaunchNative = false;
  std::vector<StageWidgetSlot> widgets;
};

inline StageConfig DefaultStageConfig() {
  StageConfig c;
  c.widgets = {
      {"pulse", true, 40.0f, 820.0f, 1.0f, 1.0f, 1.0f, 20, false},
      {"input-kbd", true, 560.0f, 830.0f, 1.0f, 1.0f, 1.0f, 30, false},
      {"input-mouse", true, 830.0f, 830.0f, 1.0f, 1.0f, 1.0f, 31, false},
      {"cam-main", false, 0.0f, 40.0f, 1.0f, 1.0f, 1.0f, 10, false},
      {"cam-hand", true, 1480.0f, 670.0f, 1.0f, 1.0f, 1.0f, 15, false},
      {"gear", true, 1520.0f, 40.0f, 1.0f, 1.0f, 1.0f, 25, false},
  };
  return c;
}

class StageModel {
 public:
  static constexpr float kEdgeBleed = 120.0f;
  static constexpr float kMinVisible = 24.0f;

  StageModel() : cfg_(DefaultStageConfig()) {}

  void ApplyConfigJson(const JsonValue& raw) {
    const JsonValue* src = &raw;
    if (raw.GetString("type") == "stage_config") {
      if (const JsonValue* c = raw.Find("config")) src = c;
    }
    if (!src->IsObject()) return;
    cfg_.canvasW = std::clamp(src->GetInt("canvasW", cfg_.canvasW), 640, 3840);
    cfg_.canvasH = std::clamp(src->GetInt("canvasH", cfg_.canvasH), 360, 2160);
    cfg_.editMode = src->GetBool("editMode", cfg_.editMode);
    cfg_.showSafeZones = src->GetBool("showSafeZones", cfg_.showSafeZones);
    cfg_.autoLaunchNative = src->GetBool("autoLaunchNative", cfg_.autoLaunchNative);

    if (const JsonValue* wObj = src->Find("widgets"); wObj && wObj->IsObject()) {
      const JsonValue* legacyInput = wObj->Find("input");
      double maxX = std::max(0.0, static_cast<double>(cfg_.canvasW) - kMinVisible);
      double maxY = std::max(0.0, static_cast<double>(cfg_.canvasH) - kMinVisible);
      auto applySlotItem = [&](StageWidgetSlot& slot, const JsonValue* item, float dxOffset, int dzOffset) {
        if (!item || !item->IsObject()) return;
        slot.enabled = item->GetBool("enabled", slot.enabled);
        double rx = item->GetDouble("x", slot.x) + dxOffset;
        double ry = item->GetDouble("y", slot.y);
        slot.x = static_cast<float>(std::clamp(rx, -static_cast<double>(kEdgeBleed), maxX));
        slot.y = static_cast<float>(std::clamp(ry, -static_cast<double>(kEdgeBleed), maxY));
        if (item->Has("scaleX") || item->Has("scaleY")) {
          double baseS = item->GetDouble("scale", slot.scale);
          slot.scaleX = static_cast<float>(std::clamp(item->GetDouble("scaleX", baseS), 0.25, 3.0));
          slot.scaleY = static_cast<float>(std::clamp(item->GetDouble("scaleY", baseS), 0.25, 3.0));
          slot.scale = 0.5f * (slot.scaleX + slot.scaleY);
        } else if (item->Has("scale")) {
          float s = static_cast<float>(std::clamp(item->GetDouble("scale", slot.scale), 0.25, 3.0));
          slot.scale = s;
          slot.scaleX = s;
          slot.scaleY = s;
        }
        slot.zIndex = std::clamp(item->GetInt("zIndex", slot.zIndex) + dzOffset, 0, 100);
        slot.locked = item->GetBool("locked", slot.locked);
      };

      for (auto& slot : cfg_.widgets) {
        const JsonValue* item = wObj->Find(slot.id);
        if (item && item->IsObject()) {
          applySlotItem(slot, item, 0.0f, 0);
        } else if (legacyInput && legacyInput->IsObject()) {
          if (slot.id == "input-kbd") {
            applySlotItem(slot, legacyInput, 0.0f, 0);
          } else if (slot.id == "input-mouse") {
            applySlotItem(slot, legacyInput, 280.0f, 1);
          }
        }
      }
    }
  }

  StageWidgetSlot* FindWidget(std::string_view id) {
    for (auto& w : cfg_.widgets) {
      if (w.id == id) return &w;
    }
    return nullptr;
  }

  const StageWidgetSlot* FindWidget(std::string_view id) const {
    for (const auto& w : cfg_.widgets) {
      if (w.id == id) return &w;
    }
    return nullptr;
  }

  static std::string HitTestWidget(
      float px,
      float py,
      const std::vector<StageWidgetRect>& rects,
      bool includeLocked = false) {
    std::string bestId;
    int bestZ = -1;
    for (const auto& r : rects) {
      if (!r.enabled || (!includeLocked && r.locked)) continue;
      if (px >= r.x && px <= r.x + r.w && py >= r.y && py <= r.y + r.h) {
        if (r.zIndex >= bestZ) {
          bestZ = r.zIndex;
          bestId = r.id;
        }
      }
    }
    return bestId;
  }

  static float SnapCoordinate(
      float pos,
      float size,
      float canvasSize,
      const std::vector<float>& guides,
      float threshold = 10.0f) {
    float best = pos;
    float bestDist = threshold + 0.001f;
    auto trySnap = [&](float candidate, float dist) {
      if (dist < bestDist) {
        bestDist = dist;
        best = candidate;
      }
    };
    trySnap(0.0f, std::fabs(pos));
    trySnap(canvasSize - size, std::fabs((pos + size) - canvasSize));
    for (float g : guides) {
      trySnap(g, std::fabs(pos - g));
      trySnap(g - size, std::fabs((pos + size) - g));
    }
    return std::clamp(best, -kEdgeBleed, std::max(0.0f, canvasSize - kMinVisible));
  }

  static void ClampWidget(StageWidgetSlot& slot, float /*w*/, float /*h*/, int canvasW, int canvasH) {
    float maxX = std::max(0.0f, static_cast<float>(canvasW) - kMinVisible);
    float maxY = std::max(0.0f, static_cast<float>(canvasH) - kMinVisible);
    slot.x = std::round(std::clamp(slot.x, -kEdgeBleed, maxX));
    slot.y = std::round(std::clamp(slot.y, -kEdgeBleed, maxY));
  }

  std::string SerializeStageConfigMessage(std::string_view editorId = "native-overlay") const {
    auto round2 = [](float v) -> float {
      return std::round(std::clamp(v, 0.25f, 3.0f) * 100.0f) / 100.0f;
    };
    std::ostringstream oss;
    oss << "{\"type\":\"stage_config\",\"config\":{"
        << "\"canvasW\":" << cfg_.canvasW
        << ",\"canvasH\":" << cfg_.canvasH
        << ",\"editMode\":" << (cfg_.editMode ? "true" : "false")
        << ",\"showSafeZones\":" << (cfg_.showSafeZones ? "true" : "false")
        << ",\"autoLaunchNative\":" << (cfg_.autoLaunchNative ? "true" : "false")
        << ",\"editorId\":\"" << JsonEscape(editorId) << "\""
        << ",\"widgets\":{";
    for (size_t i = 0; i < cfg_.widgets.size(); ++i) {
      const auto& w = cfg_.widgets[i];
      if (i > 0) oss << ",";
      oss << "\"" << JsonEscape(w.id) << "\":{"
          << "\"enabled\":" << (w.enabled ? "true" : "false")
          << ",\"x\":" << static_cast<int>(std::round(w.x))
          << ",\"y\":" << static_cast<int>(std::round(w.y))
          << ",\"scale\":" << round2(w.scale)
          << ",\"scaleX\":" << round2(w.scaleX)
          << ",\"scaleY\":" << round2(w.scaleY)
          << ",\"zIndex\":" << w.zIndex
          << ",\"locked\":" << (w.locked ? "true" : "false")
          << "}";
    }
    oss << "}}}";
    return oss.str();
  }

  StageConfig& MutableConfig() { return cfg_; }
  const StageConfig& Config() const { return cfg_; }

 private:
  StageConfig cfg_;
};

}  // namespace suite
