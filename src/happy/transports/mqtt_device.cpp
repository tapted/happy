#include "happy/transports/mqtt_device.hpp"

#include <esp_log.h>
#include <mqtt_client.h>
#include <mutex>

#include "espbase/main_loop.hpp"
#include "happy/entity.hpp"
#include "stack_json/buffer.hpp"
#include "stack_json/printer.hpp"

namespace HAPPY::Transports {

static constexpr char TAG[] = "MqttDevice";

MqttDevice::~MqttDevice() {
  end();
}

void MqttDevice::end() {
  if (client_) {
    esp_mqtt_client_stop(client_);
    esp_mqtt_client_destroy(client_);
    client_ = nullptr;
  }
  is_connected_.store(false, std::memory_order_release);
  pump_scheduled_.store(false, std::memory_order_release);
  initial_setup_complete_.store(false, std::memory_order_release);
  pending_acks_.store(0, std::memory_order_release);
  reset_loaded();
}

EspResult<void> MqttDevice::begin(const esp_mqtt_client_config_t& mqtt_cfg) {
  // 1. Run the two-phase initialization to allocate topics safely
  Device::begin();

  esp_mqtt_client_config_t config_with_lwt = mqtt_cfg;
  sjson::StackBuffer<128> lwt_topic_buf;
  // Set a default last will topic if none is provided
  if (config_with_lwt.session.last_will.topic == nullptr) {
    sjson::Printer lwt_printer(lwt_topic_buf, /*escaped=*/false);
    print_topic_prefix(lwt_printer, MqttDevice::kStatusIdentifier);
    config_with_lwt.session.last_will.topic = lwt_topic_buf.c_str();
    config_with_lwt.session.last_will.msg = "offline";
    config_with_lwt.session.last_will.msg_len = 7;
    config_with_lwt.session.last_will.qos = 1;
    config_with_lwt.session.last_will.retain = 1;  // Crucial for HA restarts
  }

  client_ = esp_mqtt_client_init(&config_with_lwt);
  if (!client_) {
    ESP_LOGE(TAG, "Failed to initialize MQTT client");
    return ESP_ERR_NO_MEM;
  }

  if (EspError err = esp_mqtt_client_register_event(client_, MQTT_EVENT_ANY,
                                                    &MqttDevice::static_event_handler, this)) {
    return err.log(TAG, "Failed to register MQTT event handler");
  }

  if (EspError err = esp_mqtt_client_start(client_)) {
    return err.log(TAG, "Failed to start MQTT client");
  }
  return ESP_OK;
}

void MqttDevice::poke() {
  if (pump_scheduled_.exchange(true, std::memory_order_acquire)) {
    return;
  }
  main_loop.push<&MqttDevice::pump_queue>(this);
}

bool MqttDevice::is_idle() const {
  // 0. Not idle if not currently connected to the broker
  if (!is_connected_.load(std::memory_order_acquire)) return false;

  // 1. Not idle if we are still booting and haven't queued our first discovery
  if (!initial_setup_complete_.load(std::memory_order_acquire)) return false;

  // 2. Not idle if packets are currently traveling over the network
  if (pending_acks_.load(std::memory_order_acquire) > 0) return false;

  // 3. Not idle if any entity has data waiting to be pumped
  std::lock_guard<std::recursive_mutex> entities_lock(entities_mutex());
  for (const Entity& entity : entities_) {
    if (entity.get_pending_flags() != 0) return false;
  }

  // Truly idle. Safe to tear down.
  return true;
}

// FreeRTOS requires a static C-style function signature. We use the handler_args
// to cast the pointer back into our specific C++ instance.
void MqttDevice::static_event_handler(void* handler_args, esp_event_base_t /*base*/,
                                      int32_t event_id, void* event_data) {
  MqttDevice* instance = static_cast<MqttDevice*>(handler_args);
  esp_mqtt_event_handle_t event = static_cast<esp_mqtt_event_handle_t>(event_data);

  instance->handle_event(event_id, event);
}

void MqttDevice::pump_queue() {
  // It's a big mutex: the logic and all the statics here will fail hopelessly if there are ever
  // two pumps running at the same time. But it should never happen so long as pumps are only
  // scheduled from the main loop, and the main loop is single-threaded.
  static std::mutex pump_mutex;
  std::lock_guard<std::mutex> lock(pump_mutex);

  static uint16_t pump_count = 0;
  static bool was_disconnected = true;
  static bool have_logged_since_reconnected = false;
  sjson::StackBuffer<1024> buffer;

  // Allow another pump to be scheduled. If a pump _is_ scheduled it might end up doing nothing, but
  // we need to allow the scheduling to happen so that we don't deadlock if the pending acks are
  // full and the pump is waiting for an ACK to come back.
  pump_scheduled_.store(false, std::memory_order_release);

  // If we are offline, keep MQTT discovery/subscribe flags untouched, but drain FLAG_STATE
  // for local observers (e.g. HttpDashboard) if any are attached. Safe because on_connected()
  // unconditionally re-flags FLAG_STATE on every entity when MQTT connects.
  if (!is_connected_.load(std::memory_order_acquire)) {
    was_disconnected = true;
    if (!has_observers()) {
      return;
    }

    sjson::StackBuffer<128> topic;
    sjson::Printer topic_printer(topic, /*escaped=*/false);

    std::lock_guard<std::recursive_mutex> entities_lock(entities_mutex());
    for (Entity& entity : entities_) {
      if ((entity.get_pending_flags() & Entity::FLAG_STATE) == 0) continue;

      entity.clear_flag(Entity::FLAG_STATE);
      topic.reset();
      buffer.reset();
      entity.print_state_topic(topic_printer);

      if (!entity.get_state_payload(buffer)) {
        if (buffer.bad()) {
          ESP_LOGW(TAG, "Failed to get state payload for topic: %s (too big?)", topic.c_str());
          buffer.reset();
        }
      }
      notify_state_published(entity, topic.view(), buffer.view());
    }
    return;
  }

  sjson::StackBuffer<128> topic;
  sjson::Printer topic_printer(topic, /*escaped=*/false);

  if (was_disconnected) {
    print_unique_id(topic_printer, "");
    ESP_LOGI(TAG, "Connected to broker as %s. Pumping %zu entities.", topic.c_str(),
             entity_count());
    topic.reset();
    was_disconnected = false;
    have_logged_since_reconnected = false;
    pump_count = 0;
  }

  ++pump_count;

  constexpr int MAX_IN_FLIGHT = 2;
  int msg_id = 0;

  {
    std::lock_guard<std::recursive_mutex> entities_lock(entities_mutex());
    for (Entity& entity : entities_) {
      const uint8_t pending_flags = entity.get_pending_flags();
      if (pending_flags == 0) continue;

      // Block if the ACK window is full - we'll need to be poked!
      if (pending_acks_.load(std::memory_order_acquire) >= MAX_IN_FLIGHT) break;

      topic.reset();
      buffer.reset();

      if (pending_flags & Entity::FLAG_DISCOVERY) {
        entity.print_discovery_topic(topic_printer);
        if (!entity.get_discovery_payload(buffer)) {
          ESP_LOGW(TAG, "Failed to get discovery payload for topic: %s (too big?)", topic.c_str());
          continue;
        }
        msg_id = mqtt_enqueue(topic.c_str(), buffer.c_str(), 1, 1);
        if (msg_id >= 0) {
          entity.clear_flag(Entity::FLAG_DISCOVERY);
          pending_acks_.fetch_add(1, std::memory_order_relaxed);
        }

      } else if (pending_flags & Entity::FLAG_SUBSCRIBE) {
        entity.print_command_topic(topic_printer);
        msg_id = esp_mqtt_client_subscribe_single(client_, topic.c_str(), 1);
        if (msg_id >= 0) {
          entity.clear_flag(Entity::FLAG_SUBSCRIBE);
          pending_acks_.fetch_add(1, std::memory_order_relaxed);
          ESP_LOGI(TAG, "Subscribed to topic: %s", topic.c_str());
        } else if (msg_id == -2) {
          ESP_LOGW(TAG, "Outbox full. Failed to subscribe to topic: %s", topic.c_str());
        } else if (msg_id == -1) {
          ESP_LOGW(TAG, "Failed to subscribe to topic: %s", topic.c_str());
        }

      } else if (pending_flags & Entity::FLAG_STATE) {
        // Clear First. If state changes after reading here, we'll read it again on the next pump.
        entity.clear_flag(Entity::FLAG_STATE);

        entity.print_state_topic(topic_printer);
        int qos = entity.get_state_qos();
        int retain = entity.get_state_retain();

        if (!entity.get_state_payload(buffer)) {
          if (buffer.bad()) {
            ESP_LOGW(TAG, "Failed to get state payload for topic: %s (too big?)", topic.c_str());
            buffer.reset();  // Clear the buffer so we don't send garbage.
          }
        }

        // Notify local observers with the exact serialized payload (avoids double sensor reads).
        notify_state_published(entity, topic.view(), buffer.view());

        if (qos > 0) {
          // --- CRITICAL STATE (QoS 1) ---
          // Puts it in the sliding window. Must receive an ACK.
          msg_id = mqtt_enqueue(topic.c_str(), buffer.c_str(), qos, retain);
          if (msg_id >= 0) {
            pending_acks_.fetch_add(1, std::memory_order_relaxed);
          } else {
            // Send failed! Put the flag back so we try again next time.
            entity.set_flag(Entity::FLAG_STATE);
          }
        } else {
          // --- EPHEMERAL TELEMETRY (QoS 0) ---
          // Fire and forget (flag remains cleared regardless).
          msg_id = mqtt_enqueue(topic.c_str(), buffer.c_str(), 0, 0);
        }
      }
    }
  }

  if (!have_logged_since_reconnected && is_idle()) {
    ESP_LOGI(TAG, "All entities pumped after %d pumps", int{pump_count});
    have_logged_since_reconnected = true;
  } else if (!is_idle()) {
    ESP_LOGD(TAG, "Pump %d complete. Pending ACKs: %d. Last topic: %s, last msg_id: %d",
             int{pump_count}, int{pending_acks_.load(std::memory_order_acquire)}, topic.c_str(),
             msg_id);
  }

  // TODO: If we fail to enqueue a message, we need to schedule a delayed retry. Otherwise, if the
  // pump is idle, it may never be poked again. In reality, there's usually always some interval
  // timer that will poke the device.
  // if (msg_id < 0 && pending_acks_.load(std::memory_order_acquire) == 0) {
  //   ESP_LOGW(TAG, "Failed to enqueue, and no ACKs pending. Scheduling retry.");
  //   schedule_delayed_poke(1000);  // Wait 1 second and try again
  // }
}

void MqttDevice::handle_event(int32_t event_id, esp_mqtt_event_handle_t event) {
  switch (event_id) {
    case MQTT_EVENT_ERROR:
      // Catch this quietly to stop the "Unhandled Event: 0" log spam.
      // It fires frequently when the underlying TCP socket resets or TLS fails.
      ESP_LOGW(TAG, "MQTT_EVENT_ERROR (Transport/Socket issue)");
      break;

    case MQTT_EVENT_BEFORE_CONNECT:
    case MQTT_EVENT_KEEPALIVE:
      // Safe to ignore, just noise.
      break;

    case MQTT_EVENT_CONNECTED:
      ESP_LOGD(TAG, "Connected to Broker.");
      // 1. Mark online to unpause the pump
      is_connected_.store(true, std::memory_order_release);
      // 2. Erase any stranded ACKs from packets lost during the outage
      pending_acks_.store(0, std::memory_order_release);
      // 3. Flag entities and start pumping
      on_connected();
      break;

    case MQTT_EVENT_DISCONNECTED:
      ESP_LOGW(TAG, "Disconnected from Broker.");
      // Pause the pump. We don't touch pending_acks_ because the CONNECT event will clear it.
      is_connected_.store(false, std::memory_order_release);
      break;

    case MQTT_EVENT_DATA: {
      // Wrap the raw C buffers in zero-allocation C++ views
      std::string_view topic(event->topic, event->topic_len);
      std::string_view payload(event->data, event->data_len);
      ESP_LOGI(TAG, "Received MQTT message on topic: %.*s, payload: %.*s",
               static_cast<int>(topic.size()), topic.data(), static_cast<int>(payload.size()),
               payload.data());

      // Pass directly to the base registry for routing
      this->dispatch_command(topic, payload);
      break;
    }

    case MQTT_EVENT_SUBSCRIBED:
    case MQTT_EVENT_PUBLISHED:
    case MQTT_EVENT_DELETED: {
      // Prevent underflow during internal MQTT cleanup.
      int x = pending_acks_.load(std::memory_order_acquire);
      while (x > 0 && !pending_acks_.compare_exchange_weak(x, x - 1, std::memory_order_release))  //
        ;
      poke();
      break;
    }
    default:
      ESP_LOGW(TAG, "Unhandled MQTT Event ID: %d", event_id);
      break;
  }
}

void MqttDevice::on_connected() {
  // 1. Flag everything for setup
  {
    std::lock_guard<std::recursive_mutex> entities_lock(entities_mutex());
    for (Entity& entity : entities_) {
      entity.request_discovery();
      entity.request_publish();  // Ensure the latest state is sent on boot
    }
  }

  // 2. The entities now hold the lock via their bitfields.
  // We can safely release the global boot guard.
  initial_setup_complete_.store(true, std::memory_order_release);

  // 3. Kick off the first packet
  poke();
}

int MqttDevice::mqtt_publish(const char* topic, const char* payload, int qos, int retain) {
  int msg_id = esp_mqtt_client_publish(client_, topic, payload, 0, qos, retain);
  if (msg_id >= 0) {
    ESP_LOGD(TAG, "Published message to topic: %s, qos: %d, retain: %d msgid: %d", topic, qos,
             retain, msg_id);
  } else if (msg_id == -2) {
    ESP_LOGW(TAG, "Outbox full. Failed to publish message to topic: %s", topic);
  } else if (msg_id == -1) {
    ESP_LOGW(TAG, "Failed to publish message to topic: %s", topic);
  }

  return msg_id;
}

int MqttDevice::mqtt_enqueue(const char* topic, const char* payload, int qos, int retain,
                             bool store) {
  int msg_id = esp_mqtt_client_enqueue(client_, topic, payload, 0, qos, retain, store);
  if (msg_id > 0) {
    ESP_LOGD(TAG, "Enqueued message to topic: %s, qos: %d, retain: %d msgid: %d", topic, qos,
             retain, msg_id);
  } else if (msg_id == -2) {
    ESP_LOGW(TAG, "Outbox full. Failed to enqueue message to topic: %s", topic);
  } else if (msg_id == -1) {
    ESP_LOGW(TAG, "Failed to enqueue message to topic: %s", topic);
  }
  return msg_id;
}

}  // namespace HAPPY::Transports