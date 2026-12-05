#pragma once

#include <ctime>
#include <string_view>

#include "happy/entities/text.hpp"

namespace HAPPY::Entities {

class DayMask : public TextT<8> {
 public:
  static constexpr TextBase::Config kDefaultConfig = {
      .icon = "mdi:calendar-range",
  };

  DayMask(const char* object_id, const char* name,
          const TextBase::Config& config = kDefaultConfig, void* ctx = nullptr)
      : TextT<8>(object_id, name, config, "SMTWTFS", ctx) {}
  DayMask(const char* object_id, const char* name, const TextBase::Config&& config,
          void* ctx = nullptr) = delete;

  // Intercept the MQTT command to sanitize it before saving
  void handle_command(std::string_view payload) override;

  // Checks if the day specified in the tm struct is enabled
  bool is_set(const struct tm& timeinfo) const {
    return (get_bitmask() & (1 << timeinfo.tm_wday)) != 0;
  }

  // Returns the bitmask representing the enabled days. Bit 0 corresponds to Sunday, bit 1 to
  // Monday, and so on.
  uint8_t get_bitmask() const;
};

}  // namespace HAPPY::Entities
