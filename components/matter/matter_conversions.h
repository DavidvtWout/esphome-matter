#pragma once

#include "esphome/core/defines.h"
#ifdef USE_MATTER

#include <app/data-model/Nullable.h>
#include <esp_matter.h>
#include <lib/support/SafeInt.h>

#include <cstdint>
#include <string>
#include <type_traits>

namespace esphome::matter::conversion {

esp_matter_attr_val_t ampere(float value);
esp_matter_attr_val_t boolean_state(bool value);
esp_matter_attr_val_t concentration(float value);
esp_matter_attr_val_t flow(float value);
esp_matter_attr_val_t frequency(float value);
esp_matter_attr_val_t illuminance(float value);
esp_matter_attr_val_t occupancy(bool value);
esp_matter_attr_val_t percentage(float value);
esp_matter_attr_val_t pressure(float value);
esp_matter_attr_val_t temperature(float value);
esp_matter_attr_val_t volts(float value);
esp_matter_attr_val_t watts(float value);

// New namespace structure. I'll move the other converters later.
namespace from_matter {

bool attribute_value(const esp_matter_attr_val_t &value, bool &out);
bool attribute_value(const esp_matter_attr_val_t &value, float &out);
bool attribute_value(const esp_matter_attr_val_t &value, int64_t &out);
bool attribute_value(const esp_matter_attr_val_t &value, uint64_t &out);
bool attribute_value(const esp_matter_attr_val_t &value, std::string &out);

float brightness(uint8_t level);
bool color(uint16_t x, uint16_t y, float &red, float &green, float &blue);
bool hue_saturation(uint8_t hue, uint8_t saturation, float &red, float &green, float &blue);

}  // namespace from_matter

namespace to_matter {

// Fails if the value isn't an integer or doesn't fit.
template<typename T> bool integer(const esp_matter_attr_val_t &value, T &out) {
  auto convert = [&out](auto number) {
    if (!chip::CanCastTo<T>(number))
      return false;
    out = static_cast<T>(number);
    return true;
  };
  if (int64_t number; from_matter::attribute_value(value, number))
    return convert(number);
  if (uint64_t number; from_matter::attribute_value(value, number))
    return convert(number);
  return false;
}

// Convert to the exact type of an attribute, which esp_matter::attribute::update() needs. Fails if the value doesn't
// fit. Strings aren't copied.
bool attribute_value(const esp_matter_attr_val_t &value, esp_matter_val_type_t type, esp_matter_attr_val_t &out);

// Convert to the argument type of a cluster setter. Floats and strings aren't supported.
template<typename T> bool setter_argument(const esp_matter_attr_val_t &value, T &argument) {
  if (value.is_null())
    return false;
  if constexpr (std::is_same_v<T, bool>) {
    if (from_matter::attribute_value(value, argument))
      return true;
    // Occupancy is a bitmap, but its setter takes a boolean.
    uint64_t bitmap;
    if (!from_matter::attribute_value(value, bitmap))
      return false;
    argument = bitmap != 0;
    return true;
  } else if constexpr (std::is_enum_v<T>) {
    std::underlying_type_t<T> raw;
    if (!integer(value, raw))
      return false;
    argument = static_cast<T>(raw);
    return true;
  } else {
    return integer(value, argument);
  }
}
template<typename T>
bool setter_argument(const esp_matter_attr_val_t &value, chip::app::DataModel::Nullable<T> &argument) {
  if (value.is_null()) {
    argument.SetNull();
    return true;
  }
  T raw;
  if (!setter_argument(value, raw))
    return false;
  argument.SetNonNull(raw);
  return true;
}

uint8_t brightness(float brightness);
bool color(float red, float green, float blue, uint16_t &x, uint16_t &y);
bool hue_saturation(float red, float green, float blue, uint8_t &hue, uint8_t &saturation);
uint16_t color_temperature(float color_temperature);

}  // namespace to_matter

}  // namespace esphome::matter::conversion

#endif  // USE_MATTER
