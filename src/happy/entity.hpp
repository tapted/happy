#pragma once

#include <atomic>
#include <string_view>
#include <type_traits>

#include "espbase/intrusive_list.hpp"

namespace sjson {
class Buffer;
class Builder;
class Printer;
}  // namespace sjson

namespace HAPPY {

struct EntityConfig {
  const char* object_id;
  const char* name;

  // Asks the broker to send the last known state to new subscribers. Good for truly stateful things
  // like sensors, but bad for buttons - results in "ghost" messages.
  bool retain_state;

  // Indicates whether the entity expects to receive commands from the broker.
  bool expects_commands = false;
};

class Entity : public IntrusiveNode<Entity> {
 protected:
  const char* const object_id_;
  const char* const name_;

 public:
  static constexpr uint8_t FLAG_DISCOVERY = 1 << 0;
  static constexpr uint8_t FLAG_SUBSCRIBE = 1 << 1;
  static constexpr uint8_t FLAG_STATE = 1 << 2;
  static constexpr uint8_t PENDING_MASK = FLAG_DISCOVERY | FLAG_SUBSCRIBE | FLAG_STATE;
  static constexpr uint8_t EPHEMERAL_STATE_QOS = 1 << 3;
  static constexpr uint8_t RETAIN_STATE = 1 << 4;
  static constexpr uint8_t EXPECTS_COMMANDS = 1 << 5;
  // Spare bits available to subclasses (e.g. LazySensor refresh state) at zero extra RAM cost.
  static constexpr uint8_t FLAG_SUBCLASS_0 = 1 << 6;
  static constexpr uint8_t FLAG_SUBCLASS_1 = 1 << 7;

  explicit Entity(const EntityConfig& config);
  virtual ~Entity();

  Entity(const Entity&) = delete;
  Entity& operator=(const Entity&) = delete;
  Entity(Entity&&) = delete;
  Entity& operator=(Entity&&) = delete;

  // Home Assistant domain (e.g. "sensor", "button", "light"), stored in vtable instead of per-obj.
  virtual const char* domain() const = 0;

  void request_publish();
  void request_discovery();

  uint8_t get_pending_flags() const { return get_flags() & PENDING_MASK; }
  int get_state_qos() const { return (get_flags() & EPHEMERAL_STATE_QOS) ? 0 : 1; }
  int get_state_retain() const { return (get_flags() & RETAIN_STATE) ? 1 : 0; }
  bool expects_commands() const { return (get_flags() & EXPECTS_COMMANDS) != 0; }

  void clear_flag(uint8_t flag) { flags_.fetch_and(~flag, std::memory_order_release); }
  void set_flag(uint8_t flag) { flags_.fetch_or(flag, std::memory_order_release); }

  void print_discovery_topic(sjson::Printer& print) const;
  void print_state_topic(sjson::Printer& print) const;
  void print_command_topic(sjson::Printer& print) const;

  virtual void load() {}
  virtual bool get_discovery_payload(sjson::Buffer& buffer) = 0;
  virtual size_t get_state_payload(sjson::Buffer& buffer);

  // Default empty implementation. Sensors ignore this; Lights override it.
  virtual void handle_command(std::string_view /*payload*/) {}

 protected:
  std::atomic<uint8_t> flags_{0};

  uint8_t get_flags() const { return flags_.load(std::memory_order_acquire); }

  bool load_nvs_blob(void* dest, size_t size) const;
  void save_nvs_blob(const void* src, size_t size) const;

  // Bootstraps the standard JSON fields required by all HA entities
  bool emit_with_base_config(sjson::Buffer& buffer, sjson::Builder& builder) const;
};

// Non-template base for PersistentEntity to keep NVS load/save/diff logic out of template
// instantiations (compiled once in entity.cpp).
class PersistentEntityBase : public Entity {
 protected:
  using Entity::Entity;

  virtual void on_change() = 0;

  void load_state_blob(void* dest, size_t size);
  void update_state_blob(void* dest, const void* src, size_t size);
};

// PersistentEntity is a template class that extends Entity to provide automatic state persistence
// using NVS (Non-Volatile Storage). It requires a trivially copyable state struct as its template
// parameter. The state is automatically loaded from NVS during initialization and can be saved
// back to NVS when needed.
template <typename StateStruct>
class PersistentEntity : public PersistentEntityBase {
  static_assert(std::is_trivially_copyable_v<StateStruct>,
                "PersistentEntity StateStruct must be a trivially copyable POD type.");

 public:
  const StateStruct& state() const { return state_; }

 protected:
  using PersistentEntityBase::PersistentEntityBase;

  void load() override { this->load_state_blob(&state_, sizeof(StateStruct)); }

  void set_state(const StateStruct& new_state) {
    this->update_state_blob(&state_, &new_state, sizeof(StateStruct));
  }

 private:
  StateStruct state_{};
};

}  // namespace HAPPY
