#pragma once

#include <memory>

#include "espbase/esp_task.hpp"
#include "happy/entities/button.hpp"
#include "happy/entities/sensor.hpp"
#include "happy/entities/text.hpp"
#include "stack_json/buffer.hpp"

namespace HAPPY::Entities {

class OtaController {
 public:
  explicit OtaController(const char* base_version, const char* default_project = nullptr);

  size_t get_current_version(sjson::Buffer& buffer) const;

 private:
  const char* read_current_version(char (&buf)[64]) const;
  void ota_trigger(const Button&);
  static void ota_step(EspTask<OtaController>& task);

  const char* base_version_;
  std::unique_ptr<EspTask<OtaController>> ota_task_;

  Text server_url_;
  Text project_name_;
  Button update_btn_;
  Sensor current_version_sensor_;
  Sensor base_version_sensor_;
};

}  // namespace HAPPY::Entities
