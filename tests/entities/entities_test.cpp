#include <gtest/gtest.h>
#include <memory>
#include <type_traits>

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
#include "stack_json/buffer.hpp"
#include "happy_test_harness.hpp"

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

  StatefulSensor<int16_t> dht("dht", "DHT", kPollFloatCfg, reader,
                              []() -> int16_t { return reader.reading_tenths; }, format_tenths);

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

}  // namespace HAPPY::Test
