#pragma once

#include "esphome/core/defines.h"

#ifdef USE_MATTER

namespace esphome::matter {

// With BLE commissioning over Thread, connectedhomeip runs OpenThread instead
// of ESPHome's openthread component. These functions do nothing in any other
// mode.

// Must be called before esp_matter::start().
bool configure_ble_thread();

// Makes the device register with the ESPHome name as SRP host name. Must be
// called after esp_matter::start().
void schedule_srp_host_name();

// Removes the device from the border router's SRP server, for a factory reset.
void schedule_srp_unregistration();

}  // namespace esphome::matter

#endif  // USE_MATTER
