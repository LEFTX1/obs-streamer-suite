#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <string>

#include "suite/json_lite.hpp"
#include "suite/theme_palette.hpp"

namespace suite {

struct PulseStyleConfig {
  std::string theme = "neon";
  int scale = 100;
  int fontSize = 68;
  int bgAlpha = -1;
  bool zoneColor = true;
  std::string customColor = "#ff3b6b";
  int midBpm = 92;
  int highBpm = 105;
  bool showHeart = true;
  bool showEcg = true;
  bool showUnit = true;
  bool showMeta = true;
};

class PulseModel {
 public:
  static constexpr size_t kEcgSamples = 96;

  PulseModel() { ecg_.fill(0.0f); }

  void ApplySnapshotJson(const JsonValue& msg) {
    if (msg.Has("bpm") || msg.Has("heart_rate")) {
      int b = msg.Has("bpm") ? msg.GetInt("bpm", bpm_) : msg.GetInt("heart_rate", bpm_);
      bpm_ = std::clamp(b, 0, 260);
    }
    if (msg.Has("connected")) connected_ = msg.GetBool("connected", connected_);
    if (msg.Has("stale")) stale_ = msg.GetBool("stale", stale_);
    if (bpm_ <= 0) stale_ = true;
    if (msg.Has("device")) device_ = msg.GetString("device", device_);
  }

  void ApplyStyleJson(const JsonValue& msg) {
    const JsonValue* src = &msg;
    if (msg.GetString("type") == "style") {
      if (const JsonValue* s = msg.Find("style")) src = s;
    }
    if (!src->IsObject()) return;
    if (src->Has("theme")) style_.theme = src->GetString("theme", style_.theme);
    style_.scale = std::clamp(src->GetInt("scale", style_.scale), 50, 200);
    style_.fontSize = std::clamp(src->GetInt("fontSize", style_.fontSize), 36, 140);
    style_.bgAlpha = std::clamp(src->GetInt("bgAlpha", style_.bgAlpha), -1, 95);
    style_.zoneColor = src->GetBool("zoneColor", style_.zoneColor);
    auto cc = src->GetString("customColor", style_.customColor);
    if (IsValidHex6(cc)) style_.customColor = cc;
    style_.midBpm = std::clamp(src->GetInt("midBpm", style_.midBpm), 70, 135);
    style_.highBpm = std::max(style_.midBpm + 5, std::clamp(src->GetInt("highBpm", style_.highBpm), 80, 180));
    style_.showHeart = src->GetBool("showHeart", style_.showHeart);
    style_.showEcg = src->GetBool("showEcg", style_.showEcg);
    style_.showUnit = src->GetBool("showUnit", style_.showUnit);
    style_.showMeta = src->GetBool("showMeta", style_.showMeta);
  }

  void SetDemo(int bpm, bool stale = false) {
    bpm_ = std::clamp(bpm, 0, 260);
    connected_ = !stale && bpm_ > 0;
    stale_ = stale || bpm_ <= 0;
    device_ = "小米手环 9 Pro · 演示";
  }

  bool Tick(double nowSec) {
    if (lastTickSec_ <= 0.0) {
      lastTickSec_ = nowSec;
      return !stale_ && bpm_ > 0;
    }
    double dt = std::clamp(nowSec - lastTickSec_, 0.0, 0.25);
    lastTickSec_ = nowSec;

    if (stale_ || bpm_ <= 0) {
      beatBounce_ *= 0.85f;
      if (beatBounce_ < 0.01f) beatBounce_ = 0.0f;
      return beatBounce_ > 0.01f;
    }

    double beatsPerSec = static_cast<double>(std::clamp(bpm_, 40, 200)) / 60.0;
    double prevPhase = beatPhase_;
    beatPhase_ = std::fmod(beatPhase_ + dt * beatsPerSec, 1.0);
    if (beatPhase_ < prevPhase) {
      beatBounce_ = 1.0f;
    } else {
      beatBounce_ = std::max(0.0f, beatBounce_ - static_cast<float>(dt * 2.8));
    }

    // Advance ECG scroll at ~48 samples/sec
    sampleAccumSec_ += dt;
    while (sampleAccumSec_ >= (1.0 / 48.0)) {
      sampleAccumSec_ -= (1.0 / 48.0);
      double p = std::fmod(beatPhase_, 1.0);
      float v = 0.0f;
      // P-Q-R-S-T realistic ECG waveform
      if (p > 0.08 && p < 0.16) {
        v = 0.18f * std::sin(static_cast<float>((p - 0.08) / 0.08 * 3.14159));
      } else if (p >= 0.18 && p < 0.21) {
        v = -0.20f * static_cast<float>((p - 0.18) / 0.03);
      } else if (p >= 0.21 && p < 0.25) {
        float u = static_cast<float>((p - 0.21) / 0.04);
        v = (u < 0.5f) ? (-0.20f + 2.40f * u) : (1.00f - 2.65f * (u - 0.5f));
      } else if (p >= 0.25 && p < 0.29) {
        v = -0.32f * (1.0f - static_cast<float>((p - 0.25) / 0.04));
      } else if (p >= 0.36 && p < 0.50) {
        v = 0.26f * std::sin(static_cast<float>((p - 0.36) / 0.14 * 3.14159));
      }
      ecgHead_ = (ecgHead_ + 1) % kEcgSamples;
      ecg_[ecgHead_] = v;
    }
    return true;
  }

  HrVisuals Visuals() const {
    return ResolveHrTier(bpm_, style_.midBpm, style_.highBpm, stale_, style_.zoneColor, style_.customColor);
  }

  float EcgSampleAt(size_t idxFromOldest) const {
    size_t idx = (ecgHead_ + 1 + idxFromOldest) % kEcgSamples;
    return ecg_[idx];
  }

  int Bpm() const { return bpm_; }
  bool Connected() const { return connected_; }
  bool Stale() const { return stale_; }
  float BeatBounce() const { return beatBounce_; }
  const PulseStyleConfig& Style() const { return style_; }
  const std::string& Device() const { return device_; }

 private:
  PulseStyleConfig style_;
  int bpm_ = 0;
  bool connected_ = false;
  bool stale_ = true;
  std::string device_ = "小米手环 9 Pro";
  double lastTickSec_ = 0.0;
  double beatPhase_ = 0.0;
  double sampleAccumSec_ = 0.0;
  float beatBounce_ = 0.0f;
  std::array<float, kEcgSamples> ecg_{};
  size_t ecgHead_ = 0;
};

}  // namespace suite
