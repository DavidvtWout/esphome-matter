Usually, matter devices are commissioned over BLE, but ESPHome is in the unique position of being able to commission
over Wi-Fi or Thread as well since the Wi-Fi or Thread credentials are already provided. So instead of a bluetooth (BLE)
connection, the commissioner needs to be able to reach the device via IPv6. This is similar to a device being handed
over from one Matter controller to another and every controller should be able to commission the device this way. The
only exception to this is when neither `openthread`, `wifi` or `ethernet` is in the config. Then the device is
commissioned over Bluetooth (BLE). See [BLE commissioning](#ble-commissioning).

After 48 hours or 20 incorrect pairing attempts, the commissioning window will be closed. If that happens simply restart
the device to re-open the commissioning window, or [open it with an action](#commissioning-window).

## Pairing code

To commission a device you need a pairing code. The easiest way to get this code is to create a text sensor in your
config:

```yaml
text_sensor:
  - platform: matter
    pairing_code: # Formatted as `0000-111-2222`
      name: "Matter pairing code"
```

A caveat of this is that you need the `api` component enabled in your config and need a way to read out the sensor (e.g.
Home Assistant). If that's not the case, use one of the following methods.

#### Via the logs

Alternatively you can find the pairing code in the esphome logs output:

```
[C][matter]: Matter:
[C][matter]:   Manual pairing code: 3255-201-4321
```

But this requires that device is flashed over USB/serial or an already established connection (not BLE commissioning
mode)

##### Via the config

As a "last resort" you can set pairing code in the device config:

```yaml
matter:
  # This is the default pairing code (discriminator: 3840, passcode: 20202021). If you're gonna
  # copy this example, set the pairing code to something else.
  pairing_code: 3497-011-2332
```

This is obviously less secure than letting the device generate a random passcode. But it's also not a huge problem
because the pairing code only works while the commissioning window is open.

Note: On first startup, a random pairing code is generated and stored in NVS. Setting a pairing code only temporarily
overrides the pairing code and when removed from the config, esphome-matter falls back to the pairing code from NVS.
This is mostly irrelevant except when re-commissioning the device.

`matter.factory_reset` makes the device forget all fabrics but is keeps the randomly generated pairing codes.

## BLE commissioning

Leave out `openthread`, `wifi` and `ethernet` to commission the device over BLE, like most Matter devices. The Matter
controller then provides the Wi-Fi or Thread credentials during commissioning.

Only one radio (either Wi-Fi or Thread) can be used at the same time. On devices with a single radio, esphome-matter
picks the right one. Devices that have both Wi-Fi and Thread, such as the ESP32-C5 and ESP32-C6, need the `connectivity`
option:

```yaml
matter:
  connectivity: thread # or wifi
```

## Commissioning window

A device can only be commissioned while its commissioning window is open. The window closes when the device joins a
fabric. To add the device to another Matter controller, you'd normally share it from a controller that it's already
commissioned to. That re-opens the window with a temporary pairing code.

If that's not possible, for example because you lost access to the controller, you can open the window from ESPHome.
Unlike a [factory reset](#matter-reset-button), this keeps the existing fabrics:

```yaml
button:
  - platform: template
    name: "Open Matter commissioning window"
    on_press:
      - matter.open_commissioning_window:
  - platform: template
    name: "Close Matter commissioning window"
    on_press:
      - matter.close_commissioning_window:

binary_sensor:
  - platform: matter
    commissioning_window:
      name: "Matter commissioning window"
```

See [commissioning-window.yaml](../examples/commissioning-window.yaml) for a complete example, which also shows how to
use a single switch instead of two buttons and a sensor.

`matter.open_commissioning_window` opens the window for 15 minutes, or for 48 hours if the device has no fabrics. It
does nothing if the window is already open. Use `matter.close_commissioning_window` to close the window earlier.

The action doesn't generate a temporary pairing code but uses the normal [pairing code](#pairing-code) of the device. So
while the window is open, anyone who knows that code and can reach the device can commission it.

The `commissioning_window` binary sensor is on while the window is open, no matter if it was opened at startup, by an
action or by a Matter controller.

## Matter reset button

To remove all Matter fabrics and reopen the commissioning window, use the matter.factory_reset automation. An easy way
to trigger this automation is by attaching it to a button so you can press it from Home Assistant:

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

## Commissioners

#### matterjs-server / Home Assistant

To accept the dev DAC that esphome-matter uses, matterjs-server should be started with the `--enable-test-net-dcl`
argument set to `true`;

`matterjs-server --enable-test-net-dcl=true`

Or the `ENABLE_TEST_NET_DCL` environment variable should be set to `true`.

For the Home Assistant Matter Server app, go to **Settings → Apps → Matter Server → Configuration** and click **Enable
test-net DCL usage**. Save and restart the Matter Server app to apply the setting.

When commissioning, use the "Commission existing device" option;

![matterjs-server-commission.png](img/matterjs-server-commission.png)

#### IKEA Dirigera

In the IKEA Home smart app, add the device by opening the QR url and scanning the code.

The IKEA system doesn't like it when a device has multiple endpoints. With the example config where a button,
temperature sensor and light are configured, only the temperature sensor is shown in the app. If only the light endpoint
is configured, it is detected correctly as a light.

## Persistence

A pairing code is randomly generated at first startup and is stored in flash so it survives OTA updates.
`matter.factory_reset` also keeps the code so the original code can be used again afterwards.

The fabric data is also stored on flash (nvs partition) and also survives ota updates. The fabric itself is independent
of the hardware layer (wifi or thread). This means that it's even possible to commission a device over wifi and later
substitute the wifi component with openthread (as long as the hardware supports both) and you don't need to
re-commission!

## Multiple fabrics

Up to 5 fabrics are supported by default, but if needed, this can be increased with the `CONFIG_MAX_FABRICS` sdkconfig
option:

```yaml
esp32:
  framework:
    type: esp-idf
    sdkconfig_options:
      CONFIG_MAX_FABRICS: # Set to anything from 5 to 255
```

To see which fabrics the device has joined, use the [fabric text sensors](text-sensors.md#fabrics).
