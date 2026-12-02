#pragma once

#include <cstdint>
#include <string>
#include <unordered_map>
#include <vector>

namespace obs_rawinput {

// Win32 RAWKEYBOARD / RAWMOUSE constants reproduced portably for cross-platform unit tests.
inline constexpr uint16_t kRiKeyBreak = 0x0001;
inline constexpr uint16_t kRiKeyE0 = 0x0002;
inline constexpr uint16_t kRiKeyE1 = 0x0004;

inline constexpr uint16_t kRiMouseLeftDown = 0x0001;
inline constexpr uint16_t kRiMouseLeftUp = 0x0002;
inline constexpr uint16_t kRiMouseRightDown = 0x0004;
inline constexpr uint16_t kRiMouseRightUp = 0x0008;
inline constexpr uint16_t kRiMouseMiddleDown = 0x0010;
inline constexpr uint16_t kRiMouseMiddleUp = 0x0020;
inline constexpr uint16_t kRiMouseButton4Down = 0x0040;
inline constexpr uint16_t kRiMouseButton4Up = 0x0080;
inline constexpr uint16_t kRiMouseButton5Down = 0x0100;
inline constexpr uint16_t kRiMouseButton5Up = 0x0200;
inline constexpr uint16_t kRiMouseWheel = 0x0400;
inline constexpr uint16_t kMouseMoveAbsolute = 0x0001;

struct RawKeyPacket {
  uint16_t makeCode = 0;
  uint16_t flags = 0;
  uint16_t vKey = 0;
};

struct RawMousePacket {
  uint16_t usFlags = 0;
  uint16_t buttonFlags = 0;
  int16_t buttonData = 0;
  int32_t lastX = 0;
  int32_t lastY = 0;
};

struct InputEvent {
  std::string kind;   // "key" | "mouse" | "wheel"
  std::string code;   // e.g. "W", "LSHIFT", "MOUSE1", "WHEEL_UP"
  bool down = false;  // true=pressed, false=released
  int32_t delta = 0;  // wheel delta if kind == "wheel"
};

inline const char* MapVKeyFallback(uint16_t vk) {
  if (vk >= 'A' && vk <= 'Z') {
    static const char* kLetters[26] = {
      "A","B","C","D","E","F","G","H","I","J","K","L","M",
      "N","O","P","Q","R","S","T","U","V","W","X","Y","Z"
    };
    return kLetters[vk - 'A'];
  }
  if (vk >= '0' && vk <= '9') {
    static const char* kDigits[10] = {"0","1","2","3","4","5","6","7","8","9"};
    return kDigits[vk - '0'];
  }
  switch (vk) {
    case 0x08: return "BACKSPACE";
    case 0x09: return "TAB";
    case 0x0D: return "ENTER";
    case 0x10:
    case 0xA0: return "LSHIFT";
    case 0xA1: return "RSHIFT";
    case 0x11:
    case 0xA2: return "LCTRL";
    case 0xA3: return "RCTRL";
    case 0x12:
    case 0xA4: return "LALT";
    case 0xA5: return "RALT";
    case 0x13: return "PAUSE";
    case 0x14: return "CAPS";
    case 0x1B: return "ESC";
    case 0x20: return "SPACE";
    case 0x21: return "PGUP";
    case 0x22: return "PGDN";
    case 0x23: return "END";
    case 0x24: return "HOME";
    case 0x25: return "LEFT";
    case 0x26: return "UP";
    case 0x27: return "RIGHT";
    case 0x28: return "DOWN";
    case 0x2C: return "PRINTSCREEN";
    case 0x2D: return "INSERT";
    case 0x2E: return "DELETE";
    case 0x5B: return "LWIN";
    case 0x5C: return "RWIN";
    case 0x70: return "F1";
    case 0x71: return "F2";
    case 0x72: return "F3";
    case 0x73: return "F4";
    case 0x74: return "F5";
    case 0x75: return "F6";
    case 0x76: return "F7";
    case 0x77: return "F8";
    case 0x78: return "F9";
    case 0x79: return "F10";
    case 0x7A: return "F11";
    case 0x7B: return "F12";
    default: return nullptr;
  }
}

inline const char* NormalizeKeyCode(const RawKeyPacket& pkt) {
  // Ignore Windows synthetic/overrun packets (e.g. VK 0xFF or fake E0 Shift prefixes).
  if (pkt.vKey == 0xFF || pkt.makeCode == 0xFF) {
    return nullptr;
  }
  const bool isE0 = (pkt.flags & kRiKeyE0) != 0;
  const bool isE1 = (pkt.flags & kRiKeyE1) != 0;
  if (isE1) {
    if (pkt.makeCode == 0x1D || pkt.vKey == 0x13) return "PAUSE";
    return nullptr;
  }
  if (isE0) {
    if (pkt.makeCode == 0x2A || pkt.makeCode == 0x36) return nullptr;  // synthetic shift prefix
    switch (pkt.makeCode) {
      case 0x1C: return "NUM_ENTER";
      case 0x1D: return "RCTRL";
      case 0x35: return "NUM_DIV";
      case 0x37: return "PRINTSCREEN";
      case 0x38: return "RALT";
      case 0x47: return "HOME";
      case 0x48: return "UP";
      case 0x49: return "PGUP";
      case 0x4B: return "LEFT";
      case 0x4D: return "RIGHT";
      case 0x4F: return "END";
      case 0x50: return "DOWN";
      case 0x51: return "PGDN";
      case 0x52: return "INSERT";
      case 0x53: return "DELETE";
      case 0x5B: return "LWIN";
      case 0x5C: return "RWIN";
      case 0x5D: return "APPS";
      default: return MapVKeyFallback(pkt.vKey);
    }
  }

  switch (pkt.makeCode) {
    case 0x01: return "ESC";
    case 0x02: return "1";
    case 0x03: return "2";
    case 0x04: return "3";
    case 0x05: return "4";
    case 0x06: return "5";
    case 0x07: return "6";
    case 0x08: return "7";
    case 0x09: return "8";
    case 0x0A: return "9";
    case 0x0B: return "0";
    case 0x0C: return "MINUS";
    case 0x0D: return "EQUALS";
    case 0x0E: return "BACKSPACE";
    case 0x0F: return "TAB";
    case 0x10: return "Q";
    case 0x11: return "W";
    case 0x12: return "E";
    case 0x13: return "R";
    case 0x14: return "T";
    case 0x15: return "Y";
    case 0x16: return "U";
    case 0x17: return "I";
    case 0x18: return "O";
    case 0x19: return "P";
    case 0x1A: return "LBRACKET";
    case 0x1B: return "RBRACKET";
    case 0x1C: return "ENTER";
    case 0x1D: return "LCTRL";
    case 0x1E: return "A";
    case 0x1F: return "S";
    case 0x20: return "D";
    case 0x21: return "F";
    case 0x22: return "G";
    case 0x23: return "H";
    case 0x24: return "J";
    case 0x25: return "K";
    case 0x26: return "L";
    case 0x27: return "SEMICOLON";
    case 0x28: return "APOSTROPHE";
    case 0x29: return "GRAVE";
    case 0x2A: return "LSHIFT";
    case 0x2B: return "BACKSLASH";
    case 0x2C: return "Z";
    case 0x2D: return "X";
    case 0x2E: return "C";
    case 0x2F: return "V";
    case 0x30: return "B";
    case 0x31: return "N";
    case 0x32: return "M";
    case 0x33: return "COMMA";
    case 0x34: return "PERIOD";
    case 0x35: return "SLASH";
    case 0x36: return "RSHIFT";
    case 0x37: return "NUM_MUL";
    case 0x38: return "LALT";
    case 0x39: return "SPACE";
    case 0x3A: return "CAPS";
    case 0x3B: return "F1";
    case 0x3C: return "F2";
    case 0x3D: return "F3";
    case 0x3E: return "F4";
    case 0x3F: return "F5";
    case 0x40: return "F6";
    case 0x41: return "F7";
    case 0x42: return "F8";
    case 0x43: return "F9";
    case 0x44: return "F10";
    case 0x45: return "NUMLOCK";
    case 0x46: return "SCROLL";
    case 0x47: return "NUM_7";
    case 0x48: return "NUM_8";
    case 0x49: return "NUM_9";
    case 0x4A: return "NUM_SUB";
    case 0x4B: return "NUM_4";
    case 0x4C: return "NUM_5";
    case 0x4D: return "NUM_6";
    case 0x4E: return "NUM_ADD";
    case 0x4F: return "NUM_1";
    case 0x50: return "NUM_2";
    case 0x51: return "NUM_3";
    case 0x52: return "NUM_0";
    case 0x53: return "NUM_DOT";
    case 0x57: return "F11";
    case 0x58: return "F12";
    default: return MapVKeyFallback(pkt.vKey);
  }
}

class InputDecoder {
 public:
  std::vector<InputEvent> DecodeKeyboard(const RawKeyPacket& pkt, bool deduplicateRepeats = true) {
    std::vector<InputEvent> out;
    const char* code = NormalizeKeyCode(pkt);
    if (!code) return out;

    const bool down = (pkt.flags & kRiKeyBreak) == 0;
    if (deduplicateRepeats) {
      auto it = pressed_.find(code);
      const bool prev = (it != pressed_.end()) && it->second;
      if (down && prev) return out;
      pressed_[code] = down;
    }
    out.push_back(InputEvent{"key", code, down, 0});
    return out;
  }

  std::vector<InputEvent> DecodeMouseButtons(const RawMousePacket& pkt) {
    std::vector<InputEvent> out;
    struct FlagRule {
      uint16_t mask;
      const char* code;
      bool down;
    };
    static constexpr FlagRule kRules[] = {
      {kRiMouseLeftDown, "MOUSE1", true},
      {kRiMouseLeftUp, "MOUSE1", false},
      {kRiMouseRightDown, "MOUSE2", true},
      {kRiMouseRightUp, "MOUSE2", false},
      {kRiMouseMiddleDown, "MOUSE3", true},
      {kRiMouseMiddleUp, "MOUSE3", false},
      {kRiMouseButton4Down, "MOUSE4", true},
      {kRiMouseButton4Up, "MOUSE4", false},
      {kRiMouseButton5Down, "MOUSE5", true},
      {kRiMouseButton5Up, "MOUSE5", false},
    };
    for (const auto& rule : kRules) {
      if ((pkt.buttonFlags & rule.mask) != 0) {
        pressed_[rule.code] = rule.down;
        out.push_back(InputEvent{"mouse", rule.code, rule.down, 0});
      }
    }
    if ((pkt.buttonFlags & kRiMouseWheel) != 0 && pkt.buttonData != 0) {
      const char* wheelCode = pkt.buttonData > 0 ? "WHEEL_UP" : "WHEEL_DOWN";
      out.push_back(InputEvent{"wheel", wheelCode, true, static_cast<int32_t>(pkt.buttonData)});
    }
    return out;
  }

  std::vector<std::string> ActiveCodes() const {
    std::vector<std::string> res;
    for (const auto& kv : pressed_) {
      if (kv.second) res.push_back(kv.first);
    }
    return res;
  }

  void ClearAll() { pressed_.clear(); }

 private:
  std::unordered_map<std::string, bool> pressed_;
};

inline std::string EscapeJsonString(const std::string& s) {
  std::string out;
  out.reserve(s.size() + 4);
  for (char ch : s) {
    if (ch == '"' || ch == '\\') {
      out.push_back('\\');
      out.push_back(ch);
    } else if (static_cast<unsigned char>(ch) >= 0x20) {
      out.push_back(ch);
    }
  }
  return out;
}

inline std::string SerializeEventJson(const InputEvent& ev, uint64_t tsMs) {
  std::string s = "{\"type\":\"input_event\",\"kind\":\"";
  s += EscapeJsonString(ev.kind);
  s += "\",\"code\":\"";
  s += EscapeJsonString(ev.code);
  s += "\",\"down\":";
  s += (ev.down ? "true" : "false");
  if (ev.kind == "wheel") {
    s += ",\"delta\":" + std::to_string(ev.delta);
  }
  s += ",\"ts\":" + std::to_string(tsMs) + "}";
  return s;
}

inline std::string SerializeMouseMoveJson(int32_t dx, int32_t dy, uint64_t tsMs) {
  return "{\"type\":\"input_move\",\"dx\":" + std::to_string(dx) +
         ",\"dy\":" + std::to_string(dy) +
         ",\"ts\":" + std::to_string(tsMs) + "}";
}

}  // namespace obs_rawinput
