#include <gtest/gtest.h>
#include <memory>
#include <type_traits>

#include "espbase/mac_address.hpp"
#include "espbase/main_loop.hpp"
#include "happy/entities/alarm.hpp"
#include "happy/entities/button.hpp"
#include "happy/entities/day_mask.hpp"
#include "happy/entities/lazy_sensor.hpp"
#include "happy/entities/light.hpp"
#include "happy/entities/select.hpp"
#include "happy/entities/sensor.hpp"
#include "happy/entities/status.hpp"
#include "happy/entities/switch.hpp"
#include "happy/entities/text.hpp"
#include "happy/entities/time.hpp"
#include "happy_test_harness.hpp"
#include "stack_json/buffer.hpp"
#include "stack_json/printer.hpp"

namespace HAPPY::Test {

using namespace HAPPY::Entities;

// --- Compile-time API & Memory Layout Guarantees ---

// Passing temporary rvalue Configs must be rejected so entities can never hold dangling refs.
static_assert(!std::is_constructible_v<Sensor, const char*, const char*, Sensor::Config&&>);
static_assert(!std::is_constructible_v<PollingSensor<int>, const char*, const char*,
                                       Sensor::Config&&, int (*)()>);
static_assert(!std::is_constructible_v<StatefulSensor<int>, const char*, const char*,
                                       Sensor::Config&&, SensorReader&, int (*)()>);
static_assert(!std::is_constructible_v<Button, const char*, const char*, Button::Config&&>);
static_assert(!std::is_constructible_v<Text, const char*, const char*, TextBase::Config&&>);
static_assert(!std::is_constructible_v<DayMask, const char*, const char*, TextBase::Config&&>);
static_assert(!std::is_constructible_v<Switch, const char*, const char*, Switch::Config&&>);
static_assert(!std::is_constructible_v<Time, const char*, const char*, Time::Config&&>);
static_assert(!std::is_constructible_v<Select, const char*, const char*,
                                       std::span<const char* const>, Select::Config&&>);
static_assert(!std::is_constructible_v<Light, const char*, const char*, Light::Config&&>);
static_assert(!std::is_constructible_v<StaticStatus, const char*, const char*, const char*,
                                       StaticStatus::Config&&>);

// Entity should only store vptr + next_node + object_id_ + name_ + flags_ (5 pointer-sized words).
static_assert(sizeof(Entity) == 5 * sizeof(void*));
// Sensor adds only const Config& + user_ctx_ (2 pointer-sized words).
static_assert(sizeof(Sensor) == sizeof(Entity) + 2 * sizeof(void*));
// LazySensor adds zero bytes over Sensor (flags packed into Entity::flags_ spare bits).
static_assert(sizeof(LazySensor) == sizeof(Sensor));
// TextBase stores only const Config& + ctx_ (buffer() is virtual on TextT<MaxLen>).
static_assert(sizeof(TextBase) == sizeof(Entity) + 2 * sizeof(void*));

class EntitiesTest : public HappyIntegrationTestHarness {};

// --- Entity Registration / Unlink & MqttDevice::end() Lifecycle ---

TEST_F(EntitiesTest, EntityUnlinksCleanlyInAnyOrder) {
  static constexpr Sensor::Config kCfg = {
      .get_value = [](void*, sjson::Buffer& b) { return b.write("1"); },
  };

  auto e1 = std::make_unique<Sensor>("e1", "E1", kCfg);
  auto e2 = std::make_unique<Sensor>("e2", "E2", kCfg);
  auto e3 = std::make_unique<Sensor>("e3", "E3", kCfg);
  EXPECT_EQ(device_.entity_count(), 3u);

  // Remove middle
  e2.reset();
  EXPECT_EQ(device_.entity_count(), 2u);

  // Remove head
  e1.reset();
  EXPECT_EQ(device_.entity_count(), 1u);

  // Add another after tail to verify tail_ pointer stayed valid
  auto e4 = std::make_unique<Sensor>("e4", "E4", kCfg);
  EXPECT_EQ(device_.entity_count(), 2u);

  // Remove tail then remaining head
  e4.reset();
  EXPECT_EQ(device_.entity_count(), 1u);
  e3.reset();
  EXPECT_EQ(device_.entity_count(), 0u);
}

TEST_F(EntitiesTest, MqttDeviceEndAndRestartLifecycle) {
  static constexpr Sensor::Config kCfg = {
      .get_value = [](void*, sjson::Buffer& b) { return b.write("42"); },
  };

  // Cycle 1 (mirrors espuck on-demand connect -> publish -> teardown)
  {
    Sensor s("val", "Value", kCfg);
    connect_and_pump_until_idle();
    EXPECT_TRUE(device_.is_idle());
    ASSERT_NE(find_enqueue_call("test_device/val/state"), nullptr);
    device_.end();
  }
  EXPECT_EQ(device_.entity_count(), 0u);
  EXPECT_EQ(device_.get_client(), nullptr);
  EXPECT_FALSE(device_.is_idle());

  // Cycle 2: clean restart with new entities
  MockMqtt::instance().reset();
  {
    Sensor s2("val2", "Value 2", kCfg);
    connect_and_pump_until_idle();
    EXPECT_TRUE(device_.is_idle());
    ASSERT_NE(find_enqueue_call("test_device/val2/state"), nullptr);
    EXPECT_EQ(find_enqueue_call("test_device/val/state"), nullptr);
    device_.end();
  }
}

// --- PollingSensor & StatefulSensor ---

static int g_poll_int = 10;
static float g_poll_float = 20.0f;
static std::string g_last_published_cb;

static constexpr Sensor::Config kPollIntCfg = {
    .icon = "mdi:counter",
    .on_state_publish = [](Sensor&, std::string_view v) { g_last_published_cb = std::string(v); },
};

static constexpr Sensor::Config kPollFloatCfg = {
    .device_class = "temperature",
    .unit_of_measurement = "°C",
};

TEST_F(EntitiesTest, PollingSensorOnlyPublishesOnChangeAndFloatEpsilon) {
  g_poll_int = 10;
  g_poll_float = 20.0f;
  g_last_published_cb.clear();

  PollingSensor<int> int_sensor("cnt", "Count", kPollIntCfg, []() { return g_poll_int; });
  PollingSensor<float> flt_sensor("temp", "Temp", kPollFloatCfg, []() { return g_poll_float; });

  connect_and_pump_until_idle();
  EXPECT_EQ(g_last_published_cb, "10");
  const size_t after_boot = enqueue_calls().size();

  // Unchanged int + sub-epsilon float jitter should NOT trigger any publish
  g_poll_float = 20.02f;
  int_sensor.publish_if_changed();
  flt_sensor.publish_if_changed();
  main_loop.wait_idle();
  pump_until_idle();
  EXPECT_EQ(enqueue_calls().size(), after_boot);

  // Real change publishes both
  g_poll_int = 11;
  g_poll_float = 20.2f;
  int_sensor.publish_if_changed();
  flt_sensor.publish_if_changed();
  main_loop.wait_idle();
  pump_until_idle();
  EXPECT_EQ(g_last_published_cb, "11");
  EXPECT_EQ(enqueue_calls().size(), after_boot + 2);
}

class FakeReader : public SensorReader {
 public:
  bool should_succeed = false;
  int16_t reading_tenths = -45;  // -4.5
  bool refresh() override { return should_succeed; }
};

TEST_F(EntitiesTest, StatefulSensorWaitsForFirstSuccessfulRefresh) {
  static FakeReader reader;
  reader.should_succeed = false;
  reader.reading_tenths = -45;

  StatefulSensor<int16_t> dht(
      "dht", "DHT", kPollFloatCfg, reader, []() -> int16_t { return reader.reading_tenths; },
      format_tenths);

  // Before refresh succeeds, initial state payload is "unknown"
  connect_and_pump_until_idle();
  const EnqueueCall* initial = find_enqueue_call("test_device/dht/state");
  ASSERT_NE(initial, nullptr);
  EXPECT_EQ(initial->payload, "unknown");

  const size_t before_fail = enqueue_calls().size();
  dht.publish_if_changed();
  main_loop.wait_idle();
  pump_until_idle();
  EXPECT_EQ(enqueue_calls().size(), before_fail);

  // Once refresh succeeds, formatted value is published
  reader.should_succeed = true;
  dht.publish_if_changed();
  main_loop.wait_idle();
  pump_until_idle();
  ASSERT_EQ(enqueue_calls().size(), before_fail + 1);
  EXPECT_EQ(enqueue_calls().back().payload, "-4.5");
}

// --- Button, Text, DayMask, Switch, Time, Select, Light, StaticStatus ---

TEST_F(EntitiesTest, ButtonPressAndCommandDispatch) {
  int press_count = 0;
  static constexpr Button::Config kBtnCfg = {
      .icon = "mdi:restart",
      .on_press = [](void* ctx, const Button&) { ++(*static_cast<int*>(ctx)); },
  };

  Button btn("reboot", "Reboot", kBtnCfg, &press_count);
  EXPECT_STREQ(btn.domain(), "button");

  device_.dispatch_command("test_device/reboot/set", "IGNORED");
  EXPECT_EQ(press_count, 0);

  device_.dispatch_command("test_device/reboot/set", "PRESS");
  EXPECT_EQ(press_count, 1);
}

TEST_F(EntitiesTest, TextAndDayMaskVirtualBufferAndSanitization) {
  static constexpr TextBase::Config kTextCfg = {.icon = "mdi:text"};
  TextT<16> text("host", "Host", kTextCfg, "init");
  EXPECT_STREQ(text.domain(), "text");
  EXPECT_EQ(text.get_value(), "init");

  // Truncates to MaxLen - 1 (15 chars)
  device_.dispatch_command("test_device/host/set", "0123456789abcdefXYZ");
  EXPECT_EQ(text.get_value(), "0123456789abcde");

  DayMask days("days", "Days");
  EXPECT_EQ(days.get_value(), "SMTWTFS");
  EXPECT_EQ(days.get_bitmask(), 0x7F);

  device_.dispatch_command("test_device/days/set", "m w f");
  EXPECT_EQ(days.get_value(), "_M_W_F_");
  EXPECT_EQ(days.get_bitmask(), (1 << 1) | (1 << 3) | (1 << 5));
}

TEST_F(EntitiesTest, SwitchTimeSelectLightAndStatus) {
  static constexpr Switch::Config kSwCfg = {};
  Switch sw("relay", "Relay", kSwCfg);
  EXPECT_STREQ(sw.domain(), "switch");
  device_.dispatch_command("test_device/relay/set", "ON");
  EXPECT_TRUE(sw.is_on());
  device_.dispatch_command("test_device/relay/set", "TOGGLE");
  EXPECT_FALSE(sw.is_on());

  static constexpr Time::Config kTimeCfg = {};
  Time alarm_time("wake", "Wake", kTimeCfg);
  EXPECT_STREQ(alarm_time.domain(), "time");
  device_.dispatch_command("test_device/wake/set", "06:45:30");
  EXPECT_EQ(alarm_time.hour(), 6);
  EXPECT_EQ(alarm_time.minute(), 45);
  EXPECT_EQ(alarm_time.second(), 30);

  static constexpr const char* kOpts[] = {"alpha", "beta", "gamma"};
  static constexpr Select::Config kSelCfg = {};
  Select sel("mode", "Mode", kOpts, kSelCfg);
  EXPECT_STREQ(sel.domain(), "select");
  device_.dispatch_command("test_device/mode/set", "beta");
  EXPECT_EQ(sel.get_selected(), "beta");

  static constexpr Light::Config kLightCfg = {.supports_rgb = true, .supports_brightness = true};
  Light led("led", "LED", kLightCfg);
  EXPECT_STREQ(led.domain(), "light");
  device_.dispatch_command("test_device/led/set",
                           R"({"state":"ON","brightness":255,"color":{"r":10,"g":20,"b":30}})");
  EXPECT_TRUE(led.is_on());
  auto rgb = led.raw_rgb();
  EXPECT_EQ(rgb.r, 10);
  EXPECT_EQ(rgb.g, 20);
  EXPECT_EQ(rgb.b, 30);

  LastWillStatus status;
  EXPECT_STREQ(status.domain(), "sensor");
  EXPECT_STREQ(status.get_state(), "online");
}

TEST_F(EntitiesTest, AppendMacCharsFormatsTopicsAndDiscoveryPayload) {
  auto cfg = device_config_;
  cfg.append_mac_chars = 4;
  device_.set_config(cfg);

  const MacAddress& m = MacAddress::mine();
  char mac_suffix[5];
  std::snprintf(mac_suffix, sizeof(mac_suffix), "%02X%02X", m[4], m[5]);
  const std::string suffix(mac_suffix);

  static constexpr Switch::Config kSwCfg = {};
  Switch sw("relay", "Relay", kSwCfg);

  connect_and_pump_until_idle();

  const std::string expected_prefix = "test_device_" + suffix + "/relay";
  const std::string expected_discovery_topic =
      "homeassistant/switch/" + expected_prefix + "/config";
  const std::string expected_state_topic = expected_prefix + "/state";
  const std::string expected_cmd_topic = expected_prefix + "/set";

  const EnqueueCall* discovery = find_enqueue_call(expected_discovery_topic);
  ASSERT_NE(discovery, nullptr);
  EXPECT_EQ(
      discovery->payload,
      R"({"command_topic":"test_device_)" + suffix +
          R"(/relay/set","name":"Relay","unique_id":"test_device_)" + suffix +
          R"(_relay","state_topic":"test_device_)" + suffix +
          R"(/relay/state","device":{"identifiers":["test_device_)" + suffix + R"("],"name":")" +
          suffix +
          R"( Test Device","manufacturer":"Test Manufacturer","model":"Test Model","sw_version":"1.0.0"}})");

  EXPECT_NE(find_subscribe_call(expected_cmd_topic), nullptr);
  EXPECT_NE(find_enqueue_call(expected_state_topic), nullptr);
}

TEST_F(EntitiesTest, AllCommandEntitiesEmitValidDiscoveryPayloads) {
  static constexpr Button::Config kBtnCfg = {};
  Button btn("btn", "Btn", kBtnCfg);

  static constexpr Light::Config kLightCfg = {.supports_rgb = true, .supports_brightness = true};
  Light light("led", "LED", kLightCfg);

  static constexpr const char* kOpts[] = {"alpha", "beta"};
  static constexpr Select::Config kSelCfg = {};
  Select sel("mode", "Mode", kOpts, kSelCfg);

  static constexpr Switch::Config kSwCfg = {};
  Switch sw("relay", "Relay", kSwCfg);

  static constexpr TextBase::Config kTextCfg = {};
  Text text("host", "Host", kTextCfg, "init");

  static constexpr Time::Config kTimeCfg = {};
  Time alarm_time("wake", "Wake", kTimeCfg);

  connect_and_pump_until_idle();

  constexpr std::string_view kDeviceJson =
      R"("device":{"identifiers":["test_device"],"name":"Test Device","manufacturer":"Test Manufacturer","model":"Test Model","sw_version":"1.0.0"}})";

  struct Case {
    const char* discovery_topic;
    const char* command_topic;
    std::string expected_payload;
  };
  const Case cases[] = {
      {"homeassistant/button/test_device/btn/config", "test_device/btn/set",
       std::string(
           R"({"command_topic":"test_device/btn/set","icon":"mdi:gesture-tap-button","entity_category":"config","name":"Btn","unique_id":"test_device_btn","state_topic":"test_device/btn/state",)") +
           std::string(kDeviceJson)},
      {"homeassistant/light/test_device/led/config", "test_device/led/set",
       std::string(
           R"({"schema":"json","command_topic":"test_device/led/set","optimistic":false,"icon":"mdi:led-strip-variant","brightness":true,"color_mode":true,"supported_color_modes":["rgb"],"name":"LED","unique_id":"test_device_led","state_topic":"test_device/led/state",)") +
           std::string(kDeviceJson)},
      {"homeassistant/select/test_device/mode/config", "test_device/mode/set",
       std::string(
           R"({"command_topic":"test_device/mode/set","icon":"mdi:format-list-bulleted","entity_category":"config","options":["alpha","beta"],"name":"Mode","unique_id":"test_device_mode","state_topic":"test_device/mode/state",)") +
           std::string(kDeviceJson)},
      {"homeassistant/switch/test_device/relay/config", "test_device/relay/set",
       std::string(
           R"({"command_topic":"test_device/relay/set","name":"Relay","unique_id":"test_device_relay","state_topic":"test_device/relay/state",)") +
           std::string(kDeviceJson)},
      {"homeassistant/text/test_device/host/config", "test_device/host/set",
       std::string(
           R"({"command_topic":"test_device/host/set","optimistic":true,"icon":"mdi:form-textbox","entity_category":"config","name":"Host","unique_id":"test_device_host","state_topic":"test_device/host/state",)") +
           std::string(kDeviceJson)},
      {"homeassistant/time/test_device/wake/config", "test_device/wake/set",
       std::string(
           R"({"command_topic":"test_device/wake/set","icon":"mdi:alarm","name":"Wake","unique_id":"test_device_wake","state_topic":"test_device/wake/state",)") +
           std::string(kDeviceJson)},
  };

  for (const auto& c : cases) {
    const EnqueueCall* discovery = find_enqueue_call(c.discovery_topic);
    ASSERT_NE(discovery, nullptr) << "Missing discovery for " << c.discovery_topic;
    EXPECT_EQ(discovery->payload, c.expected_payload);
    EXPECT_NE(find_subscribe_call(c.command_topic), nullptr);
  }
}

TEST_F(EntitiesTest, DefaultLastWillTopic) {
  start_device_and_connect();
  EXPECT_EQ(MockMqtt::instance().last_will_topic(), "test_device/status");

  device_.end();
  MockMqtt::instance().reset();

  auto cfg = device_config_;
  cfg.append_mac_chars = 4;
  device_.set_config(cfg);

  const MacAddress& m = MacAddress::mine();
  char mac_suffix[5];
  std::snprintf(mac_suffix, sizeof(mac_suffix), "%02X%02X", m[4], m[5]);

  start_device_and_connect();
  EXPECT_EQ(MockMqtt::instance().last_will_topic(),
            std::string("test_device_") + mac_suffix + "/status");
}

TEST_F(EntitiesTest, AppendMacCharsEdgeCasesAndEscaping) {
  const MacAddress& m = MacAddress::mine();
  char full_mac[13];
  std::snprintf(full_mac, sizeof(full_mac), "%02X%02X%02X%02X%02X%02X", m[0], m[1], m[2], m[3],
                m[4], m[5]);
  const std::string mac_str(full_mac);

  static constexpr Switch::Config kSwCfg = {};
  Switch sw("relay", "Relay", kSwCfg);

  // Odd length (3), full MAC (12), and clamped (> 12 -> 12)
  for (uint8_t requested : {uint8_t{3}, uint8_t{12}, uint8_t{20}}) {
    auto cfg = device_config_;
    cfg.append_mac_chars = requested;
    cfg.name = "Dev \"Quoted\"";
    device_.set_config(cfg);

    const uint8_t effective = requested <= 12 ? requested : 12;
    const std::string suffix = mac_str.substr(12 - effective);

    sjson::StackBuffer<1024> buf;
    ASSERT_TRUE(sw.get_discovery_payload(buf));

    EXPECT_EQ(
        buf.view(),
        R"({"command_topic":"test_device_)" + suffix +
            R"(/relay/set","name":"Relay","unique_id":"test_device_)" + suffix +
            R"(_relay","state_topic":"test_device_)" + suffix +
            R"(/relay/state","device":{"identifiers":["test_device_)" + suffix + R"("],"name":")" +
            suffix +
            R"( Dev \"Quoted\"","manufacturer":"Test Manufacturer","model":"Test Model","sw_version":"1.0.0"}})");

    // Verify command dispatch works with MAC-suffixed command topic
    device_.dispatch_command("test_device_" + suffix + "/relay/set", "ON");
    EXPECT_TRUE(sw.is_on());
    device_.dispatch_command("test_device_" + suffix + "/relay/set", "OFF");
    EXPECT_FALSE(sw.is_on());
  }
}

TEST(PrinterTest, EscapedAndRawWriteModes) {
  sjson::StackBuffer<128> escaped_buf;
  sjson::Printer escaped(escaped_buf);
  escaped.write("a\"b\\c\n");
  escaped.write('\t');
  escaped.write("plain");
  EXPECT_EQ(escaped_buf.view(), R"(a\"b\\c\n\tplain)");

  sjson::StackBuffer<128> raw_buf;
  sjson::Printer raw(raw_buf, /*escaped=*/false);
  raw.write("a\"b\\");
  raw.write('/');
  raw("%s\n", "end");
  EXPECT_EQ(raw_buf.view(), "a\"b\\/end\n");
}

}  // namespace HAPPY::Test
