# AGENTS.md

Guidance for coding agents working in this repository.

ESPHome external component that adds Matter 1.6 support to ESP32 devices (ESP-IDF framework only), over Wi-Fi or Thread.

It builds on two layers, both forks maintained for this project on `esphome-matter-<version>` branches:

- **connectedhomeip (CHIP)**, the reference implementation of Matter.
  [DavidvtWout/connectedhomeip](https://github.com/DavidvtWout/connectedhomeip) is a fork of
  [project-chip/connectedhomeip](https://github.com/project-chip/connectedhomeip) that lets ESPHome manage Wi-Fi and
  OpenThread while CHIP shares the existing network stacks and advertises Matter services. The fork also changes when
  service discovery becomes ready and locks OpenThread while reading Thread diagnostics.
- **esp-matter**, Espressif's SDK on top of CHIP. [DavidvtWout/esp-matter](https://github.com/DavidvtWout/esp-matter) is
  a fork of [espressif/esp-matter](https://github.com/espressif/esp-matter) whose main change is that its CHIP submodule
  points to the fork above.

Firmware builds don't use these repositories directly. They download the packaged
[davidvtwout/esp_matter](https://components.espressif.com/components/davidvtwout/esp_matter) component, which includes
CHIP, from the ESP Component Registry. The version is pinned in `to_code` in `components/matter/__init__.py`, so a
change in either fork only takes effect once a new version is published and the pin is updated. To test unpublished
changes, use the commented-out `path=` option there.

## Project direction

esphome-matter should mainly be a translation layer between Matter and ESPHome. The actual behaviour of a device
preferably already exists in ESPHome itself, so keep device type implementations in C++ limited.

The idea is that most device types can eventually be implemented purely in YAML, as packages in `packages/`. The
building blocks for this are:

- `on_attribute` triggers and the `matter.set_attribute` action, to keep Matter attributes and ESPHome entities in sync.
- `matter.send_command` and `matter.send_event` actions.
- The converter functions in `esphome::matter::conversion::to_matter` and `from_matter` (`matter_conversions.h`), which
  can be used in lambdas.
- An `on_command` trigger, which is planned but not implemented yet.

A package is also a quick way to prototype a new device type. If something can't be done in YAML yet, prefer adding the
missing generic building block over writing C++ for that one device type.

The light packages are examples of this approach, although the `light_id` option, which is implemented in C++, is still
recommended for normal use of lights.

## Personal instructions

Check for an `AGENTS.local.md` in the repository root and read it if it exists. It is listed in `.gitignore` and may
contain more, personal instructions from the developer you're working with. Where the two files conflict,
`AGENTS.local.md` takes precedence. Don't commit it or copy its contents into tracked files.

## Contributing

Keep changes small and reviewable, and split bigger ones into steps. See `CONTRIBUTING.md` for the project's guidelines,
including those on AI usage.

## Commands

CI installs ESPHome and pytest in a `.venv`, which the scripts in `tools/` prefer over whatever is on `PATH`. The Nix
dev shell (`nix develop`) provides ESPHome but not pytest. Its plain `esphome` is the latest release; specific releases
are available as `esphome-<version>` (e.g. `esphome-2026.12.2`).

```sh
python -m venv .venv && .venv/bin/python -m pip install esphome==2026.12.2 pytest

tools/validate-configs     # `esphome config` on every fixture in tests/configs (seconds, no toolchain needed)
tools/run_tests            # unit tests, plus integration tests if a fixture has been compiled before

# Single test. Must be `python -m pytest` from the repo root; bare `pytest` can't import `components`.
.venv/bin/python -m pytest tests/unit/test_feature_conformance.py::test_feature_cascading

esphome compile tests/configs/esp32-wifi.yaml                          # slow, downloads the toolchain and builds everything
esphome -s esp32_variant ESP32H2 compile tests/configs/esp32-thread.yaml
```

`esphome config` runs schema and final validation but no codegen, so changes to `to_code`, `Endpoint.register` or C++
are only really exercised by a compile (`test_feature_conformance.py` covers a bit of codegen using a `MockObj`).

Integration tests compare the data model with the esp-matter sources in
`tests/configs/.esphome/build/*/managed_components/`, or in `$ESP_MATTER_SOURCE`. Only the device types in
`tests/integration/required_device_types.py` and their clusters have to pass; the rest may fail.

Formatting is done by pre-commit hooks that `nix develop` generates: clang-format, ruff-format, ruff import sorting,
prettier (md/yaml) and nixfmt. `.clang-format` is a copy of ESPHome's and the ruff rules in `pyproject.toml` are based
on ESPHome's. The hooks only enforce import sorting from those rules, since the code doesn't pass all of them yet.

## Architecture

### Generated data model drives the YAML schema

`components/matter/data_model/data/{clusters,device_types}.json` and `docs/generated/*.md` are generated from
connectedhomeip's ZAP XML by `tools/zap_converter.py`. Never edit them by hand. Things esp-matter doesn't support go in
the converter's exclusion lists. The converter's default paths are relative to `tools/` and expect a connectedhomeip
checkout next to this repo. It needs PyYAML, so run it with a Python that has ESPHome installed:

```sh
cd tools && ../.venv/bin/python zap_converter.py
```

Corrections go in `data_model/data/overrides.yaml`, which explains the available keys at the top. `overrides.py` merges
them into the generated data at import time, so they take effect without running the converter. Only changes to the
`default` of a command argument need a new run, to update `docs/generated/`.

The Python modules in `data_model/` load the data at import time into `CLUSTERS` and `DEVICE_TYPES`. Endpoint schemas,
`on_attribute` triggers and action validation are all derived from these, so YAML keys (`conf_key`, snake_case) aren't
listed anywhere by hand. One cluster has several independent spellings: `conf_key`, `espm_namespace` (esp-matter C++),
`chip_fqn`/`chip_include` (CHIP C++) and `sdkconfig_option`. When a derived spelling is wrong, override it in
`overrides.yaml`.

### From YAML to firmware

1. **Final validation** (`_final_validate` → `build_endpoints`) creates an `Endpoint` per configured endpoint and scans
   the _entire_ ESPHome config for `matter.set_attribute` and `matter.send_event` actions. `Endpoint.resolve()` uses
   Matter conformance rules (`data_model/conformance.py`) to infer which cluster features those usages need. The result
   is kept in `CORE.data["matter"]["endpoints"]` for codegen.
2. **Codegen** (`Endpoint.register`) emits one C++ lambda per endpoint that creates its device types, clusters and
   features through the esp-matter API. If a cluster has "choice" features, all of its features must be in the
   `feature_flags` of the cluster config at creation. The features of other clusters are added afterwards. The docstring
   of `Endpoint.register` explains the esp-matter quirks behind this.
3. `register_endpoints` sets every `CONFIG_SUPPORT_*_CLUSTER` sdkconfig option explicitly, so unused clusters aren't
   compiled. A few are always enabled because esp-matter doesn't guard them properly.
4. **Boot** (`MatterComponent::setup`) loads or generates the commissioning data in NVS, creates the node, runs the
   endpoint lambdas, starts Matter, and only then initializes the entity mappings.

Actions pass their arguments as esp-matter's JSON-to-TLV strings, e.g. `{"0:U8":0,"1:U16":10}` (`_build_data` in
`actions.py`). `matter.send_command` goes to the devices bound to the endpoint, not to the local cluster. The
per-command `matter.<cluster>.<command>` actions are deprecated.

### Runtime: two threads and two kinds of clusters

ESPHome entities live on the main loop and Matter attributes on the CHIP thread. Hop from ESPHome to Matter with
`PlatformMgr().ScheduleWork` (or take `ScopedChipStackLock`), and from Matter to ESPHome with `defer_to_main_loop`.
Attribute callbacks run on the CHIP thread.

Two-way sync needs echo suppression: `synchronizing_from_matter_` for lights and `MatterAttributeDispatchGuard` for
`matter.set_attribute` inside an `on_attribute` trigger.

esp-matter mixes _legacy_ clusters (`esp_matter::attribute::update` works) with _code-driven_ ones, where a CHIP class
owns the value. Its read-only attributes can only be changed with a setter of the class. The setters are listed as
`chip_setter` in `data_model/data/overrides.yaml`, and are used by both sensors and `matter.set_attribute`.

ESPHome entities are mapped by subclasses of `MatterEndpointMappingBase` in `components/matter/entities/`.

### ESPHome owns the network stacks

Matter attaches to the Wi-Fi or OpenThread stack that ESPHome has already started and must not start its own.

DNS-SD uses CHIP's own implementation everywhere. On Wi-Fi and Ethernet, it shares the mDNS component with ESPHome. On
Thread, it shares OpenThread's SRP client: ESPHome sets up the host, and CHIP adds its services to it. OpenThread only
supports one set of SRP callbacks, so attaching CHIP replaces ESPHome's, which only log. Matter must therefore be set up
after ESPHome's SRP component. Sharing the client depends on changes in the CHIP fork.

On Wi-Fi, `setup()` sets CHIP's station mode to `ApplicationControlled` before starting Matter. The CHIP fork keeps that
mode during its Wi-Fi init, so it only follows the state of the connection and never manages it.

With ESPHome's `openthread` component, `CONFIG_ESP_MATTER_ENABLE_OPENTHREAD` is off. Before starting Matter, `setup()`
calls `ThreadStackManagerImpl::_AttachToThreadStack()` to attach CHIP to the existing instance. After startup it
schedules the DNS-SD advertiser for stored fabrics and registers CHIP's Thread state callback. It also forwards the
current role if Thread is already connected, since CHIP missed the initial connection event.

CHIP completes DNS-SD initialization when Wi-Fi has an IPv6 address or OpenThread has found an SRP server. This lets
CHIP resume stored subscriptions and esp-matter initialize the binding manager. Calling `binding_manager_init()` again
from `setup()` can start lookups before the network is ready.

Don't reintroduce linker wraps for `openthread_init_stack` or `openthread_launch_task`, or replace the generated
top-level `CMakeLists.txt`. Both approaches conflict with ESPHome's build generation.

## Compatibility

The minimum is `MIN_ESPHOME_VERSION` in `components/matter/__init__.py`; the aim is to support the latest ESPHome
release plus about three months of older ones. CI validates against several versions, so guard ESPHome APIs that don't
exist in all of them.

When a guard can be removed once support for an older release is dropped, add a TODO comment that names the version:

```python
# TODO: remove this guard when esphome-matter requires ESPHome >=<version>
```

Only the native ESP-IDF toolchain is tested. `toolchain: platformio` is deprecated and untested, but not blocked;
ESPHome removes it in 2027.2.0.
