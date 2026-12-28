#include "pairing_code.h"

#ifdef USE_MATTER

#include "esphome/core/log.h"

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <sdkconfig.h>

#ifdef CONFIG_CUSTOM_COMMISSIONABLE_DATA_PROVIDER
#include <esp_matter_providers.h>
#endif // CONFIG_CUSTOM_COMMISSIONABLE_DATA_PROVIDER
#include <esp_random.h>
#include <nvs.h>

#include <crypto/CHIPCryptoPAL.h>
#include <lib/support/Base64.h>
#include <lib/support/CodeUtils.h>
#include <lib/support/Span.h>
#include <platform/CHIPDeviceConfig.h>
#include <setup_payload/ManualSetupPayloadGenerator.h>
#include <setup_payload/QRCodeSetupPayloadGenerator.h>
#include <setup_payload/SetupPayload.h>

namespace esphome::matter {

static const char *const TAG = "matter";

// Keys in the "chip-factory" NVS namespace, matching CHIP's ESP32Config key
// names.
static constexpr const char *NVS_KEY_DISCRIMINATOR = "discriminator";
static constexpr const char *NVS_KEY_PASSCODE = "pin-code";
static constexpr const char *NVS_KEY_ITERATION_COUNT = "iteration-count";
static constexpr const char *NVS_KEY_SALT = "salt";
static constexpr const char *NVS_KEY_VERIFIER = "verifier";

static constexpr uint32_t SPAKE2P_ITERATION_COUNT = 1000;
static constexpr size_t SPAKE2P_SALT_LENGTH = 32;

static bool is_valid_passcode(uint32_t pin) {
  if (pin == 0 || pin > 99999998)
    return false;
  static constexpr uint32_t FORBIDDEN[] = {
      11111111, 22222222, 33333333, 44444444, 55555555, 66666666,
      77777777, 88888888, 99999999, 12345678, 87654321,
  };
  for (uint32_t f : FORBIDDEN) {
    if (pin == f)
      return false;
  }
  return true;
}

// Loads existing commissioning data from NVS, or generates random values and
// stores them. The EXAMPLE_COMMISSIONABLE_DATA_PROVIDER reads these same NVS
// keys on every boot, so whatever we write here becomes the device's
// commissioning identity. A pairing code from the YAML config is never stored
// here. See ConfigCommissionableDataProvider.
static bool load_or_generate_commissioning_data(uint16_t &discriminator,
                                                uint32_t &passcode) {
  nvs_handle_t handle;
  if (nvs_open(CHIP_FACTORY_NVS_NAMESPACE, NVS_READWRITE, &handle) != ESP_OK) {
    ESP_LOGE(TAG, "Failed to open NVS namespace '%s'",
             CHIP_FACTORY_NVS_NAMESPACE);
    return false;
  }

  uint32_t stored_discriminator, stored_passcode;
  bool already_provisioned =
      (nvs_get_u32(handle, NVS_KEY_DISCRIMINATOR, &stored_discriminator) ==
           ESP_OK &&
       nvs_get_u32(handle, NVS_KEY_PASSCODE, &stored_passcode) == ESP_OK);
  if (already_provisioned) {
    discriminator = (uint16_t)stored_discriminator;
    passcode = stored_passcode;
    nvs_close(handle);
    return true;
  }

  discriminator = (uint16_t)(esp_random() & 0x0FFFu);
  do {
    passcode = (esp_random() % 99999998u) + 1u;
  } while (!is_valid_passcode(passcode));

  // Generate random salt using the ESP32 hardware RNG.
  uint8_t salt[SPAKE2P_SALT_LENGTH];
  for (size_t i = 0; i < SPAKE2P_SALT_LENGTH; i += sizeof(uint32_t)) {
    uint32_t r = esp_random();
    size_t bytes = std::min(sizeof(uint32_t), SPAKE2P_SALT_LENGTH - i);
    memcpy(salt + i, &r, bytes);
  }

  // Compute the Spake2p verifier from the passcode + salt + iteration count.
  // Storing the verifier (rather than the raw passcode) means future boots
  // don't need to recompute it, and the factory partition holds a stronger
  // derived secret.
  chip::Crypto::Spake2pVerifier verifier;
  if (verifier.Generate(SPAKE2P_ITERATION_COUNT,
                        chip::ByteSpan(salt, SPAKE2P_SALT_LENGTH),
                        passcode) != CHIP_NO_ERROR) {
    ESP_LOGE(TAG, "Failed to generate Spake2p verifier");
    nvs_close(handle);
    return false;
  }
  uint8_t verifier_bytes[chip::Crypto::kSpake2p_VerifierSerialized_Length];
  chip::MutableByteSpan verifier_span(verifier_bytes, sizeof(verifier_bytes));
  if (verifier.Serialize(verifier_span) != CHIP_NO_ERROR) {
    ESP_LOGE(TAG, "Failed to serialize Spake2p verifier");
    nvs_close(handle);
    return false;
  }

  char salt_b64[BASE64_ENCODED_LEN(SPAKE2P_SALT_LENGTH) + 1];
  salt_b64[chip::Base64Encode32(salt, SPAKE2P_SALT_LENGTH, salt_b64)] = '\0';

  char verifier_b64[BASE64_ENCODED_LEN(
                        chip::Crypto::kSpake2p_VerifierSerialized_Length) +
                    1];
  verifier_b64[chip::Base64Encode32(verifier_bytes, sizeof(verifier_bytes),
                                    verifier_b64)] = '\0';

  nvs_set_u32(handle, NVS_KEY_DISCRIMINATOR, discriminator);
  nvs_set_u32(handle, NVS_KEY_PASSCODE, passcode);
  nvs_set_u32(handle, NVS_KEY_ITERATION_COUNT, SPAKE2P_ITERATION_COUNT);
  nvs_set_str(handle, NVS_KEY_SALT, salt_b64);
  nvs_set_str(handle, NVS_KEY_VERIFIER, verifier_b64);
  nvs_commit(handle);
  nvs_close(handle);

  return true;
}

#ifdef CONFIG_CUSTOM_COMMISSIONABLE_DATA_PROVIDER
// Used instead of CHIP's own provider when the YAML config has a pairing code.
// The code is never stored, so the device goes back to the one in NVS when it
// is removed from the config.
class ConfigCommissionableDataProvider
    : public chip::DeviceLayer::CommissionableDataProvider {
public:
  ConfigCommissionableDataProvider(uint16_t discriminator, uint32_t passcode)
      : discriminator_(discriminator), passcode_(passcode) {
    esp_fill_random(this->salt_, sizeof(this->salt_));
  }

  CHIP_ERROR GetSetupDiscriminator(uint16_t &discriminator) override {
    discriminator = this->discriminator_;
    return CHIP_NO_ERROR;
  }

  CHIP_ERROR GetSetupPasscode(uint32_t &passcode) override {
    passcode = this->passcode_;
    return CHIP_NO_ERROR;
  }

  CHIP_ERROR GetSpake2pIterationCount(uint32_t &iteration_count) override {
    iteration_count = SPAKE2P_ITERATION_COUNT;
    return CHIP_NO_ERROR;
  }

  CHIP_ERROR GetSpake2pSalt(chip::MutableByteSpan &salt) override {
    return chip::CopySpanToMutableSpan(chip::ByteSpan(this->salt_), salt);
  }

  // CHIP only calls this when the commissioning window opens, so generating the
  // verifier here doesn't slow down booting a commissioned device.
  CHIP_ERROR GetSpake2pVerifier(chip::MutableByteSpan &verifier,
                                size_t &verifier_length) override {
    verifier_length = chip::Crypto::kSpake2p_VerifierSerialized_Length;
    VerifyOrReturnError(verifier.size() >= verifier_length,
                        CHIP_ERROR_BUFFER_TOO_SMALL);

    chip::Crypto::Spake2pVerifier generated;
    ReturnErrorOnFailure(generated.Generate(
        SPAKE2P_ITERATION_COUNT, chip::ByteSpan(this->salt_), this->passcode_));
    return generated.Serialize(verifier);
  }

  CHIP_ERROR SetSetupDiscriminator(uint16_t) override {
    return CHIP_ERROR_NOT_IMPLEMENTED;
  }
  CHIP_ERROR SetSetupPasscode(uint32_t) override {
    return CHIP_ERROR_NOT_IMPLEMENTED;
  }

private:
  uint16_t discriminator_;
  uint32_t passcode_;
  uint8_t salt_[SPAKE2P_SALT_LENGTH];
};
#endif // CONFIG_CUSTOM_COMMISSIONABLE_DATA_PROVIDER

static void generate_codes(uint16_t discriminator, uint32_t passcode,
                           std::string &manual_pairing_code,
                           std::string &qr_code) {
  chip::SetupPayload payload;
  payload.version = 0;
  payload.vendorID = CHIP_DEVICE_CONFIG_DEVICE_VENDOR_ID;
  payload.productID = CHIP_DEVICE_CONFIG_DEVICE_PRODUCT_ID;
  payload.commissioningFlow = chip::CommissioningFlow::kStandard;
#ifdef CONFIG_ENABLE_CHIPOBLE
  payload.rendezvousInformation.SetValue(chip::RendezvousInformationFlag::kBLE);
#else
  payload.rendezvousInformation.SetValue(
      chip::RendezvousInformationFlag::kOnNetwork);
#endif // CONFIG_ENABLE_CHIPOBLE
  payload.discriminator.SetLongValue(discriminator);
  payload.setUpPINCode = passcode;

  if (chip::QRCodeSetupPayloadGenerator(payload).payloadBase38Representation(
          qr_code) != CHIP_NO_ERROR) {
    qr_code.clear();
    ESP_LOGE(TAG, "  Failed to generate QR code");
  }

  if (chip::ManualSetupPayloadGenerator(payload)
          .payloadDecimalStringRepresentation(manual_pairing_code) !=
      CHIP_NO_ERROR) {
    manual_pairing_code.clear();
    ESP_LOGE(TAG, "  Failed to generate manual pairing code");
  }
}

bool setup_pairing_code(std::string &manual_pairing_code,
                        std::string &qr_code) {
  uint16_t discriminator;
  uint32_t passcode;
  if (!load_or_generate_commissioning_data(discriminator, passcode))
    return false;

#ifdef CONFIG_CUSTOM_COMMISSIONABLE_DATA_PROVIDER
  discriminator = MATTER_DISCRIMINATOR;
  passcode = MATTER_PASSCODE;
  static ConfigCommissionableDataProvider data_provider(discriminator,
                                                        passcode);
  esp_matter::set_custom_commissionable_data_provider(&data_provider);
#endif // CONFIG_CUSTOM_COMMISSIONABLE_DATA_PROVIDER

  generate_codes(discriminator, passcode, manual_pairing_code, qr_code);
  return true;
}

std::string format_manual_pairing_code(const std::string &code) {
  if (code.length() != 11)
    return code;
  return code.substr(0, 4) + "-" + code.substr(4, 3) + "-" + code.substr(7, 4);
}

} // namespace esphome::matter

#endif // USE_MATTER
