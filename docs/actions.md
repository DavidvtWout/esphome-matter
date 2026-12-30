Matter devices are controlled through clusters. A cluster groups related behavior, and commands are the operations sent
to that cluster. For example, the OnOff cluster has commands such as `on`, `off`, and `toggle`, while the LevelControl
cluster has commands for dimming.

Before a command can be sent, a client device (for example a button) must be [bound](./binding.md) to a server device
(for example a light).

Commands can use a complete Matter command path:

```yaml
matter.send_command:
  path: some_endpoint.on_off.toggle
```

Or the endpoint, cluster, and command can be written separately:

```yaml
matter.send_command:
  endpoint: some_endpoint
  cluster: on_off
  command: toggle
```

First define the endpoint that sends the commands and give it an `id`. This can be any device type, because the
[Binding cluster](./binding.md) is automatically added when it's needed:

```yaml
matter:
  endpoints:
    1:
      id: dimmer_endpoint
      # A dimmer_switch doesn't need specific configuration to be created so you can keep it "bare".
      dimmer_switch:
```

After the endpoint has been bound in your Matter controller, automations can call the command actions that are listed
below using that endpoint id:

```yaml
binary_sensor:
  - name: "Some button"
    on_click:
      matter.send_command: dimmer_endpoint.on_off.toggle # 1.on_off.toggle is also accepted
```

### Units

Internally command fields are integers and Matter defines the meaning of each field. For example, the transition time
for move and step commands is measured in multiples of 100ms. So a value of 15 means 1.5s. All command fields support
raw integer values, but it's recommended to specify the unit. This way, the unit is automatically converted to the
correct Matter value.

Light levels are divided into 254 steps and a percentage value is rounded to the nearest step. For rates, the `%/s` unit
can be used.

Some fields have a distinct set of accepted values. For example the `step_mode` of the `level_control.step` can be 0 or
1 meaning `up` or `down`. In the commands below, the supported string values are shown in the comment behind the field
name. These strings are automatically converted to the correct integer value.

So for example the following two commands are equivalent:

```yaml
matter.send_command:
  path: some_endpoint.level_control.step
  arguments:
    step_mode: down
    step_size: 50%
    transition_time: 1.5s

matter.send_command:
  path: some_endpoint.level_control.step
  arguments:
    step_mode: 1
    step_size: 127
    transition_time: 15
```

### enums

Some command arguments are "enums". These are actually integers but with names mapped to specific values. One such
example is the `move_mode` argument in some of the `level_control` commands. This is an integer with a value of either 0
or 1 where 0 means "up" and 1 means "down". In the commands below, the supported values are mentioned in the comment
behind the argument. esphome-matter supports either the name in snake_case format or the integer value.

### bitmasks

Arguments can also be of the "bitmask" type. Just like the enum, internally this is just an integer.

Take for example the `days_mask`. Each day is represented by a bit. `sunday:1`, `monday:2`, `tuesday:4`, `wednesday:8`
etc... The value is the sum of all active options.

```yaml
# A single mask can be applied directly;
days_mask: monday
# The following command args are all equivalent;
days_mask: ["saturday", "sunday"]
days_mask:
  - saturday
  - sunday
days_mask: 65
```

# send_event

Use `matter.send_event` to report something that happened on a local endpoint. A controller can subscribe to these
events and use them in automations. For example, a `generic_switch` can report a button press without being bound to a
light.

This example uses a momentary button connected between GPIO3 and ground on an ESP32-C6. Adjust the pin for your board.
esphome-matter infers the required switch features from the two events.

```yaml
matter:
  endpoints:
    1:
      id: button_endpoint
      generic_switch:

binary_sensor:
  - platform: gpio
    id: wall_button
    pin:
      number: GPIO3
      mode:
        input: true
        pullup: true
      inverted: true
    on_press:
      matter.send_event:
        path: button_endpoint.switch.initial_press
        fields:
          new_position: 1
    on_release:
      matter.send_event:
        path: button_endpoint.switch.short_release
        fields:
          previous_position: 1
```

Both events refer to position `1`. On release, `previous_position` identifies the button that was pressed. Sending an
event leaves the cluster's attributes unchanged.

Use `path: endpoint.cluster.event` or specify `endpoint`, `cluster` and `event` separately. The endpoint can be its
numeric ID or the name assigned with `id`. Put the event data under `fields`. See the
[event reference](generated/events.md) for the fields each event accepts.

# set_attribute

The `matter.set_attribute` action can be used to set an attribute on a cluster.

```yaml
matter.set_attribute:
  endpoint: some_endpoint
  cluster: level_control
  attribute: current_level
  # set_attribute also supports the shorter "path" option;
  # path: light_endpoint.level_control.current_level
  value: 127 # 50%
```

Use the raw Matter value or a lambda that returns it. For example, `current_level` uses `127` for half brightness. You
can also [convert an ESPHome value in a lambda](#converting-light-values).

Not all attributes can be set. For example, lists and structs aren't supported yet, and some attributes require
delegates in esp-matter, which haven't been implemented yet. See [this overview](dev/set-attribute-support.md) for the
attributes that can and can't be set.

# on_attribute

`on_attribute` runs an ESPHome automation when Matter reports an attribute update. The automation receives the raw
Matter value as `value`. For example, `on_off.on_off` supplies a boolean. Only scalar values are supported.

At startup, esphome-matter also reads each watched attribute and runs the automation with its current value if the read
succeeds. This lets you restore an ESPHome entity after a restart. Null values are ignored.

```yaml
matter:
  endpoints:
    1:
      on_off_light:
      on_attribute:
        on_off.on_off:
          light.control:
            id: light_id
            state: !lambda return value;
```

An update from `matter.set_attribute` can also trigger `on_attribute`, except for the
[attributes with a typed setter](dev/set-attribute-support.md#set-with-a-typed-setter). To prevent feedback loops,
esphome-matter ignores a `matter.set_attribute` action that writes back to the same endpoint, cluster and attribute
while the trigger is running. This protection ends when the automation yields, for example at a `delay`. If you write to
a different attribute or update an entity asynchronously, check whether its value has changed before writing back.

### Converting light values

The [conversion functions](../components/matter/matter_conversions.h) translate brightness, colour and colour
temperature between ESPHome and Matter. For example, to apply a Matter level to an existing dimmable ESPHome light with
ID `desk_lamp`, add this trigger to the Matter endpoint.

```yaml
on_attribute:
  level_control.current_level:
    light.control:
      id: desk_lamp
      brightness: !lambda return esphome::matter::conversion::from_matter::brightness(value);
```

In the other direction, `esphome::matter::conversion::to_matter::brightness(0.5f)` returns `127`. For standard two-way
synchronization, use the [`light_id` mapping](lights.md#pre-defined-behaviour).

# Cluster commands

For an extensive list of commands, see [generated/commands](generated/commands.md)

### Identify cluster

Identify commands make a device identify itself. This is mostly useful while commissioning or debugging, so you can
confirm which physical device is receiving commands.

```yaml
# Ask the device to identify itself for a number of seconds.
matter.send_command:
  path: some_endpoint.identify.identify
  arguments:
    identify_time: # s - Use 0s to stop identifying

# Trigger a specific identify effect, if the bound device supports it.
matter.send_command:
  path: some_endpoint.identify.trigger_effect
  arguments:
    effect_identifier: # Either blink, breathe, okay, channel_effect, finish_effect or stop_effect
    # effect_variant: 0 - Depends on the specific device what options are supported.
```

### OnOff cluster

OnOff commands are used for simple binary devices such as lights, plugs and relays.

```yaml
# Turn off, turn on, or toggle a bound device. These have no arguments so the shorthand notation is possible.
matter.send_command: some_endpoint.on_off.on
matter.send_command: some_endpoint.on_off.off
matter.send_command: some_endpoint.on_off.toggle

# Turn off with a visual effect, if the bound device supports it.
# Common effect_identifier values are 0=delayed all off and 1=dying light.
matter.send_command:
  path: some_endpoint.on_off.off_with_effect
  arguments:
    effect_identifier: # Either delayed_all_off or dying_light
    # effect_variant: 0

# This command allows the recall of the settings when the device was turned off.
matter.send_command: some_endpoint.on_off.on_with_recall_global_scene

# Intended for motion sensors temporarily turning on a light.
# Official description: This command allows devices to be turned on for a specific duration with a
#  guarded off duration so that SHOULD the device be subsequently turned off, further OnWithTimedOff
#  commands, received during this time, are prevented from turning the devices back on.
matter.send_command:
  path: some_endpoint.on_off.on_with_timed_off
  arguments:
    on_time: # s
    # on_off_control: [] # Bitmap option: accept_only_when_on
    # off_wait_time: 0s # Time before accepting another on_with_timed_off command.
```

### LevelControl cluster

LevelControl commands are used for dimming. Levels can be percentages or raw Matter brightness levels, normally `0` to
`254`.

The commands with `_with_on_off` also affect the OnOff state, which is usually what you want. For example, moving to a
non-zero level may turn the light on, and moving to level `0` may turn it off. The commands without `_with_on_off` only
change the level and do not directly change the OnOff state.

```yaml
# Move directly to a brightness level.
matter.send_command:
  path: some_endpoint.level_control.move_to_level
  arguments:
    level: # %
    # transition_time: 0s

# Move continuously up or down until a stop command is sent or the device
# reaches its minimum/maximum level.
matter.send_command:
  path: some_endpoint.level_control.move
  arguments:
    move_mode: # Either up or down.
    rate: # %/s

# Step once by a fixed amount.
matter.send_command:
  path: some_endpoint.level_control.step
  arguments:
    step_mode: # Either up or down
    step_size: # %
    # transition_time: 0s

# Stop a previous move command.
matter.send_command: some_endpoint.level_control.stop

# Move directly to a brightness level and allow the device to update OnOff state.
matter.send_command:
  path: some_endpoint.level_control.move_to_level_with_on_off
  arguments:
    level: # %
    # transition_time: 0s

# Move continuously up or down and allow the device to update OnOff state.
matter.send_command:
  path: some_endpoint.level_control.move_with_on_off
  arguments:
    move_mode: # Either up or down
    rate: # %/s

# Step once by a fixed amount and allow the device to update OnOff state.
matter.send_command:
  path: some_endpoint.level_control.step_with_on_off
  arguments:
    step_mode: # Either up or down
    step_size: # %
    # transition_time: 0s

# Stop a previous move-with-on-off command.
matter.send_command: some_endpoint.level_control.stop_with_on_off
```

### ColorControl cluster

ColorControl commands are used both for colour temperature control and RGB colour control.

##### Temperature

Colour temperature control is supported by all `Color Temperature Light` and `Extended Color Light` devices. Colour
temperature is measured in mireds, which is nice because ESPHome also uses mireds.

```yaml
# This command will move the device to the requested color temperate using a transition.
matter.send_command:
  path: some_endpoint.color_control.move_to_color_temperature
  arguments:
    color_temperature_mireds:
    # transition_time: 0s

# This command allows the color temperature of the light to be moved at a specified rate.
matter.send_command:
  path: some_endpoint.color_control.move_color_temperature
  arguments:
    move_mode: # enum: stop, up, down
    rate:
    # color_temperature_minimum_mireds: 0
    # color_temperature_maximum_mireds: 0

# This command allows the color temperature of the light to be stepped with a specified step size.
matter.send_command:
  path: some_endpoint.color_control.step_color_temperature
  arguments:
    step_mode: # enum: up, down
    step_size:
    # transition_time: 0s
    # color_temperature_minimum_mireds: 0
    # color_temperature_maximum_mireds: 0
```

##### Colour

Colour control using the [CIE 1931 colour space](https://en.wikipedia.org/wiki/CIE_1931_color_space) is supported by all
`Extended Color Light` devices. In this system, colours are defined with their X and Y coordinates. Values should
between 0.0 and 1.0 except for the rates, which should be between -0.5 and 0.5.

```yaml
# This command will move the device to the requested color using a transition.
matter.send_command:
  path: some_endpoint.color_control.move_to_color
  arguments:
    color_x:
    color_y:
    # transition_time: 0s

# This command will change the color of the device with a requested rate.
matter.send_command:
  path: some_endpoint.color_control.move_color
  arguments:
    rate_x:
    rate_y:

# This command will change the color of the device using a step and transition.
matter.send_command:
  path: some_endpoint.color_control.step_color
  arguments:
    step_x:
    step_y:
    # transition_time: 0s

# This command allows a color loop to be activated such that the color light cycles through its range of hues.
matter.send_command:
  path: some_endpoint.color_control.color_loop_set
  arguments:
    # update_flags: [] # bitmap: update_action, update_direction, update_time, update_start_hue
    action: # enum: deactivate, activate_from_color_loop_start_enhanced_hue, activate_from_enhanced_current_hue
    direction: # enum: decrement, increment
    time:
    start_hue:

# This command is provided to allow MoveTo and Step commands to be stopped.
matter.send_command: some_endpoint.color_control.stop_move_step
```

##### Hue / Saturation

Hue / saturation control is an optional feature for the ColorControl cluster so not all "Extended Color Light" devices
support this.

There are also "enhanced" commands. These use int16u instead of int8u for hue. Again, this is an optional feature on top
of hue / saturation support. So not all devices that support the standard hue / saturation control also support the
extended hue commands. You can find the extended commands at the [ColorControl](generated/commands.md#colorcontrol)
section of commands.md.

Hue values are recommened to be specifies as angles using the `°` suffix (e.g.: `90°`). Hue rates can be specified as
string with unit `°/s` Saturation should be specified as a value between 0.0 and 1.0.

```yaml
# This command will move the device to the requested hue using a transition.
matter.send_command:
  path: some_endpoint.color_control.move_to_hue
  arguments:
    hue:
    direction: # enum: shortest, longest, up, down
    # transition_time: 0s

# This command will change the hue of the device with a requested rate.
matter.send_command:
  path: some_endpoint.color_control.move_hue
  arguments:
    move_mode: # enum: stop, up, down
    rate:

# This command will change the hue of the device using a step and transition.
matter.send_command:
  path: some_endpoint.color_control.step_hue
  arguments:
    step_mode: # enum: up, down
    step_size:
    # transition_time: 0s

# This command will move the device to the requested saturation using a transition.
matter.send_command:
  path: some_endpoint.color_control.move_to_saturation
  arguments:
    saturation:
    # transition_time: 0s

# This command will change the saturation of the device with a requested rate.
matter.send_command:
  path: some_endpoint.color_control.move_saturation
  arguments:
    move_mode: # enum: stop, up, down
    rate:

# This command will change the saturation of the device using a step and transition.
matter.send_command:
  path: some_endpoint.color_control.step_saturation
  arguments:
    step_mode: # enum: up, down
    step_size:
    # transition_time: 0s

# This command will move the device to the requested hue and saturation using a transition.
matter.send_command:
  path: some_endpoint.color_control.move_to_hue_and_saturation
  arguments:
    hue:
    saturation:
    # transition_time: 0s

# This command is provided to allow MoveTo and Step commands to be stopped.
matter.send_command: some_endpoint.color_control.stop_move_step
```
