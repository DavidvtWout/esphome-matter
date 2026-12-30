#include "esphome/core/defines.h"
#ifdef USE_MATTER

#include "esphome/core/log.h"
#include "matter_attributes.h"
#include "matter_component.h"

#include <platform/CHIPDeviceLayer.h>

#include <cinttypes>

static const char *const TAG = "matter";

namespace esphome::matter {

void defer_to_main_loop(MatterComponent *component, std::function<void()> &&f) {
  component->defer_to_main_loop(std::move(f));
}

namespace {

struct ActiveAttributeDispatch {
  bool active{false};
  uint16_t endpoint_id{0};
  uint32_t cluster_id{0};
  uint32_t attribute_id{0};
};

ActiveAttributeDispatch active_attribute_dispatch;

bool is_attribute_update_echo(uint16_t endpoint_id, uint32_t cluster_id, uint32_t attribute_id) {
  return active_attribute_dispatch.active && active_attribute_dispatch.endpoint_id == endpoint_id &&
         active_attribute_dispatch.cluster_id == cluster_id && active_attribute_dispatch.attribute_id == attribute_id;
}

std::string format_attribute_value(const esp_matter_attr_val_t &value) {
  if (value.is_null())
    return "null";

  switch (value.get_base_type()) {
    case ESP_MATTER_VAL_TYPE_BOOLEAN:
      return value.val.b ? "true" : "false";
    case ESP_MATTER_VAL_TYPE_FLOAT:
      return std::to_string(value.val.f);
    case ESP_MATTER_VAL_TYPE_INT8:
      return std::to_string(value.val.i8);
    case ESP_MATTER_VAL_TYPE_INT16:
      return std::to_string(value.val.i16);
    case ESP_MATTER_VAL_TYPE_INT32:
      return std::to_string(value.val.i32);
    case ESP_MATTER_VAL_TYPE_INT64:
      return std::to_string(value.val.i64);
    case ESP_MATTER_VAL_TYPE_UINT8:
    case ESP_MATTER_VAL_TYPE_ENUM8:
    case ESP_MATTER_VAL_TYPE_BITMAP8:
      return std::to_string(value.val.u8);
    case ESP_MATTER_VAL_TYPE_UINT16:
    case ESP_MATTER_VAL_TYPE_ENUM16:
    case ESP_MATTER_VAL_TYPE_BITMAP16:
      return std::to_string(value.val.u16);
    case ESP_MATTER_VAL_TYPE_UINT32:
    case ESP_MATTER_VAL_TYPE_BITMAP32:
      return std::to_string(value.val.u32);
    case ESP_MATTER_VAL_TYPE_UINT64:
      return std::to_string(value.val.u64);
    case ESP_MATTER_VAL_TYPE_CHAR_STRING:
    case ESP_MATTER_VAL_TYPE_LONG_CHAR_STRING:
      return '"' + std::string(reinterpret_cast<const char *>(value.val.a.b), value.val.a.s) + '"';
    case ESP_MATTER_VAL_TYPE_ARRAY:
      return "<array, " + std::to_string(value.val.a.s) + " bytes>";
    case ESP_MATTER_VAL_TYPE_OCTET_STRING:
    case ESP_MATTER_VAL_TYPE_LONG_OCTET_STRING:
      return "<octet string, " + std::to_string(value.val.a.s) + " bytes>";
    default:
      return "<unsupported>";
  }
}

struct AttributeActionUpdate {
  uint16_t endpoint_id;
  uint32_t cluster_id;
  uint32_t attribute_id;
  esp_matter_attr_val_t value;
  // Keeps the text of a string alive, because `value` only points to it.
  std::string text;
  MatterAttributeSetter setter;
};

void set_attribute_value_on_matter_thread(uint16_t endpoint_id, uint32_t cluster_id, uint32_t attribute_id,
                                          const esp_matter_attr_val_t &value, MatterAttributeSetter setter) {
  esp_matter_val_type_t type = esp_matter::attribute::get_val_type(endpoint_id, cluster_id, attribute_id);
  if (type == ESP_MATTER_VAL_TYPE_INVALID) {
    ESP_LOGE(TAG, "Cannot set unknown attribute: endpoint=%u cluster=0x%08" PRIx32 " attribute=0x%08" PRIx32,
             endpoint_id, cluster_id, attribute_id);
    return;
  }

  esp_matter_attr_val_t attribute_value;
  if (!conversion::to_matter::attribute_value(value, type, attribute_value)) {
    ESP_LOGE(TAG, "Value doesn't fit attribute type %u: endpoint=%u cluster=0x%08" PRIx32 " attribute=0x%08" PRIx32,
             static_cast<unsigned>(type), endpoint_id, cluster_id, attribute_id);
    return;
  }

  if (setter != nullptr) {
    CHIP_ERROR err = setter(endpoint_id, cluster_id, attribute_value);
    if (err != CHIP_NO_ERROR) {
      ESP_LOGE(TAG, "Failed to set attribute: endpoint=%u cluster=0x%08" PRIx32 " attribute=0x%08" PRIx32 ": %s",
               endpoint_id, cluster_id, attribute_id, err.AsString());
    }
    return;
  }

  esp_err_t err = esp_matter::attribute::update(endpoint_id, cluster_id, attribute_id, &attribute_value);
  if (err != ESP_OK) {
    ESP_LOGE(TAG, "Failed to set attribute: endpoint=%u cluster=0x%08" PRIx32 " attribute=0x%08" PRIx32 ": %s",
             endpoint_id, cluster_id, attribute_id, esp_err_to_name(err));
  }
}

void update_attribute_action_on_matter_thread(intptr_t context) {
  auto *update = reinterpret_cast<AttributeActionUpdate *>(context);
  set_attribute_value_on_matter_thread(update->endpoint_id, update->cluster_id, update->attribute_id, update->value,
                                       update->setter);
  delete update;
}

}  // namespace

MatterAttributeDispatchGuard::MatterAttributeDispatchGuard(uint16_t endpoint_id, uint32_t cluster_id,
                                                           uint32_t attribute_id)
    : previous_active_(active_attribute_dispatch.active),
      previous_endpoint_id_(active_attribute_dispatch.endpoint_id),
      previous_cluster_id_(active_attribute_dispatch.cluster_id),
      previous_attribute_id_(active_attribute_dispatch.attribute_id) {
  active_attribute_dispatch = {true, endpoint_id, cluster_id, attribute_id};
}

MatterAttributeDispatchGuard::~MatterAttributeDispatchGuard() {
  active_attribute_dispatch = {this->previous_active_, this->previous_endpoint_id_, this->previous_cluster_id_,
                               this->previous_attribute_id_};
}

void set_attribute_value(uint16_t endpoint_id, uint32_t cluster_id, uint32_t attribute_id,
                         const esp_matter_attr_val_t &value, MatterAttributeSetter setter) {
  if (is_attribute_update_echo(endpoint_id, cluster_id, attribute_id))
    return;

  auto *update = new AttributeActionUpdate{endpoint_id, cluster_id, attribute_id, value, {}, setter};
  if (conversion::from_matter::attribute_value(value, update->text))
    update->value.val.a.b = reinterpret_cast<uint8_t *>(update->text.data());

  CHIP_ERROR err = chip::DeviceLayer::PlatformMgr().ScheduleWork(update_attribute_action_on_matter_thread,
                                                                 reinterpret_cast<intptr_t>(update));
  if (err != CHIP_NO_ERROR) {
    ESP_LOGE(TAG, "Failed to schedule Matter attribute update: %s", err.AsString());
    delete update;
  }
}

void set_attribute_value(uint16_t endpoint_id, uint32_t cluster_id, uint32_t attribute_id, std::string value,
                         MatterAttributeSetter setter) {
  set_attribute_value(endpoint_id, cluster_id, attribute_id, esp_matter_long_char_str(value.data(), value.size()),
                      setter);
}

void MatterComponent::register_attribute_callback(uint16_t endpoint_id, uint32_t cluster_id, uint32_t attribute_id,
                                                  MatterAttributeCallback callback) {
  this->attribute_callbacks_.push_back({endpoint_id, cluster_id, attribute_id, std::move(callback)});
}

void MatterComponent::dispatch_attribute_update(uint16_t endpoint_id, uint32_t cluster_id, uint32_t attribute_id,
                                                const esp_matter_attr_val_t &value) {
  if (value.is_null())
    return;
  for (const auto &registration : this->attribute_callbacks_) {
    if (!registration.matches(endpoint_id, cluster_id, attribute_id))
      continue;
    registration.callback(value);
  }
}

// Can be used to trigger an attribute callback manually. Particularly useful
// for restoring state of ESPHome entities after a restart.
void MatterComponent::replay_attribute_callback(uint16_t endpoint_id, uint32_t cluster_id, uint32_t attribute_id) {
  esp_matter_attr_val_t value;
  if (esp_matter::attribute::get_val(endpoint_id, cluster_id, attribute_id, &value) == ESP_OK)
    this->dispatch_attribute_update(endpoint_id, cluster_id, attribute_id, value);
}

void replay_attribute_triggers(MatterComponent *component) {
  chip::DeviceLayer::SystemLayer().ScheduleLambda([component]() {
    for (auto *trigger : component->attribute_triggers_) {
      esp_matter_attr_val_t value;
      esp_err_t err = esp_matter::attribute::get_val(trigger->endpoint_id(), trigger->cluster_id(),
                                                     trigger->attribute_id(), &value);
      if (err == ESP_OK)
        trigger->dispatch(value);
    }
  });
}

esp_err_t endpoint_attribute_update_cb(esp_matter::attribute::callback_type_t type, uint16_t endpoint_id,
                                       uint32_t cluster_id, uint32_t attribute_id, esp_matter_attr_val_t *val,
                                       void *priv_data) {
  if (type != esp_matter::attribute::POST_UPDATE || global_matter_component == nullptr || val == nullptr)
    return ESP_OK;

  const std::string value = format_attribute_value(*val);
  ESP_LOGV(TAG, "Attribute update: endpoint=%u, cluster=0x%08" PRIx32 ", attribute=0x%08" PRIx32 ", value=%s",
           endpoint_id, cluster_id, attribute_id, value.c_str());

  global_matter_component->dispatch_attribute_update(endpoint_id, cluster_id, attribute_id, *val);
  return ESP_OK;
}

}  // namespace esphome::matter

#endif  // USE_MATTER
