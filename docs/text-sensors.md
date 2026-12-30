The `matter` text sensor platform exposes the pairing codes and information about the joined fabrics to ESPHome:

```yaml
text_sensor:
  - platform: matter
    qr_code: # Formatted as MT:xxxxxxxxxxxxxxxxxxx
      name: "Matter QR-code string"
    pairing_code: # Formatted as 0000-000-0000
      name: "Matter pairing code"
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

All of these are optional, but at least one is required. They accept the standard
[text sensor options](https://esphome.io/components/text_sensor/) and default to the diagnostic entity category.

To read the values remotely, the config needs the [api](https://esphome.io/components/api/) (Home Assistant),
[mqtt](https://esphome.io/components/mqtt/) or [web_server](https://esphome.io/components/web_server/) component.

# Pairing codes

`qr_code` and `pairing_code` contain the same pairing code in two different formats. Having a value does not mean that
the commissioning window is open, because the code is [stored permanently](commissioning.md#persistence). To see if it's
open, use the [commissioning window sensor](commissioning.md#commissioning-window).

For other ways to get or set the pairing code, see [Commissioning](commissioning.md#pairing-code).

# Fabrics

`fabric_1` through `fabric_255` can each expose a `compressed_fabric_id`, `fabric_id`, `label`, `node_id`, and
`vendor_id` text sensor. These are very useful for debugging commissioning issues.

The numbers follow the order of the fabrics that are currently stored on the device. When a fabric is removed, the
fabrics after it move up one place and the last one is cleared.

Text sensors remain unknown until there is a fabric for them. Due to a limitation in `text_sensor`, a value can't be set
back to unknown, so a cleared text sensor becomes an empty string until the next restart.
