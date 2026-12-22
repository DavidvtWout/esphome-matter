#include "esphome/core/defines.h"
#if defined(USE_MATTER) && defined(USE_LIGHT)

#include "esphome/core/log.h"
#include "matter_component.h"
#include "matter_conversions.h"
#include "matter_lights.h"

#include <cmath>
#include <esp_matter_cluster.h>
#include <platform/CHIPDeviceLayer.h>

static const char *const TAG = "matter";

namespace esphome::matter {

namespace {

bool read_attribute(uint16_t endpoint_id, uint32_t cluster_id,
                    uint32_t attribute_id, esp_matter_attr_val_t &value) {
  return esp_matter::attribute::get_val(endpoint_id, cluster_id, attribute_id,
                                        &value) == ESP_OK &&
         !value.is_null();
}

void report_attribute(uint16_t endpoint_id, uint32_t cluster_id,
                      uint32_t attribute_id, esp_matter_attr_val_t value) {
  esp_matter::attribute::report(endpoint_id, cluster_id, attribute_id, &value);
}

// Runs on the Matter thread.
void report_light_state(uint16_t endpoint_id, const MatterLightState &state) {
  using namespace chip::app::Clusters;
  if (state.fields & MATTER_LIGHT_ON_OFF)
    report_attribute(endpoint_id, OnOff::Id, OnOff::Attributes::OnOff::Id,
                     esp_matter_bool(state.on));
  if (state.fields & MATTER_LIGHT_LEVEL)
    report_attribute(endpoint_id, LevelControl::Id,
                     LevelControl::Attributes::CurrentLevel::Id,
                     esp_matter_nullable_uint8(nullable<uint8_t>(state.level)));
  if (state.fields & MATTER_LIGHT_XY) {
    report_attribute(endpoint_id, ColorControl::Id,
                     ColorControl::Attributes::CurrentX::Id,
                     esp_matter_uint16(state.x));
    report_attribute(endpoint_id, ColorControl::Id,
                     ColorControl::Attributes::CurrentY::Id,
                     esp_matter_uint16(state.y));
  }
  if (state.fields & MATTER_LIGHT_HUE_SATURATION) {
    report_attribute(endpoint_id, ColorControl::Id,
                     ColorControl::Attributes::CurrentHue::Id,
                     esp_matter_uint8(state.hue));
    report_attribute(endpoint_id, ColorControl::Id,
                     ColorControl::Attributes::CurrentSaturation::Id,
                     esp_matter_uint8(state.saturation));
  }
  if (state.fields & MATTER_LIGHT_COLOR_TEMPERATURE)
    report_attribute(endpoint_id, ColorControl::Id,
                     ColorControl::Attributes::ColorTemperatureMireds::Id,
                     esp_matter_uint16(state.color_temperature));
  if (state.fields & MATTER_LIGHT_COLOR_MODE) {
    // ColorMode and EnhancedColorMode use the same values for these modes.
    report_attribute(endpoint_id, ColorControl::Id,
                     ColorControl::Attributes::ColorMode::Id,
                     esp_matter_enum8(state.color_mode));
    report_attribute(endpoint_id, ColorControl::Id,
                     ColorControl::Attributes::EnhancedColorMode::Id,
                     esp_matter_enum8(state.color_mode));
  }
}

// The ESPHome color mode that shows only white at a color temperature. Keeps
// the current mode if it already does. Returns UNKNOWN when the light has no
// such mode, such as an RGBWW light without color_interlock.
light::ColorMode white_color_mode(const light::LightTraits &traits,
                                  light::ColorMode current) {
  if (!(current & light::ColorCapability::RGB) &&
      (current & (light::ColorCapability::COLOR_TEMPERATURE |
                  light::ColorCapability::COLD_WARM_WHITE)))
    return current;
  for (auto mode : {light::ColorMode::COLOR_TEMPERATURE,
                    light::ColorMode::COLD_WARM_WHITE}) {
    if (traits.supports_color_mode(mode))
      return mode;
  }
  return light::ColorMode::UNKNOWN;
}

// Removing the colour temperature capability from the ColorCapabilities
// attribute is not according to Matter spec. But the Matter spec is stupid so
// who cares...
esp_err_t remove_color_temperature_capability(uint16_t endpoint_id) {
  esp_matter_attr_val_t value;
  esp_err_t err = esp_matter::attribute::get_val(
      endpoint_id, chip::app::Clusters::ColorControl::Id,
      chip::app::Clusters::ColorControl::Attributes::ColorCapabilities::Id,
      &value);
  if (err != ESP_OK)
    return err;

  const uint16_t color_temperature_capability = static_cast<uint16_t>(
      esp_matter::cluster::color_control::feature::color_temperature::get_id());
  value.val.u16 &= ~color_temperature_capability;
  return esp_matter::attribute::update(
      endpoint_id, chip::app::Clusters::ColorControl::Id,
      chip::app::Clusters::ColorControl::Attributes::ColorCapabilities::Id,
      &value);
}

} // namespace

void MatterComponent::register_light(light::LightState *light,
                                     uint16_t endpoint_id) {
  this->mappings_.push_back(new MatterLightMapping(light, endpoint_id));
}

MatterLightMapping::MatterLightMapping(light::LightState *light,
                                       uint16_t endpoint_id)
    : MatterEndpointMappingBase(endpoint_id), light_(light) {}

void MatterLightMapping::initialize() {
  if (this->light_ == nullptr)
    return;

  this->supported_fields_ = this->detect_supported_fields_();

  // Each attribute requests a sync of its own field. Any color attribute makes
  // read_matter_state_() read the representation that ColorMode names.
  using namespace chip::app::Clusters;
  const struct {
    uint8_t field;
    uint32_t cluster_id;
    uint32_t attribute_id;
  } sync_attributes[] = {
      {MATTER_LIGHT_ON_OFF, OnOff::Id, OnOff::Attributes::OnOff::Id},
      {MATTER_LIGHT_LEVEL, LevelControl::Id,
       LevelControl::Attributes::CurrentLevel::Id},
      {MATTER_LIGHT_COLOR_MODE, ColorControl::Id,
       ColorControl::Attributes::ColorMode::Id},
      {MATTER_LIGHT_XY, ColorControl::Id,
       ColorControl::Attributes::CurrentX::Id},
      {MATTER_LIGHT_XY, ColorControl::Id,
       ColorControl::Attributes::CurrentY::Id},
      {MATTER_LIGHT_HUE_SATURATION, ColorControl::Id,
       ColorControl::Attributes::CurrentHue::Id},
      {MATTER_LIGHT_HUE_SATURATION, ColorControl::Id,
       ColorControl::Attributes::CurrentSaturation::Id},
      {MATTER_LIGHT_COLOR_TEMPERATURE, ColorControl::Id,
       ColorControl::Attributes::ColorTemperatureMireds::Id},
  };
  for (const auto &attribute : sync_attributes) {
    if (!(this->supported_fields_ & attribute.field))
      continue;
    uint8_t field = attribute.field;
    global_matter_component->register_attribute_callback(
        this->endpoint_id(), attribute.cluster_id, attribute.attribute_id,
        [this, field](const esp_matter_attr_val_t &) {
          this->request_sync_from_matter_(field);
        });
  }

  // Light calls on_light_remote_values_update() on updates.
  this->light_->add_remote_values_listener(this);

  // Apply the Matter state restored at boot to the light.
  chip::DeviceLayer::SystemLayer().ScheduleLambda(
      [this]() { this->request_sync_from_matter_(this->supported_fields_); });
}

// Fields that both the Matter endpoint and the ESPHome light support.
uint8_t MatterLightMapping::detect_supported_fields_() {
  using namespace chip::app::Clusters;
  uint8_t fields = MATTER_LIGHT_ON_OFF;
  if (this->has_server_cluster(LevelControl::Id))
    fields |= MATTER_LIGHT_LEVEL;
  if (!this->has_server_cluster(ColorControl::Id))
    return fields;

  auto traits = this->light_->get_traits();
  bool supports_rgb =
      traits.supports_color_capability(light::ColorCapability::RGB);
  bool supports_color_temperature =
      traits.supports_color_capability(
          light::ColorCapability::COLOR_TEMPERATURE) ||
      traits.supports_color_capability(light::ColorCapability::COLD_WARM_WHITE);
  if (!supports_color_temperature) {
    esp_err_t err = remove_color_temperature_capability(this->endpoint_id());
    if (err != ESP_OK) {
      ESP_LOGE(TAG,
               "Failed to remove color temperature capability from endpoint "
               "%u: %s",
               this->endpoint_id(), esp_err_to_name(err));
    }
  }

  esp_matter_attr_val_t feature_map;
  if (!read_attribute(this->endpoint_id(), ColorControl::Id,
                      Globals::Attributes::FeatureMap::Id, feature_map))
    return fields;
  auto has_feature = [&feature_map](ColorControl::Feature feature) {
    return (feature_map.val.u32 & static_cast<uint32_t>(feature)) != 0;
  };
  if (supports_rgb && has_feature(ColorControl::Feature::kXy))
    fields |= MATTER_LIGHT_XY;
  if (supports_rgb && has_feature(ColorControl::Feature::kHueAndSaturation))
    fields |= MATTER_LIGHT_HUE_SATURATION;
  if (supports_color_temperature && traits.get_min_mireds() > 0.0f &&
      traits.get_max_mireds() > 0.0f &&
      has_feature(ColorControl::Feature::kColorTemperature))
    fields |= MATTER_LIGHT_COLOR_TEMPERATURE;
  if (fields & MATTER_LIGHT_COLOR_FIELDS)
    fields |= MATTER_LIGHT_COLOR_MODE;
  return fields;
}

// Runs on the Matter thread. A Matter command often changes several attributes
// at once, such as CurrentX and CurrentY, ColorMode and the color itself, or
// OnOff and CurrentLevel. Collect the changes and read them together after the
// current Matter work item completes, so the light gets one consistent update.
void MatterLightMapping::request_sync_from_matter_(uint8_t fields) {
  bool scheduled = this->pending_fields_ != 0;
  this->pending_fields_ |= fields;
  if (scheduled)
    return;
  chip::DeviceLayer::SystemLayer().ScheduleLambda([this]() {
    MatterLightState state = this->read_matter_state_(this->pending_fields_);
    this->pending_fields_ = 0;
    global_matter_component->defer_to_main_loop(
        [this, state]() { this->apply_matter_state_(state); });
  });
}

// Runs on the Matter thread.
MatterLightState MatterLightMapping::read_matter_state_(uint8_t fields) const {
  using namespace chip::app::Clusters;
  const uint16_t eid = this->endpoint_id();
  MatterLightState state;
  esp_matter_attr_val_t first;
  esp_matter_attr_val_t second;
  fields &= this->supported_fields_;

  if ((fields & MATTER_LIGHT_ON_OFF) &&
      read_attribute(eid, OnOff::Id, OnOff::Attributes::OnOff::Id, first)) {
    state.on = first.val.b;
    state.fields |= MATTER_LIGHT_ON_OFF;
  }
  if ((fields & MATTER_LIGHT_LEVEL) &&
      read_attribute(eid, LevelControl::Id,
                     LevelControl::Attributes::CurrentLevel::Id, first)) {
    state.level = first.val.u8;
    state.fields |= MATTER_LIGHT_LEVEL;
  }

  if (!(fields & MATTER_LIGHT_COLOR_FIELDS) ||
      !read_attribute(eid, ColorControl::Id,
                      ColorControl::Attributes::ColorMode::Id, first))
    return state;
  state.color_mode = first.val.u8;
  state.fields |= MATTER_LIGHT_COLOR_MODE;
  switch (static_cast<ColorControl::ColorModeEnum>(state.color_mode)) {
  case ColorControl::ColorModeEnum::kCurrentHueAndCurrentSaturation:
    if ((this->supported_fields_ & MATTER_LIGHT_HUE_SATURATION) &&
        read_attribute(eid, ColorControl::Id,
                       ColorControl::Attributes::CurrentHue::Id, first) &&
        read_attribute(eid, ColorControl::Id,
                       ColorControl::Attributes::CurrentSaturation::Id,
                       second)) {
      state.hue = first.val.u8;
      state.saturation = second.val.u8;
      state.fields |= MATTER_LIGHT_HUE_SATURATION;
    }
    break;
  case ColorControl::ColorModeEnum::kCurrentXAndCurrentY:
    if ((this->supported_fields_ & MATTER_LIGHT_XY) &&
        read_attribute(eid, ColorControl::Id,
                       ColorControl::Attributes::CurrentX::Id, first) &&
        read_attribute(eid, ColorControl::Id,
                       ColorControl::Attributes::CurrentY::Id, second)) {
      state.x = first.val.u16;
      state.y = second.val.u16;
      state.fields |= MATTER_LIGHT_XY;
    }
    break;
  case ColorControl::ColorModeEnum::kColorTemperatureMireds:
    if ((this->supported_fields_ & MATTER_LIGHT_COLOR_TEMPERATURE) &&
        read_attribute(eid, ColorControl::Id,
                       ColorControl::Attributes::ColorTemperatureMireds::Id,
                       first)) {
      state.color_temperature = first.val.u16;
      state.fields |= MATTER_LIGHT_COLOR_TEMPERATURE;
    }
    break;
  default:
    break;
  }
  return state;
}

// Applies the Matter state to the light in a single call.
void MatterLightMapping::apply_matter_state_(const MatterLightState &state) {
  const auto &current = this->light_->remote_values;
  auto call = this->light_->make_call();
  bool changed = false;

  if ((state.fields & MATTER_LIGHT_ON_OFF) && state.on != current.is_on()) {
    call.set_state(state.on);
    changed = true;
  }
  if (state.fields & MATTER_LIGHT_LEVEL) {
    float brightness = conversion::from_matter::brightness(state.level);
    if (std::fabs(current.get_brightness() - brightness) >= (0.5f / 254.0f)) {
      call.set_brightness(brightness);
      changed = true;
    }
  }
  if (state.fields & MATTER_LIGHT_COLOR_TEMPERATURE) {
    // Matter's color temperature mode means white light. Setting only the
    // color temperature keeps a current mode that also has RGB, so switch to a
    // white-only mode explicitly.
    auto current_mode = current.get_color_mode();
    auto white_mode =
        white_color_mode(this->light_->get_traits(), current_mode);
    bool switch_mode =
        white_mode != light::ColorMode::UNKNOWN && white_mode != current_mode;
    if (switch_mode)
      call.set_color_mode(white_mode);
    if (switch_mode || std::fabs(current.get_color_temperature() -
                                 state.color_temperature) >= 0.5f) {
      call.set_color_temperature(state.color_temperature);
      changed = true;
    }
  }
  float red;
  float green;
  float blue;
  if (state.fields & MATTER_LIGHT_XY) {
    if (conversion::from_matter::color(state.x, state.y, red, green, blue)) {
      call.set_rgb(red, green, blue);
      changed = true;
    } else {
      ESP_LOGW(TAG,
               "Failed to convert Matter xy color: endpoint=%u, x=%u, y=%u",
               this->endpoint_id(), state.x, state.y);
    }
  } else if ((state.fields & MATTER_LIGHT_HUE_SATURATION) &&
             conversion::from_matter::hue_saturation(
                 state.hue, state.saturation, red, green, blue)) {
    call.set_rgb(red, green, blue);
    changed = true;
  }

  if (!changed)
    return;
  call.set_transition_length(0);
  this->synchronizing_from_matter_ = true;
  call.perform();
  this->synchronizing_from_matter_ = false;
}

void MatterLightMapping::on_light_remote_values_update() {
  if (this->synchronizing_from_matter_)
    return; // TODO: Fix this race-condition
  this->push_state_to_matter();
}

// Pushes the whole state of the light to Matter. esp-matter "deduplicates"
// attribute updates so it's okay to not check if the values are changed.
void MatterLightMapping::push_state_to_matter() {
  using ColorModeEnum = chip::app::Clusters::ColorControl::ColorModeEnum;
  const auto &values = this->light_->remote_values;
  const uint8_t supported = this->supported_fields_;
  MatterLightState state;
  state.fields = MATTER_LIGHT_ON_OFF;
  state.on = values.is_on();
  if (supported & MATTER_LIGHT_LEVEL) {
    state.level = conversion::to_matter::brightness(values.get_brightness());
    state.fields |= MATTER_LIGHT_LEVEL;
  }

  auto color_mode = values.get_color_mode();
  if (color_mode & light::ColorCapability::RGB) {
    if ((supported & MATTER_LIGHT_XY) &&
        conversion::to_matter::color(values.get_red(), values.get_green(),
                                     values.get_blue(), state.x, state.y))
      state.fields |= MATTER_LIGHT_XY;
    if ((supported & MATTER_LIGHT_HUE_SATURATION) &&
        conversion::to_matter::hue_saturation(
            values.get_red(), values.get_green(), values.get_blue(), state.hue,
            state.saturation))
      state.fields |= MATTER_LIGHT_HUE_SATURATION;
  } else if ((supported & MATTER_LIGHT_COLOR_TEMPERATURE) &&
             (color_mode & (light::ColorCapability::COLOR_TEMPERATURE |
                            light::ColorCapability::COLD_WARM_WHITE))) {
    state.color_temperature = conversion::to_matter::color_temperature(
        values.get_color_temperature());
    state.fields |= MATTER_LIGHT_COLOR_TEMPERATURE;
  }

  // ColorMode names the representation the light uses. XY is preferred over
  // hue/saturation because every extended color light has it.
  if (state.fields & MATTER_LIGHT_XY)
    state.color_mode =
        static_cast<uint8_t>(ColorModeEnum::kCurrentXAndCurrentY);
  else if (state.fields & MATTER_LIGHT_HUE_SATURATION)
    state.color_mode =
        static_cast<uint8_t>(ColorModeEnum::kCurrentHueAndCurrentSaturation);
  else if (state.fields & MATTER_LIGHT_COLOR_TEMPERATURE)
    state.color_mode =
        static_cast<uint8_t>(ColorModeEnum::kColorTemperatureMireds);
  if (state.fields & MATTER_LIGHT_COLOR_FIELDS)
    state.fields |= MATTER_LIGHT_COLOR_MODE;

  uint16_t endpoint_id = this->endpoint_id();
  chip::DeviceLayer::SystemLayer().ScheduleLambda(
      [endpoint_id, state]() { report_light_state(endpoint_id, state); });
}

} // namespace esphome::matter

#endif // USE_MATTER && USE_LIGHT
