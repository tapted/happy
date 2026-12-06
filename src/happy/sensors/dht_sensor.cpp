#include "happy/sensors/dht_sensor.hpp"

#include <algorithm>
#include <esp_log.h>
#include <esp_timer.h>

#if __has_include(<dht.h>)
#include <dht.h>

#include "espbase/pm_lock.hpp"
#else
#pragma message("Install esp-idf-lib/dht to use DHT sensors")
#endif

#ifndef ESP_ERR_INVALID_RESPONSE
#define ESP_ERR_INVALID_RESPONSE 0x108
#endif

namespace HAPPY::Sensors {

namespace {
static constexpr char TAG[] = "DhtSensorReader";
}  // namespace

int64_t DhtSensorReader::now_ms() const {
  return esp_timer_get_time() / 1000;
}

int64_t DhtSensorReader::backoff_ms() const {
  if (consecutive_failures_ < kBackoffThreshold) {
    return kMinReadIntervalMs;
  }
  uint8_t shift = std::min<uint8_t>(consecutive_failures_ - kBackoffThreshold, 5);
  return std::min<int64_t>(kMaxBackoffMs, int64_t{120'000} << shift);
}

bool DhtSensorReader::is_plausible(const DHTReading& reading) const {
  // All-zero frames (00 00 00 00 00) pass the DHT 8-bit sum checksum; reject them.
  if (reading.humidity_tenths == 0 && reading.temperature_tenths == 0) {
    return false;
  }
  if (reading.humidity_tenths < 0 || reading.humidity_tenths > 1000) {
    return false;
  }
  switch (type_) {
    case DHTType::DHT11:
      return reading.temperature_tenths >= -50 && reading.temperature_tenths <= 600;
    case DHTType::AM2301:
      return reading.temperature_tenths >= -400 && reading.temperature_tenths <= 800;
    case DHTType::SI7021:
      return reading.temperature_tenths >= -400 && reading.temperature_tenths <= 850;
  }
  return false;
}

bool DhtSensorReader::refresh() {
  const int64_t now = now_ms();

    // Enforce both the 2-second boot/inter-read recovery window and exponential backoff after
    // repeated failures. Because last_attempt_ms_ is updated on failures too, sibling entities
    // sharing this reader (e.g. temp + humidity) won't immediately re-hit a sensor that just
    // failed.
    if (now - last_attempt_ms_ < backoff_ms()) {
      return last_read_ok_;
    }

    EspResult<DHTReading> res = read();
    if (res && !is_plausible(*res)) {
      ESP_LOGW(TAG, "Implausible DHT reading on pin %d (temp=%d, hum=%d); discarding", pin_,
               res->temperature_tenths, res->humidity_tenths);
      res = ESP_ERR_INVALID_RESPONSE;
    }

    // Record completion timestamp so the recovery interval starts after the bus transaction ends.
    last_attempt_ms_ = now_ms();

    if (res) {
      if (consecutive_failures_ > 0) {
        ESP_LOGI(TAG, "DHT (pin %d) recovered after %u consecutive failure(s)", pin_,
                 consecutive_failures_);
      }
      temp_tenths_ = res->temperature_tenths;
      hum_tenths_ = res->humidity_tenths;
      consecutive_failures_ = 0;
      last_error = ESP_OK;
      last_read_ok_ = true;
      return true;
    }

    last_read_ok_ = false;
    if (consecutive_failures_ < UINT8_MAX) {
      ++consecutive_failures_;
    }
    last_error = res.error();

    if (consecutive_failures_ < kBackoffThreshold) {
      ESP_LOGW(TAG, "Failed to read DHT (pin %d, failure %u): %s(0x%x)", pin_,
               consecutive_failures_, esp_err_to_name(last_error), last_error);
    } else {
      ESP_LOGE(TAG,
               "Failed to read DHT (pin %d, %u consecutive failures): %s(0x%x); backing off %llds",
               pin_, consecutive_failures_, esp_err_to_name(last_error), last_error,
               static_cast<long long>(backoff_ms() / 1000));
    }
    return false;
  }

  EspResult<DHTReading> DhtSensorReader::read() {
#if __has_include(<dht.h>)
    DHTReading reading = {};
    dht_sensor_type_t type;
    switch (type_) {
      case DHTType::DHT11:
        type = DHT_TYPE_DHT11;
        break;
      case DHTType::AM2301:
        type = DHT_TYPE_AM2301;
        break;
      case DHTType::SI7021:
        type = DHT_TYPE_SI7021;
        break;
      default:
        return ESP_ERR_INVALID_ARG;
    }

    // Ensure internal pull-up is active (harmless in parallel with an external 4.7k-10k pull-up,
    // and prevents a floating bus if none is fitted or after a bus error).
    if (!pin_initialized_ || consecutive_failures_ > 0) {
      gpio_set_pull_mode(pin_, GPIO_PULLUP_ONLY);
      pin_initialized_ = true;
    }

    // Lock CPU at max frequency (also prevents light sleep / DFS transitions) while dht_read_data()
    // bit-bangs microsecond-sensitive pulses inside its critical section.
    static constinit PmLock cpu_lock{PmLock::CpuFreqMax};
    static bool pm_lock_inited = false;
    if (!pm_lock_inited) {
      cpu_lock.enable(true, "dht_read");
      pm_lock_inited = true;
    }
    ScopedPmLock pm_guard(cpu_lock);

    if (EspError err =
            dht_read_data(type, pin_, &reading.humidity_tenths, &reading.temperature_tenths)) {
      return err;
    }
    return reading;
#else
    return ESP_ERR_NOT_SUPPORTED;
#endif
  }

}  // namespace HAPPY::Sensors