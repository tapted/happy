#include "happy/device.hpp"

#if __has_include(<esp_app_desc.h>)
#include <esp_app_desc.h>
#else
struct esp_app_desc_t {
  const char* version;
};
esp_app_desc_t* esp_app_get_description() {
  static esp_app_desc_t desc = {
      .version = "unknown",
  };
  return &desc;
}
#endif
#include <esp_log.h>

#include "espbase/mac_address.hpp"
#include "happy/entity.hpp"
#include "stack_json/json.hpp"

namespace HAPPY {

namespace {
std::mutex& observers_mutex() {
  static std::mutex mutex;
  return mutex;
}
}  // namespace

std::recursive_mutex& Device::entities_mutex() {
  static std::recursive_mutex mutex;
  return mutex;
}

void Device::print_mac_chars(sjson::Printer& print) const {
  const MacAddress& m = MacAddress::mine();
  const uint8_t count = config_.append_mac_chars <= 12 ? config_.append_mac_chars : 12;
  if (count == 0) return;

  static constexpr char kHex[] = "0123456789ABCDEF";
  char hex[12];
  for (int i = 0; i < 6; ++i) {
    hex[i * 2] = kHex[m[i] >> 4];
    hex[i * 2 + 1] = kHex[m[i] & 0x0F];
  }
  print.write(std::string_view(hex + (12 - count), count));
}

void Device::print_unique_id(sjson::Printer& print, const char* object_id, char object_sep) const {
  print.write(config_.identifiers);
  if (config_.append_mac_chars > 0) {
    print.write('_');
    print_mac_chars(print);
  }
  print.write(object_sep);
  print.write(object_id);
}

bool Device::emit_with(sjson::Buffer& buffer, sjson::Builder& builder) const {
  const char* sw_ver = config_.sw_version ? config_.sw_version : esp_app_get_description()->version;
  auto device = path("device");
  auto doc = stack_json(node(device("identifiers"), stack_array([&](sjson::Printer& print) {
                               print.write(config_.identifiers);
                               if (config_.append_mac_chars > 0) {
                                 print.write('_');
                                 print_mac_chars(print);
                               }
                             })),
                        node(device("name"),
                             [&](sjson::Printer& print) {
                               if (config_.append_mac_chars > 0) {
                                 print_mac_chars(print);
                                 print.write(' ');
                               }
                               print.write(config_.name);
                             }),
                        node_if(device("manufacturer"), config_.manufacturer),  //
                        node_if(device("model"), config_.model),                //
                        node(device("sw_version"), sw_ver));
  builder.add(doc);
  return builder.emit(buffer);
}

void Device::register_entity(HAPPY::Entity* entity) {
  {
    std::lock_guard<std::recursive_mutex> lock(entities_mutex());
    entities_.push_back(entity);
  }
  // Note: entity might not be fully initialized yet; observers should defer reading state
  // (e.g. notify connected clients to re-fetch snapshot asynchronously).
  notify_entities_changed();
}

void Device::unregister_entity(HAPPY::Entity* entity) {
  {
    std::lock_guard<std::recursive_mutex> lock(entities_mutex());
    entities_.remove(entity);
  }
  notify_entities_changed();
}

void Device::add_observer(Observer* observer) {
  if (!observer) return;
  std::lock_guard<std::mutex> lock(observers_mutex());
  if (!observers_.contains(observer)) {
    observers_.push_back(observer);
    observer_count_.fetch_add(1, std::memory_order_release);
  }
}

void Device::remove_observer(Observer* observer) {
  if (!observer) return;
  std::lock_guard<std::mutex> lock(observers_mutex());
  if (observers_.remove(observer)) {
    observer_count_.fetch_sub(1, std::memory_order_release);
  }
}

void Device::notify_state_published(const Entity& entity, std::string_view state_topic,
                                    std::string_view payload) {
  if (!has_observers()) return;
  std::lock_guard<std::mutex> lock(observers_mutex());
  observers_.for_each([&](Observer& obs) { obs.on_state_published(entity, state_topic, payload); });
}

void Device::notify_entities_changed() {
  if (!has_observers()) return;
  std::lock_guard<std::mutex> lock(observers_mutex());
  observers_.for_each([](Observer& obs) { obs.on_entities_changed(); });
}

size_t Device::entity_count() const {
  std::lock_guard<std::recursive_mutex> lock(entities_mutex());
  return entities_.size();
}

void Device::republish_all() {
  std::lock_guard<std::recursive_mutex> lock(entities_mutex());
  for (Entity& entity : entities_) {
    publish(entity);
  }
}

int Device::publish(Entity& entity) {
  entity.request_publish();
  return 0;
}

void Device::load() {
  if (loaded_) return;
  loaded_ = true;
  std::lock_guard<std::recursive_mutex> lock(entities_mutex());
  for (Entity& entity : entities_) {
    entity.load();
  }
}

void Device::begin() {
  load();
}

bool Device::dispatch_command(std::string_view topic, std::string_view payload) {
  sjson::StackBuffer<128> command_topic;
  sjson::Printer topic_printer(command_topic, /*escaped=*/false);
  std::lock_guard<std::recursive_mutex> lock(entities_mutex());
  for (Entity& entity : entities_) {
    if (!entity.expects_commands()) continue;
    command_topic.reset();
    entity.print_command_topic(topic_printer);
    if (command_topic.view() == topic) {
      entity.handle_command(payload);
      // Assume the command sender expects a state update, even if nothing changes.
      entity.request_publish();
      return true;  // Stop searching once routed
    }
  }
  return false;
}

}  // namespace HAPPY