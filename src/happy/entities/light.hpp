#pragma once

#include <cstdint>
#include <span>

#include "happy/entity.hpp"

namespace HAPPY::Entities {

struct RgbColor {
  uint8_t r, g, b;
};

// The POD state that gets written to flash in a single atomic block
struct LightState {
  bool is_on = false;
  uint8_t brightness = 255;
  uint8_t r = 255, g = 255, b = 255;
};

// A Light entity that supports ON/OFF, brightness, and RGB color.
// E.g.,
// ```cpp
// static constexpr HAPPY::Entities::Light::Config kLedCfg = {
//     .on_update = on_light_update,
//     .supports_rgb = true,
// };
// HAPPY::Entities::Light onboard_led("status_led", "Onboard LED", kLedCfg);
// ```
class Light : public PersistentEntity<Light, LightState> {
 public:
  struct Config {
    const char* icon = "mdi:led-strip-variant";
    // Span for discovery payload effect list
    std::span<const char* const> effect_list = {};
    void (*on_effect)(const Light&, std::string_view) = nullptr;
    void (*on_flash)(const Light&, std::string_view) = nullptr;
    void (*on_update)(const Light&) = nullptr;
    bool supports_rgb = true;
    bool supports_brightness = true;
  };

  Light(const char* object_id, const char* name, const Config& config);
  Light(const char* object_id, const char* name, const Config&& config) = delete;

  const char* domain() const override { return "light"; }

  // --- State Accessors ---
  bool is_on() const { return state().is_on; }
  uint8_t brightness() const { return state().brightness; }
  RgbColor raw_rgb() const { return {state().r, state().g, state().b}; }

  // Computes the final RGB output. If OFF, returns {0,0,0}.
  RgbColor scaled_rgb() const {
    if (!state().is_on) return {0, 0, 0};
    uint32_t brightness = state().brightness;
    return {
        static_cast<uint8_t>((state().r * brightness) / 255),
        static_cast<uint8_t>((state().g * brightness) / 255),
        static_cast<uint8_t>((state().b * brightness) / 255),
    };
  }
  bool get_discovery_payload(sjson::Buffer& buffer) override;
  size_t get_state_payload(sjson::Buffer& buffer) override;
  void handle_command(const std::string_view payload) override;
  void on_change() override {
    if (config_.on_update) config_.on_update(*this);
  }

 private:
  const Config& config_;
};

}  // namespace HAPPY::Entities
