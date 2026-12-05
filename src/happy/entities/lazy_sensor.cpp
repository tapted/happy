#include "happy/entities/lazy_sensor.hpp"

#include <cmath>

#include "stack_json/buffer.hpp"
#include "stack_json/printer.hpp"

namespace HAPPY::Entities {

size_t format_tenths(sjson::Buffer& buffer, const int16_t& val) {
  int abs_val = std::abs(val);
  return sjson::Printer::printx(buffer, "%s%d.%d", (val < 0) ? "-" : "", abs_val / 10,
                                abs_val % 10);
}

size_t LazySensor::read_value(sjson::Buffer& buffer) {
  const uint8_t f = get_flags();
  const bool needs_refresh = (f & FLAG_NEEDS_REFRESH) != 0;
  if (needs_refresh) {
    return buffer.write("unknown");
  }
  set_flag(FLAG_PUBLISHED_AFTER_REFRESH);
  return format_current_value(buffer);
}

void LazySensor::refresh_and_maybe_publish() {
  if (refresh_reader()) {
    clear_flag(FLAG_NEEDS_REFRESH);  // Sticky after the first successful refresh.
  }
  const uint8_t f = get_flags();
  const bool needs_refresh = (f & FLAG_NEEDS_REFRESH) != 0;
  const bool published_after_refresh = (f & FLAG_PUBLISHED_AFTER_REFRESH) != 0;
  if (!needs_refresh && (!published_after_refresh || value_changed())) {
    request_publish();
  }
}

}  // namespace HAPPY::Entities
