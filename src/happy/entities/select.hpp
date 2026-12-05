#pragma once

#include <span>

#include "happy/entity.hpp"

namespace HAPPY::Entities {

struct SelectState {
  size_t selected_option_index_ = 0;
};

class Select : public PersistentEntity<Select, SelectState> {
 public:
  struct Config {
    const char* icon = "mdi:format-list-bulleted";
    const char* entity_category = "config";
    void (*on_update)(void*, const Select&) = nullptr;
  };

  Select(const char* id, const char* name, std::span<const char* const> options,
         const Config& config, void* ctx = nullptr);
  Select(const char* id, const char* name, std::span<const char* const> options,
         const Config&& config, void* ctx = nullptr) = delete;

  const char* domain() const override { return "select"; }
  bool empty() const { return options_.empty(); }
  std::string_view get_selected() const {
    return empty() ? "" : options_[state().selected_option_index_];
  }

  bool get_discovery_payload(sjson::Buffer& buffer) override;
  size_t get_state_payload(sjson::Buffer& buffer) override;
  void handle_command(std::string_view payload) override;
  void on_change() override;

 private:
  const Config& config_;
  std::span<const char* const> options_;
  void* on_update_ctx_ = nullptr;
};

}  // namespace HAPPY::Entities
