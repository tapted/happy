#pragma once

#include "espbase/nvs_store.hpp"
#include "happy/entities/button.hpp"
#include "happy/entities/day_mask.hpp"
#include "happy/entities/select.hpp"
#include "happy/entities/time.hpp"

namespace HAPPY::Entities {

// An opinionated composite entity that represents a single alarm with time, tone, and test button.
class AlarmController {
 public:
  class IdBuf {
   public:
    IdBuf(const char* prefix, uint8_t alarm_id, const char* suffix, char sep = '_');
    operator const char*() const { return buf_; }
    NvsStore::KeyBuf buf_;
  };

  using OnAlarmUpdateCallback = void (*)(const AlarmController&);

  AlarmController(uint8_t alarm_id, std::span<const char* const> alarm_tones,
                  OnAlarmUpdateCallback on_update, OnAlarmUpdateCallback on_test);

  std::string_view selected_tone() const { return tone_.get_selected(); }
  const Time& time() const { return time_; }
  const DayMask& day_mask() const { return day_mask_; }

 private:
  void on_tone_update(const Select&) { on_update_(*this); }
  void on_time_update(const Time&) { on_update_(*this); }
  void on_day_mask_update(const TextBase&) { on_update_(*this); }
  void test(const Button&) { on_test_(*this); }

  OnAlarmUpdateCallback on_update_;
  OnAlarmUpdateCallback on_test_;

  IdBuf time_id_, time_name_;
  IdBuf day_mask_id_, day_mask_name_;
  IdBuf tone_id_, tone_name_;
  IdBuf test_id_, test_name_;

  Time time_;
  DayMask day_mask_;
  Select tone_;
  Button test_btn_;

 public:
  // Placed at end to avoid 3-byte padding hole before pointer members.
  const uint8_t id;
};

}  // namespace HAPPY::Entities
