#include <gtest/gtest.h>

#include "espbase/main_loop.hpp"
#include "happy/entities/button.hpp"
#include "happy/entities/light.hpp"
#include "happy/entities/select.hpp"
#include "happy/entities/sensor.hpp"
#include "happy/entities/switch.hpp"
#include "happy/entities/text.hpp"
#include "happy/entities/time.hpp"
#include "happy/transports/http_dashboard.hpp"
#include "happy_test_harness.hpp"
#include "mocks/mock_httpd.hpp"
#include "stack_json/buffer.hpp"
#include "stack_json/httpd_chunk_buffer.hpp"
#include "stack_json/printer.hpp"

#include <ArduinoJson.h>

namespace HAPPY::Test {

using namespace HAPPY::Entities;
using HAPPY::Transports::HttpDashboard;

class HttpDashboardTest : public HappyIntegrationTestHarness {
 protected:
  void SetUp() override {
    HappyIntegrationTestHarness::SetUp();
    MockHttpd::instance().reset();
  }

  void TearDown() override {
    MockHttpd::instance().drain_work();
    MockHttpd::instance().reset();
    HappyIntegrationTestHarness::TearDown();
  }

  void drain_main_loop() { main_loop.wait_idle(); }
};

TEST_F(HttpDashboardTest, RaiiLifecycleRegistersAndUnregistersRoutesAndClosesSse) {
  static constexpr uint8_t kFakeGz[] = {0x1f, 0x8b, 0x08, 0x00};
  auto& httpd = MockHttpd::instance();

  std::shared_ptr<MockHttpResponse> sse_resp;
  {
    HttpDashboard dash;
    ASSERT_TRUE(dash.start(httpd.handle(),
                           {.logs_url = "/logs/", .html_gz_override = kFakeGz}, device_));
    EXPECT_TRUE(dash.is_started());
    EXPECT_TRUE(device_.has_observers());
    EXPECT_TRUE(httpd.has_route("/", HTTP_GET));
    EXPECT_TRUE(httpd.has_route("/api/happy/snapshot", HTTP_GET));
    EXPECT_TRUE(httpd.has_route("/api/happy/events", HTTP_GET));
    EXPECT_TRUE(httpd.has_route("/api/happy/command", HTTP_POST));

    auto idx = httpd.perform_get("/");
    EXPECT_EQ(idx->status, 200);
    EXPECT_EQ(idx->headers["Content-Encoding"], "gzip");
    EXPECT_EQ(idx->body.size(), sizeof(kFakeGz));

    sse_resp = httpd.perform_get("/api/happy/events");
    EXPECT_EQ(sse_resp->status, 200);
    EXPECT_TRUE(sse_resp->async_active);
    EXPECT_NE(sse_resp->body.find(": connected\n\n"), std::string::npos);
  }

  // Destructor must unregister all routes, detach observer, and schedule SSE close
  EXPECT_FALSE(device_.has_observers());
  EXPECT_FALSE(httpd.has_route("/", HTTP_GET));
  EXPECT_FALSE(httpd.has_route("/api/happy/snapshot", HTTP_GET));
  EXPECT_FALSE(httpd.has_route("/api/happy/events", HTTP_GET));
  EXPECT_FALSE(httpd.has_route("/api/happy/command", HTTP_POST));

  httpd.drain_work();
  EXPECT_TRUE(sse_resp->async_completed);
}

TEST_F(HttpDashboardTest, SnapshotSerializesAllEntityTypesAsValidJson) {
  static constexpr Sensor::Config kTempCfg = {
      .device_class = "temperature",
      .unit_of_measurement = "°C",
      .icon = "mdi:thermometer",
      .get_value = [](void*, sjson::Buffer& b) { return b.write("38.4"); },
  };
  static constexpr Switch::Config kSwCfg = {.icon = "mdi:power"};
  static constexpr Light::Config kLightCfg = {.supports_rgb = true, .supports_brightness = true};
  static constexpr const char* kOpts[] = {"Alpha", "Beta"};
  static constexpr Select::Config kSelCfg = {};
  static constexpr Button::Config kBtnCfg = {};
  static constexpr TextBase::Config kTxtCfg = {};
  static constexpr Time::Config kTimeCfg = {};

  Sensor temp("temp", "Temperature", kTempCfg);
  Switch relay("relay", "Relay", kSwCfg);
  Light led("led", "Status LED", kLightCfg);
  Select mode("mode", "Mode", kOpts, kSelCfg);
  Button btn("reboot", "Reboot", kBtnCfg);
  Text host("host", "Host", kTxtCfg, "10.0.0.1");
  Time wake("wake", "Wake Time", kTimeCfg);

  auto& httpd = MockHttpd::instance();
  HttpDashboard dash;
  ASSERT_TRUE(dash.start(httpd.handle(), {.logs_url = "/logs/"}, device_));

  auto resp = httpd.perform_get("/api/happy/snapshot");
  EXPECT_EQ(resp->status, 200);
  EXPECT_EQ(resp->content_type, "application/json");

  JsonDocument doc;
  DeserializationError err = deserializeJson(doc, resp->body);
  ASSERT_FALSE(err) << "JSON parse error: " << err.c_str() << "\nBody:\n" << resp->body;

  EXPECT_EQ(doc["logs_url"].as<std::string>(), "/logs/");
  JsonArray entities = doc["entities"].as<JsonArray>();
  ASSERT_EQ(entities.size(), 7u);

  EXPECT_EQ(entities[0]["discovery_topic"].as<std::string>(),
            "homeassistant/sensor/test_device/temp/config");
  EXPECT_EQ(entities[0]["discovery"]["name"].as<std::string>(), "Temperature");
  EXPECT_EQ(entities[0]["discovery"]["device_class"].as<std::string>(), "temperature");
  EXPECT_EQ(entities[0]["state_topic"].as<std::string>(), "test_device/temp/state");
  EXPECT_EQ(entities[0]["state"].as<std::string>(), "38.4");

  EXPECT_EQ(entities[2]["discovery_topic"].as<std::string>(),
            "homeassistant/light/test_device/led/config");
  EXPECT_EQ(entities[2]["discovery"]["schema"].as<std::string>(), "json");
  // Light state is a JSON string embedded cleanly inside "state"
  JsonDocument light_state;
  ASSERT_FALSE(deserializeJson(light_state, entities[2]["state"].as<std::string>()));
  EXPECT_EQ(light_state["state"].as<std::string>(), "OFF");
}

TEST_F(HttpDashboardTest, CommandEndpointRoutesCommandsAndStreamsSseOfflineAndOnline) {
  int read_count = 0;
  static constexpr Sensor::Config kCounterCfg = {
      .get_value =
          [](void* ctx, sjson::Buffer& b) {
            int& count = *static_cast<int*>(ctx);
            return sjson::Printer::printt(b, ++count);
          },
  };
  static constexpr Switch::Config kSwCfg = {};
  static constexpr Light::Config kLightCfg = {.supports_rgb = true, .supports_brightness = true};

  Sensor counter("cnt", "Counter", kCounterCfg, &read_count);
  Switch relay("relay", "Relay", kSwCfg);
  Light led("led", "LED", kLightCfg);

  auto& httpd = MockHttpd::instance();
  HttpDashboard dash;
  ASSERT_TRUE(dash.start(httpd.handle(), {}, device_));

  auto sse = httpd.perform_get("/api/happy/events");
  ASSERT_TRUE(sse->async_active);

  // --- 1. OFFLINE (MQTT disconnected): FLAG_STATE drains to SSE, is_idle() stays false ---
  EXPECT_FALSE(device_.is_idle());
  counter.request_publish();
  drain_main_loop();
  httpd.drain_work();

  EXPECT_EQ(read_count, 1);
  EXPECT_EQ(counter.get_pending_flags() & Entity::FLAG_STATE, 0);
  EXPECT_NE(sse->body.find("event: state\ndata: {\"topic\":\"test_device/cnt/state\",\"payload\":\"1\"}\n\n"),
            std::string::npos);

  // Command POST while offline toggles switch and pushes SSE update
  auto sw_resp =
      httpd.perform_post("/api/happy/command", R"({"topic":"test_device/relay/set","payload":"ON"})");
  EXPECT_EQ(sw_resp->status, 200);
  EXPECT_TRUE(relay.is_on());
  drain_main_loop();
  httpd.drain_work();
  EXPECT_NE(sse->body.find("\"topic\":\"test_device/relay/state\",\"payload\":\"ON\""),
            std::string::npos);

  // Command POST with escaped JSON payload (Light)
  auto light_resp = httpd.perform_post(
      "/api/happy/command",
      R"({"topic":"test_device/led/set","payload":"{\"state\":\"ON\",\"brightness\":128,\"color\":{\"r\":10,\"g\":20,\"b\":30}}"})");
  EXPECT_EQ(light_resp->status, 200);
  EXPECT_TRUE(led.state().is_on);
  EXPECT_EQ(led.state().brightness, 128);
  EXPECT_EQ(led.state().r, 10);
  EXPECT_EQ(led.state().g, 20);
  EXPECT_EQ(led.state().b, 30);

  // Bad / unknown commands
  EXPECT_EQ(httpd.perform_post("/api/happy/command", "")->status, 400);
  EXPECT_EQ(httpd.perform_post("/api/happy/command", R"({"topic":"no/match","payload":"ON"})")->status,
            404);

  // --- 2. ONLINE (MQTT connected): single get_state_payload() serves BOTH MQTT and SSE ---
  sse->body.clear();
  connect_and_pump_until_idle();
  httpd.drain_work();
  EXPECT_TRUE(device_.is_idle());
  const int reads_after_connect = read_count;

  sse->body.clear();
  counter.request_publish();
  pump_until_idle();
  httpd.drain_work();

  // Must have evaluated get_state_payload() exactly once (shared by MQTT + SSE)
  EXPECT_EQ(read_count, reads_after_connect + 1);
  EXPECT_NE(sse->body.find("test_device/cnt/state"), std::string::npos);
}

TEST_F(HttpDashboardTest, SseDisconnectCleanupAndRegistryNotification) {
  auto& httpd = MockHttpd::instance();
  HttpDashboard dash;
  ASSERT_TRUE(dash.start(httpd.handle(), {}, device_));

  auto sse1 = httpd.perform_get("/api/happy/events");
  auto sse2 = httpd.perform_get("/api/happy/events");
  ASSERT_TRUE(sse1->async_active);
  ASSERT_TRUE(sse2->async_active);

  // Dynamically registering an entity emits a coalesced registry event
  static constexpr Switch::Config kSwCfg = {};
  {
    Switch temp_sw("dyn", "Dynamic Switch", kSwCfg);
    httpd.drain_work();
    EXPECT_NE(sse1->body.find("event: registry\n"), std::string::npos);
    EXPECT_NE(sse2->body.find("event: registry\n"), std::string::npos);

    // Simulate sse1 socket drop on next write
    sse1->fail_next_send = true;
    temp_sw.turn_on();
    drain_main_loop();
    httpd.drain_work();
    EXPECT_TRUE(sse1->async_completed);
    EXPECT_TRUE(sse2->async_active);
    EXPECT_NE(sse2->body.find("test_device/dyn/state"), std::string::npos);
  }
  httpd.drain_work();
}

TEST_F(HttpDashboardTest, HttpdChunkBufferEnabledAndGuardsNullReq) {
  static_assert(SJSON_HAS_HTTPD_CHUNK_BUFFER == 1);
  sjson::HttpdChunkBuffer null_buf(nullptr);
  EXPECT_TRUE(null_buf.bad());
  EXPECT_EQ(null_buf.finish(), ESP_FAIL);
}

}  // namespace HAPPY::Test
