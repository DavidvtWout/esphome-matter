A device type defines one or more clusters that it requires. For example, the `temperature_sensor` requires the
`TemperatureMeasurement` cluster to be created on the endpoint it's added to.

### Descriptor

As the name suggests, this cluster describes the endpoint. Among other things, this endpoint contains an attribute that
lists all the device types on this endpoint. This cluster is automatically created, and esphome-matter does not provide
you any control over this cluster.

### Identify

This cluster is present on almost all device types. The `Identify` command can be sent to it which, for example, for a
light device makes it blink.

# Fixed attributes

Fixed attributes are set once when a cluster is created and never change afterwards. Their value can be set with
`fixed_attributes`, either under a device type or under `clusters:`. If the attribute belongs to a feature, that feature
is enabled automatically.

```yaml
matter:
  endpoints:
    1:
      fan:
        fixed_attributes:
          speed_max: 5
          rock_support: [rock_left_right, rock_up_down]
```

| Cluster         | Attribute      | Feature       | Value                                                   |
| --------------- | -------------- | ------------- | ------------------------------------------------------- |
| `fan_control`   | `speed_max`    | `multi_speed` | number of speeds, `1` to `100`                          |
| `fan_control`   | `rock_support` | `rocking`     | list of `rock_left_right`, `rock_up_down`, `rock_round` |
| `fan_control`   | `wind_support` | `wind`        | list of `sleep_wind`, `natural_wind`                    |
| `level_control` | `min_level`    |               | `1` to `254` or a percentage                            |
| `level_control` | `max_level`    |               | `1` to `254` or a percentage                            |

# Measurement clusters

# Light clusters

# Switch clusters

# Other
