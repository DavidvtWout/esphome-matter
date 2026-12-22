#pragma once

#include "esphome/core/defines.h"
#if defined(USE_MATTER) && defined(USE_LIGHT)

#include "esphome/components/light/light_state.h"
#include "matter_endpoints.h"

#include <esp_matter.h>

#include <cstdint>

namespace esphome::matter {

// Parts of the light state that are synchronized with Matter.
enum MatterLightField : uint8_t {
  MATTER_LIGHT_ON_OFF = 1 << 0,
  MATTER_LIGHT_LEVEL = 1 << 1,
  MATTER_LIGHT_COLOR_MODE = 1 << 2,
  MATTER_LIGHT_XY = 1 << 3,
  MATTER_LIGHT_HUE_SATURATION = 1 << 4,
  MATTER_LIGHT_COLOR_TEMPERATURE = 1 << 5,
  MATTER_LIGHT_COLOR_FIELDS = MATTER_LIGHT_COLOR_MODE | MATTER_LIGHT_XY |
      MATTER_LIGHT_HUE_SATURATION | MATTER_LIGHT_COLOR_TEMPERATURE,
};

// Light state in Matter encoding. `fields` holds the MatterLightField bits of
// the values that are set. This is passed between the Matter thread and the
// main loop, so it must stay small and trivially copyable to fit in a CHIP
// ScheduleLambda capture.
struct MatterLightState {
  uint8_t fields{0};
  bool on{false};
  uint8_t level{0};
  uint8_t color_mode{0};
  uint16_t x{0};
  uint16_t y{0};
  uint8_t hue{0};
  uint8_t saturation{0};
  uint16_t color_temperature{0};
};

class MatterLightMapping : public MatterEndpointMappingBase,
                           public light::LightRemoteValuesListener {
public:
  MatterLightMapping(light::LightState *light, uint16_t endpoint_id);

  void on_light_remote_values_update() override;
  void initialize() override;

  void push_state_to_matter();

protected:
  uint8_t detect_supported_fields_();
  void request_sync_from_matter_(uint8_t fields);
  MatterLightState read_matter_state_(uint8_t fields) const;
  void apply_matter_state_(const MatterLightState &state);

  light::LightState *light_;
  // MatterLightField bits supported by both the Matter endpoint and the light.
  uint8_t supported_fields_{0};
  // MatterLightField bits that changed in Matter and are not read yet. Only
  // accessed on the Matter thread.
  uint8_t pending_fields_{0};
  bool synchronizing_from_matter_{false};
};

} // namespace esphome::matter

#endif // USE_MATTER && USE_LIGHT
