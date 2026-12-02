#pragma once

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <winsock2.h>
#include <ws2tcpip.h>

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <mutex>
#include <string>
#include <thread>

namespace obs_rawinput {

struct WsEndpoint {
  std::string host = "127.0.0.1";
  std::string port = "3030";
  std::string path = "/ws-input";
  bool valid = false;
};

inline WsEndpoint ParseWsUrl(const std::string& raw) {
  WsEndpoint ep;
  std::string work = raw;
  if (work.rfind("ws://", 0) == 0) work = work.substr(5);
  else if (work.rfind("http://", 0) == 0) work = work.substr(7);

  auto slashPos = work.find('/');
  std::string hostPort = slashPos == std::string::npos ? work : work.substr(0, slashPos);
  if (slashPos != std::string::npos) {
    ep.path = work.substr(slashPos);
    if (ep.path.empty() || ep.path[0] != '/') ep.path = "/" + ep.path;
  }
  auto colonPos = hostPort.rfind(':');
  if (colonPos != std::string::npos) {
    ep.host = hostPort.substr(0, colonPos);
    ep.port = hostPort.substr(colonPos + 1);
  } else {
    ep.host = hostPort;
  }
  ep.valid = !ep.host.empty() && !ep.port.empty();
  return ep;
}

class AsyncWsSender {
 public:
  explicit AsyncWsSender(WsEndpoint ep) : ep_(std::move(ep)) {}

  ~AsyncWsSender() { Stop(); }

  void SetHelloPayload(std::string helloJson) {
    std::lock_guard<std::mutex> lock(mu_);
    helloJson_ = std::move(helloJson);
  }

  void Start() {
    if (!ep_.valid || running_.exchange(true)) return;
    WSADATA wsa{};
    wsaInitialized_ = (WSAStartup(MAKEWORD(2, 2), &wsa) == 0);
    worker_ = std::thread([this] { RunLoop(); });
  }

  void Stop() {
    if (!running_.exchange(false)) return;
    cv_.notify_all();
    CloseSocket();
    if (worker_.joinable()) worker_.join();
    if (wsaInitialized_) {
      WSACleanup();
      wsaInitialized_ = false;
    }
  }

  void Enqueue(std::string jsonLine) {
    if (!running_.load()) return;
    {
      std::lock_guard<std::mutex> lock(mu_);
      if (queue_.size() >= 1024) queue_.pop_front();
      queue_.push_back(std::move(jsonLine));
    }
    cv_.notify_one();
  }

 private:
  void CloseSocket() {
    SOCKET s = sock_.exchange(INVALID_SOCKET);
    if (s != INVALID_SOCKET) {
      closesocket(s);
    }
  }

  bool ConnectAndHandshake() {
    addrinfo hints{};
    hints.ai_family = AF_UNSPEC;
    hints.ai_socktype = SOCK_STREAM;
    hints.ai_protocol = IPPROTO_TCP;

    addrinfo* res = nullptr;
    if (getaddrinfo(ep_.host.c_str(), ep_.port.c_str(), &hints, &res) != 0 || !res) {
      return false;
    }

    SOCKET s = INVALID_SOCKET;
    for (addrinfo* p = res; p != nullptr; p = p->ai_next) {
      s = socket(p->ai_family, p->ai_socktype, p->ai_protocol);
      if (s == INVALID_SOCKET) continue;
      DWORD timeoutMs = 1500;
      setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, reinterpret_cast<const char*>(&timeoutMs), sizeof(timeoutMs));
      setsockopt(s, SOL_SOCKET, SO_SNDTIMEO, reinterpret_cast<const char*>(&timeoutMs), sizeof(timeoutMs));
      BOOL nodelay = TRUE;
      setsockopt(s, IPPROTO_TCP, TCP_NODELAY, reinterpret_cast<const char*>(&nodelay), sizeof(nodelay));
      if (connect(s, p->ai_addr, static_cast<int>(p->ai_addrlen)) == 0) break;
      closesocket(s);
      s = INVALID_SOCKET;
    }
    freeaddrinfo(res);
    if (s == INVALID_SOCKET) return false;

    const std::string req =
        "GET " + ep_.path + " HTTP/1.1\r\n"
        "Host: " + ep_.host + ":" + ep_.port + "\r\n"
        "Upgrade: websocket\r\n"
        "Connection: Upgrade\r\n"
        "Sec-WebSocket-Key: dGhlIHNhbXBsZSBub25jZQ==\r\n"
        "Sec-WebSocket-Version: 13\r\n\r\n";
    if (!SendAll(s, req.data(), req.size())) {
      closesocket(s);
      return false;
    }

    char buf[1024];
    int received = 0;
    bool ok = false;
    while (received < static_cast<int>(sizeof(buf) - 1)) {
      int n = recv(s, buf + received, static_cast<int>(sizeof(buf) - 1 - received), 0);
      if (n <= 0) break;
      received += n;
      buf[received] = '\0';
      if (std::string(buf).find("\r\n\r\n") != std::string::npos) {
        ok = (std::string(buf).find("101") != std::string::npos);
        break;
      }
    }
    if (!ok) {
      closesocket(s);
      return false;
    }
    sock_.store(s);
    return true;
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

  bool SendTextFrame(SOCKET s, const std::string& text) {
    const size_t len = text.size();
    std::string frame;
    frame.reserve(len + 14);
    frame.push_back(static_cast<char>(0x81));  // FIN + text opcode
    if (len <= 125) {
      frame.push_back(static_cast<char>(0x80 | len));
    } else if (len <= 65535) {
      frame.push_back(static_cast<char>(0x80 | 126));
      frame.push_back(static_cast<char>((len >> 8) & 0xff));
      frame.push_back(static_cast<char>(len & 0xff));
    } else {
      return false;
    }
    uint32_t seed = static_cast<uint32_t>(GetTickCount64() ^ (GetCurrentProcessId() * 2654435761u));
    const unsigned char mask[4] = {
      static_cast<unsigned char>(seed & 0xff),
      static_cast<unsigned char>((seed >> 8) & 0xff),
      static_cast<unsigned char>((seed >> 16) & 0xff),
      static_cast<unsigned char>((seed >> 24) & 0xff)
    };
    frame.append(reinterpret_cast<const char*>(mask), 4);
    for (size_t i = 0; i < len; ++i) {
      frame.push_back(static_cast<char>(static_cast<unsigned char>(text[i]) ^ mask[i % 4]));
    }
    return SendAll(s, frame.data(), frame.size());
  }

  void RunLoop() {
    while (running_.load()) {
      if (!ConnectAndHandshake()) {
        std::this_thread::sleep_for(std::chrono::milliseconds(600));
        continue;
      }
      {
        std::string helloCopy;
        {
          std::lock_guard<std::mutex> lock(mu_);
          helloCopy = helloJson_;
        }
        SOCKET s = sock_.load();
        if (!helloCopy.empty() && s != INVALID_SOCKET) {
          if (!SendTextFrame(s, helloCopy)) {
            CloseSocket();
            continue;
          }
        }
      }

      while (running_.load() && sock_.load() != INVALID_SOCKET) {
        std::string msg;
        {
          std::unique_lock<std::mutex> lock(mu_);
          cv_.wait_for(lock, std::chrono::milliseconds(200), [this] {
            return !running_.load() || !queue_.empty();
          });
          if (!running_.load()) break;
          if (queue_.empty()) continue;
          msg = std::move(queue_.front());
          queue_.pop_front();
        }
        SOCKET s = sock_.load();
        if (s == INVALID_SOCKET || !SendTextFrame(s, msg)) {
          CloseSocket();
          break;
        }
      }
    }
  }

  WsEndpoint ep_;
  std::atomic<bool> running_{false};
  bool wsaInitialized_ = false;
  std::atomic<SOCKET> sock_{INVALID_SOCKET};
  std::mutex mu_;
  std::condition_variable cv_;
  std::deque<std::string> queue_;
  std::string helloJson_;
  std::thread worker_;
};

}  // namespace obs_rawinput
