#pragma once

#include "esphome/core/defines.h"

#ifdef USE_MATTER

#include <cstdint>

namespace esphome::matter {

// NVS namespace that CHIP reads factory data from. It survives a Matter factory
// reset.
static constexpr const char *CHIP_FACTORY_NVS_NAMESPACE = "chip-factory";

// Makes sure that CHIP has a discriminator and passcode to commission the
// device with, and returns them. These come from the pairing code in the YAML
// config, or otherwise from NVS, where random values are stored on the first
// boot.
//
// Must be called before esp_matter::start().
bool setup_pairing_code(uint16_t &discriminator, uint32_t &passcode);

} // namespace esphome::matter

#endif // USE_MATTER
