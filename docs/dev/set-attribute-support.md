# Attributes supported by set_attribute

This is an overview of the attributes that the [`matter.set_attribute`](../actions.md#set_attribute) action can and
can't set. It covers the 1026 server attributes in our data model, and uses the names from the YAML config.

It was made by comparing `components/matter/data_model/clusters.json` with the sources of esp-matter 1.6.1 (its _legacy_
data model, which is the one we use) and connectedhomeip, not by trying every attribute on a device.

| Group                                                                                       | Attributes |
| ------------------------------------------------------------------------------------------- | ---------: |
| **Can be set**                                                                              |    **291** |
| [Stored by esp-matter](#stored-by-esp-matter)                                               |        250 |
| [Writable attributes of code-driven clusters](#writable-attributes-of-code-driven-clusters) |         17 |
| [Set with a typed setter](#set-with-a-typed-setter)                                         |         24 |
| **Can't be set**                                                                            |    **735** |
| [Needs a delegate](#needs-a-delegate)                                                       |        228 |
| [Optional attribute that we can't create yet](#optional-attribute-that-we-cant-create-yet)  |        124 |
| [Needs more than a value](#needs-more-than-a-value)                                         |         11 |
| [List or struct](#list-or-struct)                                                           |         78 |
| [Octet string](#octet-string)                                                               |         10 |
| [Needs a server object from the application](#needs-a-server-object-from-the-application)   |         20 |
| [Fixed when the cluster is created](#fixed-when-the-cluster-is-created)                     |         52 |
| [Maintained by connectedhomeip](#maintained-by-connectedhomeip)                             |        149 |
| [Not available in esp-matter](#not-available-in-esp-matter)                                 |         63 |

If several reasons apply to an attribute, it's only listed under the one that has to be solved first.

Not included are the global attributes such as `feature_map`, which can never be set, and the clusters that
`tools/zap_converter.py` excludes because esp-matter doesn't support them.

## How an attribute is set

`matter.set_attribute` calls `esp_matter::attribute::update()`, except for attributes that have a `chip_setter` in
`components/matter/data_model/overrides/clusters.json`. What `update()` does depends on who owns the value:

- For most older clusters, esp-matter stores the value itself. `update()` works for all of these attributes, unless
  esp-matter has marked one as managed internally.
- For _code-driven_ clusters, a C++ class of connectedhomeip owns the value. `update()` then does the same as a write
  from a controller, so it only works for attributes that a controller can write. For read-only attributes it returns
  `ESP_ERR_NOT_SUPPORTED`. These can only be changed with a function of the class, for example
  `BooleanStateCluster::SetStateValue()`. That's what `chip_setter` is for.

To support another attribute of the second kind, add its setter as `chip_setter` to `overrides/clusters.json` and run
`tools/zap_converter.py`. The setter must take a single number, enum or boolean (optionally nullable). Check that
`chip_fqn` and `chip_include` of the cluster are right, and correct them in the same file if they aren't.

# Can be set

The following applies to all attributes in this section:

- The cluster must be on the endpoint. The features that an attribute needs are enabled automatically.
- A value that doesn't fit in the type of the attribute isn't set. The cluster can also refuse a value, for example
  because it's out of range. Both are logged as an error.
- Null can't be set yet.

## Stored by esp-matter

This only changes the stored value. It doesn't run the logic behind the commands of the cluster, such as transitions.

- `on_off`: all attributes
- `level_control`: `current_level`, `remaining_time`, `min_level`, `max_level`, `current_frequency`, `min_frequency`,
  `max_frequency`, `on_level`, `options`, `start_up_current_level`
- `power_source`: `status`, `order`, `description`, `wired_current_type`, `bat_voltage`, `bat_percent_remaining`,
  `bat_time_remaining`, `bat_charge_level`, `bat_replacement_needed`, `bat_replaceability`,
  `bat_replacement_description`, `bat_capacity`, `bat_quantity`, `bat_charge_state`, `bat_time_to_full_charge`,
  `bat_functional_while_charging`, `bat_charging_current`
- `bridged_device_basic_information`: `reachable`, `unique_id`
- `laundry_dryer_controls`: `selected_dryness_level`
- `mode_select`: `description`, `standard_namespace`, `current_mode`, `on_mode`
- `refrigerator_alarm`: all attributes
- `energy_preference`: `current_energy_balance`, `current_low_power_mode_sensitivity`
- `door_lock`: `lock_state`, `lock_type`, `actuator_enabled`, `door_state`, `number_of_total_users_supported`,
  `number_of_pin_users_supported`, `number_of_rfid_users_supported`, `number_of_week_day_schedules_supported_per_user`,
  `number_of_year_day_schedules_supported_per_user`, `number_of_holiday_schedules_supported`, `max_pin_code_length`,
  `min_pin_code_length`, `max_rfid_code_length`, `min_rfid_code_length`, `credential_rules_support`,
  `number_of_credentials_supported_per_user`, `operating_mode`, `supported_operating_modes`, `wrong_code_entry_limit`,
  `user_code_temporary_disable_time`, `require_pi_nfor_remote_operation`
- `window_covering`: `type`, `config_status`, `operational_status`, `target_position_lift_percent100ths`,
  `target_position_tilt_percent100ths`, `end_product_type`, `current_position_lift_percent100ths`,
  `current_position_tilt_percent100ths`, `mode`
- `pump_configurationand_control`: `max_pressure`, `max_speed`, `max_flow`, `min_const_pressure`, `max_const_pressure`,
  `min_comp_pressure`, `max_comp_pressure`, `min_const_speed`, `max_const_speed`, `min_const_flow`, `max_const_flow`,
  `min_const_temp`, `max_const_temp`, `effective_operation_mode`, `effective_control_mode`, `capacity`, `operation_mode`
- `thermostat`: `local_temperature`, `occupancy`, `occupied_cooling_setpoint`, `occupied_heating_setpoint`,
  `unoccupied_cooling_setpoint`, `unoccupied_heating_setpoint`, `min_setpoint_dead_band`,
  `control_sequence_of_operation`, `system_mode`, `occupied_setback`, `occupied_setback_min`, `occupied_setback_max`,
  `unoccupied_setback`, `unoccupied_setback_min`, `unoccupied_setback_max`, `number_of_schedules`,
  `number_of_schedule_transitions`, `number_of_schedule_transition_per_day`
- `thermostat_user_interface_configuration`: `temperature_display_mode`, `keypad_lockout`
- `color_control`: `current_hue`, `current_saturation`, `remaining_time`, `current_x`, `current_y`,
  `color_temperature_mireds`, `color_mode`, `options`, `number_of_primaries`, `primary1_x`, `primary1_y`,
  `primary1_intensity`, `primary2_x`, `primary2_y`, `primary2_intensity`, `primary3_x`, `primary3_y`,
  `primary3_intensity`, `primary4_x`, `primary4_y`, `primary4_intensity`, `primary5_x`, `primary5_y`,
  `primary5_intensity`, `primary6_x`, `primary6_y`, `primary6_intensity`, `enhanced_current_hue`, `enhanced_color_mode`,
  `color_loop_active`, `color_loop_direction`, `color_loop_time`, `color_loop_start_enhanced_hue`,
  `color_loop_stored_enhanced_hue`, `color_capabilities`, `color_temp_physical_min_mireds`,
  `color_temp_physical_max_mireds`, `couple_color_temp_to_level_min_mireds`, `start_up_color_temperature_mireds`
- All ten `*_concentration_measurement` clusters: `measured_value`, `min_measured_value`, `max_measured_value`,
  `peak_measured_value`, `peak_measured_value_window`, `average_measured_value`, `average_measured_value_window`,
  `measurement_unit`, `measurement_medium`, `level_value`

Some of these are only created by specific device types. `bat_voltage`, `bat_percent_remaining`, `bat_time_remaining`,
`bat_capacity`, `bat_time_to_full_charge` and `bat_charging_current` need `battery_storage`. `remaining_time` of
`color_control` needs `color_temperature_light` or `extended_color_light`.

## Writable attributes of code-driven clusters

- `identify`: `identify_time`
- `basic_information`: `node_label`, `location`
- `localization_configuration`: `active_locale`
- `time_format_localization`: `hour_format`, `active_calendar_type`
- `unit_localization`: `temperature_unit`
- `general_commissioning`: `breadcrumb`
- `network_commissioning`: `interface_enabled`
- `boolean_state_configuration`: `current_sensitivity_level`
- `valve_configurationand_control`: `default_open_duration`
- `fan_control`: `fan_mode`, `percent_setting`, `speed_setting`, `rock_setting`, `wind_setting`, `airflow_direction`

`speed_setting` can't be higher than `speed_max`, which is 10 by default. `rock_setting` and `wind_setting` can only
have the values in `rock_support` and `wind_support`, which are empty by default. `speed_max`, `rock_support` and
`wind_support` can be set with [`fixed_attributes`](../clusters.md#fixed-attributes).

## Set with a typed setter

- `switch`: `current_position`
- `boolean_state`: `state_value`
- `air_quality`: `air_quality`
- `smoke_co_alarm`: `smoke_state`, `co_state`, `battery_alert`, `test_in_progress`, `hardware_fault_alert`,
  `end_of_service_alert`
- `hepa_filter_monitoring`: `condition`, `change_indication`
- `activated_carbon_filter_monitoring`: `condition`, `change_indication`
- `valve_configurationand_control`: `current_state`, `current_level`
- `fan_control`: `percent_current`, `speed_current`
- `illuminance_measurement`: `measured_value`
- `temperature_measurement`: `measured_value`
- `pressure_measurement`: `measured_value`, `scaled_value`
- `flow_measurement`: `measured_value`
- `relative_humidity_measurement`: `measured_value`
- `occupancy_sensing`: `occupancy`

Some things to know about these:

- Changes made with a typed setter don't trigger `on_attribute`, because esp-matter doesn't see them.
- The setters also send the events that belong to the change, for example `state_change` of `boolean_state`.
- `current_position` of `switch` must be 0 or 1, because `number_of_positions` is always 2.
- Some values of `air_quality` and `change_indication` need a feature. This can't be derived from the value, so enable
  it with `with_features`.
- `expressed_state` of `smoke_co_alarm` doesn't follow the other attributes yet. See
  [Needs more than a value](#needs-more-than-a-value).

# Can't be set

## Needs a delegate

A delegate is an object that the application gives to a cluster. The cluster uses it to get values and to handle
commands. esphome-matter doesn't have any delegates yet.

All attributes of these clusters need one. Most of these clusters aren't started at all without a delegate:

`laundry_washer_mode`, `rvc_run_mode`, `rvc_clean_mode`, `microwave_oven_mode`, `microwave_oven_control`,
`operational_state`, `rvc_operational_state`, `electrical_power_measurement`, `water_heater_management`,
`commodity_price`, `device_energy_management`, `energy_evse`, `power_topology`, `energy_evse_mode`, `water_heater_mode`,
`device_energy_management_mode`, `electrical_grid_conditions`, `closure_control`, `closure_dimension`, `service_area`,
`application_basic`, `zone_management`, `camera_av_stream_management`, `camera_av_settings_user_level_management`,
`web_rtc_transport_provider`, `web_rtc_transport_requestor`, `chime`, `commodity_tariff`, `commissioner_control`,
`tls_certificate_management`, `tls_client_management`.

These clusters do work without a delegate, except for the following attributes:

- `laundry_washer_controls`: `spin_speed_current`, `number_of_rinses`
- `temperature_control`: `selected_temperature_level`
- `door_lock`: `aliro_ble_advertising_version`, `number_of_aliro_credential_issuer_keys_supported`,
  `number_of_aliro_endpoint_keys_supported`
- `thermostat`: `number_of_presets`

## Optional attribute that we can't create yet

These attributes are optional, and some are only allowed in combination with a certain feature. esp-matter doesn't
create them together with the cluster, and enabling the feature doesn't create them either. It leaves that to the
application, and esphome-matter can't do it yet. Setting one of these attributes only logs
`Cannot set unknown attribute`.

- `level_control`: `on_off_transition_time`, `on_transition_time`, `off_transition_time`, `default_move_rate`
- `actions`: `setup_url`
- `basic_information`: `local_config_disabled`
- `power_source`: `wired_assessed_input_voltage`, `wired_assessed_input_frequency`, `wired_assessed_current`,
  `wired_nominal_voltage`, `wired_maximum_current`, `wired_present`, `bat_present`, `bat_common_designation`,
  `bat_ansi_designation`, `bat_iec_designation`, `bat_approved_chemistry`
- `bridged_device_basic_information`: `vendor_name`, `vendor_id`, `product_name`, `product_id`, `node_label`,
  `hardware_version`, `hardware_version_string`, `software_version`, `software_version_string`, `manufacturing_date`,
  `part_number`, `product_url`, `product_label`, `serial_number`
- `mode_select`: `start_up_mode`
- `smoke_co_alarm`: `device_muted`, `interconnect_smoke_alarm`, `interconnect_co_alarm`, `contamination_state`,
  `smoke_sensitivity_level`
- `hepa_filter_monitoring`: `in_place_indicator`, `last_changed_time`
- `activated_carbon_filter_monitoring`: `in_place_indicator`, `last_changed_time`
- `boolean_state_configuration`: `sensor_fault`
- `valve_configurationand_control`: `default_open_level`, `valve_fault`
- `door_lock`: `door_open_events`, `door_closed_events`, `open_period`, `language`, `led_settings`, `auto_relock_time`,
  `sound_volume`, `default_configuration_register`, `enable_local_programming`, `enable_one_touch_locking`,
  `enable_inside_status_led`, `enable_privacy_mode_button`, `local_programming_features`, `send_pin_over_the_air`,
  `expiring_user_timeout`
- `window_covering`: `number_of_actuations_lift`, `number_of_actuations_tilt`, `current_position_lift_percentage`,
  `current_position_tilt_percentage`, `safety_status`
- `pump_configurationand_control`: `pump_status`, `speed`, `lifetime_running_hours`, `power`,
  `lifetime_energy_consumed`, `control_mode`
- `thermostat`: `outdoor_temperature`, `abs_min_heat_setpoint_limit`, `abs_max_heat_setpoint_limit`,
  `abs_min_cool_setpoint_limit`, `abs_max_cool_setpoint_limit`, `pi_cooling_demand`, `pi_heating_demand`,
  `local_temperature_calibration`, `min_heat_setpoint_limit`, `max_heat_setpoint_limit`, `min_cool_setpoint_limit`,
  `max_cool_setpoint_limit`, `remote_sensing`, `thermostat_running_mode`, `temperature_setpoint_hold`,
  `temperature_setpoint_hold_duration`, `thermostat_programming_operation_mode`, `thermostat_running_state`,
  `setpoint_change_source`, `setpoint_change_amount`, `setpoint_change_source_timestamp`, `emergency_heat_delta`,
  `ac_type`, `ac_capacity`, `ac_refrigerant_type`, `ac_compressor_type`, `ac_error_code`, `ac_louver_position`,
  `ac_coil_temperature`, `ac_capacityformat`, `setpoint_hold_expiry_timestamp`
- `thermostat_user_interface_configuration`: `schedule_programming_visibility`
- `color_control`: `drift_compensation`, `compensation_text`
- `occupancy_sensing`: `hold_time`, `pir_occupied_to_unoccupied_delay`, `pir_unoccupied_to_occupied_delay`,
  `pir_unoccupied_to_occupied_threshold`, `ultrasonic_occupied_to_unoccupied_delay`,
  `ultrasonic_unoccupied_to_occupied_delay`, `ultrasonic_unoccupied_to_occupied_threshold`,
  `physical_contact_occupied_to_unoccupied_delay`, `physical_contact_unoccupied_to_occupied_delay`,
  `physical_contact_unoccupied_to_occupied_threshold`
- All ten `*_concentration_measurement` clusters: `uncertainty`

Once they can be created, most of these work without further changes. These also need a `chip_setter`:
`in_place_indicator`, `sensor_fault`, `device_muted`, `interconnect_smoke_alarm`, `interconnect_co_alarm` and
`contamination_state`. `valve_fault` has a setter too, but it doesn't report the change to controllers.

## Needs more than a value

connectedhomeip has a function to change these, but only calling it with the new value doesn't work.

- `temperature_control.temperature_setpoint`: must be between `min_temperature` and `max_temperature`. We can't
  configure those yet and esp-matter's defaults only allow 0 to 0.1 °C.
- `boolean_state_configuration.alarms_active`: a controller must have enabled the alarm. That's only possible for the
  alarms in `alarms_supported`, which is empty by default and can't be configured yet.
- `soil_measurement.soil_moisture_measured_value`: has to be within the measurement limits. esphome-matter doesn't set
  those yet, and esp-matter aborts at startup without them.
- `smoke_co_alarm.expressed_state`: derived from the other attributes with `SetExpressedStateByPriority()`. It should be
  called after one of those changes.
- `min_measured_value` and `max_measured_value` of `temperature_measurement`, `illuminance_measurement` and
  `flow_measurement`: can only be set together, with `SetMeasuredValueRange()`.
- `valve_configurationand_control.auto_close_time`: `UpdateAutoCloseTime()` takes the current time and adds the
  remaining duration to it.

## List or struct

`matter.set_attribute` only supports single values. Many of these would also need a delegate or are maintained by
connectedhomeip.

- `descriptor`: `device_type_list`, `server_list`, `client_list`, `parts_list`, `tag_list`
- `binding`: `binding`
- `access_control`: `acl`, `extension`, `commissioning_arl`, `arl`, `auxiliary_acl`
- `actions`: `action_list`, `endpoint_lists`
- `basic_information`: `capability_minima`, `product_appearance`
- `ota_software_update_requestor`: `default_ota_providers`
- `localization_configuration`: `supported_locales`
- `time_format_localization`: `supported_calendar_types`
- `unit_localization`: `supported_temperature_units`
- `power_source`: `active_wired_faults`, `active_bat_faults`, `active_bat_charge_faults`, `endpoint_list`
- `general_commissioning`: `basic_commissioning_info`
- `network_commissioning`: `networks`, `supported_wi_fi_bands`
- `general_diagnostics`: `network_interfaces`, `active_hardware_faults`, `active_radio_faults`, `active_network_faults`
- `software_diagnostics`: `thread_metrics`
- `thread_network_diagnostics`: `neighbor_table`, `route_table`, `security_policy`, `operational_dataset_components`,
  `active_network_faults_list`
- `time_synchronization`: `trusted_time_source`, `time_zone`, `dst_offset`
- `bridged_device_basic_information`: `product_appearance`
- `operational_credentials`: `no_cs`, `fabrics`, `trusted_root_certificates`
- `group_key_management`: `group_key_map`, `group_table`
- `fixed_label`: `label_list`
- `user_label`: `label_list`
- `icd_management`: `registered_clients`
- `laundry_dryer_controls`: `supported_dryness_levels`
- `mode_select`: `supported_modes`
- `laundry_washer_controls`: `spin_speeds`, `supported_rinses`
- `temperature_control`: `supported_temperature_levels`
- `scenes_management`: `fabric_scene_info`
- `groupcast`: `membership`
- `hepa_filter_monitoring`: `replacement_product_list`
- `activated_carbon_filter_monitoring`: `replacement_product_list`
- `electrical_energy_measurement`: all attributes
- `energy_preference`: `energy_balances`, `energy_priorities`, `low_power_mode_sensitivities`
- `door_lock`: `aliro_expedited_transaction_supported_protocol_versions`, `aliro_supported_bleuwb_protocol_versions`
- `thermostat`: `preset_types`, `schedule_types`, `presets`, `schedules`
- `occupancy_sensing`: `hold_time_limits`
- `soil_measurement`: `soil_moisture_measurement_limits`
- `push_av_stream_transport`: all attributes
- `ecosystem_information`: all attributes

## Octet string

There is no way to write a value of this type in YAML yet. All of these are maintained by connectedhomeip or provided by
a delegate, so supporting the type isn't enough to make them work.

- `network_commissioning`: `last_network_id`
- `thread_network_diagnostics`: `mesh_local_prefix`, `channel_page0_mask`
- `wi_fi_network_diagnostics`: `bssid`
- `door_lock`: `aliro_reader_verification_key`, `aliro_reader_group_identifier`, `aliro_reader_group_sub_identifier`,
  `aliro_group_resolving_key`
- `thermostat`: `active_preset_handle`, `active_schedule_handle`

## Needs a server object from the application

These clusters don't have a delegate, but their values come from an object that has to be created or updated in C++.

- `wi_fi_network_management`: all attributes
- `thread_border_router_management`: all attributes
- `thread_network_directory`: all attributes
- `meter_identification`: all attributes
- `commodity_metering`: all attributes

## Fixed when the cluster is created

These describe the device and don't change while it runs. They need configuration options instead of
`matter.set_attribute`. So far, only `speed_max`, `rock_support` and `wind_support` can be configured, with
[`fixed_attributes`](../clusters.md#fixed-attributes).

- `identify`: `identify_type`
- `groups`: `name_support`
- `basic_information`: all attributes that aren't in another group
- `switch`: `number_of_positions`, `multi_press_max`
- `temperature_control`: `min_temperature`, `max_temperature`, `step`
- `hepa_filter_monitoring`: `degradation_direction`
- `activated_carbon_filter_monitoring`: `degradation_direction`
- `boolean_state_configuration`: `supported_sensitivity_levels`, `default_sensitivity_level`, `alarms_supported`
- `valve_configurationand_control`: `level_step`
- `fan_control`: `fan_mode_sequence`, `speed_max`, `rock_support`, `wind_support`
- `illuminance_measurement`: `tolerance`, `light_sensor_type`
- `temperature_measurement`: `tolerance`
- `pressure_measurement`: `min_measured_value`, `max_measured_value`, `tolerance`, `min_scaled_value`,
  `max_scaled_value`, `scaled_tolerance`, `scale`
- `flow_measurement`: `tolerance`
- `relative_humidity_measurement`: `min_measured_value`, `max_measured_value`, `tolerance`
- `occupancy_sensing`: `occupancy_sensor_type`, `occupancy_sensor_type_bitmap`

## Maintained by connectedhomeip

connectedhomeip updates these itself, for example from the network stack or when it receives a command.

- `descriptor`: `endpoint_unique_id`
- `access_control`: `subjects_per_access_control_entry`, `targets_per_access_control_entry`,
  `access_control_entries_per_fabric`
- `ota_software_update_requestor`: `update_possible`, `update_state`, `update_state_progress`
- `general_commissioning`: `regulatory_config`, `location_capability`, `supports_concurrent_connection`,
  `tc_accepted_version`, `tc_min_required_version`, `tc_acknowledgements`, `tc_acknowledgements_required`,
  `tc_update_deadline`, `is_commissioning_without_power`
- `network_commissioning`: `max_networks`, `scan_max_time_seconds`, `connect_max_time_seconds`,
  `last_networking_status`, `last_connect_error_value`, `supported_thread_features`, `thread_version`
- `general_diagnostics`: `reboot_count`, `up_time`, `total_operational_hours`, `boot_reason`,
  `test_event_triggers_enabled`
- `software_diagnostics`: `current_heap_free`, `current_heap_used`, `current_heap_high_watermark`
- `thread_network_diagnostics`: all attributes that aren't in another group
- `wi_fi_network_diagnostics`: all attributes that aren't in another group
- `ethernet_network_diagnostics`: all attributes
- `time_synchronization`: `utc_time`, `granularity`, `time_source`, `default_ntp`, `local_time`, `time_zone_database`,
  `ntp_server_available`, `time_zone_list_max_size`, `dst_offset_list_max_size`, `supports_dns_resolve`
- `bridged_device_basic_information`: `configuration_version`
- `administrator_commissioning`: all attributes
- `operational_credentials`: `supported_fabrics`, `commissioned_fabrics`, `current_fabric_index`
- `group_key_management`: `max_groups_per_fabric`, `max_group_keys_per_fabric`
- `icd_management`: `idle_mode_duration`, `active_mode_duration`, `active_mode_threshold`, `icd_counter`,
  `clients_supported_per_fabric`, `user_active_mode_trigger_hint`, `user_active_mode_trigger_instruction`,
  `operating_mode`, `maximum_check_in_back_off`
- `scenes_management`: `scene_table_size`
- `groupcast`: `max_membership_count`, `max_mcast_addr_count`, `used_mcast_addr_count`, `fabric_under_test`
- `boolean_state_configuration`: `alarms_suppressed`, `alarms_enabled`
- `valve_configurationand_control`: `open_duration`, `remaining_duration`, `target_state`, `target_level`

## Not available in esp-matter

These are in our data model, but the legacy data model of esp-matter can't create them.

- `basic_information`: `device_location`
- `general_commissioning`: `recovery_identifier`, `network_recovery_reason`
- `general_diagnostics`: `device_load_status`
- `bridged_device_basic_information`: `device_location`
- `group_key_management`: `groupcast_adoption`
- `smoke_co_alarm`: `expiry_date`, `unmounted`
- `device_energy_management`: `power_range_adjustment`
- `power_topology`: `electrical_circuit_nodes`
- `window_covering`: `physical_closed_limit_lift`, `physical_closed_limit_tilt`, `current_position_lift`,
  `current_position_tilt`, `installed_open_limit_lift`, `installed_closed_limit_lift`, `installed_open_limit_tilt`,
  `installed_closed_limit_tilt`
- `thermostat`: `hvac_system_type_configuration`, `start_of_week`, `number_of_weekly_transitions`,
  `number_of_daily_transitions`, `max_thermostat_suggestions`, `thermostat_suggestions`,
  `current_thermostat_suggestion`, `thermostat_suggestion_not_following_reason`
- `color_control`: `white_point_x`, `white_point_y`, `color_point_rx`, `color_point_ry`, `color_point_r_intensity`,
  `color_point_gx`, `color_point_gy`, `color_point_g_intensity`, `color_point_bx`, `color_point_by`,
  `color_point_b_intensity`
- `occupancy_sensing`: `predicted_occupancy`
- `media_file_management`: `total_storage`, `available_storage`, `available_files`, `supported_mime_types`
- `audio_control`: `soft_muted`, `physically_muted`, `volume`, `min_device_volume`, `max_device_volume`,
  `max_device_volume_db`, `max_user_volume`, `default_step_size`, `set_volume_unmute_policy`,
  `increase_volume_unmute_policy`, `increase_volume_unmute_volume`, `decrease_volume_unmute_policy`, `start_up_muted`,
  `start_up_volume`, `bass`, `mid`, `treble`, `min_correction`, `max_correction`
- `camera_av_stream_management`: `image_rotation_discrete_angles`
- `test_hidden_manufacturer_specific`: `test_attribute`
