#pragma once

#include <deque>
#include <esp_http_server.h>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <utility>
#include <vector>

namespace HAPPY::Test {

struct MockHttpResponse {
  int status = 200;
  std::string content_type;
  std::map<std::string, std::string> headers;
  std::string body;
  bool async_active = false;
  bool async_completed = false;
  bool fail_next_send = false;
  httpd_req_t* async_req = nullptr;
};

struct MockRoute {
  std::string uri;
  httpd_method_t method;
  httpd_uri_handler_t handler;
  void* user_ctx;
};

class MockHttpd {
 public:
  static MockHttpd& instance();

  void reset();
  httpd_handle_t handle() { return reinterpret_cast<httpd_handle_t>(this); }

  const std::vector<MockRoute>& routes() const { return routes_; }
  bool has_route(const std::string& uri, httpd_method_t method) const;

  std::shared_ptr<MockHttpResponse> perform_get(const std::string& uri);
  std::shared_ptr<MockHttpResponse> perform_post(const std::string& uri, const std::string& body);

  void drain_work();
  size_t pending_work_count() const;

  // C mock hooks
  esp_err_t register_uri(const httpd_uri_t* uri_handler);
  esp_err_t unregister_uri(const char* uri, httpd_method_t method);
  esp_err_t queue_work(httpd_work_fn_t work, void* arg);

 private:
  struct WorkItem {
    httpd_work_fn_t fn;
    void* arg;
  };

  std::vector<MockRoute> routes_;
  mutable std::mutex work_mutex_;
  std::deque<WorkItem> work_queue_;
};

}  // namespace HAPPY::Test
