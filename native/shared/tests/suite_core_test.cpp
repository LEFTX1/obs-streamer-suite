#include <cassert>
#include <cmath>
#include <iostream>
#include <string>

#include "suite/cam_geometry.hpp"
#include "suite/gear_model.hpp"
#include "suite/input_hud_model.hpp"
#include "suite/json_lite.hpp"
#include "suite/pulse_model.hpp"
#include "suite/stage_model.hpp"
#include "suite/theme_palette.hpp"

int main() {
  using namespace suite;

  // 1. JSON parser & UTF-8 Chinese literal handling
  {
    JsonValue v;
    const std::string sample =
        "{\"mouse\":\"毒蝰 Mini 有线\",\"keyboard\":\"醉鹿 G60\",\"dpi\":800,\"sens\":0.3,\"ok\":true}";
    assert(ParseJson(sample, v));
    assert(v.IsObject());
    assert(v.GetString("mouse") == "毒蝰 Mini 有线");
    assert(v.GetString("keyboard") == "醉鹿 G60");
    assert(v.GetInt("dpi") == 800);
    assert(std::fabs(v.GetDouble("sens") - 0.3) < 1e-6);
    assert(v.GetBool("ok") == true);

    JsonValue uni;
    assert(ParseJson("{\"u\":\"\\u4e2d\\u6587\"}", uni));
    assert(uni.GetString("u") == "中文");
  }

  // 2. Theme & 3-tier HR visuals
  {
    auto low = ResolveHrTier(78, 92, 105, false, true);
    auto mid = ResolveHrTier(96, 92, 105, false, true);
    auto high = ResolveHrTier(118, 92, 105, false, true);
    assert(low.active && low.tier == HrTier::Low);
    assert(mid.active && mid.tier == HrTier::Mid);
    assert(high.active && high.tier == HrTier::High);
    assert(high.camSpeedSec < low.camSpeedSec);
    auto staleHr = ResolveHrTier(120, 92, 105, true, true);
    assert(!staleHr.active);
  }

  // 3. InputHudModel geometry, MOUSE_BODY <= 50% clamp, center scaling
  {
    InputHudModel hud;
    JsonValue cfg;
    assert(ParseJson(
        "{\"layout\":\"wasd-minimal\",\"mouseBodyOpacity\":95,\"keyboardScale\":150,\"mouseScale\":80,\"idleOpacity\":10,\"idleDelayMs\":1000}",
        cfg));
    hud.ApplyConfigJson(cfg);
    assert(hud.Config().mouseBodyOpacity == 50);
    assert(hud.Config().keyboardScale == 150);
    assert(hud.Config().mouseScale == 80);

    auto g = hud.Measure();
    assert(g.vw > 250.0f && g.vh > 140.0f);
    assert(std::fabs(g.ks - 1.5f) < 1e-4f);
    assert(std::fabs(g.ms - 0.8f) < 1e-4f);
    assert(g.mouseCx > g.kbdCx);

    JsonValue evDown;
    assert(ParseJson("{\"kind\":\"mouse_btn\",\"code\":\"MOUSE1\",\"state\":\"down\",\"kps\":6,\"apm\":120}", evDown));
    hud.ApplyInputEventJson(evDown, 10.0);
    assert(hud.IsActive("MOUSE1"));
    assert(hud.ComputeElementOpacity("MOUSE1", 10.0) > 0.99f);
    assert(hud.ComputeElementOpacity("MOUSE_BODY", 10.0) <= 0.501f);

    JsonValue evUp;
    assert(ParseJson("{\"kind\":\"mouse_btn\",\"code\":\"MOUSE1\",\"state\":\"up\"}", evUp));
    hud.ApplyInputEventJson(evUp, 10.1);
    assert(!hud.IsActive("MOUSE1"));
    // Decayed after hold + delay
    assert(hud.ComputeElementOpacity("MOUSE1", 13.0) < 0.15f);

    // Real input-hub.mjs wire protocol payloads (down:bool, kind:key|mouse|wheel, input_move, input_clear, input_status)
    JsonValue zeroIdleCfg;
    assert(ParseJson("{\"idleOpacity\":0,\"showMove\":true,\"fadeMs\":0}", zeroIdleCfg));
    hud.ApplyConfigJson(zeroIdleCfg);

    JsonValue wireKeyDown;
    assert(ParseJson("{\"type\":\"input_event\",\"kind\":\"key\",\"code\":\"W\",\"down\":true,\"kps\":5,\"apm\":90}", wireKeyDown));
    hud.ApplyInputEventJson(wireKeyDown, 20.0);
    assert(hud.IsActive("W"));
    assert(hud.Kps() == 5 && hud.Apm() == 90);
    assert(hud.ComputeElementOpacity("W", 20.0) > 0.99f);

    JsonValue wireMouseDown;
    assert(ParseJson("{\"type\":\"input_event\",\"kind\":\"mouse\",\"code\":\"MOUSE1\",\"down\":true}", wireMouseDown));
    hud.ApplyInputEventJson(wireMouseDown, 20.05);
    assert(hud.IsActive("MOUSE1"));
    assert(hud.ComputeElementOpacity("MOUSE_BODY", 20.05) >= 0.49f);

    JsonValue wireWheel;
    assert(ParseJson("{\"type\":\"input_event\",\"kind\":\"wheel\",\"code\":\"WHEEL_UP\",\"down\":false,\"delta\":120}", wireWheel));
    hud.ApplyInputEventJson(wireWheel, 20.1);
    assert(hud.IsWheelUpActive(20.12));

    JsonValue wireMove;
    assert(ParseJson("{\"type\":\"input_move\",\"dx\":20,\"dy\":-10}", wireMove));
    hud.ApplyInputEventJson(wireMove, 20.15);
    assert(hud.MoveDotX() > 0.0f && hud.MoveDotY() < 0.0f);

    JsonValue wireClear;
    assert(ParseJson("{\"type\":\"input_clear\"}", wireClear));
    hud.ApplyInputEventJson(wireClear, 20.2);
    assert(!hud.IsActive("W") && !hud.IsActive("MOUSE1"));

    JsonValue wireStatus;
    assert(ParseJson("{\"type\":\"input_status\",\"status\":{\"activeCodes\":[\"A\",\"D\"],\"kps\":8,\"apm\":150}}", wireStatus));
    hud.ApplyInputStateJson(wireStatus, 21.0);
    assert(hud.IsActive("A") && hud.IsActive("D"));
    assert(hud.Kps() == 8 && hud.Apm() == 150);
  }

  // 4. CamGeometry main vs hand slot + 4 corner badge positions + inputPulse
  {
    CamModel hand("hand");
    assert(hand.Config().slot == "hand");
    assert(hand.Config().inputPulse == true);
    JsonValue patch;
    assert(ParseJson("{\"type\":\"cam_config\",\"slot\":\"hand\",\"config\":{\"badgePos\":\"br\",\"tag\":\"MOUSE CAM\",\"w\":400,\"h\":300}}", patch));
    hand.ApplyConfigJson(patch);
    assert(hand.Config().badgePos == "br");
    assert(hand.Config().tag == "MOUSE CAM");
    hand.TriggerInputPulse(5.0, 1.0f);
    assert(hand.pulseStrength(5.05) > 0.7f);
    assert(hand.pulseStrength(6.0) == 0.0f);
    auto geom = hand.ComputeGeometry(5.05, 85, 92, 105, false, true, "#ff3b6b");
    assert(geom.livePill.x > geom.W * 0.5f && geom.livePill.y > geom.H * 0.5f);
    assert(geom.tagPlate.x < geom.W * 0.5f);  // moved away from br LIVE pill

    hand.SetSize(200, 640);
    auto tallGeom = hand.ComputeGeometry(5.10, 85, 92, 105, false, true, "#ff3b6b");
    assert(tallGeom.W == 200.0f && tallGeom.H == 640.0f);
    assert(tallGeom.fw > 40.0f && tallGeom.fh > 40.0f && tallGeom.outerPoly.size() >= 4);

    hand.SetSize(960, 180);
    auto wideGeom = hand.ComputeGeometry(5.15, 85, 92, 105, false, true, "#ff3b6b");
    assert(wideGeom.W == 960.0f && wideGeom.H == 180.0f);
    assert(wideGeom.fw > 40.0f && wideGeom.fh > 40.0f && wideGeom.outerPoly.size() >= 4);

    hand.SetSize(50, 40);
    assert(hand.Config().w == 120 && hand.Config().h == 90);
  }

  // 5. GearModel defaults & eDPI / cm360 calculation
  {
    GearModel gear;
    assert(gear.ActiveGame().dpi == 800);
    assert(std::fabs(gear.ActiveGame().sens - 0.30) < 1e-6);
    assert(std::fabs(ComputeEdpi(gear.ActiveGame().dpi, gear.ActiveGame().sens) - 240.0) < 1e-4);
    assert(std::fabs(ComputeCm360(800, 0.30, 0.07) - 54.42857) < 0.05);
    assert(gear.Config().peripherals.mouse == "毒蝰 Mini 有线");
    assert(gear.Config().peripherals.keyboard == "醉鹿 G60");
    assert(gear.Config().peripherals.mousepad == "国产剑匠零 20r");
    assert(gear.Config().displayMode == "ticker");
    auto lines = gear.BuildTickerLines();
    assert(lines.size() == 4);
    assert(lines[0].tag == "DPI" && lines[0].text.find("800") != std::string::npos);
    assert(lines[0].sub == "eDPI 240");
    assert(lines[1].tag == "鼠标" && lines[1].text == "毒蝰 Mini 有线");
    assert(lines[2].tag == "键盘" && lines[2].text == "醉鹿 G60");
    assert(lines[3].tag == "鼠标垫" && lines[3].text == "国产剑匠零 20r");
    assert(gear.CycleProgress() >= 0.0f && gear.CycleProgress() <= 1.0f);
    assert(gear.CurrentPageId() == "sens");
    gear.Tick(1.0);
    gear.Tick(10.0);
    assert(gear.CurrentPageId() == "gear");
    assert(gear.TickerStep() == 1);
  }

  // 6. PulseModel ECG wave generation
  {
    PulseModel pulse;
    pulse.SetDemo(98, false);
    for (int i = 0; i < 30; ++i) {
      assert(pulse.Tick(1.0 + i * 0.02));
    }
    assert(pulse.Visuals().tier == HrTier::Mid);
  }

  // 7. StageModel hit-test z-order, snapping, serialization round-trip
  {
    StageModel st;
    std::vector<StageWidgetRect> rects = {
        {"cam-main", 40, 40, 400, 300, 10, true, false},
        {"input", 100, 100, 320, 160, 30, true, false},
    };
    assert(StageModel::HitTestWidget(150, 150, rects) == "input");
    float snapped = StageModel::SnapCoordinate(35.0f, 300.0f, 1920.0f, {40.0f, 960.0f}, 10.0f);
    assert(std::fabs(snapped - 40.0f) < 1e-4f);

    std::string msg = st.SerializeStageConfigMessage("test");
    JsonValue parsed;
    assert(ParseJson(msg, parsed));
    assert(parsed.GetString("type") == "stage_config");
    StageModel st2;
    st2.ApplyConfigJson(parsed);
    assert(st2.FindWidget("gear") != nullptr);
    assert(std::fabs(st2.FindWidget("gear")->x - 1560.0f) < 1e-4f);
  }

  std::cout << "suite_core_test: ALL ASSERTIONS PASSED\n";
  return 0;
}
