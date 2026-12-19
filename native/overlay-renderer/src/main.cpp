#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <memory>
#include <string>
#include <thread>

#include "d3d_d2d_host.hpp"
#include "module_registry.hpp"
#include "suite/json_lite.hpp"
#include "ws_state_sync.hpp"

namespace {

std::wstring ResolveAssetsDir() {
  wchar_t exePath[MAX_PATH]{};
  DWORD len = GetModuleFileNameW(nullptr, exePath, MAX_PATH);
  if (len == 0 || len >= MAX_PATH) return L"overlay\\assets";
  std::wstring p(exePath, len);
  auto slash1 = p.find_last_of(L"\\/");
  if (slash1 == std::wstring::npos) return L"assets";
  std::wstring binDir = p.substr(0, slash1);
  std::wstring trySibling = binDir + L"\\..\\assets";
  if (GetFileAttributesW(trySibling.c_str()) != INVALID_FILE_ATTRIBUTES) return trySibling;
  return binDir + L"\\assets";
}

void EnableDpiAwareness() {
  HMODULE user32 = GetModuleHandleW(L"user32.dll");
  if (user32) {
    using SetCtxFn = BOOL(WINAPI*)(DPI_AWARENESS_CONTEXT);
    auto fn = reinterpret_cast<SetCtxFn>(GetProcAddress(user32, "SetProcessDpiAwarenessContext"));
    if (fn) {
      // DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2 = ((DPI_AWARENESS_CONTEXT)-4)
      if (fn(reinterpret_cast<DPI_AWARENESS_CONTEXT>(-4))) return;
    }
  }
  SetProcessDPIAware();
}

void UpdatePulseClock(const suite::JsonValue& msg, suite::native::SharedPulseClock& clock, double nowSec, double& lastLiveHrSec) {
  std::string t = msg.GetString("type");
  if (t == "style") {
    const suite::JsonValue* st = msg.Find("style");
    if (st && st->IsObject()) {
      clock.midBpm = st->GetInt("midBpm", clock.midBpm);
      clock.highBpm = st->GetInt("highBpm", clock.highBpm);
      clock.zoneColor = st->GetBool("zoneColor", clock.zoneColor);
      clock.customColor = st->GetString("customColor", clock.customColor);
    }
  } else if (msg.Has("bpm") || msg.Has("heart_rate")) {
    int b = msg.Has("bpm") ? msg.GetInt("bpm", clock.bpm) : msg.GetInt("heart_rate", clock.bpm);
    clock.bpm = b;
    clock.stale = msg.GetBool("stale", b <= 0);
    if (clock.bpm <= 0) clock.stale = true;
    if (!clock.stale && clock.bpm > 0) lastLiveHrSec = nowSec;
  }
}

void ApplyDemoHrToModule(suite::native::IOverlayModule& mod, int demoBpm, double nowSec) {
  char buf[128];
  std::snprintf(buf, sizeof(buf), "{\"type\":\"hr\",\"bpm\":%d,\"connected\":true,\"stale\":false}", demoBpm);
  suite::JsonValue jv;
  if (suite::ParseJson(buf, jv)) {
    mod.OnMessage(jv, nowSec);
  }
  mod.EnableDemo(nowSec);
  for (int i = 0; i < 36; ++i) {
    mod.Tick(nowSec + i * 0.025);
  }
}

double SteadySec() {
  using namespace std::chrono;
  static const auto t0 = steady_clock::now();
  return duration_cast<duration<double>>(steady_clock::now() - t0).count();
}

}  // namespace

int main(int argc, char** argv) {
  EnableDpiAwareness();
  std::string modName = "composite";
  std::string slot = "main";
  int port = 3030;
  uint32_t width = 1920;
  uint32_t height = 1080;
  bool editMode = false;
  bool demo = false;
  int demoBpm = 98;
  bool selfTest = false;
  bool verifyWindow = false;
  bool verifySpout = false;
  bool enableSpout = false;
  bool headless = false;
  std::string spoutName;
  int benchFrames = 0;
  int targetFps = 120;
  std::string dumpPngPath;

  for (int i = 1; i < argc; ++i) {
    std::string arg = argv[i];
    if (arg == "--module" && i + 1 < argc) modName = argv[++i];
    else if (arg == "--slot" && i + 1 < argc) slot = argv[++i];
    else if (arg == "--port" && i + 1 < argc) port = std::atoi(argv[++i]);
    else if (arg == "--width" && i + 1 < argc) width = static_cast<uint32_t>(std::atoi(argv[++i]));
    else if (arg == "--height" && i + 1 < argc) height = static_cast<uint32_t>(std::atoi(argv[++i]));
    else if (arg == "--edit") editMode = true;
    else if (arg == "--demo") demo = true;
    else if (arg == "--demo-bpm" && i + 1 < argc) demoBpm = std::clamp(std::atoi(argv[++i]), 0, 240);
    else if (arg == "--self-test") selfTest = true;
    else if (arg == "--verify-window") verifyWindow = true;
    else if (arg == "--verify-spout") verifySpout = true;
    else if (arg == "--spout") enableSpout = true;
    else if (arg == "--headless") headless = true;
    else if (arg == "--spout-name" && i + 1 < argc) spoutName = argv[++i];
    else if (arg == "--fps" && i + 1 < argc) targetFps = std::clamp(std::atoi(argv[++i]), 30, 240);
    else if (arg == "--bench-frames" && i + 1 < argc) benchFrames = std::clamp(std::atoi(argv[++i]), 1, 5000);
    else if (arg == "--dump-png" && i + 1 < argc) dumpPngPath = argv[++i];
  }

  if (spoutName.empty()) {
    if (modName == "composite") spoutName = "OBS-Streamer-Suite";
    else if (modName == "cam" && slot == "hand") spoutName = "OBS-Streamer-Suite-CamHand";
    else spoutName = "OBS-Streamer-Suite-" + modName;
  }

  auto& reg = suite::native::ModuleRegistry::Instance();
  auto mod = reg.Create(modName, slot);
  if (!mod) {
    std::fprintf(stderr, "{\"ok\":false,\"error\":\"unknown module\"}\n");
    return 1;
  }

  if (selfTest) {
    suite::native::D3dD2dHost host;
    if (!host.Init(640, 360, false, false, false)) {
      std::fprintf(stderr, "{\"ok\":false,\"error\":\"d3d/d2d init failed\"}\n");
      mod->ReleaseGpuResources();
      mod.reset();
      host.Shutdown();
      return 2;
    }
    suite::native::SharedPulseClock clk;
    clk.bpm = demoBpm;
    clk.stale = false;
    ApplyDemoHrToModule(*mod, demoBpm, 1.0);
    bool rendered = host.RenderAndPresent(1.9, clk, ResolveAssetsDir(), *mod);
    auto names = reg.ListNames();
    std::printf("{\"ok\":%s,\"selfTest\":\"%s\",\"modules\":[",
                rendered ? "true" : "false", rendered ? "passed" : "failed");
    for (size_t i = 0; i < names.size(); ++i) {
      std::printf("%s\"%s\"", i > 0 ? "," : "", names[i].c_str());
    }
    std::printf("]}\n");
    std::fflush(stdout);
    mod->ReleaseGpuResources();
    mod.reset();
    host.Shutdown();
    return rendered ? 0 : 3;
  }

  if (verifySpout) {
    suite::native::D3dD2dHost host;
    if (!host.Init(width, height, false, false, false)) {
      std::fprintf(stderr, "{\"ok\":false,\"error\":\"spout offscreen init failed\"}\n");
      mod->ReleaseGpuResources();
      mod.reset();
      host.Shutdown();
      return 2;
    }
    const std::string testSender = "OBS-Streamer-Suite-SelfTest";
    if (!host.EnableSpout(testSender)) {
      std::fprintf(stderr, "{\"ok\":false,\"error\":\"spout sender init failed\"}\n");
      mod->ReleaseGpuResources();
      mod.reset();
      host.Shutdown();
      return 6;
    }
    suite::native::SharedPulseClock clk;
    clk.bpm = demoBpm;
    clk.stale = false;
    ApplyDemoHrToModule(*mod, demoBpm, 2.0);
    bool rendered = host.RenderAndPresent(2.9, clk, ResolveAssetsDir(), *mod);
    suite::native::SpoutVerifyStats stats;
    bool rxOk = rendered && suite::native::VerifySpout2CrossDeviceZeroCopy(testSender, stats);
    host.DisableSpout();
    stats.cleanedUp = !suite::native::Spout2Sender::IsSenderRegistered(testSender);
    bool allOk = rxOk && stats.cleanedUp;
    std::printf(
        "{\"ok\":%s,\"sender\":\"%s\",\"senderRegistered\":%s,\"infoReadable\":%s,"
        "\"crossDeviceOpened\":%s,\"cleanedUp\":%s,\"width\":%u,\"height\":%u,\"format\":%u,"
        "\"transparentPixels\":%llu,\"semiTransparentPixels\":%llu,\"opaquePixels\":%llu}\n",
        allOk ? "true" : "false",
        testSender.c_str(),
        stats.senderRegistered ? "true" : "false",
        stats.infoReadable ? "true" : "false",
        stats.crossDeviceOpened ? "true" : "false",
        stats.cleanedUp ? "true" : "false",
        stats.width, stats.height, stats.format,
        static_cast<unsigned long long>(stats.transparentPixels),
        static_cast<unsigned long long>(stats.semiTransparentPixels),
        static_cast<unsigned long long>(stats.opaquePixels));
    std::fflush(stdout);
    mod->ReleaseGpuResources();
    mod.reset();
    host.Shutdown();
    return allOk ? 0 : 7;
  }

  if (benchFrames > 0) {
    suite::native::D3dD2dHost host;
    if (!host.Init(width, height, false, editMode, false)) {
      std::fprintf(stderr, "{\"ok\":false,\"error\":\"bench offscreen init failed\"}\n");
      mod->ReleaseGpuResources();
      mod.reset();
      host.Shutdown();
      return 2;
    }
    if (enableSpout) {
      host.EnableSpout(spoutName + "-Bench");
    }
    suite::native::SharedPulseClock clk;
    clk.bpm = demoBpm;
    clk.stale = (demoBpm <= 0);
    std::wstring assetsDir = ResolveAssetsDir();
    ApplyDemoHrToModule(*mod, demoBpm, 2.0);
    // Warm up 2 frames before timing steady-state GPU cached rendering
    host.RenderAndPresent(2.90, clk, assetsDir, *mod);
    host.RenderAndPresent(2.92, clk, assetsDir, *mod);
    double tStart = SteadySec();
    for (int f = 0; f < benchFrames; ++f) {
      double t = 3.0 + static_cast<double>(f) * (1.0 / 60.0);
      mod->Tick(t);
      host.RenderAndPresent(t, clk, assetsDir, *mod);
    }
    double totalMs = (SteadySec() - tStart) * 1000.0;
    double avgMs = totalMs / static_cast<double>(benchFrames);
    double fps = avgMs > 0.001 ? (1000.0 / avgMs) : 0.0;
    std::printf("{\"ok\":true,\"spout\":%s,\"frames\":%d,\"totalMs\":%.2f,\"avgMs\":%.4f,\"fps\":%.1f}\n",
                host.SpoutActive() ? "true" : "false", benchFrames, totalMs, avgMs, fps);
    std::fflush(stdout);
    mod->ReleaseGpuResources();
    mod.reset();
    host.Shutdown();
    return 0;
  }

  if (!dumpPngPath.empty()) {
    suite::native::D3dD2dHost host;
    if (!host.Init(width, height, false, editMode, false)) {
      std::fprintf(stderr, "{\"ok\":false,\"error\":\"offscreen init failed\"}\n");
      mod->ReleaseGpuResources();
      mod.reset();
      host.Shutdown();
      return 2;
    }
    suite::native::SharedPulseClock clk;
    double renderSec = 2.1;
    if (demo) {
      clk.bpm = demoBpm;
      clk.stale = (demoBpm <= 0);
      ApplyDemoHrToModule(*mod, demoBpm, 2.0);
      renderSec = 2.9;
    }
    host.RenderAndPresent(renderSec, clk, ResolveAssetsDir(), *mod);
    suite::native::AlphaDumpStats stats;
    std::wstring wpath = suite::native::Utf8ToWide(dumpPngPath);
    if (!host.DumpFrameToPng(wpath, stats)) {
      std::fprintf(stderr, "{\"ok\":false,\"error\":\"png encode failed\"}\n");
      mod->ReleaseGpuResources();
      mod.reset();
      host.Shutdown();
      return 4;
    }
    std::printf(
        "{\"ok\":true,\"png\":\"%s\",\"width\":%u,\"height\":%u,"
        "\"transparentPixels\":%llu,\"semiTransparentPixels\":%llu,\"opaquePixels\":%llu}\n",
        suite::JsonEscape(dumpPngPath).c_str(),
        stats.width, stats.height,
        static_cast<unsigned long long>(stats.transparentPixels),
        static_cast<unsigned long long>(stats.semiTransparentPixels),
        static_cast<unsigned long long>(stats.opaquePixels));
    std::fflush(stdout);
    mod->ReleaseGpuResources();
    mod.reset();
    host.Shutdown();
    return 0;
  }

  if (verifyWindow) {
    suite::native::D3dD2dHost host;
    if (!host.Init(640, 360, true, editMode, false)) {
      std::fprintf(stderr, "{\"ok\":false,\"error\":\"window init failed\"}\n");
      mod->ReleaseGpuResources();
      mod.reset();
      host.Shutdown();
      return 2;
    }
    suite::native::SharedPulseClock clk;
    clk.bpm = demoBpm;
    clk.stale = false;
    ApplyDemoHrToModule(*mod, demoBpm, 2.0);
    bool rendered = host.RenderAndPresent(2.9, clk, ResolveAssetsDir(), *mod);
    std::string reportJson;
    bool ready = host.VerifyWindowCaptureReady(reportJson);
    std::printf("%s\n", reportJson.c_str());
    std::fflush(stdout);
    host.SetModule(nullptr);
    mod->ReleaseGpuResources();
    mod.reset();
    host.Shutdown();
    return (rendered && ready) ? 0 : 5;
  }

  // Detach hidden console window so capture enumerators see only the D3D11 overlay HWND
  FreeConsole();

  const bool showWindow = !headless;
  if (headless) {
    enableSpout = true;
  }

  suite::native::D3dD2dHost host;
  if (!host.Init(width, height, showWindow, showWindow && editMode, false)) {
    std::fprintf(stderr, "Failed to initialize D3D11 overlay host.\n");
    mod->ReleaseGpuResources();
    mod.reset();
    host.Shutdown();
    return 2;
  }
  if (enableSpout) {
    host.EnableSpout(spoutName);
  }
  host.SetModule(mod.get());

  std::string wsPath = "/ws?role=overlay";
  if (modName == "cam") wsPath += "&slot=" + slot + "&inputPulse=1";
  suite::native::WsStateSync ws("127.0.0.1", port, wsPath);
  ws.Start();

  suite::native::SharedPulseClock pulseClock;
  std::wstring assetsDir = ResolveAssetsDir();
  double lastLiveHrSec = 0.0;
  if (demo) {
    pulseClock.bpm = demoBpm;
    pulseClock.stale = (demoBpm <= 0);
    ApplyDemoHrToModule(*mod, demoBpm, SteadySec());
  }

  // High-resolution waitable timer (sub-millisecond precision on Windows 10 1803+ / 11; avoids 15.625ms coarse ticks)
  constexpr DWORD kCreateWaitableTimerHighRes = 0x00000002;
  HANDLE frameTimer = CreateWaitableTimerExW(nullptr, nullptr, kCreateWaitableTimerHighRes, TIMER_ALL_ACCESS);
  if (!frameTimer) {
    frameTimer = CreateWaitableTimerW(nullptr, FALSE, nullptr);
  }

  const double activeIntervalSec = 1.0 / static_cast<double>(targetFps);
  bool dirty = true;
  double lastPresentSec = -1.0;
  double nextDeadlineSec = SteadySec();

  MSG msg{};
  while (true) {
    while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
      if (msg.message == WM_QUIT) {
        if (frameTimer) CloseHandle(frameTimer);
        ws.Stop();
        host.SetModule(nullptr);
        mod->ReleaseGpuResources();
        mod.reset();
        host.Shutdown();
        return 0;
      }
      TranslateMessage(&msg);
      DispatchMessageW(&msg);
      dirty = true;
    }

    double nowSec = SteadySec();
    auto inbound = ws.DrainInbound();
    for (const auto& raw : inbound) {
      suite::JsonValue jv;
      if (suite::ParseJson(raw, jv)) {
        UpdatePulseClock(jv, pulseClock, nowSec, lastLiveHrSec);
        mod->OnMessage(jv, nowSec);
        dirty = true;
      }
    }
    if (!demo && !pulseClock.stale && lastLiveHrSec > 0.0 && (nowSec - lastLiveHrSec) > 16.0) {
      pulseClock.stale = true;
      pulseClock.bpm = 0;
      suite::JsonValue staleJv;
      if (suite::ParseJson("{\"type\":\"hr\",\"bpm\":0,\"connected\":false,\"stale\":true}", staleJv)) {
        mod->OnMessage(staleJv, nowSec);
      }
      dirty = true;
    }

    bool reqEdit = false;
    if (mod->ConsumeEditModeRequest(reqEdit)) {
      host.SetEditMode(reqEdit);
      dirty = true;
    }
    if (host.ConsumeHotkeyToggle(reqEdit)) {
      suite::JsonValue patch;
      std::string s = std::string("{\"type\":\"stage_config\",\"config\":{\"editMode\":") +
                      (reqEdit ? "true" : "false") + "}}";
      if (suite::ParseJson(s, patch)) mod->OnMessage(patch, nowSec);
      ws.SendText(s);
      dirty = true;
    }
    for (auto& dragMsg : host.DrainEditedStagePayloads()) {
      ws.SendText(std::move(dragMsg));
      dirty = true;
    }

    if (modName != "composite") {
      D2D1_SIZE_F pref = mod->MeasurePreferredSize();
      host.ResizeIfNeeded(static_cast<uint32_t>(pref.width), static_cast<uint32_t>(pref.height));
    }

    bool activeAnim = mod->Tick(nowSec);
    bool iconic = (host.Hwnd() && IsIconic(host.Hwnd()) != 0);
    double intervalSec = 1.0;  // 0% GPU idle keepalive when completely static; wakes in <0.1ms on input
    if (iconic) {
      intervalSec = 0.1;  // Low-power 10 FPS when minimized to taskbar
    } else if (dirty || host.EditMode() || !pulseClock.stale || activeAnim) {
      intervalSec = activeIntervalSec;  // Full target FPS (default 120 FPS) for all active animations/input
    }

    bool shouldPresent = dirty || (lastPresentSec < 0.0) || (nowSec >= nextDeadlineSec) ||
                         ((nowSec - lastPresentSec) >= intervalSec);
    if (shouldPresent) {
      host.RenderAndPresent(nowSec, pulseClock, assetsDir, *mod);
      double afterRender = SteadySec();
      lastPresentSec = afterRender;
      if (dirty || (afterRender - nextDeadlineSec) > intervalSec * 2.0) {
        nextDeadlineSec = afterRender + intervalSec;
      } else {
        nextDeadlineSec += intervalSec;
      }
      dirty = false;
    }

    double remainSec = nextDeadlineSec - SteadySec();
    if (remainSec <= 0.00025) {
      continue;
    }
    double clampedRemainSec = std::clamp(remainSec, 0.0005, iconic ? 0.10 : 1.0);
    HANDLE wakeEv = ws.WakeEvent();
    HANDLE waitHandles[2]{};
    DWORD handleCount = 0;
    if (wakeEv) waitHandles[handleCount++] = wakeEv;
    if (frameTimer) {
      LARGE_INTEGER due{};
      due.QuadPart = -static_cast<LONGLONG>(clampedRemainSec * 10000000.0);  // 100-ns relative ticks
      if (SetWaitableTimer(frameTimer, &due, 0, nullptr, nullptr, FALSE)) {
        waitHandles[handleCount++] = frameTimer;
      }
    }
    DWORD fallbackWaitMs = frameTimer ? INFINITE : static_cast<DWORD>(std::max(1.0, std::floor(clampedRemainSec * 1000.0)));
    MsgWaitForMultipleObjectsEx(handleCount, handleCount ? waitHandles : nullptr, fallbackWaitMs, QS_ALLINPUT, MWMO_INPUTAVAILABLE);
  }
}
