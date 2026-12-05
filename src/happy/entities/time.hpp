#pragma once

#include "happy/entity.hpp"

namespace HAPPY::Entities {

struct TimeState {
  uint8_t hour_ = 7;
  uint8_t minute_ = 0;
  uint8_t second_ = 0;
};

class Time : public PersistentEntity<Time, TimeState> {
 public:
  struct Config {
    const char* icon = "mdi:alarm";
    void (*on_update)(void*, const Time&) = nullptr;
  };

  Time(const char* id, const char* name, const Config& config, void* ctx = nullptr);
  Time(const char* id, const char* name, const Config&& config, void* ctx = nullptr) = delete;

  const char* domain() const override { return "time"; }
  uint8_t hour() const { return state().hour_; }
  uint8_t minute() const { return state().minute_; }
  uint8_t second() const { return state().second_; }

  bool get_discovery_payload(sjson::Buffer& buffer) override;
  size_t get_state_payload(sjson::Buffer& buffer) override;
  void handle_command(std::string_view payload) override;
  void on_change() override {
    if (config_.on_update) config_.on_update(on_update_ctx_, *this);
  }

 private:
  const Config& config_;
  void* on_update_ctx_ = nullptr;
};

}  // namespace HAPPY::Entities
