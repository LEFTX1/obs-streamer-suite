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

  // 2. Theme, 3-tier HR visuals & ComputeBeatPulse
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

    float lub = ComputeBeatPulse(0.24, 1.0f);
    float dub = ComputeBeatPulse(0.42, 1.0f);
    float base = ComputeBeatPulse(0.85, 1.0f);
    assert(lub > 0.90f);
    assert(dub > 0.45f && dub < lub);
    assert(base < 0.05f);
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
    assert(std::fabs(hud.PressedAt("W") - 20.0) < 1e-6);
    assert(hud.PressedAt("Z") < 0.0);
    assert(hud.ComputeElementOpacity("W", 20.0) > 0.99f);
    assert(hud.PressImpact("W", 20.085) > 0.2f && hud.PressImpact("W", 20.085) < 0.3f);
    assert(hud.PressImpact("W", 20.40) < 0.0f);
    assert(hud.HoldDepth("W", 20.5) > 0.5f);

    JsonValue wireKeyUp;
    assert(ParseJson("{\"type\":\"input_event\",\"kind\":\"key\",\"code\":\"W\",\"down\":false}", wireKeyUp));
    hud.ApplyInputEventJson(wireKeyUp, 20.10);
    assert(hud.ReleaseRebound("W", 20.15) > 0.2f && hud.ReleaseRebound("W", 20.15) < 0.4f);
    assert(hud.ReleaseRebound("W", 20.35) < 0.0f);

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
    assert(hud.MoveTrailCount() >= 1);

    JsonValue wireClear;
    assert(ParseJson("{\"type\":\"input_clear\"}", wireClear));
    hud.ApplyInputEventJson(wireClear, 20.2);
    assert(!hud.IsActive("W") && !hud.IsActive("MOUSE1"));

    JsonValue wireStatus;
    assert(ParseJson("{\"type\":\"input_status\",\"status\":{\"activeCodes\":[\"A\",\"D\"],\"kps\":8,\"apm\":150}}", wireStatus));
    hud.ApplyInputStateJson(wireStatus, 21.0);
    assert(hud.IsActive("A") && hud.IsActive("D"));
    assert(hud.Kps() == 8 && hud.Apm() == 150);

    // Mouse body hard-capped <= 50% and smooth per-button + body decay when idleOpacity == 0
    {
      InputHudModel mHud;
      JsonValue clampCfg;
      assert(ParseJson("{\"idleOpacity\":0,\"mouseBodyOpacity\":80,\"idleDelayMs\":1000,\"overallOpacity\":100}", clampCfg));
      mHud.ApplyConfigJson(clampCfg);
      assert(mHud.Config().mouseBodyOpacity == 50);

      JsonValue mDown;
      assert(ParseJson("{\"type\":\"input_event\",\"kind\":\"mouse\",\"code\":\"MOUSE1\",\"down\":true}", mDown));
      mHud.ApplyInputEventJson(mDown, 30.0);
      assert(mHud.ComputeElementOpacity("MOUSE1", 30.0) > 0.99f);
      assert(mHud.ComputeElementOpacity("MOUSE_BODY", 30.0) <= 0.501f);

      JsonValue body8Cfg;
      assert(ParseJson("{\"mouseBodyOpacity\":8}", body8Cfg));
      mHud.ApplyConfigJson(body8Cfg);
      assert(mHud.Config().mouseBodyOpacity == 8);

      JsonValue mUp;
      assert(ParseJson("{\"type\":\"input_event\",\"kind\":\"mouse\",\"code\":\"MOUSE1\",\"down\":false}", mUp));
      mHud.ApplyInputEventJson(mUp, 30.2);
      assert(mHud.ComputeElementOpacity("MOUSE1", 30.2) > 0.99f);
      assert(std::fabs(mHud.ComputeElementOpacity("MOUSE_BODY", 30.2) - 0.08f) < 0.005f);

      // Mid-decay window (t = 30.2 + 0.08 + 0.50 = 30.78s)
      float midBtn = mHud.ComputeElementOpacity("MOUSE1", 30.78);
      float midBody = mHud.ComputeElementOpacity("MOUSE_BODY", 30.78);
      assert(midBtn > 0.1f && midBtn < 0.9f);
      assert(midBody > 0.01f && midBody < 0.07f);

      // Full decay to 0.0 after hold (0.08s) + delay (1.00s)
      assert(mHud.ComputeElementOpacity("MOUSE1", 32.0) < 0.001f);
      assert(mHud.ComputeElementOpacity("MOUSE_BODY", 32.0) < 0.001f);

      // Move wakes MOUSE_BODY even when showMove == false, capped <= 0.50, then decays
      JsonValue moveWakeCfg;
      assert(ParseJson("{\"idleOpacity\":0,\"showMove\":false,\"mouseBodyOpacity\":50,\"idleDelayMs\":1000}", moveWakeCfg));
      mHud.ApplyConfigJson(moveWakeCfg);
      JsonValue mv;
      assert(ParseJson("{\"type\":\"input_move\",\"dx\":18,\"dy\":0}", mv));
      mHud.ApplyInputEventJson(mv, 40.0);
      assert(mHud.ComputeElementOpacity("MOUSE_BODY", 40.1) > 0.49f);
      assert(mHud.ComputeElementOpacity("MOUSE_BODY", 40.1) <= 0.501f);
      assert(mHud.ComputeElementOpacity("MOUSE_BODY", 42.0) < 0.001f);
    }

    // Split KeyboardOnly & MouseOnly independent parts
    auto gBoth = hud.Measure(InputHudPart::Both);
    auto gKbd = hud.Measure(InputHudPart::KeyboardOnly);
    auto gMouse = hud.Measure(InputHudPart::MouseOnly);
    assert(gKbd.showKeyboard && !gKbd.showMouse);
    assert(!gMouse.showKeyboard && gMouse.showMouse);
    assert(gMouse.apmHeight == 0.0f);
    assert(gKbd.vw < gBoth.vw && gMouse.vw < gKbd.vw);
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

    // Verify zero left-edge dead padding on cam-main (outer bracket sits within 1px of x=0)
    CamModel mainFlush("main");
    JsonValue thickCfg;
    assert(ParseJson("{\"w\":381,\"h\":258,\"thick\":13.5,\"bpmSync\":true}", thickCfg));
    mainFlush.ApplyConfigJson(thickCfg);
    auto flushLow = mainFlush.ComputeGeometry(1.0, 76, 92, 105, false, true, "#ff3b6b");
    auto flushHigh = mainFlush.ComputeGeometry(1.0, 126, 92, 105, false, true, "#ff3b6b");
    assert(flushLow.hrActive && flushHigh.hrActive);
    assert(flushHigh.camSpeedSec < flushLow.camSpeedSec);
    assert(!flushLow.cornerBrackets.empty());
    float leftOuterEdge = flushLow.cornerBrackets[0][0].x - flushLow.bracketThick * 0.5f;
    assert(leftOuterEdge <= 1.01f);

    auto fastGeom = mainFlush.ComputeGeometry(1.0, 126, 92, 105, false, true, "#ff3b6b", false);
    assert(fastGeom.outerPoly.empty() && fastGeom.innerPoly.empty() && fastGeom.cornerBrackets.empty());
    assert(fastGeom.hrActive && fastGeom.effGlow > 0.6f && fastGeom.livePill.w > 40.0f);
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

    const auto& cachedRef1 = gear.CurrentTickerLine();
    const auto& cachedRef2 = gear.CurrentTickerLine();
    assert(&cachedRef1 == &cachedRef2);
    JsonValue updGear;
    assert(ParseJson("{\"games\":[{\"id\":\"valorant\",\"name\":\"VALORANT\",\"dpi\":1600,\"sens\":0.25,\"yaw\":0.07}]}", updGear));
    gear.ApplyConfigJson(updGear);
    assert(gear.CurrentTickerLine().tag != "DPI" || gear.CurrentTickerLine().text.find("1600") != std::string::npos);
  }

  // 6. PulseModel ECG wave generation, EcgRevision tracking & continuous gentle breathing when stale
  {
    PulseModel pulse;
    uint64_t r0 = pulse.EcgRevision();
    assert(pulse.Tick(1.0));
    assert(pulse.Tick(1.5));
    assert(pulse.EcgRevision() >= r0 + 1);
    assert(std::fabs(pulse.SmoothBpm() - 64.0) < 0.5);
    pulse.SetDemo(98, false);
    uint64_t r1 = pulse.EcgRevision();
    for (int i = 0; i < 30; ++i) {
      assert(pulse.Tick(1.6 + i * 0.02));
    }
    assert(pulse.EcgRevision() > r1);
    assert(pulse.Visuals().tier == HrTier::Mid);
    assert(pulse.SmoothBpm() > 68.0);
  }

  // 7. StageModel 6 widgets, scaleX/scaleY, legacy input migration, edge bleed, snap
  {
    StageModel st;
    assert(st.FindWidget("input-kbd") != nullptr);
    assert(st.FindWidget("input-mouse") != nullptr);
    assert(st.FindWidget("input") == nullptr);

    std::vector<StageWidgetRect> rects = {
        {"cam-main", 40, 40, 400, 300, 10, true, false},
        {"input-kbd", 100, 100, 220, 136, 30, true, false},
    };
    assert(StageModel::HitTestWidget(150, 150, rects) == "input-kbd");
    float snapped = StageModel::SnapCoordinate(35.0f, 300.0f, 1920.0f, {40.0f, 960.0f}, 10.0f);
    assert(std::fabs(snapped - 40.0f) < 1e-4f);
    float edgeBleed = StageModel::SnapCoordinate(-24.0f, 300.0f, 1920.0f, {40.0f, 960.0f}, 10.0f);
    assert(std::fabs(edgeBleed - (-24.0f)) < 1e-4f);

    std::string msg = st.SerializeStageConfigMessage("test");
    JsonValue parsed;
    assert(ParseJson(msg, parsed));
    assert(parsed.GetString("type") == "stage_config");
    StageModel st2;
    st2.ApplyConfigJson(parsed);
    assert(st2.FindWidget("gear") != nullptr);
    assert(std::fabs(st2.FindWidget("gear")->x - 1520.0f) < 1e-4f);

    // Legacy "input" migration + independent scaleX/scaleY + negative edge bleed
    StageModel stLegacy;
    JsonValue leg;
    assert(ParseJson("{\"widgets\":{\"input\":{\"x\":500,\"y\":700,\"scale\":1.25},\"cam-main\":{\"x\":-18,\"y\":-10}}}", leg));
    stLegacy.ApplyConfigJson(leg);
    assert(std::fabs(stLegacy.FindWidget("input-kbd")->x - 500.0f) < 1e-4f);
    assert(std::fabs(stLegacy.FindWidget("input-kbd")->scaleX - 1.25f) < 1e-4f);
    assert(std::fabs(stLegacy.FindWidget("input-mouse")->x - 780.0f) < 1e-4f);
    assert(std::fabs(stLegacy.FindWidget("cam-main")->x - (-18.0f)) < 1e-4f);

    StageModel stStretch;
    JsonValue stretch;
    assert(ParseJson("{\"widgets\":{\"pulse\":{\"scaleX\":1.6,\"scaleY\":0.8,\"x\":-999}}}", stretch));
    stStretch.ApplyConfigJson(stretch);
    assert(std::fabs(stStretch.FindWidget("pulse")->scaleX - 1.6f) < 1e-4f);
    assert(std::fabs(stStretch.FindWidget("pulse")->scaleY - 0.8f) < 1e-4f);
    assert(std::fabs(stStretch.FindWidget("pulse")->x - (-120.0f)) < 1e-4f);
  }

  std::cout << "suite_core_test: ALL ASSERTIONS PASSED\n";
  return 0;
}
