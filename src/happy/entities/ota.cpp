#include "happy/entities/ota.hpp"

#include <esp_app_desc.h>
#include <esp_heap_caps.h>
#include <esp_http_client.h>
#include <esp_https_ota.h>
#include <esp_log.h>
#include <esp_system.h>
#include <esp_wifi.h>
#include <string>

#include "espbase/nvs_store.hpp"
#include "espbase/trampoline.hpp"
#include "stack_json/json.hpp"

namespace HAPPY::Entities {

static constexpr char TAG[] = "HAPPY_OTA";
static constexpr char NAMESPACE[] = "ha_ota";

static void perform_ota(const char* url, const char* new_version_str) {
  ESP_LOGI(TAG, "Downloading firmware: %s (version: %s)", url, new_version_str);

  wifi_ps_type_t prev_ps = WIFI_PS_MIN_MODEM;
  esp_wifi_get_ps(&prev_ps);
  esp_wifi_set_ps(WIFI_PS_NONE);

  esp_http_client_config_t ota_client_config{};
  ota_client_config.url = url;
  ota_client_config.keep_alive_enable = true;
  ota_client_config.buffer_size = 8192;

  esp_https_ota_config_t ota_config{};
  ota_config.http_config = &ota_client_config;
#if CONFIG_SPIRAM
  ota_config.buffer_caps = MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT;
#endif

  esp_err_t ret = esp_https_ota(&ota_config);
  if (ret == ESP_OK) {
    ESP_LOGI(TAG, "OTA Success! Saving new version %s to NVS...", new_version_str);

    // Save the dynamic version so it survives the reboot
    auto store = NvsStore::open(NAMESPACE, NVS_READWRITE);
    if (store) {
      store->set_string("version", new_version_str);
      store->commit();
    }

    ESP_LOGI(TAG, "OTA Success! Rebooting...");
    vTaskDelay(pdMS_TO_TICKS(1000));
    esp_wifi_disconnect();
    esp_wifi_stop();
    esp_restart();
  } else {
    esp_wifi_set_ps(prev_ps);
    ESP_LOGE(TAG, "OTA Failed: %s", esp_err_to_name(ret));
  }
}

const char* OtaController::read_current_version(char (&buf)[64]) const {
  auto store = NvsStore::open(NAMESPACE, NVS_READONLY);
  if (store && store->get_string("version", buf, sizeof(buf))) {
    return buf;
  }
  return base_version_;
}

size_t OtaController::get_current_version(sjson::Buffer& buffer) const {
  char buf[64]{};
  return buffer.write(read_current_version(buf));
}

// static
void OtaController::ota_step(EspTask<OtaController>& task) {
  OtaController* self = task.data();
  std::string host(self->server_url_.get_value());
  std::string proj(self->project_name_.get_value());
  if (host.empty() || proj.empty()) {
    ESP_LOGE(TAG, "Server or Project not configured.");
    return;
  }

  // 2. Clean URL construction using operator+ (No std::format, no snprintf)
  const char* scheme = host.find("://") != std::string::npos ? "" : "http://";
  const char* slash = host.ends_with('/') ? "" : "/";
  std::string manifest_url = scheme + host + slash + "manifest.json";
  ESP_LOGI(TAG, "Fetching manifest[%s] from: %s", proj.c_str(), manifest_url.c_str());

  esp_http_client_config_t config{};
  config.url = manifest_url.c_str();
  esp_http_client_handle_t client = esp_http_client_init(&config);

  if (EspError err = esp_http_client_open(client, 0)) {
    err.log(TAG, "Failed to open HTTP connection");
    esp_http_client_cleanup(client);
    return;
  }

  int content_length = esp_http_client_fetch_headers(client);
  if (content_length <= 0) {
    ESP_LOGE(TAG, "Invalid manifest size.");
    esp_http_client_cleanup(client);
    return;
  }

  // Dynamic Heap Buffer for the Manifest. We're about to update so who cares about fragmentation.
  std::string json_buffer(content_length, '\0');
  int read_len = esp_http_client_read(client, json_buffer.data(), content_length);
  esp_http_client_cleanup(client);

  if (read_len <= 0) return;

  // Manifest looks like
  // [project]: {
  //     "version": dynamic_version,
  //     "image": bin_filename
  // }
  std::string new_version, image;
  auto project = path(proj);
  auto parser = json_parser(bind(project("version"), new_version), bind(project("image"), image));
  parser.parse(std::string_view(json_buffer.data(), read_len));

  if (new_version.empty() || image.empty()) {
    ESP_LOGE(TAG, "Manifest missing version or image for project: %s", proj.c_str());
    return;
  }

  char current_buf[64]{};
  const char* current_version = self->read_current_version(current_buf);
  if (new_version != current_version) {
    ESP_LOGI(TAG, "New version found! Upgrading from %s to %s", current_version,
             new_version.c_str());

    std::string bin_url = scheme + host + slash + image;
    perform_ota(bin_url.c_str(), new_version.c_str());
  } else {
    ESP_LOGI(TAG, "Firmware is up to date (%s).", current_version);
  }
}

static constexpr TextBase::Config kServerUrlCfg = {
    .icon = "mdi:server-network",
};

static constexpr TextBase::Config kProjectNameCfg = {
    .icon = "mdi:application-brackets",
};

static constexpr Sensor::Config kBaseVersionCfg = {
    .icon = "mdi:tag-outline",
    .get_value =
        [](void*, sjson::Buffer& buffer) {
          return buffer.write(esp_app_get_description()->version);
        },
};

OtaController::OtaController(const char* base_version, const char* default_project)
    : base_version_(base_version),
      server_url_("ota_server", "OTA Server IP", kServerUrlCfg),
      project_name_("ota_project", "OTA Project Name", kProjectNameCfg,
                    (default_project && default_project[0] != '\0')
                        ? default_project
                        : esp_app_get_description()->project_name),
      update_btn_("ota_trigger", "Check & Apply Update",
                  []() -> const Button::Config& {
                    static constexpr Button::Config cfg = {
                        .icon = "mdi:cellphone-arrow-down",
                        .on_press = trampoline<&OtaController::ota_trigger>(),
                    };
                    return cfg;
                  }(),
                  this),
      current_version_sensor_("current_version", "Running Firmware Version",
                              []() -> const Sensor::Config& {
                                static constexpr Sensor::Config cfg = {
                                    .icon = "mdi:tag-check",
                                    .get_value = trampoline<&OtaController::get_current_version>(),
                                };
                                return cfg;
                              }(),
                              this),
      base_version_sensor_("base_version", "Compiled Base Version", kBaseVersionCfg) {
  char buf[64]{};
  ESP_LOGI(TAG, "OTA Controller initialized. Current version: %s", read_current_version(buf));
}

void OtaController::ota_trigger(const Button&) {
  ESP_LOGI("HAPPY_OTA", "Saw ota_trigger. Starting OTA task...");
  if (!ota_task_) {
    ota_task_ = std::make_unique<EspTask<OtaController>>();
  }
  ota_task_
      ->start(
          {
              .name = "ota_task",
              .stack_size = 4096,
              .prevent_light_sleep = true,
              .notify_if_started = false,  // Error if running.
          },
          this, &OtaController::ota_step)
      .log_error(TAG, "Failed to start OTA task (already running?)");
}

}  // namespace HAPPY::Entities
