#pragma once

#if !defined(HAPPY_HAS_DHT) && !defined(HAPPY_DHT_MOCK)
#error "DhtSensorReader requires the esp-idf-lib/dht component (add `esp-idf-lib/dht` to idf_component.yml)."
#endif

#include <cstdint>
#include <driver/gpio.h>

#include "espbase/esp_result.hpp"
#include "happy/entities/lazy_sensor.hpp"

// idf_component.yml
//   esp-idf-lib/dht: '^1.2.*'
//
// static constinit HAPPY::Sensors::DhtSensorReader dht_reader(GPIO_NUM_4,
//                                                             HAPPY::Sensors::DHTType::DHT11);
// static constexpr HAPPY::Entities::Sensor::Config kTempCfg = {
//     .device_class = "temperature", .unit_of_measurement = "°C"};
// static HAPPY::Entities::StatefulSensor<int16_t> temp_entity(
//     "dht11_temp", "DHT11 Temperature", kTempCfg, dht_reader,
//     []() -> int16_t { return dht_reader.get_temp(); }, HAPPY::Entities::format_tenths);

namespace HAPPY::Sensors {

enum class DHTType : uint8_t {
  DHT11,
  AM2301,  // (DHT21, DHT22, AM2302, AM2321)
  SI7021
};

struct DHTReading {
  int16_t temperature_tenths;
  int16_t humidity_tenths;
};

class DhtSensorReader : public HAPPY::Entities::SensorReader {
 public:
  static constexpr int64_t kMinReadIntervalMs = 2000;
  static constexpr int64_t kMaxBackoffMs = 30 * 60 * 1000;  // 30 minutes
  static constexpr uint8_t kBackoffThreshold = 3;

  esp_err_t last_error = ESP_OK;

  constexpr DhtSensorReader(gpio_num_t pin = GPIO_NUM_4, DHTType type = DHTType::DHT11)
      : pin_(pin), type_(type) {}

  bool refresh() override;

  int16_t get_temp() const { return temp_tenths_; }
  int16_t get_humidity() const { return hum_tenths_; }
  uint8_t consecutive_failures() const { return consecutive_failures_; }

 protected:
  virtual EspResult<DHTReading> read();
  virtual int64_t now_ms() const;

 private:
  int64_t backoff_ms() const;
  bool is_plausible(const DHTReading& reading) const;

  gpio_num_t pin_;
  int64_t last_attempt_ms_ = 0;
  int16_t temp_tenths_ = 0;
  int16_t hum_tenths_ = 0;
  uint8_t consecutive_failures_ = 0;
  DHTType type_;
  bool pin_initialized_ = false;
  bool last_read_ok_ = false;
};

}  // namespace HAPPY::Sensors
