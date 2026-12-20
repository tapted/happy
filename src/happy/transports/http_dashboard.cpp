#include "happy/transports/http_dashboard.hpp"

#include <atomic>
#include <cstdio>
#include <cstring>
#include <esp_http_server.h>
#include <esp_log.h>
#include <esp_timer.h>
#include <memory>
#include <string>

#include "happy/entity.hpp"
#include "stack_json/buffer.hpp"
#include "stack_json/dynamic_buffer.hpp"
#include "stack_json/generate.hpp"
#include "stack_json/httpd_chunk_buffer.hpp"
#include "stack_json/parse.hpp"
#include "stack_json/printer.hpp"

#if !defined(HAPPY_HTTP_DASHBOARD_NO_EMBED)
extern const uint8_t happy_dashboard_html_gz_start[] asm("_binary_dashboard_html_gz_start");
extern const uint8_t happy_dashboard_html_gz_end[] asm("_binary_dashboard_html_gz_end");
#endif

namespace HAPPY::Transports {

namespace {

constexpr char TAG[] = "HappyHttp";
constexpr size_t kMaxSseClients = 3;
constexpr size_t kMaxCommandBodyBytes = 512;
constexpr uint64_t kSseKeepaliveIntervalUs = 15'000'000;  // 15 seconds

std::span<const uint8_t> default_embedded_html_gz() {
#if !defined(HAPPY_HTTP_DASHBOARD_NO_EMBED)
  return {happy_dashboard_html_gz_start,
          static_cast<size_t>(happy_dashboard_html_gz_end - happy_dashboard_html_gz_start)};
#else
  return {};
#endif
}

}  // namespace

struct HttpDashboard::SharedState {
  httpd_handle_t server = nullptr;
  Device* device = nullptr;
  std::span<const uint8_t> html_gz;
  std::string logs_url;

  std::string base_uri;
  std::string snapshot_uri;
  std::string events_uri;
  std::string command_uri;

  // Accessed exclusively on the httpd task.
  httpd_req_t* sse_clients[kMaxSseClients]{};
  esp_timer_handle_t keepalive_timer = nullptr;

  std::atomic<bool> active{true};
  std::atomic<int> client_count{0};
  std::atomic<bool> registry_event_queued{false};
  std::atomic<bool> keepalive_queued{false};

  // Weak self-reference for timer callbacks (timer is stopped & deleted in stop()).
  std::weak_ptr<SharedState> self_weak;

  void close_client_on_httpd(size_t index) {
    httpd_req_t* req = sse_clients[index];
    if (!req) return;
    sse_clients[index] = nullptr;
    httpd_req_async_handler_complete(req);
    if (client_count.fetch_sub(1, std::memory_order_acq_rel) == 1 && keepalive_timer) {
      esp_timer_stop(keepalive_timer);
    }
  }

  void close_all_clients_on_httpd() {
    for (size_t i = 0; i < kMaxSseClients; ++i) {
      close_client_on_httpd(i);
    }
  }

  void broadcast_on_httpd(std::string_view frame) {
    for (size_t i = 0; i < kMaxSseClients; ++i) {
      if (!sse_clients[i]) continue;
      if (httpd_resp_send_chunk(sse_clients[i], frame.data(), frame.size()) != ESP_OK) {
        close_client_on_httpd(i);
      }
    }
  }
};

namespace {

struct SseWorkItem {
  std::shared_ptr<HttpDashboard::SharedState> state;
  sjson::DynamicBuffer<> frame_buf;
  bool is_registry_event = false;
  bool is_keepalive = false;
  bool close_all = false;
};

void sse_work_handler(void* arg) {
  std::unique_ptr<SseWorkItem> item(static_cast<SseWorkItem*>(arg));
  auto& st = *item->state;

  if (item->is_registry_event) {
    st.registry_event_queued.store(false, std::memory_order_release);
  }
  if (item->is_keepalive) {
    st.keepalive_queued.store(false, std::memory_order_release);
  }

  if (item->close_all || !st.active.load(std::memory_order_acquire)) {
    st.close_all_clients_on_httpd();
    return;
  }

  if (item->frame_buf.length() > 0) {
    st.broadcast_on_httpd(item->frame_buf.view());
  }
}

void keepalive_timer_cb(void* arg) {
  auto* st = static_cast<HttpDashboard::SharedState*>(arg);
  if (!st->active.load(std::memory_order_acquire)) return;
  if (st->client_count.load(std::memory_order_acquire) == 0) return;

  auto shared = st->self_weak.lock();
  if (!shared) return;

  if (shared->keepalive_queued.exchange(true, std::memory_order_acq_rel)) {
    return;
  }

  auto item = std::make_unique<SseWorkItem>();
  item->state = shared;
  item->frame_buf.write(": keepalive\n\n");
  item->is_keepalive = true;

  if (httpd_queue_work(shared->server, &sse_work_handler, item.get()) == ESP_OK) {
    item.release();
  } else {
    shared->keepalive_queued.store(false, std::memory_order_release);
  }
}

esp_err_t index_handler(httpd_req_t* req) {
  auto* st = static_cast<HttpDashboard::SharedState*>(req->user_ctx);
  if (!st || !st->active.load(std::memory_order_acquire)) {
    return httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "Dashboard stopped");
  }

  httpd_resp_set_type(req, "text/html; charset=utf-8");
  httpd_resp_set_hdr(req, "Content-Encoding", "gzip");
  httpd_resp_set_hdr(req, "Cache-Control", "no-cache");
  return httpd_resp_send(req, reinterpret_cast<const char*>(st->html_gz.data()),
                         st->html_gz.size());
}

esp_err_t snapshot_handler(httpd_req_t* req) {
  auto* st = static_cast<HttpDashboard::SharedState*>(req->user_ctx);
  if (!st || !st->active.load(std::memory_order_acquire) || !st->device) {
    return httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "Dashboard stopped");
  }

  sjson::HttpdChunkBuffer chunk_buf(req);
  if (chunk_buf.bad()) {
    return httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "Out of memory");
  }

  httpd_resp_set_type(req, "application/json");
  httpd_resp_set_hdr(req, "Cache-Control", "no-store");

  // PSRAM-backed reusable buffers (via sjson::PsramAllocator under ESP-IDF + CONFIG_SPIRAM).
  sjson::DynamicBuffer<> disc_buf;
  sjson::DynamicBuffer<> state_buf;

  auto doc = sjson::stack_json(
      sjson::node_if(!st->logs_url.empty(), "logs_url", st->logs_url),
      sjson::node("entities", sjson::stream_array([&](sjson::ArrayEmitter& arr) {
        std::lock_guard<std::recursive_mutex> lock(Device::entities_mutex());
        for (Entity& entity : st->device->entities()) {
          disc_buf.reset();
          state_buf.reset();

          if (!entity.get_discovery_payload(disc_buf) || disc_buf.bad()) {
            ESP_LOGW(TAG, "Skipping entity with oversized discovery payload");
            continue;
          }
          if (!entity.get_state_payload(state_buf) && state_buf.bad()) {
            state_buf.reset();
          }

          auto entry = sjson::stack_json(
              sjson::node("discovery_topic",
                          [&](sjson::Printer& p) { entity.print_discovery_topic(p); }),
              sjson::node("discovery", sjson::raw_json(disc_buf.view())),
              sjson::node("state_topic", [&](sjson::Printer& p) { entity.print_state_topic(p); }),
              sjson::node("state", state_buf.view()));

          if (!arr.emit(entry)) {
            break;
          }
        }
      })));

  doc.emit(chunk_buf);
  return chunk_buf.finish();
}

esp_err_t events_handler(httpd_req_t* req) {
  auto* st = static_cast<HttpDashboard::SharedState*>(req->user_ctx);
  if (!st || !st->active.load(std::memory_order_acquire)) {
    return httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "Dashboard stopped");
  }

  size_t slot = kMaxSseClients;
  for (size_t i = 0; i < kMaxSseClients; ++i) {
    if (!st->sse_clients[i]) {
      slot = i;
      break;
    }
  }
  if (slot == kMaxSseClients) {
    httpd_resp_set_status(req, "503 Service Unavailable");
    httpd_resp_set_type(req, "text/plain");
    return httpd_resp_sendstr(req, "Too many concurrent dashboard clients");
  }

  httpd_req_t* async_req = nullptr;
  if (httpd_req_async_handler_begin(req, &async_req) != ESP_OK) {
    return ESP_FAIL;
  }

  httpd_resp_set_type(async_req, "text/event-stream");
  httpd_resp_set_hdr(async_req, "Cache-Control", "no-cache");
  httpd_resp_set_hdr(async_req, "X-Accel-Buffering", "no");

  constexpr char kConnectedFrame[] = ": connected\n\n";
  if (httpd_resp_send_chunk(async_req, kConnectedFrame, sizeof(kConnectedFrame) - 1) != ESP_OK) {
    httpd_req_async_handler_complete(async_req);
    return ESP_OK;
  }

  st->sse_clients[slot] = async_req;
  if (st->client_count.fetch_add(1, std::memory_order_acq_rel) == 0 && st->keepalive_timer) {
    esp_timer_start_periodic(st->keepalive_timer, kSseKeepaliveIntervalUs);
  }
  return ESP_OK;
}

esp_err_t command_handler(httpd_req_t* req) {
  auto* st = static_cast<HttpDashboard::SharedState*>(req->user_ctx);
  if (!st || !st->active.load(std::memory_order_acquire) || !st->device) {
    return httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "Dashboard stopped");
  }

  if (req->content_len == 0) {
    return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "Empty command body");
  }
  if (req->content_len > kMaxCommandBodyBytes) {
    return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "Command body too large");
  }

  std::string body(req->content_len, '\0');
  size_t received = 0;
  while (received < body.size()) {
    int n = httpd_req_recv(req, body.data() + received, body.size() - received);
    if (n <= 0) {
      if (n == HTTPD_SOCK_ERR_TIMEOUT) {
        continue;
      }
      return ESP_FAIL;
    }
    received += static_cast<size_t>(n);
  }

  std::string topic;
  auto payload_node = sjson::bind("payload");
  auto parser = sjson::json_parser(sjson::bind("topic", topic), payload_node);
  parser.parse(body);

  if (topic.empty() || !payload_node.is_set() || payload_node.is_null()) {
    return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "Missing topic or payload");
  }

  std::string payload;
  if (payload_node.is_string()) {
    payload = payload_node.as<std::string>();
  } else {
    payload.assign(payload_node.raw());
  }

  if (!st->device->dispatch_command(topic, payload)) {
    return httpd_resp_send_err(req, HTTPD_404_NOT_FOUND, "Unknown command topic");
  }

  httpd_resp_set_type(req, "application/json");
  return httpd_resp_sendstr(req, "{\"ok\":true}");
}

std::string join_path(const char* prefix, const char* suffix) {
  std::string out(prefix ? prefix : "");
  while (!out.empty() && out.back() == '/') {
    out.pop_back();
  }
  out.append(suffix);
  return out;
}

}  // namespace

HttpDashboard::~HttpDashboard() {
  stop();
}

EspResult<void> HttpDashboard::start(httpd_handle_t server, const Config& config, Device& device) {
  if (!server) {
    return ESP_ERR_INVALID_ARG;
  }
  if (server_) {
    stop();
  }

  auto state = std::make_shared<SharedState>();
  state->server = server;
  state->device = &device;
  state->html_gz = config.html_gz_override.empty() ? default_embedded_html_gz()
                                                   : config.html_gz_override;
  if (config.logs_url && config.logs_url[0] != '\0') {
    state->logs_url = config.logs_url;
  }
  state->base_uri = (config.base_path && config.base_path[0] != '\0') ? config.base_path : "/";
  state->snapshot_uri = join_path(config.api_prefix, "/snapshot");
  state->events_uri = join_path(config.api_prefix, "/events");
  state->command_uri = join_path(config.api_prefix, "/command");
  state->self_weak = state;

  esp_timer_create_args_t timer_args{};
  timer_args.callback = &keepalive_timer_cb;
  timer_args.arg = state.get();
  timer_args.name = "happy_sse_ka";
  if (esp_timer_create(&timer_args, &state->keepalive_timer) != ESP_OK) {
    state->keepalive_timer = nullptr;
  }

  auto register_uri = [&](const std::string& uri, httpd_method_t method,
                          esp_err_t (*handler)(httpd_req_t*)) -> EspResult<void> {
    httpd_uri_t desc{};
    desc.uri = uri.c_str();
    desc.method = method;
    desc.handler = handler;
    desc.user_ctx = state.get();
    if (EspError err = httpd_register_uri_handler(server, &desc)) {
      return err.log(TAG, "Failed to register URI handler");
    }
    return ESP_OK;
  };

  auto cleanup_partial = [&]() {
    httpd_unregister_uri_handler(server, state->base_uri.c_str(), HTTP_GET);
    httpd_unregister_uri_handler(server, state->snapshot_uri.c_str(), HTTP_GET);
    httpd_unregister_uri_handler(server, state->events_uri.c_str(), HTTP_GET);
    httpd_unregister_uri_handler(server, state->command_uri.c_str(), HTTP_POST);
    if (state->keepalive_timer) {
      esp_timer_delete(state->keepalive_timer);
      state->keepalive_timer = nullptr;
    }
  };

  if (auto res = register_uri(state->base_uri, HTTP_GET, &index_handler); !res) {
    cleanup_partial();
    return res;
  }
  if (auto res = register_uri(state->snapshot_uri, HTTP_GET, &snapshot_handler); !res) {
    cleanup_partial();
    return res;
  }
  if (auto res = register_uri(state->events_uri, HTTP_GET, &events_handler); !res) {
    cleanup_partial();
    return res;
  }
  if (auto res = register_uri(state->command_uri, HTTP_POST, &command_handler); !res) {
    cleanup_partial();
    return res;
  }

  server_ = server;
  device_ = &device;
  state_ = std::move(state);
  device_->add_observer(this);

  ESP_LOGI(TAG, "Dashboard mounted at %s (API: %s/*)", state_->base_uri.c_str(),
           config.api_prefix ? config.api_prefix : "");
  return ESP_OK;
}

void HttpDashboard::stop() {
  if (!state_) return;

  if (device_) {
    device_->remove_observer(this);
    device_ = nullptr;
  }

  state_->active.store(false, std::memory_order_release);

  if (state_->keepalive_timer) {
    esp_timer_stop(state_->keepalive_timer);
    esp_timer_delete(state_->keepalive_timer);
    state_->keepalive_timer = nullptr;
  }

  if (server_) {
    httpd_unregister_uri_handler(server_, state_->base_uri.c_str(), HTTP_GET);
    httpd_unregister_uri_handler(server_, state_->snapshot_uri.c_str(), HTTP_GET);
    httpd_unregister_uri_handler(server_, state_->events_uri.c_str(), HTTP_GET);
    httpd_unregister_uri_handler(server_, state_->command_uri.c_str(), HTTP_POST);

    auto item = std::make_unique<SseWorkItem>();
    item->state = state_;
    item->close_all = true;
    if (httpd_queue_work(server_, &sse_work_handler, item.get()) == ESP_OK) {
      item.release();
    }
    server_ = nullptr;
  }

  state_.reset();
}

void HttpDashboard::on_state_published(const Entity& /*entity*/, std::string_view state_topic,
                                       std::string_view payload) {
  auto st = state_;
  if (!st || !st->active.load(std::memory_order_acquire)) return;
  if (st->client_count.load(std::memory_order_acquire) == 0) return;

  // Format SSE frame directly into a PSRAM-backed DynamicBuffer (zero copy):
  //   event: state\ndata: {"topic":"...","payload":"..."}\n\n
  auto item = std::make_unique<SseWorkItem>();
  item->state = st;
  item->frame_buf.write("event: state\ndata: ");
  auto doc = sjson::stack_json(sjson::node("topic", state_topic), sjson::node("payload", payload));
  doc.emit(item->frame_buf);
  item->frame_buf.write("\n\n");

  if (item->frame_buf.bad()) {
    ESP_LOGW(TAG, "SSE state frame failed for topic: %.*s", static_cast<int>(state_topic.size()),
             state_topic.data());
    return;
  }

  if (httpd_queue_work(st->server, &sse_work_handler, item.get()) == ESP_OK) {
    item.release();
  }
}

void HttpDashboard::on_entities_changed() {
  auto st = state_;
  if (!st || !st->active.load(std::memory_order_acquire)) return;
  if (st->client_count.load(std::memory_order_acquire) == 0) return;

  if (st->registry_event_queued.exchange(true, std::memory_order_acq_rel)) {
    return;
  }

  auto item = std::make_unique<SseWorkItem>();
  item->state = st;
  item->frame_buf.write("event: registry\ndata: {}\n\n");
  item->is_registry_event = true;

  if (httpd_queue_work(st->server, &sse_work_handler, item.get()) == ESP_OK) {
    item.release();
  } else {
    st->registry_event_queued.store(false, std::memory_order_release);
  }
}

}  // namespace HAPPY::Transports
