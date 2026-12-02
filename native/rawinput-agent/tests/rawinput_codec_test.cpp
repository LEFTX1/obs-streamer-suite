#include "../src/rawinput_codec.hpp"

#include <cassert>
#include <cstdio>

int main() {
  using namespace obs_rawinput;

  InputDecoder dec;
  auto qDown = dec.DecodeKeyboard({0x10, 0, 'Q'});
  assert(qDown.size() == 1 && qDown[0].code == "Q" && qDown[0].down);
  assert(dec.DecodeKeyboard({0x10, 0, 'Q'}).empty());
  auto qUp = dec.DecodeKeyboard({0x10, kRiKeyBreak, 'Q'});
  assert(qUp.size() == 1 && qUp[0].code == "Q" && !qUp[0].down);

  auto lshift = dec.DecodeKeyboard({0x2A, 0, 0xA0});
  auto rshift = dec.DecodeKeyboard({0x36, 0, 0xA1});
  assert(lshift.size() == 1 && lshift[0].code == "LSHIFT");
  assert(rshift.size() == 1 && rshift[0].code == "RSHIFT");

  auto rctrl = dec.DecodeKeyboard({0x1D, kRiKeyE0, 0xA3});
  assert(rctrl.size() == 1 && rctrl[0].code == "RCTRL");

  assert(dec.DecodeKeyboard({0x2A, kRiKeyE0, 0x10}).empty());
  assert(dec.DecodeKeyboard({0x11, 0, 0xFF}).empty());

  RawMousePacket mp{};
  mp.buttonFlags = kRiMouseLeftDown | kRiMouseRightDown | kRiMouseButton5Down | kRiMouseWheel;
  mp.buttonData = -120;
  auto mevs = dec.DecodeMouseButtons(mp);
  assert(mevs.size() == 4);
  assert(mevs[0].code == "MOUSE1" && mevs[0].down);
  assert(mevs[1].code == "MOUSE2" && mevs[1].down);
  assert(mevs[2].code == "MOUSE5" && mevs[2].down);
  assert(mevs[3].code == "WHEEL_DOWN" && mevs[3].delta == -120);

  auto json = SerializeEventJson(qDown[0], 1700000000000ULL);
  assert(json.find("\"code\":\"Q\"") != std::string::npos);
  assert(json.find("\"down\":true") != std::string::npos);

  auto mvJson = SerializeMouseMoveJson(-14, 7, 1700000000001ULL);
  assert(mvJson.find("\"dx\":-14") != std::string::npos);

  std::printf("rawinput_codec_test passed.\n");
  return 0;
}
