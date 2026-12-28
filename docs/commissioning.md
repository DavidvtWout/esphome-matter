How a device is commissioned depends on whether it already has Wi-Fi or Thread credentials:

- **With `openthread`, `wifi` or `ethernet` in the config**, ESPHome connects to the network and the device is
  commissioned over that network. This is different from most Matter devices.
- **Without either of these**, the device is commissioned over Bluetooth (BLE). See
  [BLE commissioning](#ble-commissioning).

### Pairing code

After flashing the device, a commission code is generated and shown (SetupQRCode). Copy this code or click the link and
scan the QR-code. This only works when you flash it via USB/serial or an already established connection (not BLE
commissioning mode)

```
[C][matter]: Matter:
[C][matter]:   SetupQRCode: MT:Y.K904QI14-O992WI00
[C][matter]:   QR URL: https://project-chip.github.io/connectedhomeip/qrcode.html?data=MT:Y.K904QI14-O992WI00
[C][matter]:   Manual pairing code: 3255-201-4321
[C][matter]:   Commissioning window: open
[C][matter]:   Fabrics: none
```

If you don't have access to the esphome logs output, you can also set pairing code in the device config:

```yaml
matter:
  # This is the default pairing code (discriminator: 3840, passcode: 20202021). If you're gonna
  # copy this example, set the pairing code to something else.
  pairing_code: 3497-011-2332
```

This is obviously less secure than letting the device generate a random passcode. But it's also not a huge problem
because the pairing code is only used once during commissioning.

Note: On first startup, a random pairing code is generated and stored in NVS. Setting a pairing code only temporarily
overrides the pairing code and when removed from the config, esphome-matter falls back to the pairing code from NVS.
This is mostly irrelevant except when re-commissioning the device.

`matter.factory_reset` makes the device forget all fabrics but is keeps the randomly generated pairing codes.

## BLE commissioning

Leave out `openthread`, `wifi` and `ethernet` to commission the device over BLE, like most Matter devices. The Matter
controller then provides the Wi-Fi or Thread credentials during commissioning.

The firmware only includes one of the two networks. On devices with a single radio, esphome-matter picks the right one.
Devices that have both Wi-Fi and Thread, such as the ESP32-C5 and ESP32-C6, need the `connectivity` option:

```yaml
matter:
  connectivity: thread # or wifi
```

## Setup codes in Home Assistant

Setup codes are printed at CONFIG log level during startup. To read them after boot through the
[native ESPHome API](https://esphome.io/components/api/), add a Matter text sensor:

```yaml
text_sensor:
  - platform: matter
    qr_code: # QR code formatted as MT:xxxxxxxxxxxxxxxxxxx
      name: "Matter QR-code string"
    manual_pairing_code: # Pairing code formatted as 0000-000-0000
      name: "Matter manual pairing code"
    fabric_1:
      compressed_fabric_id:
        name: "Matter fabric 1 compressed ID"
      fabric_id:
        name: "Matter fabric 1 ID"
      label:
        name: "Matter fabric 1 label"
      node_id:
        name: "Matter fabric 1 node ID"
      vendor_id:
        name: "Matter fabric 1 vendor ID"
```

Both accept the standard [text sensor options](https://esphome.io/components/text_sensor/) and default to the diagnostic
entity category. Values remain available when Home Assistant reconnects. A code value does not indicate whether the
commissioning window is open; see [Persistence](#persistence) below.

Fabric slots `fabric_1` through `fabric_255` can each expose a `compressed_fabric_id`, `fabric_id`, `label`, `node_id`,
and `vendor_id` text sensor and are very useful for debugging commissioning issues. Slots remain unknown while they have
never contained a fabric. When an existing fabric is removed, its slot is cleared. However, due to a limitation in the
`text_sensor`, the values can't be set back to unknown and becomes an empty string until after a restart.

## Matter reset button

To remove all Matter fabrics and restart for initial commissioning:

```yaml
button:
  - platform: template
    name: "Matter Factory Reset"
    on_press:
      - matter.factory_reset:
```

This keeps the stored setup code, ESPHome preferences, and the Wi-Fi or Thread credentials from your ESPHome config.
Stored Matter attributes, such as `StartUpOnOff`, go back to their defaults. Pair the device with its Matter controllers
again after the reset.

With [BLE commissioning](#ble-commissioning), the Wi-Fi or Thread credentials came from the Matter controller, so they
are erased as well. The device can then be commissioned to a different network.

# Commissioners

### matterjs-server / Home Assistant

To accept the dev DAC that esphome-matter uses, matterjs-server should be started with the `--enable-test-net-dcl`
argument set to `true`;

`matterjs-server --enable-test-net-dcl=true`

Or the `ENABLE_TEST_NET_DCL` environment variable should be set to `true`.

For the Home Assistant Matter Server app, enable **Enable test-net DCL usage** under **Settings → Apps → Matter Server →
Configuration**. Save and restart the Matter Server app to apply the setting.

When commissioning, use the "Commission existing device" option;

![matterjs-server-commission.png](img/matterjs-server-commission.png)

### python-matter-server

Accepts the dev DAC without any problems. But python-matter-server is discontinued and replaced by matterjs-server.

##### IKEA Dirigera

In the IKEA Home smart app, add the device by opening the QR url and scanning the code.

The IKEA system doesn't like it when a device has multiple endpoints. With the example config where a button,
temperature sensor and light are configured, only the temperature sensor is shown in the app. If only the light endpoint
is configured, it is detected correctly as a light.

# Persistence

The SetupQRCode is stored in flash and survives OTA updates. For a device with no stored fabrics, restarting reopens the
initial commissioning window for 15 minutes. Once the device has a fabric, a restart does not reopen that window: use
the controller's sharing flow and its temporary code to add another controller. The original code can be used again
after a Matter factory reset.

The fabric data is also stored on flash (nvs partition) and also survives ota updates. The fabric itself is independent
of the hardware layer (wifi or thread). This means that it's even possible to commission a device over wifi and later
substitute the wifi component with openthread (as long as the hardware supports both) and you don't need to
re-commission!

Keep the NVS partition and endpoint IDs stable across updates. For discovery problems after a Thread reboot, see
[Thread debugging](dev/thread-debugging.md#commissioned-devices-after-reboot).

# Multiple fabrics

Up to 5 fabrics are supported by default, but if needed, this can be increased with the `CONFIG_MAX_FABRICS` sdkconfig
option:

```yaml
esp32:
  framework:
    type: esp-idf
    sdkconfig_options:
      CONFIG_MAX_FABRICS: # Set to anything from 5 to 255
```
