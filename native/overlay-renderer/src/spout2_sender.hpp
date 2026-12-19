#pragma once

// Clean-room MIT implementation of the Spout2 DX11 shared-texture sender wire protocol.
// Compatible with Spout2 v2.007 receivers including obs-spout2-plugin.

#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <d3d11_1.h>
#include <dxgi1_3.h>
#include <wrl/client.h>

#include <algorithm>
#include <climits>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <set>
#include <string>

namespace suite::native {

constexpr size_t kSpoutMaxSenderNameLen = 256;
constexpr size_t kSpoutDefaultMaxSenders = 256;
constexpr DWORD kSpoutWaitTimeoutMs = 67;

struct SpoutSharedTextureInfo {
  uint32_t shareHandle;
  uint32_t width;
  uint32_t height;
  uint32_t format;
  uint32_t usage;
  uint8_t description[256];
  uint32_t partnerId;
};
static_assert(sizeof(SpoutSharedTextureInfo) == 280, "Spout2 SharedTextureInfo must be 280 bytes");

class SpoutSharedMap {
 public:
  SpoutSharedMap() = default;
  ~SpoutSharedMap() { Close(); }

  SpoutSharedMap(const SpoutSharedMap&) = delete;
  SpoutSharedMap& operator=(const SpoutSharedMap&) = delete;

  bool CreateOrOpen(const char* name, size_t sizeBytes) {
    Close();
    if (!name || !*name || sizeBytes == 0) return false;
    name_ = name;
    size_ = sizeBytes;

    std::string mutexName = name_ + "_mutex";
    mutex_ = CreateMutexA(nullptr, FALSE, mutexName.c_str());
    if (!mutex_) return false;

    map_ = CreateFileMappingA(
        INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE,
        0, static_cast<DWORD>(sizeBytes), name_.c_str());
    if (!map_) {
      Close();
      return false;
    }

    view_ = static_cast<char*>(MapViewOfFile(map_, FILE_MAP_ALL_ACCESS, 0, 0, 0));
    if (!view_) {
      Close();
      return false;
    }
    return true;
  }

  bool OpenExisting(const char* name) {
    Close();
    if (!name || !*name) return false;
    name_ = name;
    std::string mutexName = name_ + "_mutex";
    mutex_ = OpenMutexA(SYNCHRONIZE | MUTEX_MODIFY_STATE, FALSE, mutexName.c_str());
    if (!mutex_) {
      mutex_ = CreateMutexA(nullptr, FALSE, mutexName.c_str());
    }
    map_ = OpenFileMappingA(FILE_MAP_ALL_ACCESS, FALSE, name_.c_str());
    if (!map_) {
      Close();
      return false;
    }
    view_ = static_cast<char*>(MapViewOfFile(map_, FILE_MAP_ALL_ACCESS, 0, 0, 0));
    if (!view_) {
      Close();
      return false;
    }
    MEMORY_BASIC_INFORMATION mbi{};
    if (VirtualQuery(view_, &mbi, sizeof(mbi)) != 0) {
      size_ = mbi.RegionSize;
    }
    return true;
  }

  char* Lock() {
    if (!view_ || !mutex_) return nullptr;
    DWORD w = WaitForSingleObject(mutex_, kSpoutWaitTimeoutMs);
    if (w == WAIT_OBJECT_0 || w == WAIT_ABANDONED) {
      return view_;
    }
    return nullptr;
  }

  void Unlock() {
    if (mutex_) ReleaseMutex(mutex_);
  }

  size_t Size() const { return size_; }
  bool IsOpen() const { return view_ != nullptr; }

  void Close() {
    if (view_) {
      UnmapViewOfFile(view_);
      view_ = nullptr;
    }
    if (map_) {
      CloseHandle(map_);
      map_ = nullptr;
    }
    if (mutex_) {
      CloseHandle(mutex_);
      mutex_ = nullptr;
    }
    size_ = 0;
    name_.clear();
  }

 private:
  std::string name_;
  HANDLE map_ = nullptr;
  HANDLE mutex_ = nullptr;
  char* view_ = nullptr;
  size_t size_ = 0;
};

class Spout2Sender {
 public:
  Spout2Sender() = default;
  ~Spout2Sender() { Release(); }

  Spout2Sender(const Spout2Sender&) = delete;
  Spout2Sender& operator=(const Spout2Sender&) = delete;

  bool Init(ID3D11Device* device, const std::string& senderName, uint32_t width, uint32_t height,
            DXGI_FORMAT format = DXGI_FORMAT_B8G8R8A8_UNORM) {
    if (!device || senderName.empty() || width == 0 || height == 0) return false;
    std::string cleanName = senderName.substr(0, kSpoutMaxSenderNameLen - 1);

    if (initialized_ && senderName_ == cleanName && width_ == width && height_ == height &&
        format_ == format && sharedTex_ && shareHandle_ != nullptr) {
      return true;
    }

    bool nameChanged = (!initialized_ || senderName_ != cleanName);
    if (nameChanged && initialized_) {
      Release();
    } else {
      sharedTex_.Reset();
      shareHandle_ = nullptr;
    }

    senderName_ = cleanName;
    width_ = width;
    height_ = height;
    format_ = format;

    D3D11_TEXTURE2D_DESC td{};
    td.Width = width_;
    td.Height = height_;
    td.MipLevels = 1;
    td.ArraySize = 1;
    td.Format = format_;
    td.SampleDesc.Count = 1;
    td.SampleDesc.Quality = 0;
    td.Usage = D3D11_USAGE_DEFAULT;
    td.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
    td.CPUAccessFlags = 0;
    td.MiscFlags = D3D11_RESOURCE_MISC_SHARED;

    HRESULT hr = device->CreateTexture2D(&td, nullptr, &sharedTex_);
    if (FAILED(hr) || !sharedTex_) {
      Release();
      return false;
    }

    Microsoft::WRL::ComPtr<IDXGIResource> dxgiRes;
    hr = sharedTex_.As(&dxgiRes);
    if (FAILED(hr) || !dxgiRes) {
      Release();
      return false;
    }
    hr = dxgiRes->GetSharedHandle(&shareHandle_);
    if (FAILED(hr) || !shareHandle_) {
      Release();
      return false;
    }

    if (!senderInfoMap_.IsOpen()) {
      if (!senderInfoMap_.CreateOrOpen(senderName_.c_str(), sizeof(SpoutSharedTextureInfo))) {
        Release();
        return false;
      }
    }

    WriteSenderInfo();

    if (!accessMutex_) {
      std::string accName = senderName_ + "_SpoutAccessMutex";
      accessMutex_ = CreateMutexA(nullptr, FALSE, accName.c_str());
    }
    if (!countSem_) {
      std::string semName = senderName_ + "_Count_Semaphore";
      countSem_ = CreateSemaphoreA(nullptr, 0, LONG_MAX, semName.c_str());
    }
    if (!registered_) {
      registered_ = RegisterSenderName(senderName_);
    }

    initialized_ = true;
    return true;
  }

  bool SendTexture(ID3D11Device* device, ID3D11DeviceContext* ctx, ID3D11Texture2D* srcTex) {
    if (!device || !ctx || !srcTex) return false;
    D3D11_TEXTURE2D_DESC srcDesc{};
    srcTex->GetDesc(&srcDesc);
    if (!initialized_ || srcDesc.Width != width_ || srcDesc.Height != height_ || srcDesc.Format != format_) {
      if (!Init(device, senderName_.empty() ? "OBS-Streamer-Suite" : senderName_,
                srcDesc.Width, srcDesc.Height, srcDesc.Format)) {
        return false;
      }
    }

    bool locked = false;
    if (accessMutex_) {
      DWORD w = WaitForSingleObject(accessMutex_, kSpoutWaitTimeoutMs);
      locked = (w == WAIT_OBJECT_0 || w == WAIT_ABANDONED);
      if (!locked) return false;
    }

    ctx->CopyResource(sharedTex_.Get(), srcTex);
    ctx->Flush();
    SignalNewFrame();

    if (locked) {
      ReleaseMutex(accessMutex_);
    }
    ++framesSent_;
    return true;
  }

  void Release() {
    if (registered_ && !senderName_.empty()) {
      UnregisterSenderName(senderName_);
      registered_ = false;
    }
    senderInfoMap_.Close();
    activeSenderMap_.Close();
    senderNamesMap_.Close();
    if (countSem_) {
      CloseHandle(countSem_);
      countSem_ = nullptr;
    }
    if (accessMutex_) {
      CloseHandle(accessMutex_);
      accessMutex_ = nullptr;
    }
    sharedTex_.Reset();
    shareHandle_ = nullptr;
    initialized_ = false;
    width_ = 0;
    height_ = 0;
  }

  bool IsInitialized() const { return initialized_; }
  const std::string& Name() const { return senderName_; }
  HANDLE ShareHandle() const { return shareHandle_; }
  uint64_t FramesSent() const { return framesSent_; }

  static bool ReadSenderInfo(const std::string& senderName, SpoutSharedTextureInfo& outInfo) {
    SpoutSharedMap infoMap;
    if (!infoMap.OpenExisting(senderName.c_str())) return false;
    char* pBuf = infoMap.Lock();
    if (!pBuf) return false;
    std::memcpy(&outInfo, pBuf, sizeof(SpoutSharedTextureInfo));
    infoMap.Unlock();
    return true;
  }

  static bool IsSenderRegistered(const std::string& senderName) {
    SpoutSharedMap namesMap;
    if (!namesMap.OpenExisting("SpoutSenderNames")) return false;
    char* pBuf = namesMap.Lock();
    if (!pBuf) return false;
    std::set<std::string> names;
    size_t slots = (std::max)(size_t(1), namesMap.Size() / kSpoutMaxSenderNameLen);
    ReadSenderSet(pBuf, names, slots);
    namesMap.Unlock();
    return names.find(senderName) != names.end();
  }

 private:
  static void ReadSenderSet(const char* buffer, std::set<std::string>& out, size_t maxSenders) {
    out.clear();
    if (!buffer) return;
    char entry[kSpoutMaxSenderNameLen]{};
    for (size_t i = 0; i < maxSenders; ++i) {
      const char* slot = buffer + i * kSpoutMaxSenderNameLen;
      if (static_cast<unsigned char>(slot[0]) == 0) break;
      size_t slen = strnlen(slot, kSpoutMaxSenderNameLen - 1);
      std::memcpy(entry, slot, slen);
      entry[slen] = '\0';
      if (entry[0] != '\0') out.insert(entry);
    }
  }

  static void WriteSenderSet(const std::set<std::string>& names, char* buffer, size_t maxSenders) {
    if (!buffer) return;
    size_t i = 0;
    for (const auto& nm : names) {
      if (i >= maxSenders) break;
      char* slot = buffer + i * kSpoutMaxSenderNameLen;
      std::memset(slot, 0, kSpoutMaxSenderNameLen);
      size_t copyLen = (std::min)(nm.size(), kSpoutMaxSenderNameLen - 1);
      std::memcpy(slot, nm.c_str(), copyLen);
      ++i;
    }
    if (i < maxSenders) {
      buffer[i * kSpoutMaxSenderNameLen] = '\0';
    }
  }

  void SetActiveSenderName(const std::string& name) {
    if (name.empty() || name.size() >= kSpoutMaxSenderNameLen) return;
    if (!activeSenderMap_.IsOpen()) {
      if (!activeSenderMap_.CreateOrOpen("ActiveSenderName", kSpoutMaxSenderNameLen)) return;
    }
    char* pBuf = activeSenderMap_.Lock();
    if (!pBuf) return;
    std::memset(pBuf, 0, kSpoutMaxSenderNameLen);
    std::memcpy(pBuf, name.c_str(), name.size() + 1);
    activeSenderMap_.Unlock();
  }

  bool RegisterSenderName(const std::string& name) {
    if (!senderNamesMap_.IsOpen()) {
      if (!senderNamesMap_.CreateOrOpen("SpoutSenderNames", kSpoutDefaultMaxSenders * kSpoutMaxSenderNameLen)) {
        return false;
      }
    }
    char* pBuf = senderNamesMap_.Lock();
    if (!pBuf) return false;
    size_t slots = (std::max)(size_t(1), senderNamesMap_.Size() / kSpoutMaxSenderNameLen);
    std::set<std::string> names;
    ReadSenderSet(pBuf, names, slots);
    // Prune orphaned sender entries whose shared memory map no longer exists
    for (auto it = names.begin(); it != names.end(); ) {
      if (*it != name) {
        HANDLE hProbe = OpenFileMappingA(FILE_MAP_READ, FALSE, it->c_str());
        if (!hProbe) {
          it = names.erase(it);
          continue;
        }
        CloseHandle(hProbe);
      }
      ++it;
    }
    if (names.size() < slots) {
      names.insert(name);
      WriteSenderSet(names, pBuf, slots);
      SetActiveSenderName(name);
    }
    senderNamesMap_.Unlock();
    return true;
  }

  void UnregisterSenderName(const std::string& name) {
    if (!senderNamesMap_.IsOpen()) {
      if (!senderNamesMap_.OpenExisting("SpoutSenderNames")) return;
    }
    char* pBuf = senderNamesMap_.Lock();
    if (!pBuf) return;
    size_t slots = (std::max)(size_t(1), senderNamesMap_.Size() / kSpoutMaxSenderNameLen);
    std::set<std::string> names;
    ReadSenderSet(pBuf, names, slots);
    if (names.erase(name) > 0) {
      WriteSenderSet(names, pBuf, slots);
      if (!names.empty()) {
        if (!activeSenderMap_.IsOpen()) {
          (void)activeSenderMap_.OpenExisting("ActiveSenderName");
        }
        if (activeSenderMap_.IsOpen()) {
          char* aBuf = activeSenderMap_.Lock();
          if (aBuf) {
            bool wasActive = (std::strncmp(aBuf, name.c_str(), kSpoutMaxSenderNameLen) == 0);
            if (wasActive || names.size() == 1) {
              const std::string& next = *names.begin();
              std::memset(aBuf, 0, kSpoutMaxSenderNameLen);
              std::memcpy(aBuf, next.c_str(), (std::min)(next.size(), kSpoutMaxSenderNameLen - 1));
            }
            activeSenderMap_.Unlock();
          }
        }
      }
    }
    senderNamesMap_.Unlock();
  }

  void WriteSenderInfo() {
    char* pBuf = senderInfoMap_.Lock();
    if (!pBuf) return;
    SpoutSharedTextureInfo info{};
    info.shareHandle = static_cast<uint32_t>(reinterpret_cast<uintptr_t>(shareHandle_));
    info.width = width_;
    info.height = height_;
    info.format = static_cast<uint32_t>(format_);
    info.usage = 0;
    char exePath[256]{};
    DWORD n = GetModuleFileNameA(nullptr, exePath, sizeof(exePath) - 1);
    if (n > 0) {
      std::memcpy(info.description, exePath, (std::min)(static_cast<size_t>(n), sizeof(info.description) - 1));
    }
    info.partnerId = 0;
    std::memcpy(pBuf, &info, sizeof(info));
    senderInfoMap_.Unlock();
  }

  void SignalNewFrame() {
    if (!countSem_) return;
    // Standard Spout2 frame-count semaphore convention: unconditionally increment by 1 per frame
    ReleaseSemaphore(countSem_, 1, nullptr);
  }

  std::string senderName_;
  uint32_t width_ = 0;
  uint32_t height_ = 0;
  DXGI_FORMAT format_ = DXGI_FORMAT_B8G8R8A8_UNORM;
  Microsoft::WRL::ComPtr<ID3D11Texture2D> sharedTex_;
  HANDLE shareHandle_ = nullptr;
  SpoutSharedMap senderInfoMap_;
  SpoutSharedMap senderNamesMap_;
  SpoutSharedMap activeSenderMap_;
  HANDLE accessMutex_ = nullptr;
  HANDLE countSem_ = nullptr;
  bool registered_ = false;
  bool initialized_ = false;
  uint64_t framesSent_ = 0;
};

struct SpoutVerifyStats {
  bool senderRegistered = false;
  bool infoReadable = false;
  bool crossDeviceOpened = false;
  bool cleanedUp = false;
  uint32_t width = 0;
  uint32_t height = 0;
  uint32_t format = 0;
  uint64_t transparentPixels = 0;
  uint64_t semiTransparentPixels = 0;
  uint64_t opaquePixels = 0;
};

inline bool VerifySpout2CrossDeviceZeroCopy(const std::string& senderName, SpoutVerifyStats& outStats) {
  outStats = SpoutVerifyStats{};
  outStats.senderRegistered = Spout2Sender::IsSenderRegistered(senderName);
  SpoutSharedTextureInfo info{};
  outStats.infoReadable = Spout2Sender::ReadSenderInfo(senderName, info);
  if (!outStats.senderRegistered || !outStats.infoReadable || info.shareHandle == 0) {
    return false;
  }
  outStats.width = info.width;
  outStats.height = info.height;
  outStats.format = info.format;

  // Create an independent second D3D11 device (simulating OBS Studio receiving the Spout2 texture)
  D3D_FEATURE_LEVEL levels[] = {D3D_FEATURE_LEVEL_11_1, D3D_FEATURE_LEVEL_11_0};
  Microsoft::WRL::ComPtr<ID3D11Device> rxDev;
  Microsoft::WRL::ComPtr<ID3D11DeviceContext> rxCtx;
  HRESULT hr = D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr,
                                 D3D11_CREATE_DEVICE_BGRA_SUPPORT, levels, 2,
                                 D3D11_SDK_VERSION, &rxDev, nullptr, &rxCtx);
  if (FAILED(hr)) {
    hr = D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr,
                           D3D11_CREATE_DEVICE_BGRA_SUPPORT, levels, 2,
                           D3D11_SDK_VERSION, &rxDev, nullptr, &rxCtx);
  }
  if (FAILED(hr)) {
    return false;
  }

  HANDLE sharedH = reinterpret_cast<HANDLE>(static_cast<uintptr_t>(info.shareHandle));
  Microsoft::WRL::ComPtr<ID3D11Texture2D> rxTex;
  if (FAILED(rxDev->OpenSharedResource(sharedH, IID_PPV_ARGS(&rxTex))) || !rxTex) {
    return false;
  }
  outStats.crossDeviceOpened = true;

  D3D11_TEXTURE2D_DESC desc{};
  rxTex->GetDesc(&desc);
  D3D11_TEXTURE2D_DESC stDesc = desc;
  stDesc.Usage = D3D11_USAGE_STAGING;
  stDesc.BindFlags = 0;
  stDesc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
  stDesc.MiscFlags = 0;

  Microsoft::WRL::ComPtr<ID3D11Texture2D> staging;
  if (FAILED(rxDev->CreateTexture2D(&stDesc, nullptr, &staging))) return false;
  rxCtx->CopyResource(staging.Get(), rxTex.Get());

  D3D11_MAPPED_SUBRESOURCE mapped{};
  if (FAILED(rxCtx->Map(staging.Get(), 0, D3D11_MAP_READ, 0, &mapped))) return false;
  for (UINT y = 0; y < desc.Height; ++y) {
    const uint8_t* row = static_cast<const uint8_t*>(mapped.pData) + y * mapped.RowPitch;
    for (UINT x = 0; x < desc.Width; ++x) {
      uint8_t a = row[x * 4 + 3];
      if (a == 0) ++outStats.transparentPixels;
      else if (a == 255) ++outStats.opaquePixels;
      else ++outStats.semiTransparentPixels;
    }
  }
  rxCtx->Unmap(staging.Get(), 0);
  return outStats.transparentPixels > 0 && (outStats.opaquePixels + outStats.semiTransparentPixels) > 0;
}

}  // namespace suite::native
