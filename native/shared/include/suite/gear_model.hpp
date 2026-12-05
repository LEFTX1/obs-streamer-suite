#pragma once

#include <algorithm>
#include <cmath>
#include <string>
#include <string_view>
#include <vector>

#include "suite/json_lite.hpp"

namespace suite {

struct GameSensProfile {
  std::string id;
  std::string name;
  int dpi = 800;
  double sens = 0.30;
  double yaw = 0.07;  // degrees per count (VALORANT default 0.07, OW2 0.0066, CS2 0.022)
  std::string scopeNote;
  std::string crosshair;
};

struct PeripheralsInfo {
  std::string mouse = "毒蝰 Mini 有线";
  std::string keyboard = "醉鹿 G60";
  std::string mousepad = "国产剑匠零 20r";
  std::string headset;
  std::string monitor;
  std::string extra;
};

struct GearStatsInfo {
  bool showStats = false;
  int wins = 0;
  int losses = 0;
  bool showPeakHr = true;
  bool showPeakKps = true;
};

struct GearTickerLine {
  std::string tag;
  std::string text;
  std::string sub;
};

struct GearConfig {
  std::string displayMode = "ticker";  // "ticker" (transparent neon), "bare" (no accent chrome), "card" (full card)
  std::string activeGameId = "valorant";
  std::vector<GameSensProfile> games;
  PeripheralsInfo peripherals;
  GearStatsInfo stats;
  std::vector<std::string> pages = {"sens", "gear"};
  int intervalSec = 5;
  std::string theme = "cyber-outline";
  std::string accent = "#38bdf8";
  bool bpmSync = true;
  int opacity = 92;
  bool solidBg = false;
  int width = 360;
  int scale = 100;
};

inline double ComputeEdpi(int dpi, double sens) {
  if (dpi <= 0 || sens <= 0.0) return 0.0;
  return static_cast<double>(dpi) * sens;
}

inline double ComputeCm360(int dpi, double sens, double yaw) {
  if (dpi <= 0 || sens <= 0.0 || yaw <= 0.0) return 0.0;
  return (360.0 / (static_cast<double>(dpi) * sens * yaw)) * 2.54;
}

inline GearConfig DefaultGearConfig() {
  GearConfig cfg;
  cfg.activeGameId = "valorant";
  cfg.games = {
      {"valorant", "VALORANT", 800, 0.30, 0.07, "800 × 0.30", ""},
      {"ow2", "OVERWATCH 2", 800, 4.50, 0.0066, "全英雄通用", ""},
      {"cs2", "CS2", 800, 0.95, 0.022, "", ""},
  };
  cfg.peripherals = PeripheralsInfo{};
  cfg.pages = {"sens", "gear"};
  return cfg;
}

class GearModel {
 public:
  GearModel() : cfg_(DefaultGearConfig()) {}

  void ApplyConfigJson(const JsonValue& raw) {
    const JsonValue* src = &raw;
    if (raw.GetString("type") == "gear_config") {
      if (const JsonValue* c = raw.Find("config")) src = c;
    }
    if (!src->IsObject()) return;

    if (src->Has("displayMode")) {
      std::string dm = src->GetString("displayMode", cfg_.displayMode);
      if (dm == "ticker" || dm == "bare" || dm == "card") cfg_.displayMode = dm;
    }
    if (src->Has("activeGameId")) {
      std::string gid = src->GetString("activeGameId", cfg_.activeGameId);
      if (!gid.empty()) cfg_.activeGameId = gid;
    }
    if (const JsonValue* arr = src->Find("games"); arr && arr->IsArray() && !arr->arrVal.empty()) {
      std::vector<GameSensProfile> nextGames;
      for (const auto& item : arr->arrVal) {
        if (!item.IsObject()) continue;
        GameSensProfile g;
        g.id = item.GetString("id", "custom");
        g.name = item.GetString("name", "GAME");
        g.dpi = std::clamp(item.GetInt("dpi", 800), 100, 32000);
        g.sens = std::clamp(item.GetDouble("sens", 1.0), 0.01, 200.0);
        g.yaw = std::clamp(item.GetDouble("yaw", 0.022), 0.001, 1.0);
        g.scopeNote = item.GetString("scopeNote", "");
        g.crosshair = item.GetString("crosshair", "");
        nextGames.push_back(std::move(g));
      }
      if (!nextGames.empty()) cfg_.games = std::move(nextGames);
    }
    if (const JsonValue* p = src->Find("peripherals"); p && p->IsObject()) {
      cfg_.peripherals.mouse = p->GetString("mouse", cfg_.peripherals.mouse);
      cfg_.peripherals.keyboard = p->GetString("keyboard", cfg_.peripherals.keyboard);
      cfg_.peripherals.mousepad = p->GetString("mousepad", cfg_.peripherals.mousepad);
      cfg_.peripherals.headset = p->GetString("headset", cfg_.peripherals.headset);
      cfg_.peripherals.monitor = p->GetString("monitor", cfg_.peripherals.monitor);
      cfg_.peripherals.extra = p->GetString("extra", cfg_.peripherals.extra);
    }
    if (const JsonValue* st = src->Find("stats"); st && st->IsObject()) {
      cfg_.stats.showStats = st->GetBool("showStats", cfg_.stats.showStats);
      cfg_.stats.wins = std::clamp(st->GetInt("wins", cfg_.stats.wins), 0, 999);
      cfg_.stats.losses = std::clamp(st->GetInt("losses", cfg_.stats.losses), 0, 999);
      cfg_.stats.showPeakHr = st->GetBool("showPeakHr", cfg_.stats.showPeakHr);
      cfg_.stats.showPeakKps = st->GetBool("showPeakKps", cfg_.stats.showPeakKps);
    }
    if (const JsonValue* pg = src->Find("pages"); pg && pg->IsArray()) {
      std::vector<std::string> nextPages;
      for (const auto& it : pg->arrVal) {
        if (!it.IsString()) continue;
        if (it.strVal == "sens" || it.strVal == "gear" || it.strVal == "stats") {
          nextPages.push_back(it.strVal);
        }
      }
      if (!nextPages.empty()) cfg_.pages = std::move(nextPages);
    }
    cfg_.intervalSec = std::clamp(src->GetInt("intervalSec", cfg_.intervalSec), 2, 60);
    if (src->Has("theme")) cfg_.theme = src->GetString("theme", cfg_.theme);
    if (src->Has("accent")) cfg_.accent = src->GetString("accent", cfg_.accent);
    cfg_.bpmSync = src->GetBool("bpmSync", cfg_.bpmSync);
    cfg_.opacity = std::clamp(src->GetInt("opacity", cfg_.opacity), 20, 100);
    cfg_.solidBg = src->GetBool("solidBg", cfg_.solidBg);
    cfg_.width = std::clamp(src->GetInt("width", cfg_.width), 220, 560);
    cfg_.scale = std::clamp(src->GetInt("scale", cfg_.scale), 50, 200);
    linesDirty_ = true;
  }

  void ObservePeaks(int bpm, bool stale, int kps) {
    if (!stale && bpm > peakBpm_) {
      peakBpm_ = bpm;
      linesDirty_ = true;
    }
    if (kps > peakKps_) peakKps_ = kps;
  }

  bool Tick(double nowSec) {
    lastNowSec_ = nowSec;
    bool isCard = (cfg_.displayMode == "card");
    if (isCard && cfg_.pages.size() <= 1) {
      curPageIdx_ = 0;
      prevPageIdx_ = 0;
      transitionT_ = 1.0f;
      return false;
    }
    if (lastSwitchSec_ <= 0.0) {
      lastSwitchSec_ = nowSec;
      curPageIdx_ = 0;
      prevPageIdx_ = 0;
      transitionT_ = 1.0f;
      return false;
    }
    double interval = static_cast<double>(std::max(2, cfg_.intervalSec));
    double elapsed = nowSec - lastSwitchSec_;
    if (elapsed >= interval) {
      if (!cfg_.pages.empty()) {
        prevPageIdx_ = curPageIdx_ % cfg_.pages.size();
        curPageIdx_ = (prevPageIdx_ + 1) % cfg_.pages.size();
      }
      ++tickerStep_;
      lastSwitchSec_ = nowSec;
      transitionStartSec_ = nowSec;
      transitionT_ = 0.0f;
      return true;
    }
    if (transitionT_ < 1.0f) {
      double dt = nowSec - transitionStartSec_;
      float raw = std::clamp(static_cast<float>(dt / 0.48), 0.0f, 1.0f);
      float inv = 1.0f - raw;
      float inv2 = inv * inv;
      transitionT_ = 1.0f - inv2 * inv2;
      return raw < 1.0f;
    }
    return false;
  }

  std::vector<GearTickerLine> BuildTickerLines(int /*liveBpm*/ = 0, bool /*liveStale*/ = true) const {
    std::vector<GearTickerLine> lines;
    auto hasPage = [&](std::string_view p) {
      return std::find(cfg_.pages.begin(), cfg_.pages.end(), p) != cfg_.pages.end();
    };
    if (hasPage("sens")) {
      const auto& g = ActiveGame();
      char valBuf[64];
      char subBuf[64];
      double edpi = ComputeEdpi(g.dpi, g.sens);
      std::snprintf(valBuf, sizeof(valBuf), "%d × %.2f", g.dpi, g.sens);
      std::snprintf(subBuf, sizeof(subBuf), "eDPI %.0f", edpi);
      lines.push_back({"DPI", valBuf, subBuf});
      if (!g.crosshair.empty()) {
        lines.push_back({"准星", g.crosshair, ""});
      }
    }
    if (hasPage("gear")) {
      const auto& p = cfg_.peripherals;
      if (!p.mouse.empty()) lines.push_back({"鼠标", p.mouse, ""});
      if (!p.keyboard.empty()) lines.push_back({"键盘", p.keyboard, ""});
      if (!p.mousepad.empty()) lines.push_back({"鼠标垫", p.mousepad, ""});
      if (!p.headset.empty()) lines.push_back({"耳机", p.headset, ""});
      if (!p.monitor.empty()) lines.push_back({"显示器", p.monitor, ""});
      if (!p.extra.empty()) lines.push_back({"备注", p.extra, ""});
    }
    if (hasPage("stats")) {
      char buf[64];
      std::snprintf(buf, sizeof(buf), "%dW - %dL", cfg_.stats.wins, cfg_.stats.losses);
      lines.push_back({"战绩", buf, ""});
      if (peakBpm_ > 0) {
        std::snprintf(buf, sizeof(buf), "%d BPM", peakBpm_);
        lines.push_back({"峰值", buf, ""});
      }
    }
    if (lines.empty()) {
      lines.push_back({"DPI", "800 × 0.30", "eDPI 240"});
    }
    return lines;
  }

  float CycleProgress() const {
    if (lastSwitchSec_ <= 0.0) return 0.62f;
    double interval = static_cast<double>(std::max(2, cfg_.intervalSec));
    return std::clamp(static_cast<float>((lastNowSec_ - lastSwitchSec_) / interval), 0.0f, 1.0f);
  }

  const GearTickerLine& CurrentTickerLine(int liveBpm = 0, bool liveStale = true) const {
    if (linesDirty_ || cachedLines_.empty()) {
      cachedLines_ = BuildTickerLines(liveBpm, liveStale);
      linesDirty_ = false;
    }
    return cachedLines_[tickerStep_ % cachedLines_.size()];
  }

  size_t TickerStep() const { return tickerStep_; }

  const GameSensProfile& ActiveGame() const {
    for (const auto& g : cfg_.games) {
      if (g.id == cfg_.activeGameId) return g;
    }
    return cfg_.games.front();
  }

  const std::string& CurrentPageId() const {
    static const std::string kFallback = "sens";
    if (cfg_.pages.empty()) return kFallback;
    return cfg_.pages[curPageIdx_ % cfg_.pages.size()];
  }

  const std::string& PrevPageId() const {
    static const std::string kFallback = "sens";
    if (cfg_.pages.empty()) return kFallback;
    return cfg_.pages[prevPageIdx_ % cfg_.pages.size()];
  }

  float TransitionProgress() const { return transitionT_; }
  size_t CurrentPageIndex() const { return cfg_.pages.empty() ? 0 : (curPageIdx_ % cfg_.pages.size()); }
  int PeakBpm() const { return peakBpm_; }
  int PeakKps() const { return peakKps_; }
  const GearConfig& Config() const { return cfg_; }

 private:
  GearConfig cfg_;
  double lastNowSec_ = 0.0;
  double lastSwitchSec_ = 0.0;
  double transitionStartSec_ = 0.0;
  size_t curPageIdx_ = 0;
  size_t prevPageIdx_ = 0;
  size_t tickerStep_ = 0;
  float transitionT_ = 1.0f;
  int peakBpm_ = 0;
  int peakKps_ = 0;
  mutable std::vector<GearTickerLine> cachedLines_;
  mutable bool linesDirty_ = true;
};

}  // namespace suite
