#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include "ws_client.hpp"
#include "rawinput_codec.hpp"

#include <windows.h>

#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <memory>
#include <string>
#include <vector>

namespace {

using obs_rawinput::AsyncWsSender;
using obs_rawinput::InputDecoder;
using obs_rawinput::ParseWsUrl;
using obs_rawinput::RawKeyPacket;
using obs_rawinput::RawMousePacket;

uint64_t NowMs() {
  using namespace std::chrono;
  return static_cast<uint64_t>(duration_cast<milliseconds>(system_clock::now().time_since_epoch()).count());
}

std::string WideToUtf8(const wchar_t* wstr) {
  if (!wstr || !*wstr) return "";
  int needed = WideCharToMultiByte(CP_UTF8, 0, wstr, -1, nullptr, 0, nullptr, nullptr);
  if (needed <= 1) return "";
  std::string out(static_cast<size_t>(needed - 1), '\0');
  WideCharToMultiByte(CP_UTF8, 0, wstr, -1, out.data(), needed, nullptr, nullptr);
  return out;
}

std::string QueryDesktopName() {
  wchar_t buf[256] = {};
  DWORD bytes = 0;
  HDESK desk = GetThreadDesktop(GetCurrentThreadId());
  if (desk && GetUserObjectInformationW(desk, UOI_NAME, buf, sizeof(buf), &bytes)) {
    return WideToUtf8(buf);
  }
  return "unknown";
}

std::string QueryWindowStationName() {
  wchar_t buf[256] = {};
  DWORD bytes = 0;
  HWINSTA winsta = GetProcessWindowStation();
  if (winsta && GetUserObjectInformationW(winsta, UOI_NAME, buf, sizeof(buf), &bytes)) {
    return WideToUtf8(buf);
  }
  return "unknown";
}

bool IsProcessElevated() {
  HANDLE tok = nullptr;
  if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &tok)) return false;
  TOKEN_ELEVATION elev{};
  DWORD cb = 0;
  bool ok = GetTokenInformation(tok, TokenElevation, &elev, sizeof(elev), &cb) && elev.TokenIsElevated != 0;
  CloseHandle(tok);
  return ok;
}

int RunSelfTest() {
  InputDecoder dec;
  int failed = 0;
  auto expect = [&](bool cond, const char* label) {
    if (!cond) {
      std::fprintf(stderr, "SELF-TEST FAILED: %s\n", label);
      ++failed;
    }
  };

  // 1. Standard WASD & Q/E/LShift/Space scancodes
  auto wDown = dec.DecodeKeyboard({0x11, 0, 'W'});
  expect(wDown.size() == 1 && wDown[0].code == "W" && wDown[0].down, "W down");
  // Repeat while held must be deduplicated
  auto wRepeat = dec.DecodeKeyboard({0x11, 0, 'W'});
  expect(wRepeat.empty(), "W repeat deduplicated");
  auto wUp = dec.DecodeKeyboard({0x11, obs_rawinput::kRiKeyBreak, 'W'});
  expect(wUp.size() == 1 && wUp[0].code == "W" && !wUp[0].down, "W up");

  // 2. Left vs Right Shift/Ctrl + Extended Arrow
  auto ls = dec.DecodeKeyboard({0x2A, 0, VK_SHIFT});
  auto rc = dec.DecodeKeyboard({0x1D, obs_rawinput::kRiKeyE0, VK_CONTROL});
  auto arrowUp = dec.DecodeKeyboard({0x48, obs_rawinput::kRiKeyE0, VK_UP});
  expect(ls.size() == 1 && ls[0].code == "LSHIFT", "LSHIFT");
  expect(rc.size() == 1 && rc[0].code == "RCTRL", "RCTRL");
  expect(arrowUp.size() == 1 && arrowUp[0].code == "UP", "Extended Arrow UP");

  // 3. Synthetic E0 prefix / VK=0xFF must be ignored
  expect(dec.DecodeKeyboard({0x2A, obs_rawinput::kRiKeyE0, 0xFF}).empty(), "Fake VK 0xFF ignored");
  expect(dec.DecodeKeyboard({0x2A, obs_rawinput::kRiKeyE0, VK_SHIFT}).empty(), "Fake E0 2A ignored");

  // 4. Simultaneous mouse buttons + wheel
  RawMousePacket mp{};
  mp.buttonFlags = obs_rawinput::kRiMouseLeftDown | obs_rawinput::kRiMouseButton4Down | obs_rawinput::kRiMouseWheel;
  mp.buttonData = 120;
  auto mevs = dec.DecodeMouseButtons(mp);
  expect(mevs.size() == 3, "Mouse multi-flag decode");
  expect(mevs[0].code == "MOUSE1" && mevs[0].down, "MOUSE1 down");
  expect(mevs[1].code == "MOUSE4" && mevs[1].down, "MOUSE4 down");
  expect(mevs[2].code == "WHEEL_UP" && mevs[2].delta == 120, "WHEEL_UP");

  if (failed == 0) {
    std::printf("{\"ok\":true,\"selfTest\":\"passed\",\"cases\":8}\n");
    return 0;
  }
  return 1;
}

struct AgentState {
  InputDecoder decoder;
  bool useStdout = false;
  bool emitMoves = true;
  bool timerArmed = false;
  AsyncWsSender* wsSender = nullptr;
  int32_t accumDx = 0;
  int32_t accumDy = 0;
  uint64_t lastMoveEmitMs = 0;
  std::vector<uint8_t> rawBuf;
};

bool EmitBuf(AgentState& st, const char* data, size_t len, bool flushNow) {
  if (!data || len == 0) return false;
  if (st.useStdout) {
    std::fwrite(data, 1, len, stdout);
    std::fputc('\n', stdout);
    if (flushNow) std::fflush(stdout);
  }
  if (st.wsSender) {
    st.wsSender->Enqueue(std::string(data, len));
  }
  return true;
}

bool FlushMovesIfDue(HWND hwnd, AgentState& st, uint64_t nowMs, bool force = false) {
  if (!st.emitMoves || (st.accumDx == 0 && st.accumDy == 0)) {
    if (st.timerArmed && st.accumDx == 0 && st.accumDy == 0) {
      KillTimer(hwnd, 1);
      st.timerArmed = false;
    }
    return false;
  }
  if (!force && nowMs - st.lastMoveEmitMs < 33) {
    if (!st.timerArmed) {
      SetTimer(hwnd, 1, 33, nullptr);
      st.timerArmed = true;
    }
    return false;
  }
  char jsonBuf[128];
  const int n = obs_rawinput::FormatMouseMoveJsonFast(st.accumDx, st.accumDy, nowMs, jsonBuf, sizeof(jsonBuf));
  if (n > 0 && static_cast<size_t>(n) < sizeof(jsonBuf)) {
    EmitBuf(st, jsonBuf, static_cast<size_t>(n), force);
  }
  st.accumDx = 0;
  st.accumDy = 0;
  st.lastMoveEmitMs = nowMs;
  if (st.timerArmed && force) {
    KillTimer(hwnd, 1);
    st.timerArmed = false;
  }
  return true;
}

LRESULT CALLBACK RawWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
  auto* st = reinterpret_cast<AgentState*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
  if (msg == WM_INPUT && st) {
    alignas(RAWINPUT) uint8_t stackBuf[128];
    UINT size = sizeof(stackBuf);
    const RAWINPUT* raw = nullptr;
    UINT got = GetRawInputData(
      reinterpret_cast<HRAWINPUT>(lParam), RID_INPUT, stackBuf, &size, sizeof(RAWINPUTHEADER));
    if (got != static_cast<UINT>(-1)) {
      raw = reinterpret_cast<const RAWINPUT*>(stackBuf);
    } else if (GetLastError() == ERROR_INSUFFICIENT_BUFFER && size > 0 && size <= 4096) {
      st->rawBuf.resize(size);
      got = GetRawInputData(
        reinterpret_cast<HRAWINPUT>(lParam), RID_INPUT, st->rawBuf.data(), &size, sizeof(RAWINPUTHEADER));
      if (got != static_cast<UINT>(-1)) {
        raw = reinterpret_cast<const RAWINPUT*>(st->rawBuf.data());
      }
    }
    if (raw) {
      const uint64_t ts = NowMs();
      char jsonBuf[192];
      bool wroteStdout = false;
      if (raw->header.dwType == RIM_TYPEKEYBOARD) {
        RawKeyPacket pkt{raw->data.keyboard.MakeCode, raw->data.keyboard.Flags, raw->data.keyboard.VKey};
        const char* code = nullptr;
        bool down = false;
        if (st->decoder.DecodeKeyboardFast(pkt, code, down, true)) {
          const int n = obs_rawinput::FormatEventJsonFast("key", code, down, 0, ts, jsonBuf, sizeof(jsonBuf));
          if (n > 0 && static_cast<size_t>(n) < sizeof(jsonBuf)) {
            wroteStdout = EmitBuf(*st, jsonBuf, static_cast<size_t>(n), false) && st->useStdout;
          }
        }
      } else if (raw->header.dwType == RIM_TYPEMOUSE) {
        const RAWMOUSE& rm = raw->data.mouse;
        RawMousePacket mp{
          rm.usFlags,
          rm.usButtonFlags,
          static_cast<int16_t>(rm.usButtonData),
          rm.lLastX,
          rm.lLastY,
        };
        obs_rawinput::InputEventFast mEvents[6];
        const size_t evCount = st->decoder.DecodeMouseButtonsFast(mp, mEvents);
        for (size_t i = 0; i < evCount; ++i) {
          const int n = obs_rawinput::FormatEventJsonFast(
            mEvents[i].kind, mEvents[i].code, mEvents[i].down, mEvents[i].delta, ts, jsonBuf, sizeof(jsonBuf));
          if (n > 0 && static_cast<size_t>(n) < sizeof(jsonBuf)) {
            wroteStdout = (EmitBuf(*st, jsonBuf, static_cast<size_t>(n), false) && st->useStdout) || wroteStdout;
          }
        }
        if (st->emitMoves && (rm.usFlags & MOUSE_MOVE_ABSOLUTE) == 0 && (rm.lLastX != 0 || rm.lLastY != 0)) {
          st->accumDx += rm.lLastX;
          st->accumDy += rm.lLastY;
          if (FlushMovesIfDue(hwnd, *st, ts, false) && st->useStdout) {
            wroteStdout = true;
          }
        }
      }
      if (wroteStdout) {
        std::fflush(stdout);
      }
    }
    return 0;
  }
  if (msg == WM_TIMER && st && wParam == 1) {
    FlushMovesIfDue(hwnd, *st, NowMs(), true);
    return 0;
  }
  if (msg == WM_DESTROY) {
    PostQuitMessage(0);
    return 0;
  }
  return DefWindowProcW(hwnd, msg, wParam, lParam);
}

void PrintUsage() {
  std::printf(
    "obs-streamer-suite Raw Input Agent (MIT License)\n"
    "Usage:\n"
    "  rawinput-agent.exe [--stdout] [--ws ws://127.0.0.1:3030/ws-input] [--no-move] [--hide-console] [--allow-multiple] [--self-test]\n"
  );
}

}  // namespace

int main(int argc, char** argv) {
  bool stdoutMode = false;
  bool emitMoves = true;
  bool hideConsole = false;
  bool allowMultiple = false;
  std::string wsUrl;

  for (int i = 1; i < argc; ++i) {
    const std::string arg = argv[i];
    if (arg == "--self-test") {
      return RunSelfTest();
    } else if (arg == "--stdout") {
      stdoutMode = true;
    } else if (arg == "--no-move") {
      emitMoves = false;
    } else if (arg == "--hide-console") {
      hideConsole = true;
    } else if (arg == "--allow-multiple") {
      allowMultiple = true;
    } else if (arg == "--ws" && i + 1 < argc) {
      wsUrl = argv[++i];
    } else if (arg == "--server" && i + 1 < argc) {
      std::string base = argv[++i];
      if (!base.empty() && base.back() == '/') base.pop_back();
      wsUrl = base + "/ws-input";
    } else if (arg == "--help" || arg == "-h") {
      PrintUsage();
      return 0;
    }
  }

  HANDLE singleMutex = nullptr;
  if (!allowMultiple) {
    singleMutex = CreateMutexW(nullptr, FALSE, L"Local\\ObsStreamerSuiteRawInputAgent");
    if (singleMutex && GetLastError() == ERROR_ALREADY_EXISTS) {
      std::fprintf(stderr, "{\"type\":\"agent_error\",\"reason\":\"already_running\"}\n");
      CloseHandle(singleMutex);
      return 0;
    }
  }

  if (hideConsole && !stdoutMode) {
    FreeConsole();
  }

  if (!stdoutMode && wsUrl.empty()) {
    wsUrl = "ws://127.0.0.1:3030/ws-input";
  }

  AgentState state;
  state.useStdout = stdoutMode;
  state.emitMoves = emitMoves;

  std::unique_ptr<AsyncWsSender> wsSender;
  if (!wsUrl.empty()) {
    wsSender = std::make_unique<AsyncWsSender>(ParseWsUrl(wsUrl));
    state.wsSender = wsSender.get();
  }

  const wchar_t* kClassName = L"ObsStreamerSuiteRawInputMsgWindow";
  WNDCLASSEXW wc{};
  wc.cbSize = sizeof(wc);
  wc.lpfnWndProc = RawWndProc;
  wc.hInstance = GetModuleHandleW(nullptr);
  wc.lpszClassName = kClassName;
  if (!RegisterClassExW(&wc)) {
    std::fprintf(stderr, "RegisterClassExW failed: %lu\n", GetLastError());
    return 2;
  }

  HWND hwnd = CreateWindowExW(
    0, kClassName, L"ObsStreamerSuiteRawInput", 0,
    0, 0, 0, 0, HWND_MESSAGE, nullptr, wc.hInstance, nullptr);
  if (!hwnd) {
    std::fprintf(stderr, "CreateWindowExW failed: %lu\n", GetLastError());
    return 3;
  }
  SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(&state));

  RAWINPUTDEVICE devs[2]{};
  devs[0].usUsagePage = 0x01;
  devs[0].usUsage = 0x06;  // Keyboard
  devs[0].dwFlags = RIDEV_INPUTSINK;
  devs[0].hwndTarget = hwnd;

  devs[1].usUsagePage = 0x01;
  devs[1].usUsage = 0x02;  // Mouse
  devs[1].dwFlags = RIDEV_INPUTSINK;
  devs[1].hwndTarget = hwnd;

  const BOOL regOk = RegisterRawInputDevices(devs, 2, sizeof(RAWINPUTDEVICE));
  const DWORD regErr = regOk ? 0 : GetLastError();

  const std::string helloJson =
      "{\"type\":\"agent_hello\",\"pid\":" + std::to_string(GetCurrentProcessId()) +
      ",\"winsta\":\"" + obs_rawinput::EscapeJsonString(QueryWindowStationName()) +
      "\",\"desktop\":\"" + obs_rawinput::EscapeJsonString(QueryDesktopName()) +
      "\",\"elevated\":" + (IsProcessElevated() ? "true" : "false") +
      ",\"registered\":" + (regOk ? "true" : "false") +
      ",\"regErr\":" + std::to_string(regErr) +
      ",\"ts\":" + std::to_string(NowMs()) + "}";

  if (wsSender) {
    wsSender->SetHelloPayload(helloJson);
    wsSender->Start();
  }
  if (stdoutMode) {
    std::fwrite(helloJson.data(), 1, helloJson.size(), stdout);
    std::fputc('\n', stdout);
    std::fflush(stdout);
  }
  if (!regOk) {
    std::fprintf(stderr, "RegisterRawInputDevices failed: %lu\n", regErr);
    if (wsSender) wsSender->Stop();
    DestroyWindow(hwnd);
    if (singleMutex) CloseHandle(singleMutex);
    return 4;
  }

  MSG msg{};
  while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
    TranslateMessage(&msg);
    DispatchMessageW(&msg);
  }

  if (state.timerArmed) {
    KillTimer(hwnd, 1);
  }
  if (wsSender) wsSender->Stop();
  if (singleMutex) CloseHandle(singleMutex);
  return 0;
}
