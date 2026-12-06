#include "happy/entities/text.hpp"

#include <algorithm>
#include <cstring>

#include "stack_json/json.hpp"

namespace HAPPY::Entities {

template class TextT<TextBase::kDefaultBufferSize>;

TextBase::TextBase(const char* object_id, const char* name, const Config& config, void* ctx)
    : Entity({
          .object_id = object_id,
          .name = name,
          .retain_state = true,
          .expects_commands = true,
      }),
      config_(config),
      ctx_(ctx) {
}

bool TextBase::get_discovery_payload(sjson::Buffer& out) {
  sjson::StackBuilder<32> builder;  // Max 32 entries.

  // optimistic:true because HA won't update to show sanitised payloads and will leave the text
  // field in a dirty state when the sanitised payload is unchanged. Optimistic means the text field
  // always gets dirty and will return to the sanitised payload when it changes.
  auto doc =
      stack_json(node("command_topic", [&](auto& print) { print_command_topic(print); }),  //
                 node("optimistic", true),                                                 //
                 node_if("icon", config_.icon),                                            //
                 node_if("entity_category", config_.entity_category));

  builder.add(doc);
  return this->emit_with_base_config(out, builder);
}

size_t TextBase::get_state_payload(sjson::Buffer& out) {
  return out.write(buffer().data());
}

void TextBase::handle_command(std::string_view payload) {
  set_value(payload);
}

void TextBase::set_value(std::string_view new_value) {
  auto buf = buffer();
  // Truncate the payload view to fit the buffer (leaving room for the null terminator)
  size_t copy_len = std::min(new_value.size(), buf.size() - 1);
  std::string_view truncated_new(new_value.data(), copy_len);

  // Prevent unnecessary NVS wear if the value hasn't changed
  if (std::string_view(buf.data()) == truncated_new) {
    return;
  }

  std::ranges::fill(buf, '\0');
  std::ranges::copy(truncated_new, buf.data());

  this->save_nvs_blob(buf.data(), buf.size());
  this->request_publish();
  this->on_change();
}

void TextBase::load() {
  // Mirrors PersistentEntity::load(), but here to avoid template bloat.
  auto buf = buffer();
  this->load_nvs_blob(buf.data(), buf.size());
  this->on_change();
}

void TextBase::on_change() {
  if (config_.on_update) {
    config_.on_update(ctx_, *this);
  }
}

}  // namespace HAPPY::Entities
