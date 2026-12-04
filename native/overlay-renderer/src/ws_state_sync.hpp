#pragma once

#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <winsock2.h>
#include <ws2tcpip.h>

#include <atomic>
#include <chrono>
#include <cstdint>
#include <deque>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace suite::native {

class WsStateSync {
 public:
  WsStateSync(std::string host, int port, std::string path)
      : host_(std::move(host)), port_(std::to_string(port)), path_(std::move(path)) {
    wakeEvent_ = CreateEventW(nullptr, FALSE, FALSE, nullptr);
  }

  ~WsStateSync() {
    Stop();
    if (wakeEvent_) {
      CloseHandle(wakeEvent_);
      wakeEvent_ = nullptr;
    }
  }

  void Start() {
    if (running_.exchange(true)) return;
    WSADATA wsa{};
    wsaOk_ = (WSAStartup(MAKEWORD(2, 2), &wsa) == 0);
    worker_ = std::thread([this] { RunLoop(); });
  }

  void Stop() {
    if (!running_.exchange(false)) return;
    CloseSocket();
    if (worker_.joinable()) worker_.join();
    if (wsaOk_) {
      WSACleanup();
      wsaOk_ = false;
    }
  }

  void SendText(std::string payload) {
    if (!running_.load()) return;
    std::lock_guard<std::mutex> lock(outMu_);
    if (outbound_.size() >= 128) outbound_.pop_front();
    outbound_.push_back(std::move(payload));
  }

  std::vector<std::string> DrainInbound() {
    std::vector<std::string> out;
    std::lock_guard<std::mutex> lock(inMu_);
    while (!inbound_.empty()) {
      out.push_back(std::move(inbound_.front()));
      inbound_.pop_front();
    }
    return out;
  }

  bool IsConnected() const { return connected_.load(); }
  HANDLE WakeEvent() const { return wakeEvent_; }

 private:
  void CloseSocket() {
    SOCKET s = sock_.exchange(INVALID_SOCKET);
    if (s != INVALID_SOCKET) {
      closesocket(s);
    }
    connected_.store(false);
  }

  static bool SendAll(SOCKET s, const char* data, size_t len) {
    size_t off = 0;
    while (off < len) {
      int sent = send(s, data + off, static_cast<int>(len - off), 0);
      if (sent <= 0) return false;
      off += static_cast<size_t>(sent);
    }
    return true;
  }

  static bool SendWsFrame(SOCKET s, uint8_t opcode, const std::string& payload) {
    uint8_t header[14];
    size_t hdrLen = 0;
    header[0] = static_cast<uint8_t>(0x80u | (opcode & 0x0Fu));
    size_t len = payload.size();
    if (len <= 125) {
      header[1] = static_cast<uint8_t>(0x80u | len);
      hdrLen = 2;
    } else if (len <= 65535) {
      header[1] = static_cast<uint8_t>(0x80u | 126u);
      header[2] = static_cast<uint8_t>((len >> 8) & 0xFFu);
      header[3] = static_cast<uint8_t>(len & 0xFFu);
      hdrLen = 4;
    } else {
      header[1] = static_cast<uint8_t>(0x80u | 127u);
      uint64_t l64 = static_cast<uint64_t>(len);
      for (int i = 0; i < 8; ++i) {
        header[2 + i] = static_cast<uint8_t>((l64 >> (56 - i * 8)) & 0xFFu);
      }
      hdrLen = 10;
    }
    const uint8_t mask[4] = {0x37u, 0x9Au, 0xC4u, 0x19u};
    for (int i = 0; i < 4; ++i) header[hdrLen + i] = mask[i];
    hdrLen += 4;

    std::string packet;
    packet.resize(hdrLen + len);
    std::memcpy(packet.data(), header, hdrLen);
    for (size_t i = 0; i < len; ++i) {
      packet[hdrLen + i] = static_cast<char>(static_cast<uint8_t>(payload[i]) ^ mask[i & 3u]);
    }
    return SendAll(s, packet.data(), packet.size());
  }

  bool ConnectHandshake(SOCKET& outSock, std::string& initialLeftover) {
    addrinfo hints{};
    hints.ai_family = AF_UNSPEC;
    hints.ai_socktype = SOCK_STREAM;
    hints.ai_protocol = IPPROTO_TCP;
    addrinfo* res = nullptr;
    if (getaddrinfo(host_.c_str(), port_.c_str(), &hints, &res) != 0 || !res) {
      return false;
    }
    SOCKET s = INVALID_SOCKET;
    for (addrinfo* p = res; p != nullptr; p = p->ai_next) {
      s = socket(p->ai_family, p->ai_socktype, p->ai_protocol);
      if (s == INVALID_SOCKET) continue;
      DWORD timeoutMs = 40;
      setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, reinterpret_cast<const char*>(&timeoutMs), sizeof(timeoutMs));
      DWORD sndTimeout = 1500;
      setsockopt(s, SOL_SOCKET, SO_SNDTIMEO, reinterpret_cast<const char*>(&sndTimeout), sizeof(sndTimeout));
      BOOL nodelay = TRUE;
      setsockopt(s, IPPROTO_TCP, TCP_NODELAY, reinterpret_cast<const char*>(&nodelay), sizeof(nodelay));
      if (connect(s, p->ai_addr, static_cast<int>(p->ai_addrlen)) == 0) break;
      closesocket(s);
      s = INVALID_SOCKET;
    }
    freeaddrinfo(res);
    if (s == INVALID_SOCKET) return false;

    const std::string req =
        "GET " + path_ + " HTTP/1.1\r\n"
        "Host: " + host_ + ":" + port_ + "\r\n"
        "Upgrade: websocket\r\n"
        "Connection: Upgrade\r\n"
        "Sec-WebSocket-Key: dGhlIHNhbXBsZSBub25jZQ==\r\n"
        "Sec-WebSocket-Version: 13\r\n\r\n";
    if (!SendAll(s, req.data(), req.size())) {
      closesocket(s);
      return false;
    }

    std::string hdrBuf;
    char tmp[2048];
    auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(1800);
    while (std::chrono::steady_clock::now() < deadline && running_.load()) {
      int n = recv(s, tmp, sizeof(tmp), 0);
      if (n > 0) {
        hdrBuf.append(tmp, static_cast<size_t>(n));
        auto pos = hdrBuf.find("\r\n\r\n");
        if (pos != std::string::npos) {
          if (hdrBuf.substr(0, pos).find("101") == std::string::npos) {
            closesocket(s);
            return false;
          }
          initialLeftover = hdrBuf.substr(pos + 4);
          outSock = s;
          sock_.store(s);
          connected_.store(true);
          return true;
        }
      } else if (n == 0) {
        break;
      } else {
        int err = WSAGetLastError();
        if (err != WSAETIMEDOUT && err != WSAEWOULDBLOCK) break;
      }
    }
    closesocket(s);
    return false;
  }

  void RunLoop() {
    int backoffMs = 250;
    while (running_.load()) {
      SOCKET s = INVALID_SOCKET;
      std::string buf;
      if (!ConnectHandshake(s, buf)) {
        std::this_thread::sleep_for(std::chrono::milliseconds(backoffMs));
        backoffMs = (std::min)(3000, backoffMs * 2);
        continue;
      }
      backoffMs = 250;

      std::string fragMsg;
      uint8_t fragOp = 0;
      char recvTmp[8192];

      while (running_.load() && connected_.load()) {
        // Flush outbound messages
        {
          std::deque<std::string> batch;
          {
            std::lock_guard<std::mutex> lock(outMu_);
            batch.swap(outbound_);
          }
          bool sendOk = true;
          for (const auto& msg : batch) {
            if (!SendWsFrame(s, 0x1, msg)) {
              sendOk = false;
              break;
            }
          }
          if (!sendOk) break;
        }

        int n = recv(s, recvTmp, sizeof(recvTmp), 0);
        if (n > 0) {
          buf.append(recvTmp, static_cast<size_t>(n));
        } else if (n == 0) {
          break;
        } else {
          int err = WSAGetLastError();
          if (err != WSAETIMEDOUT && err != WSAEWOULDBLOCK) break;
        }

        size_t pos = 0;
        bool disconnect = false;
        while (buf.size() - pos >= 2) {
          uint8_t b0 = static_cast<uint8_t>(buf[pos]);
          uint8_t b1 = static_cast<uint8_t>(buf[pos + 1]);
          bool fin = (b0 & 0x80u) != 0;
          uint8_t opcode = b0 & 0x0Fu;
          bool masked = (b1 & 0x80u) != 0;
          uint64_t len = b1 & 0x7Fu;
          size_t hdr = 2;
          if (len == 126) {
            if (buf.size() - pos < 4) break;
            len = (static_cast<uint64_t>(static_cast<uint8_t>(buf[pos + 2])) << 8) |
                  static_cast<uint64_t>(static_cast<uint8_t>(buf[pos + 3]));
            hdr = 4;
          } else if (len == 127) {
            if (buf.size() - pos < 10) break;
            len = 0;
            for (int i = 0; i < 8; ++i) {
              len = (len << 8) | static_cast<uint64_t>(static_cast<uint8_t>(buf[pos + 2 + i]));
            }
            hdr = 10;
          }
          size_t maskLen = masked ? 4 : 0;
          if (len > 4 * 1024 * 1024) {
            disconnect = true;
            break;
          }
          if (buf.size() - pos < hdr + maskLen + static_cast<size_t>(len)) break;

          size_t dataStart = pos + hdr + maskLen;
          std::string payload = buf.substr(dataStart, static_cast<size_t>(len));
          if (masked) {
            for (size_t i = 0; i < payload.size(); ++i) {
              payload[i] = static_cast<char>(
                  static_cast<uint8_t>(payload[i]) ^ static_cast<uint8_t>(buf[pos + hdr + (i & 3u)]));
            }
          }
          pos = dataStart + static_cast<size_t>(len);

          if (opcode == 0x8) {
            disconnect = true;
            break;
          } else if (opcode == 0x9) {
            SendWsFrame(s, 0xA, payload);
          } else if (opcode == 0x1 || opcode == 0x2) {
            if (fin) {
              fragMsg.clear();
              fragOp = 0;
              PushInbound(std::move(payload));
            } else {
              fragOp = opcode;
              fragMsg = std::move(payload);
            }
          } else if (opcode == 0x0 && fragOp != 0) {
            fragMsg.append(payload);
            if (fin) {
              fragOp = 0;
              PushInbound(std::move(fragMsg));
              fragMsg.clear();
            }
          }
        }
        if (pos > 0) buf.erase(0, pos);
        if (disconnect) break;
      }

      CloseSocket();
    }
  }

  void PushInbound(std::string msg) {
    std::lock_guard<std::mutex> lock(inMu_);
    if (inbound_.size() >= 2048) inbound_.pop_front();
    inbound_.push_back(std::move(msg));
    if (wakeEvent_) SetEvent(wakeEvent_);
  }

  std::string host_;
  std::string port_;
  std::string path_;
  std::atomic<bool> running_{false};
  std::atomic<bool> connected_{false};
  std::atomic<SOCKET> sock_{INVALID_SOCKET};
  HANDLE wakeEvent_ = nullptr;
  bool wsaOk_ = false;
  std::thread worker_;
  std::mutex inMu_;
  std::deque<std::string> inbound_;
  std::mutex outMu_;
  std::deque<std::string> outbound_;
};

}  // namespace suite::native
