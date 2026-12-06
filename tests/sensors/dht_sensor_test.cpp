#include "happy/sensors/dht_sensor.hpp"

#include <gtest/gtest.h>

#include "espbase/main_loop.hpp"
#include "happy/entities/lazy_sensor.hpp"
#include "happy_test_harness.hpp"

namespace HAPPY::Test {

using HAPPY::Entities::format_tenths;
using HAPPY::Entities::Sensor;
using HAPPY::Entities::StatefulSensor;
using HAPPY::Sensors::DHTReading;
using HAPPY::Sensors::DhtSensorReader;
using HAPPY::Sensors::DHTType;

namespace {

class TestableDhtReader : public DhtSensorReader {
 public:
  using DhtSensorReader::DhtSensorReader;

  int64_t mock_now_ms = 0;
  int64_t read_duration_ms = 22;
  int read_calls = 0;
  EspResult<DHTReading> next_result = DHTReading{225, 480};

 protected:
  EspResult<DHTReading> read() override {
    ++read_calls;
    mock_now_ms += read_duration_ms;
    return next_result;
  }

  int64_t now_ms() const override { return mock_now_ms; }
};

}  // namespace

TEST(DhtSensorReaderTest, RespectsBootSettlingAndCachesSuccess) {
  TestableDhtReader reader(GPIO_NUM_4, DHTType::AM2301);
  reader.mock_now_ms = 1000;  // Inside 2s boot settling window
  EXPECT_FALSE(reader.refresh());
  EXPECT_EQ(reader.read_calls, 0);

  reader.mock_now_ms = 2000;
  reader.next_result = DHTReading{234, 512};
  EXPECT_TRUE(reader.refresh());
  EXPECT_EQ(reader.read_calls, 1);
  EXPECT_EQ(reader.get_temp(), 234);
  EXPECT_EQ(reader.get_humidity(), 512);
  EXPECT_EQ(reader.last_error, ESP_OK);
  EXPECT_EQ(reader.consecutive_failures(), 0);

  // Sibling entity polling 1ms later reuses cached value without touching hardware.
  reader.mock_now_ms += 1;
  EXPECT_TRUE(reader.refresh());
  EXPECT_EQ(reader.read_calls, 1);
}

TEST(DhtSensorReaderTest, FailureEnforcesCooldownAndRecovers) {
  TestableDhtReader reader(GPIO_NUM_4, DHTType::AM2301);

  // Initial good read
  reader.mock_now_ms = 5000;
  reader.next_result = DHTReading{210, 450};
  ASSERT_TRUE(reader.refresh());
  EXPECT_EQ(reader.read_calls, 1);

  // Transient error on next poll (60s later)
  reader.mock_now_ms += 60'000;
  reader.next_result = ESP_ERR_TIMEOUT;
  EXPECT_FALSE(reader.refresh());
  EXPECT_EQ(reader.read_calls, 2);
  EXPECT_EQ(reader.last_error, ESP_ERR_TIMEOUT);
  EXPECT_EQ(reader.consecutive_failures(), 1);
  // Previous cached reading stays intact
  EXPECT_EQ(reader.get_temp(), 210);
  EXPECT_EQ(reader.get_humidity(), 450);

  // Sibling entity polling 1ms later must NOT slam the sensor again!
  reader.mock_now_ms += 1;
  EXPECT_FALSE(reader.refresh());
  EXPECT_EQ(reader.read_calls, 2);
  EXPECT_EQ(reader.consecutive_failures(), 1);

  // Next poll 60s later succeeds and clears error state.
  reader.mock_now_ms += 60'000;
  reader.next_result = DHTReading{215, 460};
  EXPECT_TRUE(reader.refresh());
  EXPECT_EQ(reader.read_calls, 3);
  EXPECT_EQ(reader.last_error, ESP_OK);
  EXPECT_EQ(reader.consecutive_failures(), 0);
  EXPECT_EQ(reader.get_temp(), 215);
  EXPECT_EQ(reader.get_humidity(), 460);
}

TEST(DhtSensorReaderTest, ExponentialBackoffAndRecovery) {
  TestableDhtReader reader(GPIO_NUM_16, DHTType::DHT11);
  reader.read_duration_ms = 0;
  reader.next_result = ESP_ERR_TIMEOUT;

  // Failures 1, 2, 3 happen at normal 60s polls (below backoff threshold of 3 before attempt 3).
  reader.mock_now_ms = 60'000;
  EXPECT_FALSE(reader.refresh());
  EXPECT_EQ(reader.consecutive_failures(), 1);

  reader.mock_now_ms += 60'000;
  EXPECT_FALSE(reader.refresh());
  EXPECT_EQ(reader.consecutive_failures(), 2);

  reader.mock_now_ms += 60'000;
  EXPECT_FALSE(reader.refresh());
  EXPECT_EQ(reader.consecutive_failures(), 3);
  EXPECT_EQ(reader.read_calls, 3);

  // At 3 failures, backoff is 120s: a poll at +60s is skipped.
  reader.mock_now_ms += 60'000;
  EXPECT_FALSE(reader.refresh());
  EXPECT_EQ(reader.read_calls, 3);

  // At +120s total, retry fires -> failure 4 -> backoff becomes 240s.
  reader.mock_now_ms += 60'000;
  EXPECT_FALSE(reader.refresh());
  EXPECT_EQ(reader.read_calls, 4);
  EXPECT_EQ(reader.consecutive_failures(), 4);

  reader.mock_now_ms += 180'000;
  EXPECT_FALSE(reader.refresh());
  EXPECT_EQ(reader.read_calls, 4);

  // At +240s total, sensor recovers!
  reader.mock_now_ms += 60'000;
  reader.next_result = DHTReading{240, 550};
  EXPECT_TRUE(reader.refresh());
  EXPECT_EQ(reader.read_calls, 5);
  EXPECT_EQ(reader.consecutive_failures(), 0);
  EXPECT_EQ(reader.last_error, ESP_OK);

  // After recovery, normal 2s interval resumes.
  reader.mock_now_ms += 2000;
  reader.next_result = DHTReading{250, 560};
  EXPECT_TRUE(reader.refresh());
  EXPECT_EQ(reader.read_calls, 6);
}

TEST(DhtSensorReaderTest, RejectsImplausibleAndAllZeroReadings) {
  TestableDhtReader dht11(GPIO_NUM_16, DHTType::DHT11);
  dht11.read_duration_ms = 0;

  dht11.mock_now_ms = 5000;
  dht11.next_result = DHTReading{220, 500};
  ASSERT_TRUE(dht11.refresh());

  // All-zero frame (passes DHT 8-bit sum checksum) must be rejected.
  dht11.mock_now_ms += 60'000;
  dht11.next_result = DHTReading{0, 0};
  EXPECT_FALSE(dht11.refresh());
  EXPECT_EQ(dht11.consecutive_failures(), 1);
  EXPECT_EQ(dht11.get_temp(), 220);
  EXPECT_EQ(dht11.get_humidity(), 500);

  // Out-of-range humidity (> 100.0%)
  dht11.mock_now_ms += 60'000;
  dht11.next_result = DHTReading{220, 1050};
  EXPECT_FALSE(dht11.refresh());
  EXPECT_EQ(dht11.consecutive_failures(), 2);

  // Out-of-range temperature for DHT11 (75.0C)
  dht11.mock_now_ms += 60'000;
  dht11.next_result = DHTReading{750, 500};
  EXPECT_FALSE(dht11.refresh());
  EXPECT_EQ(dht11.consecutive_failures(), 3);
}

class DhtEntityIntegrationTest : public HappyIntegrationTestHarness {};

TEST_F(DhtEntityIntegrationTest, SharedTempAndHumidityEntitiesRecoverAfterTransientError) {
  static TestableDhtReader reader(GPIO_NUM_4, DHTType::AM2301);
  reader = TestableDhtReader(GPIO_NUM_4, DHTType::AM2301);

  static constexpr Sensor::Config kTempCfg = {
      .device_class = "temperature",
      .unit_of_measurement = "°C",
  };
  static constexpr Sensor::Config kHumCfg = {
      .device_class = "humidity",
      .unit_of_measurement = "%",
  };

  StatefulSensor<int16_t> temp("dht_temp", "Temp", kTempCfg, reader,
                               []() { return reader.get_temp(); }, format_tenths);
  StatefulSensor<int16_t> hum("dht_hum", "Hum", kHumCfg, reader,
                              []() { return reader.get_humidity(); }, format_tenths);

  connect_and_pump_until_idle();

  // First good poll publishes both temp and hum with a single hardware read.
  reader.mock_now_ms = 10'000;
  reader.next_result = DHTReading{215, 480};
  temp.publish_if_changed();
  hum.publish_if_changed();
  main_loop.wait_idle();
  pump_until_idle();
  EXPECT_EQ(reader.read_calls, 1);

  const size_t after_first = enqueue_calls().size();

  // Transient error: neither publishes, and hardware is only read once (no 22ms double-hit).
  reader.mock_now_ms += 60'000;
  reader.next_result = ESP_ERR_TIMEOUT;
  temp.publish_if_changed();
  hum.publish_if_changed();
  main_loop.wait_idle();
  pump_until_idle();
  EXPECT_EQ(reader.read_calls, 2);
  EXPECT_EQ(enqueue_calls().size(), after_first);

  // Next poll recovers with new values and publishes both!
  reader.mock_now_ms += 60'000;
  reader.next_result = DHTReading{220, 495};
  temp.publish_if_changed();
  hum.publish_if_changed();
  main_loop.wait_idle();
  pump_until_idle();
  EXPECT_EQ(reader.read_calls, 3);
  ASSERT_EQ(enqueue_calls().size(), after_first + 2);
  EXPECT_EQ(enqueue_calls()[after_first].payload, "22.0");
  EXPECT_EQ(enqueue_calls()[after_first + 1].payload, "49.5");
}

}  // namespace HAPPY::Test
