#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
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
  static constexpr size_t kEcgSamples = 192;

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
      return (!stale_ && bpm_ > 0) || style_.showHeart;
    }
    double dt = std::clamp(nowSec - lastTickSec_, 0.0, 0.1);
    lastTickSec_ = nowSec;

    bool liveActive = (!stale_ && bpm_ > 0);
    double targetBpm = liveActive ? static_cast<double>(std::clamp(bpm_, 40, 200)) : 64.0;
    smoothBpm_ += (targetBpm - smoothBpm_) * std::min(1.0, dt * 4.5);
    beatPhase_ = std::fmod(beatPhase_ + dt * (smoothBpm_ / 60.0), 1.0);

    double lub = std::exp(-std::pow(beatPhase_ - 0.24, 2.0) / 0.0025);
    double dub = 0.52 * std::exp(-std::pow(beatPhase_ - 0.42, 2.0) / 0.0038);
    beatPulse_ = static_cast<float>(std::clamp(lub + dub, 0.0, 1.25));
    beatBounce_ = std::clamp(beatPulse_, 0.0f, 1.0f);

    if (style_.showEcg) {
      sampleAccumSec_ = std::min(0.1, sampleAccumSec_ + dt);
      while (sampleAccumSec_ >= 0.016) {
        sampleAccumSec_ -= 0.016;
        float v = 0.0f;
        if (liveActive) {
          double p = beatPhase_;
          if (p > 0.08 && p < 0.16) {
            v = 0.16f * std::sin(static_cast<float>((p - 0.08) / 0.08 * 3.14159));
          } else if (p >= 0.20 && p < 0.23) {
            v = -0.22f * static_cast<float>((p - 0.20) / 0.03);
          } else if (p >= 0.23 && p < 0.26) {
            v = -0.22f + 1.18f * static_cast<float>((p - 0.23) / 0.03);
          } else if (p >= 0.26 && p < 0.295) {
            v = 0.96f - 1.30f * static_cast<float>((p - 0.26) / 0.035);
          } else if (p >= 0.295 && p < 0.33) {
            v = -0.34f * (1.0f - static_cast<float>((p - 0.295) / 0.035));
          } else if (p >= 0.42 && p < 0.56) {
            v = 0.26f * std::sin(static_cast<float>((p - 0.42) / 0.14 * 3.14159));
          }
        }
        if (std::fabs(v) < 0.001f) {
          ++ecgFlatFrames_;
        } else {
          ecgFlatFrames_ = 0;
        }
        if (liveActive || ecgFlatFrames_ <= static_cast<int>(kEcgSamples) + 2) {
          ecgHead_ = (ecgHead_ + 1) % kEcgSamples;
          ecg_[ecgHead_] = v;
          ++ecgRevision_;
        }
      }
    }
    return liveActive || style_.showHeart || ecgFlatFrames_ <= static_cast<int>(kEcgSamples);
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
  float BeatPulse() const { return beatPulse_; }
  double BeatPhase() const { return beatPhase_; }
  double SmoothBpm() const { return smoothBpm_; }
  const PulseStyleConfig& Style() const { return style_; }
  const std::string& Device() const { return device_; }
  uint64_t EcgRevision() const { return ecgRevision_; }

 private:
  PulseStyleConfig style_;
  int bpm_ = 0;
  bool connected_ = false;
  bool stale_ = true;
  std::string device_ = "小米手环 9 Pro";
  double lastTickSec_ = 0.0;
  double smoothBpm_ = 64.0;
  double beatPhase_ = 0.0;
  double sampleAccumSec_ = 0.0;
  float beatPulse_ = 0.0f;
  float beatBounce_ = 0.0f;
  int ecgFlatFrames_ = 0;
  std::array<float, kEcgSamples> ecg_{};
  size_t ecgHead_ = 0;
  uint64_t ecgRevision_ = 1;
};

}  // namespace suite
