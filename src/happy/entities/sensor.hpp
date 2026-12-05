#pragma once

#include "happy/entity.hpp"
#include "stack_json/buffer.hpp"

namespace HAPPY::Entities {

class Sensor : public Entity {
 public:
  struct Config {
    const char* device_class = nullptr;
    const char* unit_of_measurement = nullptr;
    const char* icon = nullptr;
    const char* entity_category = "diagnostic";  // Default to diagnostic
    // TODO: Add a "state_class" field for sensors that have a state class.

    // The lambda that fetches the real-time value (optional for LazySensor subclasses).
    size_t (*get_value)(void*, sjson::Buffer&) = nullptr;
    void (*on_state_publish)(Sensor&, std::string_view) = nullptr;
  };

  Sensor(const char* id, const char* name, const Config& config, void* user_ctx = nullptr);
  Sensor(const char* id, const char* name, const Config&& config, void* user_ctx = nullptr) =
      delete;

  const char* domain() const override { return "sensor"; }
  const Config& config() const { return config_; }
  bool get_discovery_payload(sjson::Buffer& buffer) override;

  // Evaluates read_value() and fires on_state_publish if configured.
  size_t get_state_payload(sjson::Buffer& buffer) override;

 protected:
  virtual size_t read_value(sjson::Buffer& buffer);

  const Config& config_;
  void* user_ctx_ = nullptr;  // User context for the get_value lambda.
};

}  // namespace HAPPY::Entities
