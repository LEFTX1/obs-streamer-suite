#pragma once

#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <d3d11_1.h>
#include <d2d1_1.h>
#include <dwmapi.h>
#include <dxgi1_3.h>
#include <dwrite.h>
#include <objbase.h>
#include <wincodec.h>
#include <wrl/client.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <string>
#include <vector>

#include "module_interface.hpp"
#include "spout2_sender.hpp"

namespace suite::native {

struct AlphaDumpStats {
  uint32_t width = 0;
  uint32_t height = 0;
  uint64_t transparentPixels = 0;
  uint64_t semiTransparentPixels = 0;
  uint64_t opaquePixels = 0;
};

class D3dD2dHost {
 public:
  static constexpr UINT kEditHotkeyId = 1;
  static constexpr UINT kMinimizeHotkeyId = 2;

  D3dD2dHost() = default;
  ~D3dD2dHost() { Shutdown(); }

  bool Init(uint32_t width, uint32_t height, bool showWindow, bool editMode, bool preferWarp = false) {
    width_ = (std::max)(120u, width);
    height_ = (std::max)(80u, height);
    editMode_ = editMode;

    HRESULT hr = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    if (SUCCEEDED(hr)) comInit_ = true;

    if (showWindow) {
      if (!CreateHostWindow()) return false;
    }

    if (!CreateD3dAndD2d(preferWarp)) return false;
    if (showWindow) {
      if (!CreateHwndSwapChain()) return false;
    } else {
      if (!CreateOffscreenTarget()) return false;
    }
    return BindTargetBitmap();
  }

  void Shutdown() {
    if (hwnd_ && hotkeyRegistered_) {
      UnregisterHotKey(hwnd_, kEditHotkeyId);
      hotkeyRegistered_ = false;
    }
    if (hwnd_ && minimizeHotkeyRegistered_) {
      UnregisterHotKey(hwnd_, kMinimizeHotkeyId);
      minimizeHotkeyRegistered_ = false;
    }
    spoutSender_.Release();
    spoutEnabled_ = false;
    if (d2dContext_) d2dContext_->SetTarget(nullptr);
    d2dTargetBitmap_.Reset();
    offscreenTex_.Reset();
    swapChain_.Reset();
    d2dContext_.Reset();
    d2dDevice_.Reset();
    d2dFactory_.Reset();
    dwriteFactory_.Reset();
    wicFactory_.Reset();
    d3dContext_.Reset();
    d3dDevice_.Reset();
    if (hwnd_) {
      DestroyWindow(hwnd_);
      hwnd_ = nullptr;
    }
    if (comInit_) {
      CoUninitialize();
      comInit_ = false;
    }
  }

  void SetModule(IOverlayModule* mod) { module_ = mod; }

  void SetEditMode(bool enabled) {
    if (editMode_ == enabled) return;
    editMode_ = enabled;
    if (!hwnd_) return;
    LONG_PTR ex = GetWindowLongPtrW(hwnd_, GWL_EXSTYLE);
    ex |= (WS_EX_APPWINDOW | WS_EX_LAYERED);
    ex &= ~(WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE);
    if (editMode_) {
      ex &= ~WS_EX_TRANSPARENT;
    } else {
      ex |= WS_EX_TRANSPARENT;
    }
    SetWindowLongPtrW(hwnd_, GWL_EXSTYLE, ex);
    SetLayeredWindowAttributes(hwnd_, 0, 255, LWA_ALPHA);
    SetWindowPos(
        hwnd_,
        editMode_ ? HWND_TOPMOST : HWND_NOTOPMOST,
        0, 0, 0, 0,
        SWP_NOMOVE | SWP_NOSIZE | SWP_FRAMECHANGED | SWP_NOACTIVATE);
  }

  bool EnableSpout(const std::string& senderName) {
    if (!d3dDevice_ || senderName.empty()) return false;
    spoutName_ = senderName;
    if (!spoutSender_.Init(d3dDevice_.Get(), spoutName_, width_, height_, DXGI_FORMAT_B8G8R8A8_UNORM)) {
      spoutEnabled_ = false;
      return false;
    }
    spoutEnabled_ = true;
    return true;
  }

  void DisableSpout() {
    spoutEnabled_ = false;
    spoutSender_.Release();
  }

  bool SpoutActive() const { return spoutEnabled_ && spoutSender_.IsInitialized(); }
  const std::string& SpoutName() const { return spoutName_; }

  bool EditMode() const { return editMode_; }
  HWND Hwnd() const { return hwnd_; }
  uint32_t Width() const { return width_; }
  uint32_t Height() const { return height_; }
  ID2D1DeviceContext* D2DContext() const { return d2dContext_.Get(); }
  IDWriteFactory* DWriteFactory() const { return dwriteFactory_.Get(); }
  IWICImagingFactory* WicFactory() const { return wicFactory_.Get(); }

  void ResizeIfNeeded(uint32_t newW, uint32_t newH) {
    newW = (std::max)(120u, (std::min)(3840u, newW));
    newH = (std::max)(80u, (std::min)(2160u, newH));
    if (newW == width_ && newH == height_) return;
    width_ = newW;
    height_ = newH;

    // Release D2D reference to swapchain buffer before ResizeBuffers (never destroy/recreate hooked SwapChain!)
    d2dContext_->SetTarget(nullptr);
    d2dTargetBitmap_.Reset();

    if (swapChain_) {
      HRESULT hr = swapChain_->ResizeBuffers(0, width_, height_, DXGI_FORMAT_B8G8R8A8_UNORM, 0);
      if (SUCCEEDED(hr)) {
        BindTargetBitmap();
      }
      if (hwnd_) {
        SetWindowPos(hwnd_, nullptr, 0, 0, static_cast<int>(width_), static_cast<int>(height_),
                     SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
      }
    } else {
      offscreenTex_.Reset();
      if (CreateOffscreenTarget()) {
        BindTargetBitmap();
      }
    }
  }

  bool RenderAndPresent(double nowSec, const SharedPulseClock& pulse, const std::wstring& assetsDir, IOverlayModule& mod) {
    if (!d2dContext_ || !d2dTargetBitmap_) return false;

    RenderContext ctx;
    ctx.d2d = d2dContext_.Get();
    ctx.d2dFactory = d2dFactory_.Get();
    ctx.dwrite = dwriteFactory_.Get();
    ctx.wic = wicFactory_.Get();
    ctx.width = static_cast<float>(width_);
    ctx.height = static_cast<float>(height_);
    ctx.nowSec = nowSec;
    ctx.assetsDir = assetsDir;
    ctx.editMode = editMode_;
    ctx.pulse = pulse;

    mod.PrepareFrame(ctx);

    d2dContext_->SetTarget(d2dTargetBitmap_.Get());
    d2dContext_->BeginDraw();
    d2dContext_->SetPrimitiveBlend(D2D1_PRIMITIVE_BLEND_SOURCE_OVER);
    d2dContext_->SetTransform(D2D1::Matrix3x2F::Identity());
    d2dContext_->Clear(D2D1::ColorF(0.0f, 0.0f, 0.0f, 0.0f));

    mod.Render(ctx);

    d2dContext_->SetPrimitiveBlend(D2D1_PRIMITIVE_BLEND_SOURCE_OVER);
    HRESULT hr = d2dContext_->EndDraw();
    if (FAILED(hr)) return false;

    if (spoutEnabled_) {
      Microsoft::WRL::ComPtr<ID3D11Texture2D> srcTex;
      if (swapChain_) {
        (void)swapChain_->GetBuffer(0, IID_PPV_ARGS(&srcTex));
      } else {
        srcTex = offscreenTex_;
      }
      if (srcTex) {
        spoutSender_.SendTexture(d3dDevice_.Get(), d3dContext_.Get(), srcTex.Get());
      }
    }

    if (swapChain_) {
      hr = swapChain_->Present(0, 0);
      return SUCCEEDED(hr);
    }
    return true;
  }

  bool DumpFrameToPng(const std::wstring& outPath, AlphaDumpStats& stats) {
    if (!d3dDevice_ || !d3dContext_ || !wicFactory_) return false;
    Microsoft::WRL::ComPtr<ID3D11Texture2D> backBuf;
    if (swapChain_) {
      if (FAILED(swapChain_->GetBuffer(0, IID_PPV_ARGS(&backBuf)))) return false;
    } else {
      backBuf = offscreenTex_;
    }
    if (!backBuf) return false;

    D3D11_TEXTURE2D_DESC desc{};
    backBuf->GetDesc(&desc);
    D3D11_TEXTURE2D_DESC stDesc = desc;
    stDesc.Usage = D3D11_USAGE_STAGING;
    stDesc.BindFlags = 0;
    stDesc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    stDesc.MiscFlags = 0;

    Microsoft::WRL::ComPtr<ID3D11Texture2D> staging;
    if (FAILED(d3dDevice_->CreateTexture2D(&stDesc, nullptr, &staging))) return false;
    d3dContext_->CopyResource(staging.Get(), backBuf.Get());

    D3D11_MAPPED_SUBRESOURCE mapped{};
    if (FAILED(d3dContext_->Map(staging.Get(), 0, D3D11_MAP_READ, 0, &mapped))) return false;

    stats = AlphaDumpStats{};
    stats.width = desc.Width;
    stats.height = desc.Height;
    std::vector<uint8_t> straight(static_cast<size_t>(desc.Width) * desc.Height * 4u, 0);

    for (UINT y = 0; y < desc.Height; ++y) {
      const uint8_t* srcRow = static_cast<const uint8_t*>(mapped.pData) + y * mapped.RowPitch;
      uint8_t* dstRow = straight.data() + static_cast<size_t>(y) * desc.Width * 4u;
      for (UINT x = 0; x < desc.Width; ++x) {
        uint8_t b = srcRow[x * 4 + 0];
        uint8_t g = srcRow[x * 4 + 1];
        uint8_t r = srcRow[x * 4 + 2];
        uint8_t a = srcRow[x * 4 + 3];
        if (a == 0) {
          ++stats.transparentPixels;
          dstRow[x * 4 + 0] = 0;
          dstRow[x * 4 + 1] = 0;
          dstRow[x * 4 + 2] = 0;
          dstRow[x * 4 + 3] = 0;
        } else {
          if (a == 255) ++stats.opaquePixels;
          else ++stats.semiTransparentPixels;
          // Un-premultiply so straight-alpha PNG preserves exact neon glow & glass tint
          dstRow[x * 4 + 0] = static_cast<uint8_t>((std::min)(255, (static_cast<int>(b) * 255 + a / 2) / a));
          dstRow[x * 4 + 1] = static_cast<uint8_t>((std::min)(255, (static_cast<int>(g) * 255 + a / 2) / a));
          dstRow[x * 4 + 2] = static_cast<uint8_t>((std::min)(255, (static_cast<int>(r) * 255 + a / 2) / a));
          dstRow[x * 4 + 3] = a;
        }
      }
    }
    d3dContext_->Unmap(staging.Get(), 0);

    Microsoft::WRL::ComPtr<IWICStream> stream;
    if (FAILED(wicFactory_->CreateStream(&stream))) return false;
    if (FAILED(stream->InitializeFromFilename(outPath.c_str(), GENERIC_WRITE))) return false;

    Microsoft::WRL::ComPtr<IWICBitmapEncoder> encoder;
    if (FAILED(wicFactory_->CreateEncoder(GUID_ContainerFormatPng, nullptr, &encoder))) return false;
    if (FAILED(encoder->Initialize(stream.Get(), WICBitmapEncoderNoCache))) return false;

    Microsoft::WRL::ComPtr<IWICBitmapFrameEncode> frame;
    if (FAILED(encoder->CreateNewFrame(&frame, nullptr))) return false;
    if (FAILED(frame->Initialize(nullptr))) return false;
    if (FAILED(frame->SetSize(desc.Width, desc.Height))) return false;
    WICPixelFormatGUID pf = GUID_WICPixelFormat32bppBGRA;
    if (FAILED(frame->SetPixelFormat(&pf))) return false;
    if (FAILED(frame->WritePixels(desc.Height, desc.Width * 4u, static_cast<UINT>(straight.size()), straight.data()))) {
      return false;
    }
    if (FAILED(frame->Commit())) return false;
    return SUCCEEDED(encoder->Commit());
  }

  std::vector<std::string> DrainEditedStagePayloads() {
    std::vector<std::string> out;
    out.swap(pendingStageMsgs_);
    return out;
  }

  bool ConsumeHotkeyToggle(bool& outNewEdit) {
    if (!hotkeyToggled_) return false;
    hotkeyToggled_ = false;
    outNewEdit = editMode_;
    return true;
  }

  bool VerifyWindowCaptureReady(std::string& outJson) const {
    bool hasHwnd = (hwnd_ != nullptr);
    bool visible = hasHwnd && (IsWindowVisible(hwnd_) != 0);
    LONG_PTR style = hasHwnd ? GetWindowLongPtrW(hwnd_, GWL_STYLE) : 0;
    LONG_PTR exStyle = hasHwnd ? GetWindowLongPtrW(hwnd_, GWL_EXSTYLE) : 0;
    bool isToolWindow = (exStyle & WS_EX_TOOLWINDOW) != 0;
    bool isAppWindow = (exStyle & WS_EX_APPWINDOW) != 0;
    bool minimizeBox = (style & WS_MINIMIZEBOX) != 0;
    bool sysMenu = (style & WS_SYSMENU) != 0;

    RECT wr{}, cr{};
    bool borderlessExact = false;
    if (hasHwnd && GetWindowRect(hwnd_, &wr) && GetClientRect(hwnd_, &cr)) {
      LONG winW = wr.right - wr.left;
      LONG winH = wr.bottom - wr.top;
      LONG cliW = cr.right - cr.left;
      LONG cliH = cr.bottom - cr.top;
      borderlessExact = (winW == static_cast<LONG>(width_) && winH == static_cast<LONG>(height_) &&
                         cliW == static_cast<LONG>(width_) && cliH == static_cast<LONG>(height_));
    }

    bool canMinimize = false;
    if (hasHwnd && minimizeBox) {
      ShowWindow(hwnd_, SW_MINIMIZE);
      bool minimized = (IsIconic(hwnd_) != 0);
      ShowWindow(hwnd_, SW_RESTORE);
      bool restored = (IsIconic(hwnd_) == 0) && (IsWindowVisible(hwnd_) != 0);
      canMinimize = minimized && restored;
    }

    bool outputWindowMatches = false;
    bool formatBgra = false;
    DXGI_SWAP_CHAIN_DESC desc{};
    if (swapChain_ && SUCCEEDED(swapChain_->GetDesc(&desc))) {
      outputWindowMatches = hasHwnd && (desc.OutputWindow == hwnd_);
      formatBgra = (desc.BufferDesc.Format == DXGI_FORMAT_B8G8R8A8_UNORM);
    }
    bool ok = hasHwnd && visible && !isToolWindow && isAppWindow &&
              minimizeBox && sysMenu && canMinimize && borderlessExact &&
              outputWindowMatches && formatBgra;
    char buf[512];
    std::snprintf(
        buf, sizeof(buf),
        "{\"ok\":%s,\"visible\":%s,\"toolWindow\":%s,\"appWindow\":%s,"
        "\"minimizeBox\":%s,\"sysMenu\":%s,\"canMinimize\":%s,\"borderlessExact\":%s,"
        "\"outputWindowMatches\":%s,\"formatBgra\":%s,\"width\":%u,\"height\":%u}",
        ok ? "true" : "false",
        visible ? "true" : "false",
        isToolWindow ? "true" : "false",
        isAppWindow ? "true" : "false",
        minimizeBox ? "true" : "false",
        sysMenu ? "true" : "false",
        canMinimize ? "true" : "false",
        borderlessExact ? "true" : "false",
        outputWindowMatches ? "true" : "false",
        formatBgra ? "true" : "false",
        width_, height_);
    outJson = buf;
    return ok;
  }

 private:
  static LRESULT CALLBACK StaticWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    D3dD2dHost* self = nullptr;
    if (msg == WM_NCCREATE) {
      auto* cs = reinterpret_cast<CREATESTRUCTW*>(lParam);
      self = static_cast<D3dD2dHost*>(cs->lpCreateParams);
      SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
    } else {
      self = reinterpret_cast<D3dD2dHost*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    }
    if (self) return self->WndProc(hwnd, msg, wParam, lParam);
    return DefWindowProcW(hwnd, msg, wParam, lParam);
  }

  LRESULT WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    switch (msg) {
      case WM_HOTKEY:
        if (wParam == kEditHotkeyId) {
          SetEditMode(!editMode_);
          hotkeyToggled_ = true;
          return 0;
        }
        if (wParam == kMinimizeHotkeyId) {
          if (IsIconic(hwnd)) {
            ShowWindow(hwnd, SW_RESTORE);
          } else {
            if (editMode_) {
              SetEditMode(false);
              hotkeyToggled_ = true;
            }
            ShowWindow(hwnd, SW_MINIMIZE);
          }
          return 0;
        }
        break;
      case WM_SYSCOMMAND:
        if ((wParam & 0xFFF0) == SC_MINIMIZE && editMode_) {
          SetEditMode(false);
          hotkeyToggled_ = true;
        }
        break;
      case WM_LBUTTONDOWN:
        if (editMode_ && module_) {
          float x = static_cast<float>(static_cast<short>(LOWORD(lParam)));
          float y = static_cast<float>(static_cast<short>(HIWORD(lParam)));
          if (module_->OnPointerDown(x, y, NowSec())) {
            SetCapture(hwnd);
          }
          return 0;
        }
        break;
      case WM_SETCURSOR:
        if (editMode_ && module_ && LOWORD(lParam) == HTCLIENT) {
          POINT pt{};
          GetCursorPos(&pt);
          ScreenToClient(hwnd, &pt);
          SetCursor(LoadCursorW(nullptr, module_->QueryCursor(static_cast<float>(pt.x), static_cast<float>(pt.y))));
          return TRUE;
        }
        break;
      case WM_MOUSEMOVE:
        if (editMode_ && module_) {
          float x = static_cast<float>(static_cast<short>(LOWORD(lParam)));
          float y = static_cast<float>(static_cast<short>(HIWORD(lParam)));
          module_->OnPointerMove(x, y, NowSec());
          for (auto& liveMsg : module_->ConsumeLiveOutboundPayloads()) {
            pendingStageMsgs_.push_back(std::move(liveMsg));
          }
          return 0;
        }
        break;
      case WM_LBUTTONUP:
        if (editMode_ && module_) {
          ReleaseCapture();
          float x = static_cast<float>(static_cast<short>(LOWORD(lParam)));
          float y = static_cast<float>(static_cast<short>(HIWORD(lParam)));
          std::string json = module_->OnPointerUp(x, y, NowSec());
          for (auto& liveMsg : module_->ConsumeLiveOutboundPayloads()) {
            pendingStageMsgs_.push_back(std::move(liveMsg));
          }
          if (!json.empty()) pendingStageMsgs_.push_back(std::move(json));
          return 0;
        }
        break;
      case WM_ERASEBKGND:
        return 1;
      case WM_PAINT: {
        PAINTSTRUCT ps{};
        BeginPaint(hwnd, &ps);
        EndPaint(hwnd, &ps);
        return 0;
      }
      case WM_CLOSE:
        PostQuitMessage(0);
        return 0;
      case WM_DESTROY:
        PostQuitMessage(0);
        return 0;
      default:
        break;
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
  }

  static double NowSec() {
    LARGE_INTEGER freq{}, counter{};
    QueryPerformanceFrequency(&freq);
    QueryPerformanceCounter(&counter);
    return static_cast<double>(counter.QuadPart) / static_cast<double>(freq.QuadPart);
  }

  bool CreateHostWindow() {
    HINSTANCE hInst = GetModuleHandleW(nullptr);
    const wchar_t* clsName = L"ObsStreamerSuiteOverlayWnd";
    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = StaticWndProc;
    wc.hInstance = hInst;
    wc.lpszClassName = clsName;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    RegisterClassExW(&wc);

    DWORD exStyle = WS_EX_APPWINDOW | WS_EX_LAYERED;
    if (!editMode_) exStyle |= WS_EX_TRANSPARENT;

    hwnd_ = CreateWindowExW(
        exStyle,
        clsName,
        L"OBS Streamer Suite Overlay",
        WS_POPUP | WS_VISIBLE | WS_MINIMIZEBOX | WS_SYSMENU,
        0, 0, static_cast<int>(width_), static_cast<int>(height_),
        nullptr, nullptr, hInst, this);
    if (!hwnd_) return false;

    SetLayeredWindowAttributes(hwnd_, 0, 255, LWA_ALPHA);
    MARGINS margins = {-1, -1, -1, -1};
    DwmExtendFrameIntoClientArea(hwnd_, &margins);

    hotkeyRegistered_ = (RegisterHotKey(hwnd_, kEditHotkeyId, MOD_CONTROL | MOD_ALT, VK_F9) != 0);
    minimizeHotkeyRegistered_ = (RegisterHotKey(hwnd_, kMinimizeHotkeyId, MOD_CONTROL | MOD_ALT, VK_F10) != 0);
    // Double ShowWindow ensures STARTF_USESHOWWINDOW (SW_HIDE from windowsHide:true) on first call does not hide the HWND
    ShowWindow(hwnd_, SW_SHOWNOACTIVATE);
    ShowWindow(hwnd_, SW_SHOWNA);
    UpdateWindow(hwnd_);
    if (editMode_) {
      SetWindowPos(hwnd_, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
    }
    return true;
  }

  bool CreateD3dAndD2d(bool preferWarp) {
    UINT flags = D3D11_CREATE_DEVICE_BGRA_SUPPORT;
    D3D_FEATURE_LEVEL levels[] = {D3D_FEATURE_LEVEL_11_1, D3D_FEATURE_LEVEL_11_0};
    HRESULT hr = E_FAIL;
    if (!preferWarp) {
      hr = D3D11CreateDevice(
          nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, flags,
          levels, 2, D3D11_SDK_VERSION, &d3dDevice_, nullptr, &d3dContext_);
    }
    if (FAILED(hr)) {
      hr = D3D11CreateDevice(
          nullptr, D3D_DRIVER_TYPE_WARP, nullptr, flags,
          levels, 2, D3D11_SDK_VERSION, &d3dDevice_, nullptr, &d3dContext_);
    }
    if (FAILED(hr)) return false;

    D2D1_FACTORY_OPTIONS opts{};
    if (FAILED(D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, __uuidof(ID2D1Factory1), &opts, &d2dFactory_))) {
      return false;
    }

    Microsoft::WRL::ComPtr<IDXGIDevice> dxgiDevice;
    if (FAILED(d3dDevice_.As(&dxgiDevice))) return false;
    if (FAILED(d2dFactory_->CreateDevice(dxgiDevice.Get(), &d2dDevice_))) return false;
    if (FAILED(d2dDevice_->CreateDeviceContext(D2D1_DEVICE_CONTEXT_OPTIONS_NONE, &d2dContext_))) {
      return false;
    }
    d2dContext_->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE);

    if (FAILED(DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory),
                                   reinterpret_cast<IUnknown**>(dwriteFactory_.GetAddressOf())))) {
      return false;
    }
    if (FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER,
                                IID_PPV_ARGS(&wicFactory_)))) {
      return false;
    }
    return true;
  }

  bool CreateHwndSwapChain() {
    Microsoft::WRL::ComPtr<IDXGIDevice> dxgiDevice;
    if (FAILED(d3dDevice_.As(&dxgiDevice))) return false;
    Microsoft::WRL::ComPtr<IDXGIAdapter> adapter;
    if (FAILED(dxgiDevice->GetAdapter(&adapter))) return false;
    Microsoft::WRL::ComPtr<IDXGIFactory> factory;
    if (FAILED(adapter->GetParent(IID_PPV_ARGS(&factory)))) return false;

    DXGI_SWAP_CHAIN_DESC sd{};
    sd.BufferCount = 1;
    sd.BufferDesc.Width = width_;
    sd.BufferDesc.Height = height_;
    sd.BufferDesc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
    sd.BufferDesc.RefreshRate.Numerator = 60;
    sd.BufferDesc.RefreshRate.Denominator = 1;
    sd.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    sd.OutputWindow = hwnd_;
    sd.SampleDesc.Count = 1;
    sd.SampleDesc.Quality = 0;
    sd.Windowed = TRUE;
    sd.SwapEffect = DXGI_SWAP_EFFECT_DISCARD;

    if (FAILED(factory->CreateSwapChain(d3dDevice_.Get(), &sd, &swapChain_))) {
      return false;
    }
    factory->MakeWindowAssociation(hwnd_, DXGI_MWA_NO_ALT_ENTER);
    return true;
  }

  bool CreateOffscreenTarget() {
    D3D11_TEXTURE2D_DESC td{};
    td.Width = width_;
    td.Height = height_;
    td.MipLevels = 1;
    td.ArraySize = 1;
    td.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
    td.SampleDesc.Count = 1;
    td.Usage = D3D11_USAGE_DEFAULT;
    td.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
    return SUCCEEDED(d3dDevice_->CreateTexture2D(&td, nullptr, &offscreenTex_));
  }

  bool BindTargetBitmap() {
    Microsoft::WRL::ComPtr<IDXGISurface> surface;
    if (swapChain_) {
      if (FAILED(swapChain_->GetBuffer(0, IID_PPV_ARGS(&surface)))) return false;
    } else if (offscreenTex_) {
      if (FAILED(offscreenTex_.As(&surface))) return false;
    } else {
      return false;
    }
    D2D1_BITMAP_PROPERTIES1 bp = D2D1::BitmapProperties1(
        D2D1_BITMAP_OPTIONS_TARGET | D2D1_BITMAP_OPTIONS_CANNOT_DRAW,
        D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED));
    if (FAILED(d2dContext_->CreateBitmapFromDxgiSurface(surface.Get(), &bp, &d2dTargetBitmap_))) {
      return false;
    }
    d2dContext_->SetTarget(d2dTargetBitmap_.Get());
    return true;
  }

  uint32_t width_ = 1920;
  uint32_t height_ = 1080;
  bool editMode_ = false;
  bool comInit_ = false;
  bool hotkeyRegistered_ = false;
  bool minimizeHotkeyRegistered_ = false;
  bool hotkeyToggled_ = false;
  HWND hwnd_ = nullptr;
  IOverlayModule* module_ = nullptr;
  std::vector<std::string> pendingStageMsgs_;

  Microsoft::WRL::ComPtr<ID3D11Device> d3dDevice_;
  Microsoft::WRL::ComPtr<ID3D11DeviceContext> d3dContext_;
  Microsoft::WRL::ComPtr<IDXGISwapChain> swapChain_;
  Microsoft::WRL::ComPtr<ID3D11Texture2D> offscreenTex_;
  Microsoft::WRL::ComPtr<ID2D1Factory1> d2dFactory_;
  Microsoft::WRL::ComPtr<ID2D1Device> d2dDevice_;
  Microsoft::WRL::ComPtr<ID2D1DeviceContext> d2dContext_;
  Microsoft::WRL::ComPtr<ID2D1Bitmap1> d2dTargetBitmap_;
  Microsoft::WRL::ComPtr<IDWriteFactory> dwriteFactory_;
  Microsoft::WRL::ComPtr<IWICImagingFactory> wicFactory_;
  bool spoutEnabled_ = false;
  std::string spoutName_;
  Spout2Sender spoutSender_;
};

}  // namespace suite::native
