#pragma once

#include <cstdio>
#include <span>
#include <string_view>

#include "happy/entity.hpp"

namespace HAPPY::Entities {

class TextBase : public Entity {
 public:
  static constexpr size_t kDefaultBufferSize = 64;
  struct Config {
    const char* icon = "mdi:form-textbox";
    const char* entity_category = "config";
    void (*on_update)(void* ctx, const TextBase&) = nullptr;
  };

  TextBase(const char* object_id, const char* name, const Config& config, void* ctx = nullptr);
  TextBase(const char* object_id, const char* name, const Config&& config, void* ctx = nullptr) =
      delete;

  const char* domain() const override { return "text"; }
  void set_value(std::string_view new_value);
  std::string_view get_value() const { return std::string_view(buffer().data()); }

  bool get_discovery_payload(sjson::Buffer& buffer) override;
  size_t get_state_payload(sjson::Buffer& buffer) override;
  void handle_command(std::string_view payload) override;
  void load() override;

 protected:
  virtual std::span<char> buffer() = 0;
  virtual std::span<const char> buffer() const = 0;

 private:
  void on_change();

  const Config& config_;
  void* ctx_ = nullptr;
};

template <size_t MaxLen = TextBase::kDefaultBufferSize>
class TextT : public TextBase {
 public:
  TextT(const char* object_id, const char* name, const TextBase::Config& config,
        const char* default_val = "", void* ctx = nullptr)
      : TextBase(object_id, name, config, ctx) {
    snprintf(storage_, MaxLen, "%s", default_val);  // Seed the storage. No NVS writes.
  }
  TextT(const char* object_id, const char* name, const TextBase::Config&& config,
        const char* default_val = "", void* ctx = nullptr) = delete;

 protected:
  std::span<char> buffer() override { return storage_; }
  std::span<const char> buffer() const override { return storage_; }

 private:
  char storage_[MaxLen]{};
};

using Text = TextT<TextBase::kDefaultBufferSize>;
extern template class TextT<TextBase::kDefaultBufferSize>;

}  // namespace HAPPY::Entities
