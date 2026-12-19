#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include "suite/design_tokens.hpp"
#include "suite/json_lite.hpp"
#include "suite/theme_palette.hpp"

namespace suite {

struct HudKeyCell {
  std::string code;
  std::string label;
  float w = 42.0f;
  float fontSize = 13.5f;
  bool isSpace = false;
  bool isSpacer = false;
};

struct InputHudConfig {
  std::string layout = "wasd-minimal";
  std::string theme = "cyber-outline";
  std::string accent = "#38bdf8";
  std::string pressColor = "#07101d";
  std::string pressBg = "#ffffff";
  int scale = 90;
  int keyboardScale = 100;
  int mouseScale = 100;
  int slant = 10;
  int mouseGap = 20;
  float borderWidth = 1.5f;
  int glow = 70;
  int overallOpacity = 100;
  int idleOpacity = 25;
  int idleDelayMs = 3000;
  int idleFill = 8;
  int mouseBodyOpacity = 50;
  bool showMouse = true;
  bool showMove = false;
  int moveSensitivity = 100;
  bool showApm = false;
  bool bpmSync = false;
  bool holdDeepen = true;
  int fadeMs = 75;
};

enum class InputHudPart { Both, KeyboardOnly, MouseOnly };

struct HudGeometry {
  float vw = 360.0f;
  float vh = 180.0f;
  float scaledW = 324.0f;
  float scaledH = 162.0f;
  float totalScale = 0.9f;
  float kbdW = 0.0f;
  float kbdH = 0.0f;
  float kbdCx = 0.0f;
  float mouseW = 0.0f;
  float mouseH = 0.0f;
  float mouseCx = 0.0f;
  float midY = 0.0f;
  float ks = 1.0f;
  float ms = 1.0f;
  float mouseScale = 1.0f;
  float halfSkew = 0.0f;
  float apmHeight = 0.0f;
  bool showKeyboard = true;
  bool showMouse = true;
};

inline const std::vector<std::vector<HudKeyCell>>& GetHudLayoutRows(std::string_view layoutName) {
  constexpr float kU = design::kKeyUnit;
  constexpr float kG = design::kKeyGap;
  constexpr float kWMod = design::kModWidth;

  auto spacer = [](float w) { return HudKeyCell{"", "", w, 13.5f, false, true}; };
  auto key = [](const char* c, const char* lbl, float w = 42.0f, float fs = 13.5f, bool space = false) {
    return HudKeyCell{c, lbl, w, fs, space, false};
  };

  static const std::vector<std::vector<HudKeyCell>> kWasdMinimal = {
      {spacer(kWMod), key("Q", "Q"), key("W", "W"), key("E", "E")},
      {key("LSHIFT", "SHIFT", kWMod, 11.5f), key("A", "A"), key("S", "S"), key("D", "D")},
      {key("LCTRL", "CTRL", kWMod, 11.5f), key("SPACE", "", kU * 3.0f + kG * 2.0f, 13.5f, true)},
  };
  static const std::vector<std::vector<HudKeyCell>> kUltraSlim = {
      {key("LSHIFT", "SHIFT", kWMod, 11.5f), key("Q", "Q"), key("W", "W"), key("E", "E")},
      {key("LCTRL", "CTRL", kWMod, 11.5f), key("A", "A"), key("S", "S"), key("D", "D")},
  };
  static const std::vector<std::vector<HudKeyCell>> kOwCombat = {
      {spacer(kWMod), key("1", "1"), key("2", "2"), key("3", "3"), key("V", "V")},
      {key("TAB", "TAB", kWMod, 11.5f), key("Q", "Q"), key("W", "W"), key("E", "E"), key("R", "R")},
      {key("LSHIFT", "SHIFT", kWMod, 11.5f), key("A", "A"), key("S", "S"), key("D", "D"), key("F", "F")},
      {key("LCTRL", "CTRL", kWMod, 11.5f), key("LALT", "ALT", kU, 11.5f), key("SPACE", "", kU * 2.0f + kG, 13.5f, true), key("C", "C")},
  };
  static const std::vector<std::vector<HudKeyCell>> kMobaSkill = {
      {spacer(kWMod), key("1", "1"), key("2", "2"), key("3", "3"), key("4", "4")},
      {spacer(kWMod), key("Q", "Q"), key("W", "W"), key("E", "E"), key("R", "R")},
      {key("LSHIFT", "SHIFT", kWMod, 11.5f), key("D", "D"), key("F", "F"), key("SPACE", "", kU * 2.0f + kG, 13.5f, true)},
  };

  if (layoutName == "ultra-slim") return kUltraSlim;
  if (layoutName == "ow-combat") return kOwCombat;
  if (layoutName == "moba-skill") return kMobaSkill;
  return kWasdMinimal;  // "wasd-minimal" and "compact-keys" share identical key rows
}

class InputHudModel {
 public:
  static constexpr float kUnitW = design::kKeyUnit;
  static constexpr float kKeyH = design::kKeyHeight;
  static constexpr float kKeyGap = design::kKeyGap;

  void ApplyConfigJson(const JsonValue& raw) {
    const JsonValue* src = &raw;
    if (raw.GetString("type") == "input_config") {
      if (const JsonValue* c = raw.Find("config")) src = c;
    }
    if (!src->IsObject()) return;

    auto sLayout = src->GetString("layout", cfg_.layout);
    if (sLayout == "wasd-minimal" || sLayout == "ultra-slim" || sLayout == "ow-combat" ||
        sLayout == "moba-skill" || sLayout == "compact-keys") {
      cfg_.layout = sLayout;
    }
    auto sTheme = src->GetString("theme", cfg_.theme);
    if (sTheme == "cyber-outline" || sTheme == "neon-purple" || sTheme == "yt-red" ||
        sTheme == "val-cyan" || sTheme == "glass-dark") {
      cfg_.theme = sTheme;
    }
    auto accent = src->GetString("accent", cfg_.accent);
    if (IsValidHex6(accent)) cfg_.accent = accent;
    auto pressColor = src->GetString("pressColor", cfg_.pressColor);
    if (IsValidHex6(pressColor)) cfg_.pressColor = pressColor;
    auto pressBg = src->GetString("pressBg", cfg_.pressBg);
    if (IsValidHex6(pressBg)) cfg_.pressBg = pressBg;

    cfg_.scale = std::clamp(src->GetInt("scale", cfg_.scale), 50, 200);
    cfg_.keyboardScale = std::clamp(src->GetInt("keyboardScale", cfg_.keyboardScale), 50, 200);
    cfg_.mouseScale = std::clamp(src->GetInt("mouseScale", cfg_.mouseScale), 50, 200);
    cfg_.slant = std::clamp(src->GetInt("slant", cfg_.slant), 0, 18);
    cfg_.mouseGap = std::clamp(src->GetInt("mouseGap", cfg_.mouseGap), 0, 180);
    double bw = std::clamp(src->GetDouble("borderWidth", cfg_.borderWidth), 1.0, 6.0);
    cfg_.borderWidth = static_cast<float>(std::round(bw * 2.0) / 2.0);
    cfg_.glow = std::clamp(src->GetInt("glow", cfg_.glow), 0, 100);
    cfg_.overallOpacity = std::clamp(src->GetInt("overallOpacity", cfg_.overallOpacity), 15, 100);
    cfg_.idleOpacity = std::clamp(src->GetInt("idleOpacity", cfg_.idleOpacity), 0, 100);
    cfg_.idleDelayMs = std::clamp(src->GetInt("idleDelayMs", cfg_.idleDelayMs), 0, 15000);
    cfg_.idleFill = std::clamp(src->GetInt("idleFill", cfg_.idleFill), 0, 85);
    cfg_.mouseBodyOpacity = std::clamp(src->GetInt("mouseBodyOpacity", cfg_.mouseBodyOpacity), 0, design::kMouseBodyMaxOpacity);
    cfg_.showMouse = src->GetBool("showMouse", cfg_.showMouse);
    cfg_.showMove = src->GetBool("showMove", cfg_.showMove);
    cfg_.moveSensitivity = std::clamp(src->GetInt("moveSensitivity", cfg_.moveSensitivity), 20, 300);
    cfg_.showApm = src->GetBool("showApm", cfg_.showApm);
    cfg_.bpmSync = src->GetBool("bpmSync", cfg_.bpmSync);
    cfg_.holdDeepen = src->GetBool("holdDeepen", cfg_.holdDeepen);
    cfg_.fadeMs = std::clamp(src->GetInt("fadeMs", cfg_.fadeMs), 0, 350);
  }

  void ApplyInputStateJson(const JsonValue& msg, double nowSec) {
    const JsonValue* src = (msg.GetString("type") == "input_status" && msg.Find("status"))
                               ? msg.Find("status")
                               : &msg;
    const JsonValue* keys = src->Find("activeCodes");
    if (!keys || !keys->IsArray()) {
      keys = src->Find("activeKeys");
    }
    if (keys && keys->IsArray()) {
      std::unordered_set<std::string> nextActive;
      for (const auto& item : keys->arrVal) {
        if (item.IsString()) nextActive.insert(item.strVal);
      }
      for (const auto& prev : activeCodes_) {
        if (nextActive.find(prev) == nextActive.end()) {
          auto pit = pressedAt_.find(prev);
          lastHoldSec_[prev] = (pit != pressedAt_.end()) ? std::max(0.0, nowSec - pit->second) : 0.0;
          releasedAt_[prev] = nowSec;
        }
      }
      for (const auto& cur : nextActive) {
        if (activeCodes_.find(cur) == activeCodes_.end()) {
          pressedAt_[cur] = nowSec;
          lastHoldSec_.erase(cur);
        }
        excitedUntil_[cur] = nowSec + HoldSeconds();
      }
      activeCodes_ = std::move(nextActive);
    }
    if (src->Has("kps")) kps_ = std::max(0, src->GetInt("kps", kps_));
    if (src->Has("apm")) apm_ = std::max(0, src->GetInt("apm", apm_));
  }

  void ApplyInputEventJson(const JsonValue& msg, double nowSec) {
    if (msg.Has("kps")) kps_ = std::max(0, msg.GetInt("kps", kps_));
    if (msg.Has("apm")) apm_ = std::max(0, msg.GetInt("apm", apm_));

    std::string msgType = msg.GetString("type");
    std::string kind = msg.GetString("kind");
    std::string code = msg.GetString("code");

    if (msgType == "input_clear" || msgType == "clear_all" || kind == "clear_all") {
      for (const auto& c : activeCodes_) {
        auto pit = pressedAt_.find(c);
        lastHoldSec_[c] = (pit != pressedAt_.end()) ? std::max(0.0, nowSec - pit->second) : 0.0;
        releasedAt_[c] = nowSec;
      }
      activeCodes_.clear();
      return;
    }

    if (msgType == "input_move" || kind == "mouse_move") {
      double dx = msg.GetDouble("dx", 0.0);
      double dy = msg.GetDouble("dy", 0.0);
      double sens = static_cast<double>(cfg_.moveSensitivity) / 100.0;
      float targetX = std::clamp(static_cast<float>(dx * 0.45 * sens), -13.0f, 13.0f);
      float targetY = std::clamp(static_cast<float>(dy * 0.45 * sens), -13.0f, 13.0f);
      moveDotX_ = targetX;
      moveDotY_ = targetY;
      moveTrailX_[moveTrailHead_] = targetX;
      moveTrailY_[moveTrailHead_] = targetY;
      moveTrailHead_ = (moveTrailHead_ + 1) % kMoveTrailCap;
      if (moveTrailCount_ < kMoveTrailCap) ++moveTrailCount_;
      moveHoldUntil_ = nowSec + 0.16;
      double speed = std::hypot(dx, dy) * sens;
      if (speed >= 6.0) {
        excitedUntil_["MOUSE_BODY"] = nowSec + HoldSeconds();
      }
      return;
    }

    if (kind == "wheel" || kind == "mouse_wheel" || code == "WHEEL_UP" || code == "WHEEL_DOWN") {
      std::string dir = msg.GetString("dir");
      double delta = msg.GetDouble("delta", 0.0);
      if (code == "WHEEL_UP" || dir == "up" || delta > 0.0) {
        wheelUpUntil_ = nowSec + 0.16;
      } else if (code == "WHEEL_DOWN" || dir == "down" || delta < 0.0) {
        wheelDownUntil_ = nowSec + 0.16;
      }
      excitedUntil_["MOUSE3"] = nowSec + HoldSeconds();
      excitedUntil_["MOUSE_BODY"] = nowSec + HoldSeconds();
      return;
    }

    if (kind == "key" || kind == "mouse" || kind == "mouse_btn" || (!code.empty() && msgType == "input_event")) {
      bool hasState = false;
      bool isDown = false;
      if (msg.Has("down")) {
        hasState = true;
        isDown = msg.GetBool("down", false);
      } else if (msg.Has("state")) {
        std::string state = msg.GetString("state");
        if (state == "down" || state == "up") {
          hasState = true;
          isDown = (state == "down");
        }
      }
      if (!hasState || code.empty()) return;

      bool isMouse = (kind == "mouse" || kind == "mouse_btn" || code.rfind("MOUSE", 0) == 0);
      if (isDown) {
        if (activeCodes_.find(code) == activeCodes_.end()) {
          pressedAt_[code] = nowSec;
          lastHoldSec_.erase(code);
        }
        activeCodes_.insert(code);
        excitedUntil_[code] = nowSec + HoldSeconds();
        if (isMouse) {
          excitedUntil_["MOUSE_BODY"] = nowSec + HoldSeconds();
        }
      } else {
        if (activeCodes_.find(code) != activeCodes_.end()) {
          auto pit = pressedAt_.find(code);
          lastHoldSec_[code] = (pit != pressedAt_.end()) ? std::max(0.0, nowSec - pit->second) : 0.0;
        }
        activeCodes_.erase(code);
        releasedAt_[code] = nowSec;
        excitedUntil_[code] = nowSec + HoldSeconds();
        if (isMouse) {
          excitedUntil_["MOUSE_BODY"] = nowSec + HoldSeconds();
        }
      }
    }
  }

  void SetActiveForDemo(const std::vector<std::string>& codes, int demoKps, int demoApm, double nowSec) {
    activeCodes_.clear();
    for (const auto& c : codes) {
      activeCodes_.insert(c);
      pressedAt_[c] = nowSec;
      excitedUntil_[c] = nowSec + HoldSeconds();
    }
    if (!codes.empty()) {
      excitedUntil_["MOUSE_BODY"] = nowSec + HoldSeconds();
    }
    kps_ = demoKps;
    apm_ = demoApm;
  }

  bool Tick(double nowSec) {
    double tickDt = (lastTickSec_ > 0.0) ? std::clamp(nowSec - lastTickSec_, 0.0, 0.08) : (1.0 / 60.0);
    lastTickSec_ = nowSec;
    bool animating = !activeCodes_.empty();
    if (nowSec < wheelUpUntil_ || nowSec < wheelDownUntil_) {
      animating = true;
    }
    if (nowSec >= moveHoldUntil_ && (std::fabs(moveDotX_) > 0.15f || std::fabs(moveDotY_) > 0.15f)) {
      float decay = std::pow(0.80f, static_cast<float>(tickDt * 60.0));
      moveDotX_ *= decay;
      moveDotY_ *= decay;
      for (size_t i = 0; i < kMoveTrailCap; ++i) {
        moveTrailX_[i] *= decay;
        moveTrailY_[i] *= decay;
      }
      if (std::fabs(moveDotX_) <= 0.15f && std::fabs(moveDotY_) <= 0.15f) {
        moveDotX_ = 0.0f;
        moveDotY_ = 0.0f;
        moveTrailCount_ = 0;
        moveTrailHead_ = 0;
        moveTrailX_.fill(0.0f);
        moveTrailY_.fill(0.0f);
      }
      animating = true;
    } else if (nowSec < moveHoldUntil_) {
      animating = true;
    }
    double decaySec = DecayDurationSec();
    double fadeSec = static_cast<double>(cfg_.fadeMs) / 1000.0;
    for (const auto& kv : excitedUntil_) {
      if (nowSec <= kv.second + decaySec + 0.05) {
        animating = true;
        break;
      }
    }
    if (!animating) {
      for (const auto& kv : pressedAt_) {
        double dt = nowSec - kv.second;
        if (dt >= 0.0 && dt <= 0.36) {
          animating = true;
          break;
        }
      }
    }
    if (!animating) {
      double relWindow = std::max(0.20, fadeSec + 0.05);
      for (const auto& kv : releasedAt_) {
        double dt = nowSec - kv.second;
        if (dt >= 0.0 && dt <= relWindow) {
          animating = true;
          break;
        }
      }
    }
    return animating;
  }

  HudGeometry Measure(InputHudPart part = InputHudPart::Both) const {
    const auto& rows = GetHudLayoutRows(cfg_.layout);
    float rad = static_cast<float>(cfg_.slant) * 3.14159265f / 180.0f;
    float halfSkew = 0.5f * kKeyH * std::tan(rad);

    float kbdW = 0.0f;
    for (const auto& row : rows) {
      float sum = 0.0f;
      for (size_t i = 0; i < row.size(); ++i) {
        sum += row[i].w;
        if (i > 0) sum += kKeyGap;
      }
      kbdW = std::max(kbdW, sum);
    }
    float kbdH = static_cast<float>(rows.size()) * kKeyH +
                 static_cast<float>(rows.empty() ? 0 : rows.size() - 1) * kKeyGap;

    bool showKeyboard = (part != InputHudPart::MouseOnly);
    bool showMouse = (part == InputHudPart::MouseOnly)
                         ? true
                         : ((part == InputHudPart::Both) && (cfg_.layout != "compact-keys") && cfg_.showMouse);
    float ks = static_cast<float>(cfg_.keyboardScale) / 100.0f;
    float ms = static_cast<float>(cfg_.mouseScale) / 100.0f;
    float mouseH = rows.size() <= 2 ? 98.0f : 118.0f;
    float mouseW = std::round((mouseH / 162.0f) * 112.0f);
    float mouseGap = static_cast<float>(cfg_.mouseGap);
    float skewBleed = std::ceil(halfSkew) + 2.0f;

    float kbdHalfSpan = (kbdW * 0.5f + skewBleed) * ks;
    float mouseHalfSpan = (mouseW * 0.5f) * ms;
    float totalScale = static_cast<float>(cfg_.scale) / 100.0f;

    HudGeometry g;
    if (part == InputHudPart::KeyboardOnly) {
      float padX = std::ceil(14.0f * std::max(1.0f, ks));
      float padY = std::ceil(14.0f * std::max(1.0f, ks));
      float contentH = kbdH * ks;
      g.kbdCx = padX + kbdHalfSpan;
      g.midY = padY + contentH * 0.5f;
      g.vw = std::ceil(padX * 2.0f + kbdHalfSpan * 2.0f);
      g.vh = std::ceil(padY * 2.0f + contentH);
      g.apmHeight = cfg_.showApm ? 32.0f : 0.0f;
    } else if (part == InputHudPart::MouseOnly) {
      float padX = std::ceil(14.0f * std::max(1.0f, ms));
      float padY = std::ceil(14.0f * std::max(1.0f, ms));
      float contentH = mouseH * ms;
      g.mouseCx = padX + mouseHalfSpan;
      g.midY = padY + contentH * 0.5f;
      g.vw = std::ceil(padX * 2.0f + mouseHalfSpan * 2.0f);
      g.vh = std::ceil(padY * 2.0f + contentH);
      g.apmHeight = 0.0f;
    } else {
      float padLeft = std::ceil(24.0f * std::max(1.0f, ks));
      float padRight = std::ceil(24.0f * std::max(1.0f, showMouse ? ms : ks));
      float padY = std::ceil(24.0f * std::max(1.0f, showMouse ? std::max(ks, ms) : ks));
      float contentH = std::max(kbdH * ks, showMouse ? mouseH * ms : 0.0f);
      g.kbdCx = padLeft + kbdHalfSpan;
      g.midY = padY + contentH * 0.5f;
      g.mouseCx = g.kbdCx + kbdHalfSpan + mouseGap + mouseHalfSpan;
      g.vw = std::ceil(padLeft + kbdHalfSpan * 2.0f + (showMouse ? mouseGap + mouseHalfSpan * 2.0f : 0.0f) + padRight);
      g.vh = std::ceil(padY * 2.0f + contentH);
      g.apmHeight = cfg_.showApm ? 32.0f : 0.0f;
    }

    g.totalScale = totalScale;
    g.scaledW = std::round(g.vw * g.totalScale);
    g.scaledH = std::round(g.vh * g.totalScale + g.apmHeight);
    g.kbdW = kbdW;
    g.kbdH = kbdH;
    g.mouseW = mouseW;
    g.mouseH = mouseH;
    g.ks = ks;
    g.ms = ms;
    g.mouseScale = (mouseH / 162.0f) * ms;
    g.halfSkew = halfSkew;
    g.showKeyboard = showKeyboard;
    g.showMouse = showMouse;
    return g;
  }

  bool IsActive(const std::string& code) const {
    return activeCodes_.find(code) != activeCodes_.end();
  }

  float PressFlash(const std::string& code, double nowSec) const {
    if (IsActive(code)) return 1.0f;
    if (cfg_.fadeMs <= 0) return 0.0f;
    auto it = releasedAt_.find(code);
    if (it == releasedAt_.end()) return 0.0f;
    double elapsed = std::max(0.0, nowSec - it->second);
    double fadeSec = static_cast<double>(cfg_.fadeMs) / 1000.0;
    if (elapsed >= fadeSec) return 0.0f;
    return static_cast<float>(1.0 - (elapsed / fadeSec));
  }

  float PressImpact(const std::string& code, double nowSec) const {
    auto it = pressedAt_.find(code);
    if (it == pressedAt_.end()) return -1.0f;
    double dt = nowSec - it->second;
    if (dt < 0.0 || dt >= 0.34) return -1.0f;
    return static_cast<float>(dt / 0.34);
  }

  double PressedAt(const std::string& code) const {
    auto it = pressedAt_.find(code);
    return it == pressedAt_.end() ? -1.0 : it->second;
  }

  float HoldDepth(const std::string& code, double nowSec) const {
    if (!cfg_.holdDeepen) return 0.0f;
    double holdSec = 0.0;
    if (IsActive(code)) {
      auto it = pressedAt_.find(code);
      if (it == pressedAt_.end()) return 0.0f;
      holdSec = std::max(0.0, nowSec - it->second);
    } else {
      auto it = lastHoldSec_.find(code);
      if (it == lastHoldSec_.end()) return 0.0f;
      holdSec = it->second;
    }
    double eff = std::max(0.0, holdSec - 0.025);
    return std::clamp(static_cast<float>(1.0 - std::exp(-eff / 0.36)), 0.0f, 1.0f);
  }

  float ReleaseRebound(const std::string& code, double nowSec) const {
    if (IsActive(code)) return -1.0f;
    auto it = releasedAt_.find(code);
    if (it == releasedAt_.end()) return -1.0f;
    double dt = nowSec - it->second;
    if (dt < 0.0 || dt >= 0.18) return -1.0f;
    return static_cast<float>(dt / 0.18);
  }

  float ComputeElementOpacity(const std::string& code, double nowSec) const {
    float master = static_cast<float>(cfg_.overallOpacity) / 100.0f;
    float idleFloor = static_cast<float>(cfg_.idleOpacity) / 100.0f;
    float bodyCap = static_cast<float>(cfg_.mouseBodyOpacity) / 100.0f;
    bool isBody = (code == "MOUSE_BODY");

    float excitedLevel = isBody ? bodyCap : 1.0f;
    float idleLevel = isBody ? std::min(idleFloor, bodyCap) : idleFloor;

    float local = idleLevel;
    if (!isBody && IsActive(code)) {
      local = excitedLevel;
    } else {
      auto it = excitedUntil_.find(code);
      if (it != excitedUntil_.end()) {
        if (nowSec <= it->second) {
          local = excitedLevel;
        } else {
          double decaySec = DecayDurationSec();
          double dt = nowSec - it->second;
          if (dt < decaySec) {
            float t = static_cast<float>(dt / decaySec);
            // Smooth ease matching CSS cubic-bezier(0.32, 0.14, 0.48, 0.96)
            float eased = t * t * (3.0f - 2.0f * t);
            local = excitedLevel + (idleLevel - excitedLevel) * eased;
          }
        }
      }
    }
    return std::clamp(local * master, 0.0f, 1.0f);
  }

  bool IsWheelUpActive(double nowSec) const { return nowSec < wheelUpUntil_; }
  bool IsWheelDownActive(double nowSec) const { return nowSec < wheelDownUntil_; }
  float MoveDotX() const { return moveDotX_; }
  float MoveDotY() const { return moveDotY_; }
  size_t MoveTrailCount() const { return moveTrailCount_; }
  float MoveTrailX(size_t oldestIdx) const {
    if (moveTrailCount_ == 0 || oldestIdx >= moveTrailCount_) return 0.0f;
    size_t start = (moveTrailHead_ + kMoveTrailCap - moveTrailCount_) % kMoveTrailCap;
    return moveTrailX_[(start + oldestIdx) % kMoveTrailCap];
  }
  float MoveTrailY(size_t oldestIdx) const {
    if (moveTrailCount_ == 0 || oldestIdx >= moveTrailCount_) return 0.0f;
    size_t start = (moveTrailHead_ + kMoveTrailCap - moveTrailCount_) % kMoveTrailCap;
    return moveTrailY_[(start + oldestIdx) % kMoveTrailCap];
  }
  int Kps() const { return kps_; }
  int Apm() const { return apm_; }
  const InputHudConfig& Config() const { return cfg_; }

 private:
  double HoldSeconds() const { return 0.080; }
  double DecayDurationSec() const { return std::max(0.28, static_cast<double>(cfg_.idleDelayMs) / 1000.0); }

  InputHudConfig cfg_;
  std::unordered_set<std::string> activeCodes_;
  std::unordered_map<std::string, double> pressedAt_;
  std::unordered_map<std::string, double> releasedAt_;
  std::unordered_map<std::string, double> lastHoldSec_;
  std::unordered_map<std::string, double> excitedUntil_;
  double wheelUpUntil_ = 0.0;
  double wheelDownUntil_ = 0.0;
  double moveHoldUntil_ = 0.0;
  double lastTickSec_ = 0.0;
  float moveDotX_ = 0.0f;
  float moveDotY_ = 0.0f;
  static constexpr size_t kMoveTrailCap = 6;
  std::array<float, kMoveTrailCap> moveTrailX_{};
  std::array<float, kMoveTrailCap> moveTrailY_{};
  size_t moveTrailHead_ = 0;
  size_t moveTrailCount_ = 0;
  int kps_ = 0;
  int apm_ = 0;
};

}  // namespace suite
