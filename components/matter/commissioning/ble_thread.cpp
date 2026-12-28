#include "ble_thread.h"

#ifdef USE_MATTER

#include "esphome/core/application.h"
#include "esphome/core/hal.h"
#include "esphome/core/log.h"

#include <cstdint>
#include <sdkconfig.h>

#include <platform/CHIPDeviceLayer.h>
#if CHIP_DEVICE_CONFIG_ENABLE_THREAD &&                                        \
    defined(CONFIG_ESP_MATTER_ENABLE_OPENTHREAD)
#include <openthread/srp_client.h>
#include <openthread/thread.h>
#include <platform/ESP32/OpenthreadLauncher.h>
#include <platform/ESP32/ThreadStackManagerImpl.h>
#endif // CHIP_DEVICE_CONFIG_ENABLE_THREAD &&
       // CONFIG_ESP_MATTER_ENABLE_OPENTHREAD

namespace esphome::matter {

#if CHIP_DEVICE_CONFIG_ENABLE_THREAD &&                                        \
    defined(CONFIG_ESP_MATTER_ENABLE_OPENTHREAD)

static const char *const TAG = "matter";

// Use the ESPHome name as SRP host name, just like ESPHome's openthread
// component does. connectedhomeip would otherwise use Thread's extended
// address, which is random and changes after a factory reset.
// This requires the connectedhomeip fork: upstream replaces a host name that
// the application has set.
static void set_srp_host_name() {
  // OpenThread keeps this pointer. The name of the app is never freed.
  const char *name = App.get_name().c_str();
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
      [](const chip::DeviceLayer::ChipDeviceEvent *event, intptr_t) {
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
  const uint32_t start = millis();
  bool removed = false;
  while (error == OT_ERROR_NONE && !removed && millis() - start < TIMEOUT_MS) {
    delay(20);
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

bool configure_ble_thread() {
  // connectedhomeip starts OpenThread itself and needs to know which radio and
  // NVS partition to use.
  esp_openthread_platform_config_t config = {};
  config.radio_config.radio_mode = RADIO_MODE_NATIVE;
  config.host_config.host_connection_mode = HOST_CONNECTION_MODE_NONE;
  // Same partition as ESPHome's openthread component, so the Thread network
  // survives switching between the two.
  config.port_config.storage_partition_name = "nvs";
  config.port_config.netif_queue_size = 10;
  config.port_config.task_queue_size = 10;
  if (set_openthread_platform_config(&config) != ESP_OK) {
    ESP_LOGE(TAG, "Failed to configure OpenThread");
    return false;
  }
  return true;
}

void schedule_srp_host_name() {
  CHIP_ERROR error =
      chip::DeviceLayer::PlatformMgr().ScheduleWork(setup_srp_host_name, 0);
  if (error != CHIP_NO_ERROR) {
    ESP_LOGE(
        TAG,
        "Failed to schedule setting the SRP host name: %" CHIP_ERROR_FORMAT,
        error.Format());
  }
}

void schedule_srp_unregistration() {
  CHIP_ERROR error =
      chip::DeviceLayer::PlatformMgr().ScheduleWork(unregister_srp_host, 0);
  if (error != CHIP_NO_ERROR) {
    ESP_LOGE(TAG, "Failed to schedule SRP unregistration: %" CHIP_ERROR_FORMAT,
             error.Format());
  }
}

#else

bool configure_ble_thread() { return true; }
void schedule_srp_host_name() {}
void schedule_srp_unregistration() {}

#endif // CHIP_DEVICE_CONFIG_ENABLE_THREAD &&
       // CONFIG_ESP_MATTER_ENABLE_OPENTHREAD

} // namespace esphome::matter

#endif // USE_MATTER
