#include "happy/entities/alarm.hpp"

#include "espbase/trampoline.hpp"

namespace HAPPY::Entities {

AlarmController::IdBuf::IdBuf(const char* prefix, uint8_t alarm_id, const char* suffix, char sep) {
  if (suffix[0] == '\0') {
    snprintf(buf_, sizeof(buf_), "%s%c%d", prefix, sep, alarm_id);
  } else {
    snprintf(buf_, sizeof(buf_), "%s%c%d%c%s", prefix, sep, alarm_id, sep, suffix);
  }
}

AlarmController::AlarmController(uint8_t alarm_id, std::span<const char* const> alarm_tones,
                                 OnAlarmUpdateCallback on_update, OnAlarmUpdateCallback on_test)
    : on_update_(on_update),
      on_test_(on_test),

      // We dynamically construct the IDs like "alarm_1_time"
      time_id_("alarm", alarm_id, "time"),
      time_name_("Alarm", alarm_id, "Time", ' '),
      day_mask_id_("alarm", alarm_id, "day_mas"),  // 15 chars. 16 if >=10.
      day_mask_name_("Alarm", alarm_id, "Days", ' '),
      tone_id_("alarm", alarm_id, "tone"),
      tone_name_("Alarm", alarm_id, "Tone", ' '),
      test_id_("alarm", alarm_id, "test"),
      test_name_("Test Alarm", alarm_id, "", ' '),

      // Initialize the entities directly attached to the global device registry
      time_(time_id_, time_name_,
            []() -> const Time::Config& {
              static constexpr Time::Config cfg = {
                  .on_update = trampoline<&AlarmController::on_time_update>(),
              };
              return cfg;
            }(),
            this),

      day_mask_(day_mask_id_, day_mask_name_,
                []() -> const TextBase::Config& {
                  static constexpr TextBase::Config cfg = {
                      .icon = "mdi:calendar-range",
                      .entity_category = nullptr,
                      .on_update = trampoline<&AlarmController::on_day_mask_update>(),
                  };
                  return cfg;
                }(),
                this),

      tone_(tone_id_, tone_name_, alarm_tones,
            []() -> const Select::Config& {
              static constexpr Select::Config cfg = {
                  .icon = "mdi:music-note",
                  .on_update = trampoline<&AlarmController::on_tone_update>(),
              };
              return cfg;
            }(),
            this),

      test_btn_(test_id_, test_name_,
                []() -> const Button::Config& {
                  static constexpr Button::Config cfg = {
                      .icon = "mdi:play-circle-outline",
                      .on_press = trampoline<&AlarmController::test>(),
                  };
                  return cfg;
                }(),
                this),
      id(alarm_id) {
}

}  // namespace HAPPY::Entities
