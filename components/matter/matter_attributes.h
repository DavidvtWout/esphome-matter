#pragma once

#include "esphome/core/automation.h"
#include "esphome/core/defines.h"
#include "esphome/core/helpers.h"
#ifdef USE_MATTER

#include "matter_conversions.h"

#include <data_model_provider/esp_matter_data_model_provider.h>
#include <esp_matter.h>
#include <protocols/interaction_model/StatusCode.h>

#include <cstdint>
#include <functional>
#include <string>
#include <type_traits>
#include <utility>

namespace esphome::matter {

class MatterComponent;

void defer_to_main_loop(MatterComponent *component, std::function<void()> &&f);

// Sets a read-only attribute of a code-driven cluster. esp-matter can't update these, because the connectedhomeip
// cluster class owns the value. See call_cluster_setter() and Attribute.chip_setter in data_model/attributes.py.
using MatterAttributeSetter = CHIP_ERROR (*)(uint16_t endpoint_id, uint32_t cluster_id,
                                             const esp_matter_attr_val_t &value);

void set_attribute_value(uint16_t endpoint_id, uint32_t cluster_id, uint32_t attribute_id,
                         const esp_matter_attr_val_t &value, MatterAttributeSetter setter = nullptr);
void set_attribute_value(uint16_t endpoint_id, uint32_t cluster_id, uint32_t attribute_id, std::string value,
                         MatterAttributeSetter setter = nullptr);
void replay_attribute_triggers(MatterComponent *component);

template<typename Result, typename ClusterT, typename Argument>
CHIP_ERROR call_cluster_setter(Result (ClusterT::*setter)(Argument), uint16_t endpoint_id, uint32_t cluster_id,
                               const esp_matter_attr_val_t &value) {
  auto *server = esp_matter::data_model::provider::get_instance().registry().Get({endpoint_id, cluster_id});
  if (server == nullptr)
    return CHIP_ERROR_NOT_FOUND;

  std::remove_cv_t<std::remove_reference_t<Argument>> argument{};
  if (!conversion::to_matter::setter_argument(value, argument))
    return CHIP_ERROR_INVALID_ARGUMENT;

  auto *cluster = static_cast<ClusterT *>(server);
  if constexpr (std::is_same_v<Result, CHIP_ERROR>) {
    return (cluster->*setter)(argument);
  } else if constexpr (std::is_same_v<Result, chip::Protocols::InteractionModel::Status>) {
    auto status = (cluster->*setter)(argument);
    return status == chip::Protocols::InteractionModel::Status::Success ? CHIP_NO_ERROR
                                                                        : CHIP_ERROR_IM_GLOBAL_STATUS_VALUE(status);
  } else {
    // Other results don't reliably tell if it failed. FanControlCluster for example also returns false if the value is
    // unchanged.
    (cluster->*setter)(argument);
    return CHIP_NO_ERROR;
  }
}

// A MatterAttributeSetter for a setter of a connectedhomeip cluster class, e.g.
// cluster_attribute_setter<&chip::app::Clusters::BooleanStateCluster::SetStateValue>.
template<auto Setter>
CHIP_ERROR cluster_attribute_setter(uint16_t endpoint_id, uint32_t cluster_id, const esp_matter_attr_val_t &value) {
  return call_cluster_setter(Setter, endpoint_id, cluster_id, value);
}

using MatterAttributeCallback = std::function<void(const esp_matter_attr_val_t &)>;

struct MatterAttributeCallbackRegistration {
  uint16_t endpoint_id;
  uint32_t cluster_id;
  uint32_t attribute_id;
  MatterAttributeCallback callback;

  bool matches(uint16_t endpoint, uint32_t cluster, uint32_t attribute) const {
    return this->endpoint_id == endpoint && this->cluster_id == cluster && this->attribute_id == attribute;
  }
};

class MatterAttributeDispatchGuard {
 public:
  MatterAttributeDispatchGuard(uint16_t endpoint_id, uint32_t cluster_id, uint32_t attribute_id);
  ~MatterAttributeDispatchGuard();

 protected:
  bool previous_active_;
  uint16_t previous_endpoint_id_;
  uint32_t previous_cluster_id_;
  uint32_t previous_attribute_id_;
};

class MatterAttributeTriggerBase {
 public:
  MatterAttributeTriggerBase(uint16_t endpoint_id, uint32_t cluster_id, uint32_t attribute_id)
      : endpoint_id_(endpoint_id), cluster_id_(cluster_id), attribute_id_(attribute_id) {}
  virtual ~MatterAttributeTriggerBase() = default;

  bool matches(uint16_t endpoint_id, uint32_t cluster_id, uint32_t attribute_id) const {
    return this->endpoint_id_ == endpoint_id && this->cluster_id_ == cluster_id && this->attribute_id_ == attribute_id;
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

template<typename T> class MatterAttributeTrigger : public Trigger<T>, public MatterAttributeTriggerBase {
 public:
  MatterAttributeTrigger(MatterComponent *parent, uint16_t endpoint_id, uint32_t cluster_id, uint32_t attribute_id)
      : MatterAttributeTriggerBase(endpoint_id, cluster_id, attribute_id), parent_(parent) {}

  void dispatch(const esp_matter_attr_val_t &value) override {
    if (value.is_null())
      return;
    T converted{};
    if (!conversion::from_matter::attribute_value(value, converted))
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
      MatterAttributeDispatchGuard dispatch_guard(this->endpoint_id_, this->cluster_id_, this->attribute_id_);
      this->trigger(pending_value);
    });
  }

 protected:
  MatterComponent *parent_;
  Mutex pending_mutex_;
  T pending_value_{};
  bool dispatch_pending_{false};
};

esp_err_t endpoint_attribute_update_cb(esp_matter::attribute::callback_type_t type, uint16_t endpoint_id,
                                       uint32_t cluster_id, uint32_t attribute_id, esp_matter_attr_val_t *val,
                                       void *priv_data);

}  // namespace esphome::matter

#endif  // USE_MATTER
