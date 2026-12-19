#include "happy/entity.hpp"

#include <cstdio>
#include <cstring>

#include "espbase/nvs_store.hpp"
#include "happy/device.hpp"
#include "stack_json/json.hpp"

namespace HAPPY {

Entity::Entity(const EntityConfig& c) : object_id_(c.object_id), name_(c.name) {
  if (c.expects_commands) flags_.fetch_or(EXPECTS_COMMANDS, std::memory_order_relaxed);
  if (c.retain_state) flags_.fetch_or(RETAIN_STATE, std::memory_order_relaxed);

  // Register the entity with the binary's single constinit Device upon construction.
  // No heap allocation occurs, so this is safe for static initialization in any TU.
  device().register_entity(this);
}

Entity::~Entity() {
  device().unregister_entity(this);
}

void Entity::request_publish() {
  flags_.fetch_or(FLAG_STATE, std::memory_order_release);
  device().poke();
}

void Entity::request_discovery() {
  uint8_t flags = FLAG_DISCOVERY;
  if (expects_commands()) {
    flags |= FLAG_SUBSCRIBE;
  }
  flags_.fetch_or(flags, std::memory_order_release);
  device().poke();
}

void Entity::print_discovery_topic(sjson::Printer& print) const {
  print.write("homeassistant/");
  print.write(domain());
  print.write('/');
  device().print_topic_prefix(print, object_id_);
  print.write("/config");
}

size_t Entity::get_state_payload(sjson::Buffer& buffer) {
  return buffer.write("OK");
}

void Entity::print_state_topic(sjson::Printer& print) const {
  device().print_topic_prefix(print, object_id_);
  print.write("/state");
}

void Entity::print_command_topic(sjson::Printer& print) const {
  if (!expects_commands()) return;
  device().print_topic_prefix(print, object_id_);
  print.write("/set");
}

bool Entity::load_nvs_blob(void* dest, size_t size) const {
  NvsStore::KeyBuf ns{};
  NvsStore::KeyBuf key{};

  snprintf(ns, sizeof(ns), "ha_%s", domain());
  snprintf(key, sizeof(key), "%s", object_id_);

  auto store_res = NvsStore::open(ns, NVS_READONLY);
  return store_res && store_res->get_raw_blob(NvsStore::Key(key), dest, size);
}

void Entity::save_nvs_blob(const void* src, size_t size) const {
  NvsStore::KeyBuf ns{};
  NvsStore::KeyBuf key{};

  snprintf(ns, sizeof(ns), "ha_%s", domain());
  snprintf(key, sizeof(key), "%s", object_id_);

  auto store_res = NvsStore::open(ns, NVS_READWRITE);
  if (store_res) {
    store_res->set_raw_blob(NvsStore::Key(key), src, size).log_error("Entity", key);
    store_res->commit().log_error("Entity", key);
    ESP_LOGD("Entity", "Saved state to NVS: %s/%s (%zu bytes)", ns, key, size);
  }
}

bool Entity::emit_with_base_config(sjson::Buffer& buffer, sjson::Builder& builder) const {
  auto base_doc =
      stack_json(node("name", name_),  //
                 node("unique_id", [&](auto& print) { device().print_unique_id(print, object_id_); }),
                 node("state_topic", [&](auto& print) { print_state_topic(print); }));

  builder.add(base_doc);
  return device().emit_with(buffer, builder);
}

void PersistentEntityBase::load_state_blob(void* dest, size_t size) {
  // If it exists, this overwrites the state. If not, it retains its constructor defaults.
  load_nvs_blob(dest, size);
  on_change();  // Unconditionally fire to broadcast initial state
}

void PersistentEntityBase::update_state_blob(void* dest, const void* src, size_t size) {
  if (std::memcmp(dest, src, size) == 0) {
    return;  // No change in state, do nothing
  }
  std::memcpy(dest, src, size);
  save_nvs_blob(dest, size);
  request_publish();
  on_change();
}

}  // namespace HAPPY
