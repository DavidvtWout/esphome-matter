#include "esphome/core/defines.h"
#ifdef USE_MATTER

#include "esphome/components/network/util.h"
#ifdef USE_OPENTHREAD
#include "esphome/components/openthread/openthread.h"
#endif // USE_OPENTHREAD
#include "esphome/core/application.h"
#include "esphome/core/log.h"
#include "matter_component.h"

#include <algorithm>
#include <cinttypes>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <esp_event.h>
#include <esp_netif.h>
#include <esp_random.h>
#include <nvs.h>
#include <string>

#include <app/server/Server.h>
#ifdef USE_OPENTHREAD
#include <app/server/Dnssd.h>
#endif // USE_OPENTHREAD
#include <crypto/CHIPCryptoPAL.h>
#if CHIP_DEVICE_CONFIG_ENABLE_THREAD
#ifdef CONFIG_ESP_MATTER_ENABLE_OPENTHREAD
#include <openthread/srp_client.h>
#include <openthread/thread.h>
#include <platform/ESP32/OpenthreadLauncher.h>
#endif // CONFIG_ESP_MATTER_ENABLE_OPENTHREAD
#include <platform/ESP32/ThreadStackManagerImpl.h>
#endif // CHIP_DEVICE_CONFIG_ENABLE_THREAD
#ifdef CONFIG_ENABLE_WIFI_STATION
#include <platform/ESP32/NetworkCommissioningDriver.h>
#endif // CONFIG_ENABLE_WIFI_STATION
#include <lib/support/Base64.h>
#include <lib/support/logging/CHIPLogging.h>
#ifdef USE_OPENTHREAD
#include <openthread/instance.h>
#include <openthread/ip6.h>
#include <openthread/thread.h>
#endif // USE_OPENTHREAD
#if defined(USE_WIFI) && defined(CONFIG_ENABLE_WIFI_STATION)
#include <platform/ConnectivityManager.h>
#endif // USE_WIFI && CONFIG_ENABLE_WIFI_STATION
#include <setup_payload/ManualSetupPayloadGenerator.h>
#include <setup_payload/QRCodeSetupPayloadGenerator.h>
#include <setup_payload/SetupPayload.h>

static const char *const TAG = "matter";
static const char *const TAG_EVENT = "matter.event";
static const char *const TAG_CHIP = "chip";

// Keys in the "chip-factory" NVS namespace, matching CHIP's ESP32Config key
// names.
static constexpr const char *NVS_NAMESPACE = "chip-factory";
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
// commissioning identity.
static bool load_or_generate_commissioning_data(uint16_t &discriminator,
                                                uint32_t &passcode) {
  nvs_handle_t handle;
  if (nvs_open(NVS_NAMESPACE, NVS_READWRITE, &handle) != ESP_OK) {
    ESP_LOGE(TAG, "Failed to open NVS namespace '%s'", NVS_NAMESPACE);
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

#ifdef MATTER_DISCRIMINATOR
  discriminator = MATTER_DISCRIMINATOR;
#else
  discriminator = (uint16_t)(esp_random() & 0x0FFFu);
#endif // MATTER_DISCRIMINATOR

#ifdef MATTER_PASSCODE
  passcode = MATTER_PASSCODE;
#else
  do {
    passcode = (esp_random() % 99999998u) + 1u;
  } while (!is_valid_passcode(passcode));
#endif // MATTER_PASSCODE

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

namespace esphome::matter {

MatterComponent *global_matter_component =
    nullptr; // NOLINT(cppcoreguidelines-avoid-non-const-global-variables)

// Replaces CHIP's own ESP32 logging. That uses printf for a part of each
// message and a tag on the stack, but ESPHome only stores a pointer to the tag
// when logging from other threads and prints it after the stack has been
// reused.
static void chip_log_callback(const char *module, uint8_t category,
                              const char *msg, va_list args) {
  char message[256];
  vsnprintf(message, sizeof(message), msg, args);
  int level;
  switch (category) {
  case chip::Logging::kLogCategory_Error:
    level = ESPHOME_LOG_LEVEL_ERROR;
    break;
  case chip::Logging::kLogCategory_Progress:
    level = ESPHOME_LOG_LEVEL_DEBUG;
    break;
  default:
    level = ESPHOME_LOG_LEVEL_VERBOSE;
    break;
  }
  esp_log_printf_(level, TAG_CHIP, __LINE__, "[%s] %s", module, message);
}

static const char *
connectivity_change_to_string(chip::DeviceLayer::ConnectivityChange change) {
  switch (change) {
  case chip::DeviceLayer::kConnectivity_NoChange:
    return "no_change";
  case chip::DeviceLayer::kConnectivity_Established:
    return "established";
  case chip::DeviceLayer::kConnectivity_Lost:
    return "lost";
  default:
    return "unknown";
  }
}

static void event_callback(const ChipDeviceEvent *event, intptr_t arg) {
  switch (event->Type) {
  case chip::DeviceLayer::DeviceEventType::kInterfaceIpAddressChanged: {
    // This event doesn't contain the address itself. That is logged by the
    // kESPSystemEvent that precedes it.
    using chip::DeviceLayer::InterfaceIpChangeType;
    const auto type = event->InterfaceIpAddressChanged.Type;
    ESP_LOGD(TAG_EVENT, "Interface IP address changed: %s",
             type == InterfaceIpChangeType::kIpV4_Assigned   ? "IPv4 assigned"
             : type == InterfaceIpChangeType::kIpV4_Lost     ? "IPv4 lost"
             : type == InterfaceIpChangeType::kIpV6_Assigned ? "IPv6 assigned"
             : type == InterfaceIpChangeType::kIpV6_Lost     ? "IPv6 lost"
                                                             : "?");
    break;
  }
  case chip::DeviceLayer::DeviceEventType::kCommissioningComplete:
    ESP_LOGI(TAG_EVENT, "Commissioning complete");
    break;
  case chip::DeviceLayer::DeviceEventType::kFailSafeTimerExpired:
    ESP_LOGW(TAG_EVENT, "Commissioning failed, fail safe timer expired");
    break;
  case chip::DeviceLayer::DeviceEventType::kCommissioningSessionStarted:
    ESP_LOGI(TAG_EVENT, "Commissioning session started");
    break;
  case chip::DeviceLayer::DeviceEventType::kCommissioningSessionStopped:
    ESP_LOGI(TAG_EVENT, "Commissioning session stopped");
    break;
  case chip::DeviceLayer::DeviceEventType::kCommissioningWindowOpened:
    ESP_LOGI(TAG_EVENT, "Commissioning window opened");
    break;
  case chip::DeviceLayer::DeviceEventType::kCommissioningWindowClosed:
    ESP_LOGI(TAG_EVENT, "Commissioning window closed");
    break;
  case chip::DeviceLayer::DeviceEventType::kFabricRemoved:
    ESP_LOGI(TAG_EVENT, "Fabric removed");
    global_matter_component->schedule_fabric_update();
    // TODO: reopen commissioning window?
    break;
  case chip::DeviceLayer::DeviceEventType::kFabricWillBeRemoved:
    ESP_LOGI(TAG_EVENT, "Fabric will be removed");
    break;
  case chip::DeviceLayer::DeviceEventType::kFabricUpdated:
    // This means a new fabric was added during commissioning. It's still
    // pending and kFabricCommitted signals that it has become permanent.
    ESP_LOGD(TAG_EVENT, "Fabric is updated");
    global_matter_component->schedule_fabric_update();
    break;
  case chip::DeviceLayer::DeviceEventType::kFabricCommitted:
    ESP_LOGI(TAG_EVENT, "Fabric is committed");
    global_matter_component->schedule_fabric_update();
    break;
  case chip::DeviceLayer::DeviceEventType::kDnssdRestartNeeded:
    ESP_LOGD(TAG_EVENT, "DNS-SD restart needed");
    break;
  case chip::DeviceLayer::DeviceEventType::kBindingsChangedViaCluster:
    ESP_LOGI(TAG_EVENT, "Bindings updated");
    break;
  case chip::DeviceLayer::DeviceEventType::kServerReady:
    ESP_LOGI(TAG_EVENT, "Matter Server ready!");
    break;
  case chip::DeviceLayer::DeviceEventType::kSecureSessionEstablished: {
    const auto &s = event->SecureSessionEstablished;
    ESP_LOGI(TAG_EVENT,
             "Secure session established: %s node=0x%016" PRIx64
             " fabric=%u session=%u",
             s.SecureSessionType == 2   ? "CASE"
             : s.SecureSessionType == 1 ? "PASE"
                                        : "?",
             s.PeerNodeId, s.FabricIndex, s.LocalSessionId);
    break;
  }
  case chip::DeviceLayer::DeviceEventType::kWiFiConnectivityChange: // 0x8000
    ESP_LOGD(
        TAG_EVENT, "WiFiConnectivityChange: %s",
        connectivity_change_to_string(event->WiFiConnectivityChange.Result));
    break;
  case chip::DeviceLayer::DeviceEventType::
      kThreadConnectivityChange: { // 0x8001
    switch (event->ThreadConnectivityChange.Result) {
    case chip::DeviceLayer::kConnectivity_Established:
      ESP_LOGI(TAG_EVENT, "ThreadConnectivityChange: established");
      break;
    case chip::DeviceLayer::kConnectivity_Lost:
      ESP_LOGW(TAG_EVENT, "ThreadConnectivityChange: lost");
      break;
    case chip::DeviceLayer::kConnectivity_NoChange:
      ESP_LOGV(TAG_EVENT, "ThreadConnectivityChange: no_change");
      break;
    default:
      ESP_LOGV(TAG_EVENT, "ThreadConnectivityChange: unknown (%d)",
               static_cast<int>(event->ThreadConnectivityChange.Result));
      break;
    }
    break;
  }
  case chip::DeviceLayer::DeviceEventType::
      kInternetConnectivityChange: // 0x8002
    ESP_LOGD(
        TAG_EVENT, "InternetConnectivityChange: IPv4 %s, IPv6 %s",
        connectivity_change_to_string(event->InternetConnectivityChange.IPv4),
        connectivity_change_to_string(event->InternetConnectivityChange.IPv6));
    break;
  case chip::DeviceLayer::DeviceEventType::
      kCHIPoBLEConnectionEstablished: // 0x8006
    ESP_LOGD(TAG_EVENT, "BLE connection established");
    break;
  case chip::DeviceLayer::DeviceEventType::kCHIPoBLEConnectionClosed: // 0x8007
    ESP_LOGD(TAG_EVENT, "BLE connection closed");
    break;
  case chip::DeviceLayer::DeviceEventType::kThreadStateChange: { // 0x800B
#ifdef USE_OPENTHREAD
    const auto &thread_state = event->ThreadStateChange;
    if (thread_state.RoleChanged) {
      auto lock = esphome::openthread::InstanceLock::try_acquire(1000);
      if (lock) {
        const otDeviceRole role = otThreadGetDeviceRole(lock.get_instance());
        ESP_LOGD(TAG_EVENT, "Thread role changed to %s",
                 otThreadDeviceRoleToString(role));
      } else {
        ESP_LOGW(TAG_EVENT, "Thread role changed; unable to acquire instance");
      }
    }
    if (thread_state.NetDataChanged)
      ESP_LOGV(TAG_EVENT, "Thread network data changed");
    if (thread_state.ChildNodesChanged)
      ESP_LOGV(TAG_EVENT, "Thread child nodes changed");
    if (thread_state.AddressChanged) {
      ESP_LOGD(TAG_EVENT, "Thread address(es) changed");
      auto lock = esphome::openthread::InstanceLock::try_acquire(1000);
      if (lock) {
        otInstance *instance = lock.get_instance();
        for (const otNetifAddress *addr = otIp6GetUnicastAddresses(instance);
             addr != nullptr; addr = addr->mNext) {
          char address[OT_IP6_ADDRESS_STRING_SIZE];
          otIp6AddressToString(&addr->mAddress, address, sizeof(address));
          if (addr->mValid)
            ESP_LOGD(TAG_EVENT, "  address %s/%u rloc=%s", address,
                     static_cast<unsigned>(addr->mPrefixLength),
                     YESNO(addr->mRloc));
          else
            ESP_LOGW(TAG_EVENT, "  [INVALID] address %s/%u rloc=%s", address,
                     static_cast<unsigned>(addr->mPrefixLength),
                     YESNO(addr->mRloc));
        }
      } else {
        ESP_LOGW(TAG_EVENT,
                 "ThreadStateChange: address list unavailable; failed to "
                 "acquire OpenThread lock");
      }
    }
    if (!thread_state.RoleChanged && !thread_state.AddressChanged &&
        !thread_state.NetDataChanged && !thread_state.ChildNodesChanged)
      ESP_LOGV(TAG_EVENT, "ThreadStateChange: flags=0x%08" PRIx32,
               thread_state.OpenThread.Flags);
#endif // USE_OPENTHREAD
    break;
  }
  case chip::DeviceLayer::DeviceEventType::
      kCHIPoBLEAdvertisingChange: { // 0x800D
    const auto result = event->CHIPoBLEAdvertisingChange.Result;
    if (result == chip::DeviceLayer::kActivity_Started)
      ESP_LOGI(TAG_EVENT, "BLE advertising started");
    else if (result == chip::DeviceLayer::kActivity_Stopped)
      ESP_LOGI(TAG_EVENT, "BLE advertising stopped");
    break;
  }
  case chip::DeviceLayer::DeviceEventType::kOperationalNetworkEnabled: // 0x8011
    // Posted when the ConnectNetwork command from the commissioner succeeds.
    ESP_LOGD(TAG_EVENT, "Operational network enabled");
    break;
  case chip::DeviceLayer::DeviceEventType::kDnssdInitialized: // 0x8012
    ESP_LOGD(TAG_EVENT, "DnssdInitialized");
    break;
  case chip::DeviceLayer::DeviceEventType::kBLEDeinitialized: // 0x8017
    ESP_LOGD(TAG_EVENT, "BLE deinitialized");
    break;
  case chip::DeviceLayer::DeviceEventType::kESPSystemEvent: { // 0xC000
    // Wraps all WIFI_EVENT and IP_EVENT events from ESP-IDF.
    const auto &esp_event = event->Platform.ESPSystemEvent;
    if (esp_event.Base == IP_EVENT && esp_event.Id == IP_EVENT_STA_GOT_IP) {
      const auto &got_ip = esp_event.Data.IpGotIp;
      ESP_LOGD(TAG_EVENT, "Got IPv4 address " IPSTR " on %s",
               IP2STR(&got_ip.ip_info.ip),
               esp_netif_get_ifkey(got_ip.esp_netif));
    } else if (esp_event.Base == IP_EVENT && esp_event.Id == IP_EVENT_GOT_IP6) {
      const auto &got_ip = esp_event.Data.IpGotIp6;
      ESP_LOGD(TAG_EVENT, "Got IPv6 address " IPV6STR " on %s",
               IPV62STR(got_ip.ip6_info.ip),
               esp_netif_get_ifkey(got_ip.esp_netif));
    } else {
      // IP_EVENT_ETH_GOT_IP also ends up here because CHIP doesn't copy its
      // payload, so the address and esp_netif pointer are not set.
      ESP_LOGV(TAG_EVENT, "ESPSystemEvent: %s %" PRId32, esp_event.Base,
               esp_event.Id);
    }
    break;
  }
  default:
    ESP_LOGV(TAG_EVENT, "0x%04X", event->Type);
    break;
  }
}

#ifdef USE_OPENTHREAD
// Tell connectedhomeip when Thread connects, disconnects or changes role. Call
// this after starting Matter, because connectedhomeip can't receive events
// before that.
static void forward_thread_state_changes() {
  auto lock = esphome::openthread::InstanceLock::try_acquire(1000);
  if (!lock) {
    ESP_LOGE(TAG, "Failed to lock OpenThread to forward its state changes");
    return;
  }
  otInstance *instance = lock.get_instance();

  // OpenThread supports 3 of these callbacks on ESP-IDF. ESP-IDF and ESPHome
  // both use one, so this is the last one.
  otError error = otSetStateChangedCallback(
      instance,
      chip::DeviceLayer::ThreadStackManagerImpl::OnOpenThreadStateChange,
      nullptr);
  if (error != OT_ERROR_NONE) {
    ESP_LOGE(TAG, "Failed to forward OpenThread state changes: %s",
             otThreadErrorToString(error));
    return;
  }

  // Thread may have connected before the callback was registered.
  if (otThreadGetDeviceRole(instance) >= OT_DEVICE_ROLE_CHILD) {
    chip::DeviceLayer::ThreadStackManagerImpl::OnOpenThreadStateChange(
        OT_CHANGED_THREAD_ROLE, nullptr);
  }
}
#endif // USE_OPENTHREAD

#if CHIP_DEVICE_CONFIG_ENABLE_THREAD &&                                        \
    defined(CONFIG_ESP_MATTER_ENABLE_OPENTHREAD)
// Use the ESPHome name as SRP host name, just like ESPHome's openthread
// component does. connectedhomeip would otherwise use Thread's extended
// address, which is random and changes after a factory reset.
// This requires the connectedhomeip fork: upstream replaces a host name that
// the application has set.
static void set_srp_host_name() {
  // OpenThread keeps this pointer. The name of the app is never freed.
  const char *name = esphome::App.get_name().c_str();
  otError error = OT_ERROR_NONE;

  auto &thread = chip::DeviceLayer::ThreadStackMgrImpl();
  thread.LockThreadStack();
  otInstance *instance = thread.OTInstance();
  if (otSrpClientGetHostInfo(instance)->mName != name) {
    error = otSrpClientSetHostName(instance, name);
    if (error == OT_ERROR_NONE)
      error = otSrpClientEnableAutoHostAddress(instance);
  }
  thread.UnlockThreadStack();

  if (error != OT_ERROR_NONE)
    ESP_LOGW(TAG, "Failed to set the SRP host name to %s: %s", name,
             otThreadErrorToString(error));
}

// Runs on the Matter task. Schedule this after starting Matter, so it runs
// after connectedhomeip has added its own event handler. Handlers that were
// added last run first, so this one then sets the name before connectedhomeip
// publishes its services.
static void setup_srp_host_name(intptr_t) {
  // connectedhomeip sends this event when an SRP server is found, and again
  // after it has removed the host. That happens when commissioning fails or
  // when the device moves to another Thread network.
  CHIP_ERROR error = chip::DeviceLayer::PlatformMgr().AddEventHandler(
      [](const ChipDeviceEvent *event, intptr_t) {
        if (event->Type ==
            chip::DeviceLayer::DeviceEventType::kDnssdInitialized)
          set_srp_host_name();
      },
      0);
  if (error != CHIP_NO_ERROR)
    ESP_LOGE(TAG, "Failed to add SRP event handler: %" CHIP_ERROR_FORMAT,
             error.Format());

  // If a server was already found, connectedhomeip may have set its own name.
  // That can still be replaced until OpenThread registers it.
  auto &thread = chip::DeviceLayer::ThreadStackMgrImpl();
  thread.LockThreadStack();
  const bool server_found = otSrpClientIsRunning(thread.OTInstance());
  thread.UnlockThreadStack();
  if (server_found)
    set_srp_host_name();
}

// Runs on the Matter task, just before a factory reset erases the SRP key. The
// border router would otherwise refuse the same host name with a new key until
// the old registration expires, which can take two weeks.
static void unregister_srp_host(intptr_t) {
  auto &thread = chip::DeviceLayer::ThreadStackMgrImpl();
  if (!thread.IsThreadProvisioned())
    return;

  // The host may still be registered from before a reboot. OpenThread can only
  // remove it when the name is set.
  set_srp_host_name();

  // Don't use connectedhomeip's ClearAllSrpHostAndServices(). It does nothing
  // if an earlier call, e.g. after a failed commissioning, was never confirmed.
  thread.LockThreadStack();
  otInstance *instance = thread.OTInstance();
  otError error = otSrpClientRemoveHostAndServices(instance, true, true);
  thread.UnlockThreadStack();

  // Same timeout as connectedhomeip uses when it removes the host.
  static constexpr uint32_t TIMEOUT_MS = 2000;
  const uint32_t start = esphome::millis();
  bool removed = false;
  while (error == OT_ERROR_NONE && !removed &&
         esphome::millis() - start < TIMEOUT_MS) {
    esphome::delay(20);
    thread.LockThreadStack();
    removed = otSrpClientGetHostInfo(instance)->mState ==
              OT_SRP_CLIENT_ITEM_STATE_REMOVED;
    thread.UnlockThreadStack();
  }

  if (removed) {
    ESP_LOGI(TAG, "Unregistered from the SRP server");
  } else {
    ESP_LOGW(TAG,
             "Failed to unregister from the SRP server. The border router may "
             "refuse this device until the old registration expires");
  }

  // connectedhomeip publishes its services again after a removal. Without
  // Thread, that can't reach the border router anymore.
  CHIP_ERROR disable_error = thread.SetThreadEnabled(false);
  if (disable_error != CHIP_NO_ERROR)
    ESP_LOGW(TAG, "Failed to disable Thread: %" CHIP_ERROR_FORMAT,
             disable_error.Format());
}
#endif // CHIP_DEVICE_CONFIG_ENABLE_THREAD &&
       // CONFIG_ESP_MATTER_ENABLE_OPENTHREAD

void MatterComponent::setup() {
  global_matter_component = this;
  chip::Logging::SetLogRedirectCallback(chip_log_callback);

  uint16_t discriminator;
  uint32_t passcode;
  if (!load_or_generate_commissioning_data(discriminator, passcode)) {
    this->mark_failed();
    return;
  }
  this->discriminator_ = discriminator;
  this->passcode_ = passcode;
  this->generate_commissioning_codes_();

#ifdef USE_TEXT_SENSOR
  this->publish_commissioning_code_sensors_();
#endif

  // Always update device-name so it stays in sync if the ESPHome device name
  // changes. This is the DN TXT record in _matterc._udp — what controllers show
  // in their UI.
  {
    nvs_handle_t h;
    if (nvs_open(NVS_NAMESPACE, NVS_READWRITE, &h) == ESP_OK) {
      nvs_set_str(h, "device-name", App.get_name().c_str());
      nvs_commit(h);
      nvs_close(h);
    }
  }

  esp_matter::node::config_t node_config;
  esp_matter::node_t *node = esp_matter::node::create(
      &node_config, endpoint_attribute_update_cb, nullptr);
  if (node == nullptr) {
    ESP_LOGE(TAG, "Failed to create Matter node");
    this->mark_failed();
    return;
  }

  if (!this->create_endpoints_(node)) {
    this->mark_failed();
    return;
  }

#ifdef USE_OPENTHREAD
  // ESPHome owns the OpenThread task/stack. connectedhomeip still needs its
  // ThreadStackManager bound to that existing instance for DNS-SD, Thread
  // diagnostics and other Thread helpers. Attaching replaces ESPHome's SRP
  // client callbacks, so it must happen after ESPHome's SRP setup.
  // This requires the connectedhomeip fork: upstream can't attach to an
  // existing OpenThread instance.
  if (chip::DeviceLayer::ThreadStackMgrImpl()._AttachToThreadStack() !=
      CHIP_NO_ERROR) {
    ESP_LOGE(TAG, "Failed to attach ESPHome OpenThread stack to "
                  "connectedhomeip ThreadStackManager");
    this->mark_failed();
    return;
  }
#endif // USE_OPENTHREAD

#if defined(USE_WIFI) && defined(CONFIG_ENABLE_WIFI_STATION)
  // ESPHome owns the Wi-Fi connection. This must be set before Matter starts,
  // otherwise connectedhomeip tries to manage the connection itself.
  // This requires the connectedhomeip fork: upstream's InitWiFi() resets the
  // mode, without any error.
  CHIP_ERROR wifi_error =
      chip::DeviceLayer::ConnectivityMgr().SetWiFiStationMode(
          chip::DeviceLayer::ConnectivityManager::
              kWiFiStationMode_ApplicationControlled);
  if (wifi_error != CHIP_NO_ERROR) {
    ESP_LOGE(TAG,
             "Failed to set Wi-Fi station mode to application-controlled: "
             "%" CHIP_ERROR_FORMAT,
             wifi_error.Format());
    this->mark_failed();
    return;
  }
#endif // USE_WIFI && CONFIG_ENABLE_WIFI_STATION

#if CHIP_DEVICE_CONFIG_ENABLE_THREAD &&                                        \
    defined(CONFIG_ESP_MATTER_ENABLE_OPENTHREAD)
  // Without ESPHome's openthread component, connectedhomeip starts OpenThread
  // itself and needs to know which radio and NVS partition to use.
  esp_openthread_platform_config_t thread_config = {};
  thread_config.radio_config.radio_mode = RADIO_MODE_NATIVE;
  thread_config.host_config.host_connection_mode = HOST_CONNECTION_MODE_NONE;
  // Same partition as ESPHome's openthread component, so the Thread network
  // survives switching between the two.
  thread_config.port_config.storage_partition_name = "nvs";
  thread_config.port_config.netif_queue_size = 10;
  thread_config.port_config.task_queue_size = 10;
  if (set_openthread_platform_config(&thread_config) != ESP_OK) {
    ESP_LOGE(TAG, "Failed to configure OpenThread");
    this->mark_failed();
    return;
  }
#endif // CHIP_DEVICE_CONFIG_ENABLE_THREAD &&
       // CONFIG_ESP_MATTER_ENABLE_OPENTHREAD

  /* Matter start */
  esp_err_t err = esp_matter::start(event_callback);
  if (err != ESP_OK) {
    ESP_LOGE(TAG, "Failed to start Matter: %s", esp_err_to_name(err));
    this->mark_failed();
    return;
  } else {
    ESP_LOGD(TAG, "Matter started successfully");
  }

#ifdef USE_OPENTHREAD
  // ESPHome owns Thread, so CONFIG_ESP_MATTER_ENABLE_OPENTHREAD is disabled.
  // esp_matter::start() consequently skips advertising existing fabrics.
  // Start the advertiser on the Matter task after its server is initialized;
  // connectedhomeip adds these services to the SRP host that ESPHome has set
  // up.
  CHIP_ERROR advertising_error = chip::DeviceLayer::PlatformMgr().ScheduleWork(
      [](intptr_t) { chip::app::DnssdServer::Instance().StartServer(); }, 0);
  if (advertising_error != CHIP_NO_ERROR) {
    ESP_LOGE(TAG,
             "Failed to schedule Thread Matter service advertising: "
             "0x%08" PRIx32,
             static_cast<uint32_t>(advertising_error.AsInteger()));
  } else {
    ESP_LOGD(TAG, "Scheduled Thread Matter operational advertisement");
  }

  forward_thread_state_changes();
#endif // USE_OPENTHREAD

#if CHIP_DEVICE_CONFIG_ENABLE_THREAD &&                                        \
    defined(CONFIG_ESP_MATTER_ENABLE_OPENTHREAD)
  CHIP_ERROR host_name_error =
      chip::DeviceLayer::PlatformMgr().ScheduleWork(setup_srp_host_name, 0);
  if (host_name_error != CHIP_NO_ERROR) {
    ESP_LOGE(
        TAG,
        "Failed to schedule setting the SRP host name: %" CHIP_ERROR_FORMAT,
        host_name_error.Format());
  }
#endif // CHIP_DEVICE_CONFIG_ENABLE_THREAD &&
       // CONFIG_ESP_MATTER_ENABLE_OPENTHREAD

  replay_attribute_triggers(this);
  this->initialize_endpoint_mappings_();
#ifdef USE_TEXT_SENSOR
  this->publish_fabric_sensors_();
#endif
}

void MatterComponent::factory_reset() {
  ESP_LOGW(TAG, "Matter factory reset. Erasing Matter data and rebooting");

#ifndef USE_OPENTHREAD
  // This also erases the network credentials that a controller provided during
  // BLE commissioning. That's required, because CHIP refuses to be commissioned
  // to another network while one is stored.
  if (!this->is_failed()) {
    // esp-matter restarts the device itself, without running these hooks.
    App.run_safe_shutdown_hooks();

    // esp-matter schedules the reset in two steps: first it removes the
    // fabrics, which then schedules erasing the data. Nothing runs while the
    // Matter stack is locked, so unregister_srp_host() always ends up between
    // those steps.
    chip::DeviceLayer::PlatformMgr().LockChipStack();
    esp_matter::factory_reset();
#if CHIP_DEVICE_CONFIG_ENABLE_THREAD &&                                        \
    defined(CONFIG_ESP_MATTER_ENABLE_OPENTHREAD)
    CHIP_ERROR error =
        chip::DeviceLayer::PlatformMgr().ScheduleWork(unregister_srp_host, 0);
    if (error != CHIP_NO_ERROR) {
      ESP_LOGE(TAG,
               "Failed to schedule SRP unregistration: %" CHIP_ERROR_FORMAT,
               error.Format());
    }
#endif // CHIP_DEVICE_CONFIG_ENABLE_THREAD &&
       // CONFIG_ESP_MATTER_ENABLE_OPENTHREAD
    chip::DeviceLayer::PlatformMgr().UnlockChipStack();
    return;
  }
#endif // USE_OPENTHREAD

  // With ESPHome's openthread, esp_matter::factory_reset() would also erase its
  // dataset and SRP key. The border router can refuse the same hostname with a
  // new key until the old registration expires. This is also the fallback for
  // when Matter failed to start, because esp-matter needs a running CHIP stack.
  //
  // esp_matter_kvs contains the non-volatile attributes, such as StartUpOnOff.
  for (const char *ns :
       {"chip-config", "chip-counters", "CHIP_KVS", "esp_matter_kvs"}) {
    nvs_handle_t h;
    if (nvs_open(ns, NVS_READWRITE, &h) == ESP_OK) {
      nvs_erase_all(h);
      nvs_commit(h);
      nvs_close(h);
    }
  }
  App.safe_reboot();
}

void MatterComponent::generate_commissioning_codes_() {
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
  payload.discriminator.SetLongValue(this->discriminator_);
  payload.setUpPINCode = this->passcode_;

  if (chip::QRCodeSetupPayloadGenerator(payload).payloadBase38Representation(
          this->qr_code_) != CHIP_NO_ERROR) {
    this->qr_code_.clear();
    ESP_LOGE(TAG, "  Failed to generate QR code");
  }

  if (chip::ManualSetupPayloadGenerator(payload)
          .payloadDecimalStringRepresentation(this->manual_pairing_code_) !=
      CHIP_NO_ERROR) {
    this->manual_pairing_code_.clear();
    ESP_LOGE(TAG, "  Failed to generate manual pairing code");
  }
}

// The caller must hold the CHIP stack lock.
static void log_fabrics() {
  const auto &fabric_table = chip::Server::GetInstance().GetFabricTable();
  if (fabric_table.FabricCount() == 0) {
    ESP_LOGCONFIG(TAG, "  Fabrics: none");
  } else {
    ESP_LOGCONFIG(TAG, "  Fabrics:");
    for (const auto &fabric : fabric_table) {
      char label[chip::kFabricLabelMaxLengthInBytes + 1] = {0};
      auto label_span = fabric.GetFabricLabel();
      memcpy(label, label_span.data(),
             std::min(label_span.size(), sizeof(label) - 1));
      uint64_t compressed_fabric_id = fabric.GetCompressedFabricId();
      uint64_t node_id = fabric.GetNodeId();
      ESP_LOGCONFIG(
          TAG,
          "    [%u] CompressedFabricId: 0x%08" PRIx32 "%08" PRIx32
          ", NodeId: 0x%08" PRIx32 "%08" PRIx32 " (%" PRIu64 ")"
          ", VendorId: 0x%04x%s%s",
          fabric.GetFabricIndex(), (uint32_t)(compressed_fabric_id >> 32),
          (uint32_t)(compressed_fabric_id), (uint32_t)(node_id >> 32),
          (uint32_t)(node_id), node_id, (uint16_t)fabric.GetVendorId(),
          label[0] ? ", Label: " : "", label);
    }
  }
}

void MatterComponent::schedule_fabric_update() {
  // Log from the main loop because the log buffer for other tasks is too small
  // for a list of several fabrics.
  this->defer([this]() {
    chip::DeviceLayer::PlatformMgr().LockChipStack();
    log_fabrics();
    chip::DeviceLayer::PlatformMgr().UnlockChipStack();
#ifdef USE_TEXT_SENSOR
    this->publish_fabric_sensors_();
#endif
  });
}

void MatterComponent::dump_config() {
  ESP_LOGCONFIG(TAG, "Matter:");
  if (this->is_failed()) {
    ESP_LOGE(TAG, "  Failed to initialize!");
    return;
  }

  if (!this->qr_code_.empty()) {
    ESP_LOGCONFIG(TAG, "  SetupQRCode: %s", this->qr_code_.c_str());
    ESP_LOGCONFIG(
        TAG,
        "  QR URL: "
        "https://project-chip.github.io/connectedhomeip/qrcode.html?data=%s",
        this->qr_code_.c_str());
  }
  if (!this->manual_pairing_code_.empty()) {
    ESP_LOGCONFIG(
        TAG, "  Manual pairing code: %s",
        format_manual_pairing_code(this->manual_pairing_code_).c_str());
  }

  chip::DeviceLayer::PlatformMgr().LockChipStack();
  auto &server = chip::Server::GetInstance();
  ESP_LOGCONFIG(
      TAG, "  Commissioning window: %s",
      server.GetCommissioningWindowManager().IsCommissioningWindowOpen()
          ? "open"
          : "closed");
  log_fabrics();

  // Don't log the network key, PSKc or Wi-Fi password.
#if CHIP_DEVICE_CONFIG_ENABLE_THREAD
  // Also useful when ESPHome owns OpenThread, because a stored dataset takes
  // precedence over the one in the YAML config.
  chip::Thread::OperationalDataset dataset;
  if (chip::DeviceLayer::ThreadStackMgr().GetThreadProvision(dataset) ==
      CHIP_NO_ERROR) {
    char network_name[chip::Thread::kSizeNetworkName + 1] = {0};
    uint16_t channel = 0;
    uint16_t pan_id = 0;
    uint64_t ext_pan_id = 0;
    (void)dataset.GetNetworkName(network_name);
    (void)dataset.GetChannel(channel);
    (void)dataset.GetPanId(pan_id);
    (void)dataset.GetExtendedPanId(ext_pan_id);
    ESP_LOGCONFIG(TAG,
                  "  Thread network: %s, Channel: %u, PanId: 0x%04x"
                  ", ExtPanId: 0x%08" PRIx32 "%08" PRIx32,
                  network_name, channel, pan_id, (uint32_t)(ext_pan_id >> 32),
                  (uint32_t)(ext_pan_id));
  } else {
    ESP_LOGCONFIG(TAG, "  Thread network: none");
  }
#endif // CHIP_DEVICE_CONFIG_ENABLE_THREAD
#ifdef CONFIG_ENABLE_WIFI_STATION
  // Usually "none" when ESPHome owns Wi-Fi, but it shows ESPHome's network if
  // that was already configured when Matter started (e.g. with fast_connect).
  chip::DeviceLayer::NetworkCommissioning::Network wifi_network;
  auto *wifi_networks =
      chip::DeviceLayer::NetworkCommissioning::ESPWiFiDriver::GetInstance()
          .GetNetworks();
  if (wifi_networks->Next(wifi_network)) {
    ESP_LOGCONFIG(TAG, "  Wi-Fi network: %.*s", (int)wifi_network.networkIDLen,
                  (const char *)wifi_network.networkID);
  } else {
    ESP_LOGCONFIG(TAG, "  Wi-Fi network: none");
  }
  wifi_networks->Release();
#endif // CONFIG_ENABLE_WIFI_STATION
  chip::DeviceLayer::PlatformMgr().UnlockChipStack();
}

} // namespace esphome::matter

#endif // USE_MATTER
