#include "happy/entities/system_diagnostics.hpp"

#include <driver/temperature_sensor.h>
#include <esp_app_desc.h>
#include <esp_heap_caps.h>
#include <esp_image_format.h>
#include <esp_netif.h>
#include <esp_ota_ops.h>
#include <esp_system.h>
#include <esp_timer.h>
#include <sys/statvfs.h>
#include <sys/time.h>
#include <time.h>

#include "espbase/esp_result.hpp"
#include "stack_json/buffer.hpp"

extern size_t system_diagnostic_free_iram_at_boot;
size_t system_diagnostic_free_iram_at_boot = 0;

static constexpr time_t TIME_SYNCED_THRESHOLD = 1577836800;  // Jan 1, 2020 00:00:00 UTC

static float get_temperature_celsius() {
  static auto sensor = []() -> EspResult<temperature_sensor_handle_t> {
    temperature_sensor_handle_t temp_handle;
    temperature_sensor_config_t temp_config = TEMPERATURE_SENSOR_CONFIG_DEFAULT(20, 50);
    if (EspError err = temperature_sensor_install(&temp_config, &temp_handle)) {
      return err.log("TempSensor", "Failed to install temperature sensor");
    }
    if (EspError err = temperature_sensor_enable(temp_handle)) {
      return err.log("TempSensor", "Failed to enable temperature sensor");
    }
    return temp_handle;
  }();

  if (sensor) {
    float temp_c;
    if (temperature_sensor_get_celsius(*sensor, &temp_c) == ESP_OK) {
      return temp_c;
    }
  }
  return 0.0f;
}

static const char* get_reset_reason() {
  switch (esp_reset_reason()) {
    case ESP_RST_UNKNOWN:
      return "ESP_RST_UNKNOWN";
    case ESP_RST_POWERON:
      return "Power-on";
    case ESP_RST_EXT:
      return "External Pin";
    case ESP_RST_SW:
      return "Software Reset";
    case ESP_RST_PANIC:
      return "Software Panic";
    case ESP_RST_INT_WDT:
      return "Interrupt Watchdog";
    case ESP_RST_TASK_WDT:
      return "Task Watchdog";
    case ESP_RST_WDT:
      return "Other Watchdog";
    case ESP_RST_DEEPSLEEP:
      return "Deep Sleep Wakeup";
    case ESP_RST_BROWNOUT:
      return "Brownout";
    case ESP_RST_SDIO:
      return "SDIO Reset";
    case ESP_RST_USB:
      return "USB Peripheral";
    case ESP_RST_JTAG:
      return "JTAG Reset";
    case ESP_RST_EFUSE:
      return "eFuse Error";
    case ESP_RST_PWR_GLITCH:
      return "Power Glitch";
    case ESP_RST_CPU_LOCKUP:
      return "CPU Lockup";
    default:
      return "Undefined";
  }
}

static size_t get_reset_reason_str(void*, sjson::Buffer& buffer) {
  return buffer.write(get_reset_reason());
}

static size_t get_firmware_size_str(void*, sjson::Buffer& buffer) {
  static size_t cached_size = 0;
  if (cached_size == 0) {
    if (const esp_partition_t* running = esp_ota_get_running_partition()) {
      esp_image_metadata_t data;
      const esp_partition_pos_t pos = {.offset = running->address, .size = running->size};
      if (esp_image_get_metadata(&pos, &data) == ESP_OK) {
        cached_size = data.image_len;
      }
    }
  }
  return sjson::Printer::printt(buffer, cached_size);
}

static size_t get_boot_time_iso(void*, sjson::Buffer& buffer) {
  static time_t boot_time = 0;
  if (boot_time == 0) {
    time_t now;
    time(&now);

    // If timestamp is before 2020, NTP hasn't synced yet
    if (now < TIME_SYNCED_THRESHOLD) return buffer.write("unknown");

    // Boot Time = Current UNIX Epoch - ESP32 Uptime Seconds
    int64_t uptime_sec = esp_timer_get_time() / 1000000ULL;
    boot_time = now - uptime_sec;
  }
  return sjson::Printer::print_utctime(buffer, boot_time);
}

static size_t get_ip_address(void*, sjson::Buffer& buffer) {
  // 1. Grab the default Wi-Fi Station network interface
  esp_netif_t* netif = esp_netif_get_handle_from_ifkey("WIFI_STA_DEF");
  if (!netif) {
    return buffer.write("Not Connected");
  }

  // 2. Request the IP configuration struct for this interface
  esp_netif_ip_info_t ip_info;
  if (esp_netif_get_ip_info(netif, &ip_info) == ESP_OK) {
    // 3. Convert the raw 32-bit IP into a human-readable string
    char ip_str[IP4ADDR_STRLEN_MAX];
    esp_ip4addr_ntoa(&ip_info.ip, ip_str, IP4ADDR_STRLEN_MAX);
    return buffer.write(ip_str);
  }

  return buffer.write("0.0.0.0");
}

namespace HAPPY::Entities {

void (*on_core_temperature_change)(Sensor& sensor, std::string_view value) = nullptr;

static constexpr Sensor::Config kBootTimeCfg = {
    .device_class = "timestamp",
    .icon = "mdi:clock-start",
    .get_value = get_boot_time_iso,
};

static constexpr Sensor::Config kRebootReasonCfg = {
    .icon = "mdi:restart",
    .get_value = get_reset_reason_str,
};

static constexpr Sensor::Config kCompileDateCfg = {
    .icon = "mdi:wrench-clock",
    .get_value = [](void*, sjson::Buffer& buffer) -> size_t {
      const esp_app_desc_t* desc = esp_app_get_description();
      return sjson::Printer::printx(buffer, "%.*s %.*s UTC", sizeof(desc->date), desc->date,
                                    sizeof(desc->time), desc->time);
    },
};

static constexpr Sensor::Config kFreeIramAtBootCfg = {
    .device_class = "data_size",
    .unit_of_measurement = "B",
    .icon = "mdi:memory-arrow-down",
    .get_value =
        [](void*, sjson::Buffer& buffer) {
          return sjson::Printer::printt(buffer, system_diagnostic_free_iram_at_boot);
        },
};

static constexpr Sensor::Config kFirmwareSizeCfg = {
    .device_class = "data_size",
    .unit_of_measurement = "B",
    .icon = "mdi:file-code-outline",
    .get_value = get_firmware_size_str,
};

static constexpr Sensor::Config kIpAddressCfg = {
    .icon = "mdi:ip-network",
    .get_value = get_ip_address,
};

static constexpr Sensor::Config kFreeIramCfg = {
    .device_class = "data_size",
    .unit_of_measurement = "B",
    .icon = "mdi:memory",
};

static constexpr Sensor::Config kFreeSpiramCfg = {
    .device_class = "data_size",
    .unit_of_measurement = "B",
    .icon = "mdi:expansion-card",
};

static constexpr Sensor::Config kFsUsedSpaceCfg = {
    .device_class = "data_size",
    .unit_of_measurement = "B",
    .icon = "mdi:harddisk",
};

static constexpr Sensor::Config kTemperatureCfg = {
    .device_class = "temperature",
    .unit_of_measurement = "°C",
    .icon = "mdi:thermometer",
    .on_state_publish =
        [](Sensor& sensor, std::string_view value) {
          if (on_core_temperature_change) {
            on_core_temperature_change(sensor, value);
          }
        },
};

SystemDiagnostics::SystemDiagnostics()
    : boot_time_("boot_time", "Boot Time", kBootTimeCfg),
      reboot_reason_("reboot_reason", "Reboot Reason", kRebootReasonCfg),
      compile_date_("compile_date", "Firmware Build", kCompileDateCfg),
      free_iram_at_boot_("free_iram_at_boot", "Free IRAM at Boot", kFreeIramAtBootCfg),
      firmware_size_("firmware_size", "App Image Size", kFirmwareSizeCfg),
      ip_address_("ip_address", "IP Address", kIpAddressCfg),
      free_iram_("free_iram", "Free Internal RAM", kFreeIramCfg,
                 []() -> size_t { return heap_caps_get_free_size(MALLOC_CAP_INTERNAL); }),
      free_spiram_("free_spiram", "Free External RAM", kFreeSpiramCfg,
                   []() -> size_t { return heap_caps_get_free_size(MALLOC_CAP_SPIRAM); }),
      fs_used_space_("fs_used_space", "Filesystem Used Space", kFsUsedSpaceCfg,
                     []() -> size_t {
                       struct statvfs stat;
                       if (statvfs("/fs", &stat) == 0) {
                         return (stat.f_blocks - stat.f_bfree) * stat.f_frsize;
                       }
                       return 0;
                     }),
      temperature_("temperature", "Temperature", kTemperatureCfg, get_temperature_celsius) {
}

void SystemDiagnostics::publish_all_mutable(bool is_time_sync) {
  free_iram_.publish_if_changed();
  free_spiram_.publish_if_changed();
  fs_used_space_.publish_if_changed();
  temperature_.publish_if_changed();

  static bool boot_time_published = false;
  if (is_time_sync && !boot_time_published) {
    // Special case: Boot Time is only published once, after NTP has synced.
    time_t now;
    time(&now);
    if (now >= TIME_SYNCED_THRESHOLD) {
      boot_time_.request_publish();
      boot_time_published = true;
    }
  }
}

}  // namespace HAPPY::Entities
