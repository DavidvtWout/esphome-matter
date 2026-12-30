#pragma once

#include "esphome/core/defines.h"
#ifdef USE_MATTER
#include "entities/text_sensors.h"
#include "esphome/core/automation.h"
#include "esphome/core/component.h"

#include "entities/lights.h"
#include "entities/sensors.h"
#include "matter_attributes.h"
#include "matter_endpoints.h"

#include <atomic>
#include <functional>
#include <string>
#include <vector>

#include <esp_matter.h>

namespace esphome::matter {

class MatterComponent : public Component {
 public:
  void setup() override;
  void dump_config() override;
  float get_setup_priority() const override {
    // Must run after ESPHome's network service components. On Wi-Fi/Ethernet
    // this lets ESPHome initialize the shared mDNS responder before Matter
    // publishes DNS-SD records; on Thread it keeps Matter after SRP setup.
    return setup_priority::AFTER_CONNECTION - 5.0f;
    // TODO: AFTER_BLUETOOTH in BLE commissioning mode.
  }

  void factory_reset();

  void set_matter_server_ready() {
    this->matter_server_ready_.store(true);
  }

  bool is_matter_server_ready() const {
    return this->matter_server_ready_.load();
  }

  // Logs the fabrics and updates the fabric sensors from the main loop. Safe to
  // call from the Matter thread.
  void schedule_fabric_update();

#ifdef USE_BINARY_SENSOR
  void set_commissioning_window_sensor(binary_sensor::BinarySensor *sensor) {
    this->commissioning_window_sensor_ = sensor;
  }
  void schedule_commissioning_window_update();
#endif

  void open_commissioning_window(uint32_t timeout_seconds);
  void close_commissioning_window();

#ifdef USE_TEXT_SENSOR
  void set_manual_pairing_code_sensor(text_sensor::TextSensor *sensor) { this->manual_pairing_code_sensor_ = sensor; }
  void set_qr_code_sensor(text_sensor::TextSensor *sensor) { this->qr_code_sensor_ = sensor; }
  void set_fabric_compressed_id_sensor(size_t slot, text_sensor::TextSensor *sensor);
  void set_fabric_id_sensor(size_t slot, text_sensor::TextSensor *sensor);
  void set_fabric_label_sensor(size_t slot, text_sensor::TextSensor *sensor);
  void set_fabric_node_id_sensor(size_t slot, text_sensor::TextSensor *sensor);
  void set_fabric_vendor_id_sensor(size_t slot, text_sensor::TextSensor *sensor);
#endif

  // Register Matter endpoints
  void register_endpoint(uint16_t endpoint_id, MatterEndpointBuildFn build_fn);

  // Register attribute update actions
  void register_attribute_trigger(MatterAttributeTriggerBase *trigger) {
    this->attribute_triggers_.push_back(trigger);
    this->register_attribute_callback(trigger->endpoint_id(), trigger->cluster_id(), trigger->attribute_id(),
                                      [trigger](const esp_matter_attr_val_t &value) { trigger->dispatch(value); });
  }
  void register_attribute_callback(uint16_t endpoint_id, uint32_t cluster_id, uint32_t attribute_id,
                                   MatterAttributeCallback callback);
  void dispatch_attribute_update(uint16_t endpoint_id, uint32_t cluster_id, uint32_t attribute_id,
                                 const esp_matter_attr_val_t &value);
  void replay_attribute_callback(uint16_t endpoint_id, uint32_t cluster_id, uint32_t attribute_id);
  std::vector<MatterAttributeTriggerBase *> attribute_triggers_;

  // Register ESPHome entities
#ifdef USE_LIGHT
  void register_light(light::LightState *light, uint16_t endpoint_id);
#endif  // USE_LIGHT
#ifdef USE_SENSOR
  void register_sensor_attribute(sensor::Sensor *sensor, uint16_t endpoint_id, uint32_t cluster_id,
                                 uint32_t attribute_id, SensorValueConverter converter,
                                 MatterAttributeSetter setter = nullptr);
#endif  // USE_SENSOR
#ifdef USE_BINARY_SENSOR
  void register_binary_sensor_attribute(binary_sensor::BinarySensor *sensor, uint16_t endpoint_id, uint32_t cluster_id,
                                        uint32_t attribute_id, BinarySensorValueConverter converter,
                                        MatterAttributeSetter setter = nullptr);
#endif  // USE_BINARY_SENSOR

  // Public wrapper around the protected Component scheduler; used by the
  // Matter-thread callbacks to hop onto the main loop (defer is thread-safe).
  void defer_to_main_loop(std::function<void()> &&f) { this->defer(std::move(f)); }

 private:
  // Defined in matter_endpoints.cpp
  bool create_endpoints_(esp_matter::node_t *node);
  void initialize_endpoint_mappings_();

  std::atomic<bool> matter_server_ready_{false};
  std::string manual_pairing_code_;
  std::string qr_code_;
#ifdef USE_BINARY_SENSOR
  binary_sensor::BinarySensor *commissioning_window_sensor_{nullptr};
#endif
#ifdef USE_TEXT_SENSOR
  text_sensor::TextSensor *manual_pairing_code_sensor_{nullptr};
  text_sensor::TextSensor *qr_code_sensor_{nullptr};
  std::vector<MatterFabricSensorRegistration> fabric_sensors_;
  MatterFabricSensorRegistration &get_fabric_sensors_(size_t slot);
  void publish_commissioning_code_sensors_();
  void publish_fabric_sensors_();
#endif

  std::vector<MatterEndpointRegistration> endpoint_registrations_;
  std::vector<MatterEndpointMappingBase *> mappings_;
  std::vector<MatterAttributeCallbackRegistration> attribute_callbacks_;
};

extern MatterComponent *global_matter_component;  // NOLINT(cppcoreguidelines-avoid-non-const-global-variables)

template<typename... Ts> class MatterFactoryResetAction : public Action<Ts...>, public Parented<MatterComponent> {
 public:
  void play(Ts... x) override { this->parent_->factory_reset(); }
};

template<typename... Ts>
class MatterOpenCommissioningWindowAction : public Action<Ts...>, public Parented<MatterComponent> {
 public:
  void set_timeout(TemplatableValue<uint32_t, Ts...> timeout) { timeout_ = timeout; }
  void play(const Ts &...x) override {
    this->parent_->open_commissioning_window(timeout_.value(x...));
  }

 protected:
  TemplatableValue<uint32_t, Ts...> timeout_{900};
};

template<typename... Ts>
class MatterCloseCommissioningWindowAction : public Action<Ts...>, public Parented<MatterComponent> {
 public:
  void play(const Ts &...x) override { this->parent_->close_commissioning_window(); }
};

}  // namespace esphome::matter

#endif  // USE_MATTER
