#pragma once

#include "esphome/core/defines.h"

#ifdef USE_MATTER

#include <string>

namespace esphome::matter {

// NVS namespace that CHIP reads factory data from. It survives a Matter factory
// reset.
static constexpr const char *CHIP_FACTORY_NVS_NAMESPACE = "chip-factory";

// Makes sure that CHIP has a discriminator and passcode to commission the
// device with, and returns the codes that contain them. They come from the
// pairing code in the YAML config, or otherwise from NVS, where random values
// are stored on the first boot. A code that can't be generated is left empty.
//
// Must be called before esp_matter::start().
bool setup_pairing_code(std::string &manual_pairing_code, std::string &qr_code);

// Formats the 11 digits of a manual pairing code as 0000-000-0000.
std::string format_manual_pairing_code(const std::string &code);

}  // namespace esphome::matter

#endif  // USE_MATTER
