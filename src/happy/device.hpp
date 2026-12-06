#pragma once

#include <cstdint>
#include <string_view>
#include <type_traits>

#include "happy/core/intrusive_list.hpp"

namespace sjson {
class Builder;
class Buffer;
class Printer;
}  // namespace sjson

namespace HAPPY {

class Entity;  // Forward declaration
class Device;

namespace detail {
// Embedders must define their single global constinit Device using HAPPY_DEFINE_DEVICE(...).
// Omitting it produces a linker error naming this symbol; defining more than one produces a
// duplicate symbol error.
Device& happy_device_not_defined_use_HAPPY_DEFINE_DEVICE();
}  // namespace detail

// Returns the binary's single global Device instance.
inline Device& device() {
  return detail::happy_device_not_defined_use_HAPPY_DEFINE_DEVICE();
}

// A Device represents the single physical or virtual Home Assistant device in this binary.
// Sample usage (at namespace scope in one .cpp file):
// ```cpp
// HAPPY_DEFINE_DEVICE(dongley_device, HAPPY::Transports::MqttDevice,
//                     {
//                         .identifiers = "dongley_v1_001",
//                         .name = "Dongley",
//                         .manufacturer = "Custom",
//                         .model = "ESP32-S3 WROOM-1 DevKit",
//                         .sw_version = "0.1",
//                     });
// ```
class Device {
 public:
  static const char* const kStatusIdentifier;

  struct Config {
    const char* identifiers;
    const char* name;
    const char* manufacturer = "Custom";
    const char* model = "ESP32 Device";
    const char* sw_version = nullptr;

    // Append the last N characters of the MAC address to the identifier and name when publishing.
    uint8_t append_mac_chars = 0;
  };

  explicit constexpr Device(const Config& config) : config_(config) {}
  virtual ~Device() = default;

  void print_mac_chars(sjson::Printer& print) const;
  void print_unique_id(sjson::Printer& print, const char* object_id, char object_sep = '_') const;
  void print_topic_prefix(sjson::Printer& print, const char* object_id) const {
    print_unique_id(print, object_id, '/');
  }

  const char* get_identifier_prefix() const { return config_.identifiers; }
  const char* get_name_suffix() const { return config_.name; }

  // Injects the HA "device" grouping block into an existing json.h builder
  bool emit_with(sjson::Buffer& buffer, sjson::Builder& builder) const;

  // --- Registry Implementation ---
  void register_entity(Entity* entity);
  void unregister_entity(Entity* entity);
  void republish_all();
  int publish(Entity& entity);

  virtual void poke() = 0;

  // Loads all entities from NVS. This is called automatically by begin() but can be called
  // manually if you want to load the state before initializing topics.
  void load();

  // Initializes all entities and their topics. This should be called after the transport is ready.
  void begin();

  // Parses JSON and routes it to the matching entity
  void dispatch_command(std::string_view topic, std::string_view payload) const;

  size_t entity_count() const;

  // Updates config (primarily for unit tests reusing the single global device).
  void set_config(const Config& config) { config_ = config; }

 protected:
  void reset_loaded() { loaded_ = false; }

  Config config_;
  Core::IntrusiveList<Entity> entities_;
  bool loaded_ = false;
};

}  // namespace HAPPY

// Defines the binary's single global Device instance and enforces constant initialization
// (preventing static initialization order issues when static Entities register themselves).
#define HAPPY_DEFINE_DEVICE(VarName, DeviceType, ...)                         \
  constinit DeviceType VarName{__VA_ARGS__};                                  \
  namespace HAPPY::detail {                                                   \
  static_assert(std::is_base_of_v<::HAPPY::Device, DeviceType>,               \
                "DeviceType must derive from HAPPY::Device");                 \
  ::HAPPY::Device& happy_device_not_defined_use_HAPPY_DEFINE_DEVICE() {       \
    return VarName;                                                           \
  }                                                                           \
  }                                                                           \
  static_assert(true)
