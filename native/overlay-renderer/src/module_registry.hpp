#pragma once

#include <map>
#include <memory>
#include <string>
#include <vector>

#include "module_interface.hpp"
#include "modules/cam_frame_module.hpp"
#include "modules/composite_stage_module.hpp"
#include "modules/gear_carousel_module.hpp"
#include "modules/input_hud_module.hpp"
#include "modules/pulse_heart_module.hpp"

namespace suite::native {

class ModuleRegistry {
 public:
  static ModuleRegistry& Instance() {
    static ModuleRegistry reg;
    return reg;
  }

  void Register(std::string name, ModuleFactoryFn fn) {
    factories_[std::move(name)] = std::move(fn);
  }

  std::unique_ptr<IOverlayModule> Create(const std::string& name, const std::string& slot) const {
    auto it = factories_.find(name);
    if (it == factories_.end()) return nullptr;
    return it->second(slot);
  }

  std::vector<std::string> ListNames() const {
    std::vector<std::string> names;
    names.reserve(factories_.size());
    for (const auto& kv : factories_) names.push_back(kv.first);
    return names;
  }

 private:
  ModuleRegistry() {
    Register("composite", [](const std::string&) { return std::make_unique<CompositeStageModule>(); });
    Register("input", [](const std::string&) { return std::make_unique<InputHudModule>(InputHudPart::Both); });
    Register("input-kbd", [](const std::string&) { return std::make_unique<InputHudModule>(InputHudPart::KeyboardOnly); });
    Register("input-mouse", [](const std::string&) { return std::make_unique<InputHudModule>(InputHudPart::MouseOnly); });
    Register("cam", [](const std::string& slot) { return std::make_unique<CamFrameModule>(slot); });
    Register("pulse", [](const std::string&) { return std::make_unique<PulseHeartModule>(); });
    Register("gear", [](const std::string&) { return std::make_unique<GearCarouselModule>(); });
  }

  std::map<std::string, ModuleFactoryFn> factories_;
};

}  // namespace suite::native
