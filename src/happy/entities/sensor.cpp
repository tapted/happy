#include "happy/entities/sensor.hpp"

#include <stddef.h>

#include "stack_json/json.hpp"

namespace HAPPY::Entities {

Sensor::Sensor(const char* object_id, const char* name, const Config& config, void* user_ctx)
    : Entity({
          .object_id = object_id,
          .name = name,
          .retain_state = true,  // This probably should depend on the sensor.
          .expects_commands = false,
      }),
      config_(config),
      user_ctx_(user_ctx) {
}

bool Sensor::get_discovery_payload(sjson::Buffer& buffer) {
  sjson::StackBuilder<32> builder;                                      // Max 32 entries.
  auto doc = stack_json(node_if("device_class", config_.device_class),  //
                        node_if("unit_of_measurement", config_.unit_of_measurement),  //
                        node_if("icon", config_.icon),                                //
                        node_if("entity_category", config_.entity_category));
  builder.add(doc);
  return this->emit_with_base_config(buffer, builder);
}

size_t Sensor::read_value(sjson::Buffer& buffer) {
  return config_.get_value(user_ctx_, buffer);
}

size_t Sensor::get_state_payload(sjson::Buffer& buffer) {
  size_t written = read_value(buffer);
  if (config_.on_state_publish) {
    config_.on_state_publish(*this, buffer.last_write(written));
  }
  return written;
}

}  // namespace HAPPY::Entities
