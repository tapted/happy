#pragma once

#include "happy/entities/lazy_sensor.hpp"

namespace HAPPY::Entities {

extern void (*on_core_temperature_change)(Sensor& sensor, std::string_view value);

class SystemDiagnostics {
 public:
  SystemDiagnostics();

  // Push all sensor states to MQTT that can change. Immutable sensors (boot time, compile date,
  // reboot reason, firmware size) rely on the device to call request_publish() whenever the mqtt
  // connection is established. (IP Address can change but counts as immutable for this purpose.)
  void publish_all_mutable(bool is_time_sync = false);

 private:
  Sensor boot_time_;
  Sensor reboot_reason_;
  Sensor compile_date_;
  Sensor free_iram_at_boot_;
  Sensor firmware_size_;
  Sensor ip_address_;

  PollingSensor<size_t> free_iram_;
  PollingSensor<size_t> free_spiram_;
  PollingSensor<size_t> fs_used_space_;
  PollingSensor<float> temperature_;
};

}  // namespace HAPPY::Entities
