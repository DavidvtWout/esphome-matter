#pragma once

#include "esphome/core/automation.h"
#include "esphome/core/defines.h"
#include "esphome/core/helpers.h"
#ifdef USE_MATTER

#include "matter_conversions.h"

#include <data_model_provider/esp_matter_data_model_provider.h>
#include <esp_matter.h>

#include <cstdint>
#include <functional>
#include <string>
#include <type_traits>
#include <utility>
#include <variant>

namespace esphome::matter {

class MatterComponent;

void defer_to_main_loop(MatterComponent *component, std::function<void()> &&f);

using MatterAttributeValue =
    std::variant<bool, float, int64_t, uint64_t, std::string>;

using MatterAttributeSetter =
    CHIP_ERROR (*)(uint16_t endpoint_id, uint32_t cluster_id,
                   uint32_t attribute_id, const esp_matter_attr_val_t &value);

CHIP_ERROR set_legacy_attribute(uint16_t endpoint_id, uint32_t cluster_id,
                                uint32_t attribute_id,
                                const esp_matter_attr_val_t &value);

template <typename T> T attribute_value_as(const esp_matter_attr_val_t &value) {
  if constexpr (std::is_same_v<T, bool>)
    return value.val.b;
  else if constexpr (std::is_same_v<T, int16_t>)
    return value.val.i16;
  else if constexpr (std::is_same_v<T, uint16_t>)
    return value.val.u16;
}

template <typename ResultT> CHIP_ERROR normalize_setter_result(ResultT &&) {
  return CHIP_NO_ERROR;
}

inline CHIP_ERROR normalize_setter_result(CHIP_ERROR result) { return result; }

template <typename ClusterT, typename ValueT, auto Setter>
CHIP_ERROR set_code_driven_attribute(uint16_t endpoint_id, uint32_t cluster_id,
                                     uint32_t attribute_id,
                                     const esp_matter_attr_val_t &value) {
  (void)attribute_id;
  auto *server =
      esp_matter::data_model::provider::get_instance().registry().Get(
          {endpoint_id, cluster_id});
  if (server == nullptr)
    return CHIP_ERROR_NOT_FOUND;

  auto *cluster = static_cast<ClusterT *>(server);
  if constexpr (std::is_void_v<decltype((cluster->*Setter)(
                    attribute_value_as<ValueT>(value)))>) {
    (cluster->*Setter)(attribute_value_as<ValueT>(value));
    return CHIP_NO_ERROR;
  } else {
    return normalize_setter_result(
        (cluster->*Setter)(attribute_value_as<ValueT>(value)));
  }
}

template <typename ClusterT, typename ValueT, auto Setter>
CHIP_ERROR
set_code_driven_nullable_attribute(uint16_t endpoint_id, uint32_t cluster_id,
                                   uint32_t attribute_id,
                                   const esp_matter_attr_val_t &value) {
  (void)attribute_id;
  auto *server =
      esp_matter::data_model::provider::get_instance().registry().Get(
          {endpoint_id, cluster_id});
  if (server == nullptr)
    return CHIP_ERROR_NOT_FOUND;

  chip::app::DataModel::Nullable<ValueT> converted;
  if (!value.is_null())
    converted.SetNonNull(attribute_value_as<ValueT>(value));
  return (static_cast<ClusterT *>(server)->*Setter)(converted);
}

void set_attribute_value(uint16_t endpoint_id, uint32_t cluster_id,
                         uint32_t attribute_id, MatterAttributeValue value,
                         MatterAttributeSetter setter);
void replay_attribute_triggers(MatterComponent *component);

using MatterAttributeCallback =
    std::function<void(const esp_matter_attr_val_t &)>;

struct MatterAttributeCallbackRegistration {
  uint16_t endpoint_id;
  uint32_t cluster_id;
  uint32_t attribute_id;
  MatterAttributeCallback callback;

  bool matches(uint16_t endpoint, uint32_t cluster, uint32_t attribute) const {
    return this->endpoint_id == endpoint && this->cluster_id == cluster &&
           this->attribute_id == attribute;
  }
};

class MatterAttributeTriggerBase {
public:
  MatterAttributeTriggerBase(uint16_t endpoint_id, uint32_t cluster_id,
                             uint32_t attribute_id)
      : endpoint_id_(endpoint_id), cluster_id_(cluster_id),
        attribute_id_(attribute_id) {}
  virtual ~MatterAttributeTriggerBase() = default;

  bool matches(uint16_t endpoint_id, uint32_t cluster_id,
               uint32_t attribute_id) const {
    return this->endpoint_id_ == endpoint_id &&
           this->cluster_id_ == cluster_id &&
           this->attribute_id_ == attribute_id;
  }
  uint16_t endpoint_id() const { return this->endpoint_id_; }
  uint32_t cluster_id() const { return this->cluster_id_; }
  uint32_t attribute_id() const { return this->attribute_id_; }
  virtual void dispatch(const esp_matter_attr_val_t &value) = 0;

protected:
  uint16_t endpoint_id_;
  uint32_t cluster_id_;
  uint32_t attribute_id_;
};

template <typename T>
class MatterAttributeTrigger : public Trigger<T>,
                               public MatterAttributeTriggerBase {
public:
  MatterAttributeTrigger(MatterComponent *parent, uint16_t endpoint_id,
                         uint32_t cluster_id, uint32_t attribute_id)
      : MatterAttributeTriggerBase(endpoint_id, cluster_id, attribute_id),
        parent_(parent) {}

  void dispatch(const esp_matter_attr_val_t &value) override {
    if (value.is_null())
      return;
    T converted{};
    if (!conversion::convert_attribute_value(value, converted))
      return;

    {
      LockGuard guard(this->pending_mutex_);
      this->pending_value_ = std::move(converted);
      if (this->dispatch_pending_)
        return;
      this->dispatch_pending_ = true;
    }

    defer_to_main_loop(this->parent_, [this]() {
      T pending_value;
      {
        LockGuard guard(this->pending_mutex_);
        pending_value = this->pending_value_;
        this->dispatch_pending_ = false;
      }
      this->trigger(pending_value);
    });
  }

protected:
  MatterComponent *parent_;
  Mutex pending_mutex_;
  T pending_value_{};
  bool dispatch_pending_{false};
};

esp_err_t
endpoint_attribute_update_cb(esp_matter::attribute::callback_type_t type,
                             uint16_t endpoint_id, uint32_t cluster_id,
                             uint32_t attribute_id, esp_matter_attr_val_t *val,
                             void *priv_data);

} // namespace esphome::matter

#endif // USE_MATTER
