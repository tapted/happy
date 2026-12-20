#pragma once

#include <cstdint>
#include <memory>
#include <span>

#include "espbase/esp_result.hpp"
#include "happy/device.hpp"

typedef void* httpd_handle_t;

namespace HAPPY::Transports {

struct HttpDashboardConfig {
  const char* base_path = "/";
  const char* api_prefix = "/api/happy";
  const char* logs_url = nullptr;  // Optional link shown in SPA header (e.g. "/logs/")
  std::span<const uint8_t> html_gz_override = {};  // Optional asset override (mainly for tests)
};

// Zero-entity-state RAII HTTP transport for HAPPY::Device.
//
// Installs four routes on an existing esp_http_server instance:
//   - GET  <base_path>              Embedded gzipped SPA (dashboard.html.gz)
//   - GET  <api_prefix>/snapshot    Chunked JSON snapshot of all entity discovery configs + states
//   - GET  <api_prefix>/events      Non-blocking async SSE stream of live state & registry updates
//   - POST <api_prefix>/command     Routes {"topic":"...","payload":"..."} to Device::dispatch_command
//
// All state lives in the registered HAPPY::Entity objects and the browser SPA.
// Destroying this object (or calling stop()) unregisters routes, closes open SSE streams, and
// detaches from Device::Observer.
class HttpDashboard : private Device::Observer {
 public:
  using Config = HttpDashboardConfig;
  struct SharedState;

  HttpDashboard() = default;
  ~HttpDashboard() override;

  HttpDashboard(const HttpDashboard&) = delete;
  HttpDashboard& operator=(const HttpDashboard&) = delete;
  HttpDashboard(HttpDashboard&&) = delete;
  HttpDashboard& operator=(HttpDashboard&&) = delete;

  EspResult<void> start(httpd_handle_t server, const Config& config = {},
                        Device& device = HAPPY::device());
  void stop();

  bool is_started() const { return server_ != nullptr; }

 private:
  void on_state_published(const Entity& entity, std::string_view state_topic,
                          std::string_view payload) override;
  void on_entities_changed() override;

  httpd_handle_t server_ = nullptr;
  Device* device_ = nullptr;
  std::shared_ptr<SharedState> state_;
};

}  // namespace HAPPY::Transports
