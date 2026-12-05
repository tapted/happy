#pragma once

#include <cmath>
#include <type_traits>

#include "espbase/main_loop.hpp"
#include "happy/entities/sensor.hpp"
#include "stack_json/buffer.hpp"
#include "stack_json/printer.hpp"

namespace HAPPY::Entities {

// A reusable, allocation-free formatter for tenths-of-a-degree integers
size_t format_tenths(sjson::Buffer& buffer, const int16_t& val);

// The core interface for hardware polling (e.g. shared DHT reader feeding temp + humidity sensors).
class SensorReader {
 public:
  constexpr SensorReader() = default;
  virtual ~SensorReader() = default;

  // Returns true on a successful refresh.
  virtual bool refresh() = 0;
};

// Base class for sensors that cache their last published value and only publish on change.
// Stores refresh/published state in Entity::flags_ spare bits (0 extra RAM bytes, 0 extra vptrs).
class LazySensor : public Sensor {
 public:
  // Posts to `main_loop` a refresh() and publishes if the value has changed.
  void publish_if_changed() { main_loop.push<&LazySensor::refresh_and_maybe_publish>(this); }

 protected:
  static constexpr uint8_t FLAG_NEEDS_REFRESH = Entity::FLAG_SUBCLASS_0;
  static constexpr uint8_t FLAG_PUBLISHED_AFTER_REFRESH = Entity::FLAG_SUBCLASS_1;

  LazySensor(const char* object_id, const char* name, const Config& config,
             bool needs_successful_refresh = false)
      : Sensor(object_id, name, config, nullptr) {
    if (needs_successful_refresh) {
      flags_.fetch_or(FLAG_NEEDS_REFRESH, std::memory_order_relaxed);
    }
  }

  size_t read_value(sjson::Buffer& buffer) override;

  // Override in reader-backed subclasses to poll hardware; default always succeeds.
  virtual bool refresh_reader() { return true; }
  virtual bool value_changed() = 0;
  virtual size_t format_current_value(sjson::Buffer& buffer) = 0;

 private:
  void refresh_and_maybe_publish();
};

// Polls a stateless fetch callback on publish_if_changed() and only emits MQTT when value changes.
template <typename T>
class PollingSensor : public LazySensor {
 public:
  using fetch_t = T (*)();
  using formatter_t = size_t (*)(sjson::Buffer& buffer, const T&);

  PollingSensor(const char* object_id, const char* name, const Config& config, fetch_t fetch_cb,
                formatter_t formatter = nullptr)
      : LazySensor(object_id, name, config, /*needs_successful_refresh=*/false),
        fetch_cb_(fetch_cb),
        formatter_(formatter) {}
  PollingSensor(const char* object_id, const char* name, const Config&& config, fetch_t fetch_cb,
                formatter_t formatter = nullptr) = delete;

 protected:
  PollingSensor(const char* object_id, const char* name, const Config& config,
                bool needs_successful_refresh, fetch_t fetch_cb, formatter_t formatter)
      : LazySensor(object_id, name, config, needs_successful_refresh),
        fetch_cb_(fetch_cb),
        formatter_(formatter) {}

  bool value_changed() override {
    T current_val = fetch_cb_();
    if constexpr (std::is_floating_point_v<T>) {
      // Small epsilon check to prevent floating-point analog jitter from spamming the network
      return std::abs(current_val - last_published_value_) > 0.05f;
    } else {
      return current_val != last_published_value_;
    }
  }

  size_t format_current_value(sjson::Buffer& buffer) override {
    T current_val = fetch_cb_();
    last_published_value_ = current_val;
    if (formatter_) {
      return formatter_(buffer, current_val);
    }
    return sjson::Printer::printt(buffer, current_val);
  }

  fetch_t fetch_cb_;
  formatter_t formatter_;
  T last_published_value_{};
};

// Reader-backed variant for hardware (e.g. DHT11) where multiple sensors share one SensorReader
// and initial reads may fail until hardware stabilizes.
// @example
// static constinit Sensors::DhtSensorReader dht_reader(GPIO_NUM_16, Sensors::DHTType::DHT11);
// static constexpr Entities::Sensor::Config temp_cfg = {
//     .device_class = "temperature", .unit_of_measurement = "°C"};
// static Entities::StatefulSensor<int16_t> temp_entity("temp", "Temperature", temp_cfg,
//     dht_reader, []() -> int16_t { return dht_reader.get_temp(); }, Entities::format_tenths);
template <typename T>
class StatefulSensor : public PollingSensor<T> {
 public:
  StatefulSensor(const char* object_id, const char* name, const Sensor::Config& config,
                 SensorReader& reader, typename PollingSensor<T>::fetch_t fetch_cb,
                 typename PollingSensor<T>::formatter_t formatter = nullptr)
      : PollingSensor<T>(object_id, name, config, /*needs_successful_refresh=*/true, fetch_cb,
                         formatter),
        reader_(reader) {}
  StatefulSensor(const char* object_id, const char* name, const Sensor::Config&& config,
                 SensorReader& reader, typename PollingSensor<T>::fetch_t fetch_cb,
                 typename PollingSensor<T>::formatter_t formatter = nullptr) = delete;

 protected:
  bool refresh_reader() override { return reader_.refresh(); }

 private:
  SensorReader& reader_;
};

}  // namespace HAPPY::Entities
