#include "sensors.h"

#if defined(USE_MATTER) && (defined(USE_SENSOR) || defined(USE_BINARY_SENSOR))

#include "../matter_component.h"

#include <cstdint>

namespace esphome::matter {

#ifdef USE_SENSOR
void MatterComponent::register_sensor_attribute(sensor::Sensor *sensor, uint16_t endpoint_id, uint32_t cluster_id,
                                                uint32_t attribute_id, SensorValueConverter converter,
                                                MatterAttributeSetter setter) {
  this->mappings_.push_back(
      new MatterSensorAttributeMapping(sensor, endpoint_id, cluster_id, attribute_id, converter, setter));
}

MatterSensorAttributeMapping::MatterSensorAttributeMapping(sensor::Sensor *sensor, uint16_t endpoint_id,
                                                           uint32_t cluster_id, uint32_t attribute_id,
                                                           SensorValueConverter converter, MatterAttributeSetter setter)
    : MatterEndpointMappingBase(endpoint_id),
      sensor_(sensor),
      cluster_id_(cluster_id),
      attribute_id_(attribute_id),
      converter_(converter),
      setter_(setter) {}

void MatterSensorAttributeMapping::initialize() {
  if (this->sensor_ == nullptr || this->converter_ == nullptr)
    return;
  this->sensor_->add_on_state_callback([this](float value) { this->publish_(value); });
  if (this->sensor_->has_state())
    this->publish_(this->sensor_->state);
}

void MatterSensorAttributeMapping::publish_(float value) {
  set_attribute_value(this->endpoint_id_, this->cluster_id_, this->attribute_id_, this->converter_(value),
                      this->setter_);
}
#endif  // USE_SENSOR

#ifdef USE_BINARY_SENSOR
void MatterComponent::register_binary_sensor_attribute(binary_sensor::BinarySensor *sensor, uint16_t endpoint_id,
                                                       uint32_t cluster_id, uint32_t attribute_id,
                                                       BinarySensorValueConverter converter,
                                                       MatterAttributeSetter setter) {
  this->mappings_.push_back(
      new MatterBinarySensorAttributeMapping(sensor, endpoint_id, cluster_id, attribute_id, converter, setter));
}

MatterBinarySensorAttributeMapping::MatterBinarySensorAttributeMapping(binary_sensor::BinarySensor *sensor,
                                                                       uint16_t endpoint_id, uint32_t cluster_id,
                                                                       uint32_t attribute_id,
                                                                       BinarySensorValueConverter converter,
                                                                       MatterAttributeSetter setter)
    : MatterEndpointMappingBase(endpoint_id),
      sensor_(sensor),
      cluster_id_(cluster_id),
      attribute_id_(attribute_id),
      converter_(converter),
      setter_(setter) {}

void MatterBinarySensorAttributeMapping::initialize() {
  if (this->sensor_ == nullptr || this->converter_ == nullptr)
    return;
  this->sensor_->add_on_state_callback([this](bool value) { this->publish_(value); });
  if (this->sensor_->has_state())
    this->publish_(this->sensor_->state);
}

void MatterBinarySensorAttributeMapping::publish_(bool value) {
  set_attribute_value(this->endpoint_id_, this->cluster_id_, this->attribute_id_, this->converter_(value),
                      this->setter_);
}
#endif  // USE_BINARY_SENSOR

}  // namespace esphome::matter

#endif  // USE_MATTER && (USE_SENSOR || USE_BINARY_SENSOR)
