#pragma once

#include <ctime>

#include "happy/entity.hpp"

namespace HAPPY::Entities {

class Button : public Entity {
 public:
  struct Config {
    const char* icon = "mdi:gesture-tap-button";
    const char* device_class = nullptr;  // e.g., "restart", "update"
    const char* entity_category = "config";
    void (*on_press)(void*, const Button&) = nullptr;
  };

  Button(const char* id, const char* name, const Config& config, void* ctx = nullptr);
  Button(const char* id, const char* name, const Config&& config, void* ctx = nullptr) = delete;

  const char* domain() const override { return "button"; }
  size_t get_state_payload(sjson::Buffer& buffer) override;
  bool get_discovery_payload(sjson::Buffer& buffer) override;
  void handle_command(std::string_view payload) override;

 private:
  // Placed before time_t so Entity(20B) + config_(4B) aligns last_press_time_ on 8B boundary.
  const Config& config_;
  time_t last_press_time_ = 0;
  void* ctx_ = nullptr;
};

}  // namespace HAPPY::Entities
