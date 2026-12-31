#include "esphome/core/defines.h"
#ifdef USE_MATTER

#include "esphome/components/network/util.h"
#ifdef USE_OPENTHREAD
#include "esphome/components/openthread/openthread.h"
#endif  // USE_OPENTHREAD
#include "commissioning/ble_thread.h"
#include "commissioning/pairing_code.h"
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
#include <nvs.h>
#include <string>

#include <app/server/Server.h>
#ifdef USE_OPENTHREAD
#include <app/server/Dnssd.h>
#endif  // USE_OPENTHREAD
#if CHIP_DEVICE_CONFIG_ENABLE_THREAD
#include <platform/ESP32/ThreadStackManagerImpl.h>
#endif  // CHIP_DEVICE_CONFIG_ENABLE_THREAD
#ifdef CONFIG_ENABLE_WIFI_STATION
#include <platform/ESP32/NetworkCommissioningDriver.h>
#endif  // CONFIG_ENABLE_WIFI_STATION
#include <lib/support/logging/CHIPLogging.h>
#ifdef USE_OPENTHREAD
#include <openthread/instance.h>
#include <openthread/ip6.h>
#include <openthread/thread.h>
#endif  // USE_OPENTHREAD
#if defined(USE_WIFI) && defined(CONFIG_ENABLE_WIFI_STATION)
#include <platform/ConnectivityManager.h>
#endif  // USE_WIFI && CONFIG_ENABLE_WIFI_STATION

static const char *const TAG = "matter";
static const char *const TAG_EVENT = "matter.event";
static const char *const TAG_CHIP = "chip";

namespace esphome::matter {

MatterComponent *global_matter_component = nullptr;  // NOLINT(cppcoreguidelines-avoid-non-const-global-variables)

// Replaces CHIP's own ESP32 logging. That uses printf for a part of each
// message and a tag on the stack, but ESPHome only stores a pointer to the tag
// when logging from other threads and prints it after the stack has been
// reused.
static void chip_log_callback(const char *module, uint8_t category, const char *msg, va_list args) {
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

static const char *connectivity_change_to_string(chip::DeviceLayer::ConnectivityChange change) {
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
      global_matter_component->schedule_commissioning_window_update();
      break;
    case chip::DeviceLayer::DeviceEventType::kCommissioningWindowClosed:
      ESP_LOGI(TAG_EVENT, "Commissioning window closed");
      global_matter_component->schedule_commissioning_window_update();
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
      ESP_LOGI(TAG_EVENT, "Secure session established: %s node=0x%016" PRIx64 " fabric=%u session=%u",
               s.SecureSessionType == 2   ? "CASE"
               : s.SecureSessionType == 1 ? "PASE"
                                          : "?",
               s.PeerNodeId, s.FabricIndex, s.LocalSessionId);
      break;
    }
    case chip::DeviceLayer::DeviceEventType::kWiFiConnectivityChange:  // 0x8000
      ESP_LOGD(TAG_EVENT, "WiFiConnectivityChange: %s",
               connectivity_change_to_string(event->WiFiConnectivityChange.Result));
      break;
    case chip::DeviceLayer::DeviceEventType::kThreadConnectivityChange: {  // 0x8001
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
    case chip::DeviceLayer::DeviceEventType::kInternetConnectivityChange:  // 0x8002
      ESP_LOGD(TAG_EVENT, "InternetConnectivityChange: IPv4 %s, IPv6 %s",
               connectivity_change_to_string(event->InternetConnectivityChange.IPv4),
               connectivity_change_to_string(event->InternetConnectivityChange.IPv6));
      break;
    case chip::DeviceLayer::DeviceEventType::kCHIPoBLEConnectionEstablished:  // 0x8006
      ESP_LOGD(TAG_EVENT, "BLE connection established");
      break;
    case chip::DeviceLayer::DeviceEventType::kCHIPoBLEConnectionClosed:  // 0x8007
      ESP_LOGD(TAG_EVENT, "BLE connection closed");
      break;
    case chip::DeviceLayer::DeviceEventType::kThreadStateChange: {  // 0x800B
#ifdef USE_OPENTHREAD
      const auto &thread_state = event->ThreadStateChange;
      if (thread_state.RoleChanged) {
        auto lock = esphome::openthread::InstanceLock::try_acquire(1000);
        if (lock) {
          const otDeviceRole role = otThreadGetDeviceRole(lock.get_instance());
          ESP_LOGD(TAG_EVENT, "Thread role changed to %s", otThreadDeviceRoleToString(role));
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
          for (const otNetifAddress *addr = otIp6GetUnicastAddresses(instance); addr != nullptr; addr = addr->mNext) {
            char address[OT_IP6_ADDRESS_STRING_SIZE];
            otIp6AddressToString(&addr->mAddress, address, sizeof(address));
            if (addr->mValid)
              ESP_LOGD(TAG_EVENT, "  address %s/%u rloc=%s", address, static_cast<unsigned>(addr->mPrefixLength),
                       YESNO(addr->mRloc));
            else
              ESP_LOGW(TAG_EVENT, "  [INVALID] address %s/%u rloc=%s", address,
                       static_cast<unsigned>(addr->mPrefixLength), YESNO(addr->mRloc));
          }
        } else {
          ESP_LOGW(TAG_EVENT, "ThreadStateChange: address list unavailable; failed to "
                              "acquire OpenThread lock");
        }
      }
      if (!thread_state.RoleChanged && !thread_state.AddressChanged && !thread_state.NetDataChanged &&
          !thread_state.ChildNodesChanged)
        ESP_LOGV(TAG_EVENT, "ThreadStateChange: flags=0x%08" PRIx32, thread_state.OpenThread.Flags);
#endif  // USE_OPENTHREAD
      break;
    }
    case chip::DeviceLayer::DeviceEventType::kCHIPoBLEAdvertisingChange: {  // 0x800D
      const auto result = event->CHIPoBLEAdvertisingChange.Result;
      if (result == chip::DeviceLayer::kActivity_Started)
        ESP_LOGI(TAG_EVENT, "BLE advertising started");
      else if (result == chip::DeviceLayer::kActivity_Stopped)
        ESP_LOGI(TAG_EVENT, "BLE advertising stopped");
      break;
    }
    case chip::DeviceLayer::DeviceEventType::kOperationalNetworkEnabled:  // 0x8011
      // Posted when the ConnectNetwork command from the commissioner succeeds.
      ESP_LOGD(TAG_EVENT, "Operational network enabled");
      break;
    case chip::DeviceLayer::DeviceEventType::kDnssdInitialized:  // 0x8012
      ESP_LOGD(TAG_EVENT, "DnssdInitialized");
      break;
    case chip::DeviceLayer::DeviceEventType::kBLEDeinitialized:  // 0x8017
      ESP_LOGD(TAG_EVENT, "BLE deinitialized");
      break;
    case chip::DeviceLayer::DeviceEventType::kESPSystemEvent: {  // 0xC000
      // Wraps all WIFI_EVENT and IP_EVENT events from ESP-IDF.
      const auto &esp_event = event->Platform.ESPSystemEvent;
      if (esp_event.Base == IP_EVENT && esp_event.Id == IP_EVENT_STA_GOT_IP) {
        const auto &got_ip = esp_event.Data.IpGotIp;
        ESP_LOGD(TAG_EVENT, "Got IPv4 address " IPSTR " on %s", IP2STR(&got_ip.ip_info.ip),
                 esp_netif_get_ifkey(got_ip.esp_netif));
      } else if (esp_event.Base == IP_EVENT && esp_event.Id == IP_EVENT_GOT_IP6) {
        const auto &got_ip = esp_event.Data.IpGotIp6;
        ESP_LOGD(TAG_EVENT, "Got IPv6 address " IPV6STR " on %s", IPV62STR(got_ip.ip6_info.ip),
                 esp_netif_get_ifkey(got_ip.esp_netif));
      } else {
        // IP_EVENT_ETH_GOT_IP also ends up here because CHIP doesn't copy its
        // payload, so the address and esp_netif pointer are not set.
        ESP_LOGV(TAG_EVENT, "ESPSystemEvent: %s %" PRId32, esp_event.Base, esp_event.Id);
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
  otError error =
      otSetStateChangedCallback(instance, chip::DeviceLayer::ThreadStackManagerImpl::OnOpenThreadStateChange, nullptr);
  if (error != OT_ERROR_NONE) {
    ESP_LOGE(TAG, "Failed to forward OpenThread state changes: %s", otThreadErrorToString(error));
    return;
  }

  // Thread may have connected before the callback was registered.
  if (otThreadGetDeviceRole(instance) >= OT_DEVICE_ROLE_CHILD) {
    chip::DeviceLayer::ThreadStackManagerImpl::OnOpenThreadStateChange(OT_CHANGED_THREAD_ROLE, nullptr);
  }
}
#endif  // USE_OPENTHREAD

void MatterComponent::setup() {
  global_matter_component = this;
  chip::Logging::SetLogRedirectCallback(chip_log_callback);

  if (!setup_pairing_code(this->manual_pairing_code_, this->qr_code_)) {
    this->mark_failed();
    return;
  }

#ifdef USE_TEXT_SENSOR
  this->publish_commissioning_code_sensors_();
#endif

  // Always update device-name so it stays in sync if the ESPHome device name
  // changes. This is the DN TXT record in _matterc._udp — what controllers show
  // in their UI.
  {
    nvs_handle_t h;
    if (nvs_open(CHIP_FACTORY_NVS_NAMESPACE, NVS_READWRITE, &h) == ESP_OK) {
      nvs_set_str(h, "device-name", App.get_name().c_str());
      nvs_commit(h);
      nvs_close(h);
    }
  }

  esp_matter::node::config_t node_config;
  esp_matter::node_t *node = esp_matter::node::create(&node_config, endpoint_attribute_update_cb, nullptr);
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
  if (chip::DeviceLayer::ThreadStackMgrImpl()._AttachToThreadStack() != CHIP_NO_ERROR) {
    ESP_LOGE(TAG, "Failed to attach ESPHome OpenThread stack to "
                  "connectedhomeip ThreadStackManager");
    this->mark_failed();
    return;
  }
#endif  // USE_OPENTHREAD

#if defined(USE_WIFI) && defined(CONFIG_ENABLE_WIFI_STATION)
  // ESPHome owns the Wi-Fi connection. This must be set before Matter starts,
  // otherwise connectedhomeip tries to manage the connection itself.
  // This requires the connectedhomeip fork: upstream's InitWiFi() resets the
  // mode, without any error.
  CHIP_ERROR wifi_error = chip::DeviceLayer::ConnectivityMgr().SetWiFiStationMode(
      chip::DeviceLayer::ConnectivityManager::kWiFiStationMode_ApplicationControlled);
  if (wifi_error != CHIP_NO_ERROR) {
    ESP_LOGE(TAG,
             "Failed to set Wi-Fi station mode to application-controlled: "
             "%" CHIP_ERROR_FORMAT,
             wifi_error.Format());
    this->mark_failed();
    return;
  }
#endif  // USE_WIFI && CONFIG_ENABLE_WIFI_STATION

  if (!configure_ble_thread()) {
    this->mark_failed();
    return;
  }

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
#endif  // USE_OPENTHREAD

  schedule_srp_host_name();

  replay_attribute_triggers(this);
  this->initialize_endpoint_mappings_();
  this->schedule_commissioning_window_update();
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
    chip::DeviceLayer::PlatformMgr().LockChipStack();
    chip::Server::GetInstance().GetFabricTable().DeleteAllFabrics();

    // esp-matter restarts the device itself, without running these hooks.
    App.run_safe_shutdown_hooks();

    // esp-matter schedules the reset in two steps: first it removes the
    // fabrics (none are left here), which then schedules erasing the data.
    // Nothing runs while the Matter stack is locked, so unregistering always
    // ends up between those steps.
    esp_matter::factory_reset();
    schedule_srp_unregistration();
    chip::DeviceLayer::PlatformMgr().UnlockChipStack();
    return;
  }
#endif  // USE_OPENTHREAD

  // With ESPHome's openthread, esp_matter::factory_reset() would also erase its
  // dataset and SRP key. The border router can refuse the same hostname with a
  // new key until the old registration expires. This is also the fallback for
  // when Matter failed to start, because esp-matter needs a running CHIP stack.
  //
  // esp_matter_kvs contains the non-volatile attributes, such as StartUpOnOff.
  for (const char *ns : {"chip-config", "chip-counters", "CHIP_KVS", "esp_matter_kvs"}) {
    nvs_handle_t h;
    if (nvs_open(ns, NVS_READWRITE, &h) == ESP_OK) {
      nvs_erase_all(h);
      nvs_commit(h);
      nvs_close(h);
    }
  }
  App.safe_reboot();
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
      memcpy(label, label_span.data(), std::min(label_span.size(), sizeof(label) - 1));
      uint64_t compressed_fabric_id = fabric.GetCompressedFabricId();
      uint64_t node_id = fabric.GetNodeId();
      ESP_LOGCONFIG(TAG,
                    "    [%u] CompressedFabricId: 0x%08" PRIx32 "%08" PRIx32 ", NodeId: 0x%08" PRIx32 "%08" PRIx32
                    " (%" PRIu64 ")"
                    ", VendorId: 0x%04x%s%s",
                    fabric.GetFabricIndex(), (uint32_t) (compressed_fabric_id >> 32), (uint32_t) (compressed_fabric_id),
                    (uint32_t) (node_id >> 32), (uint32_t) (node_id), node_id, (uint16_t) fabric.GetVendorId(),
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

void MatterComponent::open_commissioning_window() {
  if (!esp_matter::is_started()) {
    ESP_LOGW(TAG, "Cannot open commissioning window: Matter is not started");
    return;
  }

  esp_matter::lock::ScopedChipStackLock scoped_lock(portMAX_DELAY);
  auto &window_manager = chip::Server::GetInstance().GetCommissioningWindowManager();
  // Opening it again would restart the timer and replace the temporary pairing
  // code of a window that was opened by a controller.
  if (window_manager.IsCommissioningWindowOpen()) {
    ESP_LOGW(TAG, "Commissioning window is already open");
    return;
  }

  // The maximum is 15 minutes, or 48 hours if the device has no fabrics.
  CHIP_ERROR err = window_manager.OpenBasicCommissioningWindow(window_manager.MaxCommissioningTimeout());
  if (err != CHIP_NO_ERROR) {
    ESP_LOGE(TAG, "Failed to open commissioning window: %" CHIP_ERROR_FORMAT, err.Format());
  }
}

void MatterComponent::close_commissioning_window() {
  if (!esp_matter::is_started()) {
    ESP_LOGW(TAG, "Cannot close commissioning window: Matter is not started");
    return;
  }

  esp_matter::lock::ScopedChipStackLock scoped_lock(portMAX_DELAY);
  chip::Server::GetInstance().GetCommissioningWindowManager().CloseCommissioningWindow();
}

void MatterComponent::update_wifi_info() {
  if (this->is_failed() || !this->is_matter_server_ready()) {
    ESP_LOGW(TAG, "Cannot update Matter Wi-Fi info: Matter server is not ready");
    return;
  }

#ifdef CONFIG_ENABLE_WIFI_STATION
  esp_matter::lock::ScopedChipStackLock scoped_lock(portMAX_DELAY);
  CHIP_ERROR err =
      chip::DeviceLayer::NetworkCommissioning::ESPWiFiDriver::GetInstance().RefreshNetworkInfo();
  if (err != CHIP_NO_ERROR) {
    ESP_LOGE(TAG, "Failed to refresh Matter Wi-Fi info: %" CHIP_ERROR_FORMAT, err.Format());
  } else {
    ESP_LOGI(TAG, "Refreshed Matter Wi-Fi network information");
  }
#else
  ESP_LOGW(TAG, "Cannot update Matter Wi-Fi info: Wi-Fi station support is not enabled");
#endif
}

void MatterComponent::schedule_commissioning_window_update() {
#ifdef USE_BINARY_SENSOR
  if (this->commissioning_window_sensor_ == nullptr)
    return;

  this->defer([this]() {
    chip::DeviceLayer::PlatformMgr().LockChipStack();
    const bool is_open = chip::Server::GetInstance().GetCommissioningWindowManager().IsCommissioningWindowOpen();
    chip::DeviceLayer::PlatformMgr().UnlockChipStack();
    this->commissioning_window_sensor_->publish_state(is_open);
  });
#endif  // USE_BINARY_SENSOR
}

void MatterComponent::dump_config() {
  ESP_LOGCONFIG(TAG, "Matter:");
  if (this->is_failed()) {
    ESP_LOGE(TAG, "  Failed to initialize!");
    return;
  }

  if (!this->qr_code_.empty()) {
    ESP_LOGCONFIG(TAG, "  SetupQRCode: %s", this->qr_code_.c_str());
    ESP_LOGCONFIG(TAG,
                  "  QR URL: "
                  "https://project-chip.github.io/connectedhomeip/qrcode.html?data=%s",
                  this->qr_code_.c_str());
  }
  if (!this->manual_pairing_code_.empty()) {
    ESP_LOGCONFIG(TAG, "  Manual pairing code: %s", format_manual_pairing_code(this->manual_pairing_code_).c_str());
  }
#ifdef CONFIG_CUSTOM_COMMISSIONABLE_DATA_PROVIDER
  ESP_LOGCONFIG(TAG, "  The pairing code is set in the YAML config");
#endif  // CONFIG_CUSTOM_COMMISSIONABLE_DATA_PROVIDER

  chip::DeviceLayer::PlatformMgr().LockChipStack();
  auto &server = chip::Server::GetInstance();
  ESP_LOGCONFIG(TAG, "  Commissioning window: %s",
                server.GetCommissioningWindowManager().IsCommissioningWindowOpen() ? "open" : "closed");
  log_fabrics();

  // Don't log the network key, PSKc or Wi-Fi password.
#if CHIP_DEVICE_CONFIG_ENABLE_THREAD
  // Also useful when ESPHome owns OpenThread, because a stored dataset takes
  // precedence over the one in the YAML config.
  chip::Thread::OperationalDataset dataset;
  if (chip::DeviceLayer::ThreadStackMgr().GetThreadProvision(dataset) == CHIP_NO_ERROR) {
    char network_name[chip::Thread::kSizeNetworkName + 1] = {0};
    uint16_t channel = 0;
    uint16_t pan_id = 0;
    uint64_t ext_pan_id = 0;
    (void) dataset.GetNetworkName(network_name);
    (void) dataset.GetChannel(channel);
    (void) dataset.GetPanId(pan_id);
    (void) dataset.GetExtendedPanId(ext_pan_id);
    ESP_LOGCONFIG(TAG,
                  "  Thread network: %s, Channel: %u, PanId: 0x%04x"
                  ", ExtPanId: 0x%08" PRIx32 "%08" PRIx32,
                  network_name, channel, pan_id, (uint32_t) (ext_pan_id >> 32), (uint32_t) (ext_pan_id));
  } else {
    ESP_LOGCONFIG(TAG, "  Thread network: none");
  }
#endif  // CHIP_DEVICE_CONFIG_ENABLE_THREAD
#ifdef CONFIG_ENABLE_WIFI_STATION
  // Usually "none" when ESPHome owns Wi-Fi, but it shows ESPHome's network if
  // that was already configured when Matter started (e.g. with fast_connect).
  chip::DeviceLayer::NetworkCommissioning::Network wifi_network;
  auto *wifi_networks = chip::DeviceLayer::NetworkCommissioning::ESPWiFiDriver::GetInstance().GetNetworks();
  if (wifi_networks->Next(wifi_network)) {
    ESP_LOGCONFIG(TAG, "  Wi-Fi network: %.*s", (int) wifi_network.networkIDLen, (const char *) wifi_network.networkID);
  } else {
    ESP_LOGCONFIG(TAG, "  Wi-Fi network: none");
  }
  wifi_networks->Release();
#endif  // CONFIG_ENABLE_WIFI_STATION
  chip::DeviceLayer::PlatformMgr().UnlockChipStack();
}

}  // namespace esphome::matter

#endif  // USE_MATTER
