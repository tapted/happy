#include "mocks/mock_httpd.hpp"

#include <algorithm>
#include <cstring>

namespace HAPPY::Test {

namespace {

struct ReqAux {
  std::shared_ptr<MockHttpResponse> resp;
  std::string req_body;
  size_t read_offset = 0;
};

}  // namespace

MockHttpd& MockHttpd::instance() {
  static MockHttpd inst;
  return inst;
}

void MockHttpd::reset() {
  routes_.clear();
  std::lock_guard<std::mutex> lock(work_mutex_);
  work_queue_.clear();
}

size_t MockHttpd::pending_work_count() const {
  std::lock_guard<std::mutex> lock(work_mutex_);
  return work_queue_.size();
}

bool MockHttpd::has_route(const std::string& uri, httpd_method_t method) const {
  return std::any_of(routes_.begin(), routes_.end(), [&](const MockRoute& r) {
    return r.uri == uri && r.method == method;
  });
}

esp_err_t MockHttpd::register_uri(const httpd_uri_t* uri_handler) {
  if (!uri_handler || !uri_handler->uri || !uri_handler->handler) return ESP_ERR_INVALID_ARG;
  if (has_route(uri_handler->uri, uri_handler->method)) return ESP_ERR_INVALID_STATE;
  routes_.push_back({uri_handler->uri, uri_handler->method, uri_handler->handler,
                     uri_handler->user_ctx});
  return ESP_OK;
}

esp_err_t MockHttpd::unregister_uri(const char* uri, httpd_method_t method) {
  if (!uri) return ESP_ERR_INVALID_ARG;
  auto it = std::remove_if(routes_.begin(), routes_.end(), [&](const MockRoute& r) {
    return r.uri == uri && r.method == method;
  });
  if (it == routes_.end()) return ESP_ERR_NOT_FOUND;
  routes_.erase(it, routes_.end());
  return ESP_OK;
}

esp_err_t MockHttpd::queue_work(httpd_work_fn_t work, void* arg) {
  if (!work) return ESP_ERR_INVALID_ARG;
  std::lock_guard<std::mutex> lock(work_mutex_);
  work_queue_.push_back({work, arg});
  return ESP_OK;
}

void MockHttpd::drain_work() {
  while (true) {
    WorkItem item{};
    {
      std::lock_guard<std::mutex> lock(work_mutex_);
      if (work_queue_.empty()) break;
      item = work_queue_.front();
      work_queue_.pop_front();
    }
    item.fn(item.arg);
  }
}

std::shared_ptr<MockHttpResponse> MockHttpd::perform_get(const std::string& uri) {
  auto resp = std::make_shared<MockHttpResponse>();
  auto it = std::find_if(routes_.begin(), routes_.end(), [&](const MockRoute& r) {
    return r.uri == uri && r.method == HTTP_GET;
  });
  if (it == routes_.end()) {
    resp->status = 404;
    return resp;
  }

  ReqAux aux{.resp = resp};
  httpd_req_t req{};
  req.handle = handle();
  req.method = HTTP_GET;
  req.uri = it->uri.c_str();
  req.user_ctx = it->user_ctx;
  req.aux = &aux;

  it->handler(&req);
  return resp;
}

std::shared_ptr<MockHttpResponse> MockHttpd::perform_post(const std::string& uri,
                                                          const std::string& body) {
  auto resp = std::make_shared<MockHttpResponse>();
  auto it = std::find_if(routes_.begin(), routes_.end(), [&](const MockRoute& r) {
    return r.uri == uri && r.method == HTTP_POST;
  });
  if (it == routes_.end()) {
    resp->status = 404;
    return resp;
  }

  ReqAux aux{.resp = resp, .req_body = body, .read_offset = 0};
  httpd_req_t req{};
  req.handle = handle();
  req.method = HTTP_POST;
  req.uri = it->uri.c_str();
  req.content_len = body.size();
  req.user_ctx = it->user_ctx;
  req.aux = &aux;

  it->handler(&req);
  return resp;
}

}  // namespace HAPPY::Test

using HAPPY::Test::MockHttpd;

extern "C" {

esp_err_t httpd_register_uri_handler(httpd_handle_t /*handle*/, const httpd_uri_t* uri_handler) {
  return MockHttpd::instance().register_uri(uri_handler);
}

esp_err_t httpd_unregister_uri_handler(httpd_handle_t /*handle*/, const char* uri,
                                       httpd_method_t method) {
  return MockHttpd::instance().unregister_uri(uri, method);
}

esp_err_t httpd_resp_set_status(httpd_req_t* r, const char* status) {
  if (!r || !r->aux || !status) return ESP_ERR_INVALID_ARG;
  auto* aux = static_cast<HAPPY::Test::MockHttpResponse*>(
      static_cast<void*>(static_cast<std::shared_ptr<HAPPY::Test::MockHttpResponse>*>(nullptr)));
  (void)aux;
  // Decode status code prefix (e.g. "503 Service Unavailable")
  int code = std::atoi(status);
  // Access ReqAux
  struct ReqAuxView {
    std::shared_ptr<HAPPY::Test::MockHttpResponse> resp;
  };
  static_cast<ReqAuxView*>(r->aux)->resp->status = code;
  return ESP_OK;
}

esp_err_t httpd_resp_set_type(httpd_req_t* r, const char* type) {
  if (!r || !r->aux || !type) return ESP_ERR_INVALID_ARG;
  struct ReqAuxView {
    std::shared_ptr<HAPPY::Test::MockHttpResponse> resp;
  };
  static_cast<ReqAuxView*>(r->aux)->resp->content_type = type;
  return ESP_OK;
}

esp_err_t httpd_resp_set_hdr(httpd_req_t* r, const char* field, const char* value) {
  if (!r || !r->aux || !field || !value) return ESP_ERR_INVALID_ARG;
  struct ReqAuxView {
    std::shared_ptr<HAPPY::Test::MockHttpResponse> resp;
  };
  static_cast<ReqAuxView*>(r->aux)->resp->headers[field] = value;
  return ESP_OK;
}

esp_err_t httpd_resp_send(httpd_req_t* r, const char* buf, ssize_t buf_len) {
  if (!r || !r->aux) return ESP_ERR_INVALID_ARG;
  struct ReqAuxView {
    std::shared_ptr<HAPPY::Test::MockHttpResponse> resp;
  };
  auto& resp = static_cast<ReqAuxView*>(r->aux)->resp;
  if (resp->fail_next_send) return ESP_FAIL;
  if (buf && buf_len > 0) {
    resp->body.assign(buf, static_cast<size_t>(buf_len));
  }
  return ESP_OK;
}

esp_err_t httpd_resp_sendstr(httpd_req_t* r, const char* str) {
  if (!str) return httpd_resp_send(r, "", 0);
  return httpd_resp_send(r, str, static_cast<ssize_t>(std::strlen(str)));
}

esp_err_t httpd_resp_send_chunk(httpd_req_t* r, const char* buf, ssize_t buf_len) {
  if (!r || !r->aux) return ESP_ERR_INVALID_ARG;
  struct ReqAuxView {
    std::shared_ptr<HAPPY::Test::MockHttpResponse> resp;
  };
  auto& resp = static_cast<ReqAuxView*>(r->aux)->resp;
  if (resp->fail_next_send) return ESP_FAIL;
  if (buf && buf_len > 0) {
    resp->body.append(buf, static_cast<size_t>(buf_len));
  }
  return ESP_OK;
}

esp_err_t httpd_resp_send_err(httpd_req_t* req, httpd_err_code_t error, const char* msg) {
  if (!req || !req->aux) return ESP_ERR_INVALID_ARG;
  struct ReqAuxView {
    std::shared_ptr<HAPPY::Test::MockHttpResponse> resp;
  };
  auto& resp = static_cast<ReqAuxView*>(req->aux)->resp;
  resp->status = static_cast<int>(error);
  if (msg) resp->body = msg;
  return ESP_OK;
}

int httpd_req_recv(httpd_req_t* r, char* buf, size_t buf_len) {
  if (!r || !r->aux || !buf) return -1;
  struct ReqAuxFull {
    std::shared_ptr<HAPPY::Test::MockHttpResponse> resp;
    std::string req_body;
    size_t read_offset;
  };
  auto* aux = static_cast<ReqAuxFull*>(r->aux);
  if (aux->read_offset >= aux->req_body.size()) return 0;
  size_t avail = aux->req_body.size() - aux->read_offset;
  size_t n = std::min(avail, buf_len);
  std::memcpy(buf, aux->req_body.data() + aux->read_offset, n);
  aux->read_offset += n;
  return static_cast<int>(n);
}

esp_err_t httpd_req_async_handler_begin(httpd_req_t* r, httpd_req_t** out) {
  if (!r || !r->aux || !out) return ESP_ERR_INVALID_ARG;
  struct ReqAuxFull {
    std::shared_ptr<HAPPY::Test::MockHttpResponse> resp;
    std::string req_body;
    size_t read_offset;
  };
  auto* src_aux = static_cast<ReqAuxFull*>(r->aux);
  auto* copy = new httpd_req_t(*r);
  auto* copy_aux = new ReqAuxFull{.resp = src_aux->resp};
  copy->aux = copy_aux;
  src_aux->resp->async_active = true;
  src_aux->resp->async_req = copy;
  *out = copy;
  return ESP_OK;
}

esp_err_t httpd_req_async_handler_complete(httpd_req_t* r) {
  if (!r) return ESP_ERR_INVALID_ARG;
  struct ReqAuxFull {
    std::shared_ptr<HAPPY::Test::MockHttpResponse> resp;
    std::string req_body;
    size_t read_offset;
  };
  auto* aux = static_cast<ReqAuxFull*>(r->aux);
  if (aux && aux->resp) {
    aux->resp->async_active = false;
    aux->resp->async_completed = true;
    aux->resp->async_req = nullptr;
  }
  delete aux;
  delete r;
  return ESP_OK;
}

esp_err_t httpd_queue_work(httpd_handle_t /*handle*/, httpd_work_fn_t work, void* arg) {
  return MockHttpd::instance().queue_work(work, arg);
}

}  // extern "C"
