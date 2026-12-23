# temperature_measurement

Attributes and commands for configuring the measurement of temperature, and reporting temperature measurements.

```yaml
matter:
  endpoints:
    1:
      id: temperature_measurement_endpoint
      clusters:
        temperature_measurement:
          # with_features: (only show with_features if it actually has features)
          initial_attribute_values:
            measured_value:
            min_measured_value:
            max_measured_value:
            tolerance:
          on_attribute_update:
            measured_value:
            min_measured_value:
            max_measured_value:
            tolerance:

matter.send_command:

matter.send_event:
```
