#pragma once

#include <cstddef>
#include <cstdint>

#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef void* httpd_handle_t;

typedef enum {
  HTTP_GET = 1,
  HTTP_POST = 3,
} httpd_method_t;

typedef enum {
  HTTPD_400_BAD_REQUEST = 400,
  HTTPD_404_NOT_FOUND = 404,
  HTTPD_500_INTERNAL_SERVER_ERROR = 500,
} httpd_err_code_t;

#define HTTPD_SOCK_ERR_TIMEOUT (-2)

typedef struct httpd_req {
  httpd_handle_t handle;
  int method;
  const char* uri;
  size_t content_len;
  void* user_ctx;
  void* aux;
} httpd_req_t;

typedef esp_err_t (*httpd_uri_handler_t)(httpd_req_t* r);
typedef void (*httpd_work_fn_t)(void* arg);

typedef struct httpd_uri {
  const char* uri;
  httpd_method_t method;
  httpd_uri_handler_t handler;
  void* user_ctx;
} httpd_uri_t;

esp_err_t httpd_register_uri_handler(httpd_handle_t handle, const httpd_uri_t* uri_handler);
esp_err_t httpd_unregister_uri_handler(httpd_handle_t handle, const char* uri,
                                       httpd_method_t method);

esp_err_t httpd_resp_set_status(httpd_req_t* r, const char* status);
esp_err_t httpd_resp_set_type(httpd_req_t* r, const char* type);
esp_err_t httpd_resp_set_hdr(httpd_req_t* r, const char* field, const char* value);
esp_err_t httpd_resp_send(httpd_req_t* r, const char* buf, ssize_t buf_len);
esp_err_t httpd_resp_sendstr(httpd_req_t* r, const char* str);
esp_err_t httpd_resp_send_chunk(httpd_req_t* r, const char* buf, ssize_t buf_len);
esp_err_t httpd_resp_send_err(httpd_req_t* req, httpd_err_code_t error, const char* msg);
int httpd_req_recv(httpd_req_t* r, char* buf, size_t buf_len);

esp_err_t httpd_req_async_handler_begin(httpd_req_t* r, httpd_req_t** out);
esp_err_t httpd_req_async_handler_complete(httpd_req_t* r);
esp_err_t httpd_queue_work(httpd_handle_t handle, httpd_work_fn_t work, void* arg);

#ifdef __cplusplus
}
#endif
