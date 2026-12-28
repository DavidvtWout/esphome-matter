import logging

import esphome.codegen as cg
import esphome.config_validation as cv
import esphome.final_validate as fv
from esphome.components.esp32 import (
    add_idf_component,
    add_idf_sdkconfig_option,
    get_esp32_variant,
    request_bluetooth,
    request_wifi,
    require_certificate_bundle,
    require_vfs_select,
)
from esphome.components.esp32_ble import NO_BLUETOOTH_VARIANTS
from esphome.components.wifi import variant_has_wifi
from esphome.const import (
    CONF_ENABLE_IPV6,
    CONF_ID,
    Framework,
)
from esphome.core import CORE, HexInt
from esphome.coroutine import CoroPriority, coroutine_with_priority
from esphome.helpers import cpp_string_escape, write_file_if_changed
from esphome.loader import get_component
from esphome.types import ConfigType

from .actions import register_bound_command_actions
from .commissioning.pairing_code import decode_pairing_code, validate_pairing_code
from .const import *
from .endpoints import (
    ENDPOINT_SCHEMA,
    build_endpoints,
    register_endpoints,
)
from .types import MatterComponent

_LOGGER = logging.getLogger(__name__)

register_bound_command_actions()

CODEOWNERS = ["@DavidvtWout"]

AUTO_LOAD = ["network"]

MIN_ESPHOME_VERSION = "2026.9.0"
# Used by CI: tools/esp-matter-version parses this file to get the version for the esp-matter
# cache key. Don't rename this constant and keep it a plain string.
ESP_MATTER_VERSION = "1.6.1~6"


def _configure_basic_information(config):
    lines = ["#pragma once"]
    for config_option, define in (
        (CONF_VENDOR_NAME, "CHIP_DEVICE_CONFIG_DEVICE_VENDOR_NAME"),
        (CONF_PRODUCT_NAME, "CHIP_DEVICE_CONFIG_DEVICE_PRODUCT_NAME"),
        (
            CONF_HARDWARE_VERSION_STRING,
            "CHIP_DEVICE_CONFIG_DEFAULT_DEVICE_HARDWARE_VERSION_STRING",
        ),
    ):
        if value := config.get(config_option):
            lines.append(f"#define {define} {cpp_string_escape(value)}")
    header_path = CORE.relative_build_path("esphome_matter_project_config.h")
    write_file_if_changed(header_path, "\n".join(lines) + "\n")
    add_idf_sdkconfig_option("CONFIG_CHIP_PROJECT_CONFIG", str(header_path))

    for config_option, sdk_option in (
        (CONF_VENDOR_ID, "CONFIG_DEVICE_VENDOR_ID"),
        (CONF_PRODUCT_ID, "CONFIG_DEVICE_PRODUCT_ID"),
        (CONF_HARDWARE_VERSION, "CONFIG_DEFAULT_DEVICE_HARDWARE_VERSION"),
    ):
        if value := config.get(config_option):
            if sdk_option.endswith("_ID"):
                value = HexInt(value)
            add_idf_sdkconfig_option(sdk_option, value)


def _truncate(string: str, length: int):
    if len(string) > length:
        _LOGGER.warning(f"{string} got truncated to {length} characters")
        return string[:length]
    return string


CONFIG_SCHEMA = cv.All(
    cv.Schema(
        {
            cv.GenerateID(): cv.declare_id(MatterComponent),
            # Only required when it can't be derived. See _resolve_connectivity().
            cv.Optional(CONF_CONNECTIVITY): cv.one_of(
                "wifi", "thread", "ethernet", lower=True
            ),
            cv.Optional(CONF_PAIRING_CODE): validate_pairing_code,
            # Vendor name
            cv.Optional(CONF_VENDOR_NAME, default="ESPHome"): cv.All(
                cv.string_strict, cv.Length(min=1, max=32)
            ),
            # Vendor ID
            cv.Optional(CONF_VENDOR_ID): cv.int_range(min=1, max=0xFFFE),
            # Product name
            cv.Optional(
                CONF_PRODUCT_NAME,
                default=_truncate(CORE.name, 32),
            ): cv.All(cv.string_strict, cv.Length(min=1, max=32)),
            # Product ID
            cv.Optional(CONF_PRODUCT_ID): cv.int_range(min=1, max=0xFFFE),
            # Hardware version
            cv.Optional(CONF_HARDWARE_VERSION): cv.int_range(min=0, max=0xFFFF),
            # Hardware version string
            cv.Optional(CONF_HARDWARE_VERSION_STRING): cv.All(
                cv.string_strict, cv.Length(min=0, max=64)
            ),
            # Endpoints
            cv.Optional(CONF_ENDPOINTS, default={}): cv.Schema(
                {
                    cv.int_range(min=0, max=65534): ENDPOINT_SCHEMA,
                }
            ),
        }
    ).extend(cv.COMPONENT_SCHEMA),
    cv.only_on_esp32,
    cv.only_with_framework(Framework.ESP_IDF),
)


# TODO: try to get variant_has_thread() into upstream esphome. It already has variant_has_wifi().
def _variant_has_thread() -> bool:
    from esphome.components.openthread import _validate_platform

    try:
        _validate_platform({})
    except cv.Invalid:
        return False
    return True


# TODO: openthread + ethernet with connectivity: ethernet still breaks...
def _resolve_connectivity(config: ConfigType) -> str:
    connectivities = []
    if "openthread" in CORE.loaded_integrations:
        connectivities.append(CONNECTIVITY_THREAD)
    if "wifi" in CORE.loaded_integrations:
        connectivities.append(CONNECTIVITY_WIFI)
    if "ethernet" in CORE.loaded_integrations:
        connectivities.append(CONNECTIVITY_ETHERNET)

    if CONNECTIVITY_THREAD in connectivities and CONNECTIVITY_WIFI in connectivities:
        raise cv.Invalid(
            "esphome-matter doesn't support both thread and wifi being enabled at the same time."
        )

    # TODO: stop api and mqtt from restarting device in BLE commissioning mode
    if len(connectivities) == 0:
        for component in ("api", "mqtt"):
            if component in CORE.loaded_integrations:
                raise cv.Invalid(
                    f"The {component} component is currently incompatible with matter BLE commissioning mode since it doesn't correctly detect network connectivity. It won't accept any client connections and reboots the device every 15 minutes. Either disable the {component} component or enable at least one of openthread, wifi, or ethernet."
                )
        if "esp32_ble" in CORE.loaded_integrations:
            # Getting Bluedroid to work with matter is a dead-end... esphome should switch over to nimble anyway, so
            # if you need BLE commissioning and the esp32_ble in the same config, try to talk some sense into the
            # maintainers of esphome to switch over to nimble ;)
            raise cv.Invalid(
                "ESPHome's Bluetooth components can't be combined with matter BLE commissioning mode, because they "
                "need a different Bluetooth stack. Either remove them, or enable openthread, wifi, or ethernet to "
                "commission the device over the network instead."
            )

    variant = get_esp32_variant()
    has_wifi_radio = variant_has_wifi(variant)
    has_thread_radio = _variant_has_thread()
    has_ble_radio = variant not in NO_BLUETOOTH_VARIANTS

    if len(connectivities) == 0 and not has_ble_radio:
        raise cv.Invalid(
            f"{variant} doesn't support BLE commissioning. Please enable at least one of openthread, wifi, or ethernet."
        )

    connectivity = config.get(CONF_CONNECTIVITY)
    if connectivity is None:
        if len(connectivities) == 0:
            if has_thread_radio and has_wifi_radio:
                raise cv.Invalid(
                    f"{variant} supports both WiFi and Thread. Please set matter.connectivity to either of these."
                )
            elif has_thread_radio:
                return CONNECTIVITY_THREAD
            elif has_wifi_radio:
                return CONNECTIVITY_WIFI
            else:
                raise cv.Invalid(
                    f"{variant} doesn't support wifi or thread. Please enable ethernet."
                )
        elif len(connectivities) == 1:
            return connectivities[0]
        else:
            raise cv.Invalid(
                f"Multiple connectivity options are enabled ({', '.join(connectivities)}). Please set matter.connectivity to either of these."
            )
    else:
        if len(connectivities) == 0:
            if connectivity == CONNECTIVITY_THREAD and not has_thread_radio:
                raise cv.Invalid(
                    f"matter.connectivity is set to 'thread' but {variant} doesn't support thread."
                )
            if connectivity == CONNECTIVITY_WIFI and not has_wifi_radio:
                raise cv.Invalid(
                    f"matter.connectivity is set to 'wifi' but {variant} doesn't support Wi-Fi."
                )
            if connectivity == CONNECTIVITY_ETHERNET:
                raise cv.Invalid(
                    f"matter.connectivity is set to 'ethernet'. Please configure the ethernet component or select another connectivity option."
                )
        else:
            if connectivity not in connectivities:
                component = connectivity
                if connectivity == CONNECTIVITY_THREAD:
                    component = "openthread"
                raise cv.Invalid(
                    f"matter.connectivity is set to '{connectivity}'. Please configure the '{component}' component"
                )
        return connectivity


def _final_validate(config: dict):
    cv.validate_esphome_version(MIN_ESPHOME_VERSION)
    full_config = fv.full_config.get()

    # TODO: remove this warning when esphome-matter requires ESPHome >=2027.2.0
    if CORE.using_toolchain_platformio:
        _LOGGER.warning(
            "esphome-matter is no longer tested with the PlatformIO toolchain. "
            "Please use `toolchain: esp-idf` instead."
        )

    network_config = full_config.get("network", {})
    if not network_config.get(CONF_ENABLE_IPV6, False):
        raise cv.Invalid(
            "Matter requires IPv6 to be enabled in the network component. "
            "Please set `enable_ipv6: true` in the `network` configuration."
        )

    # Stored for to_code(), just like the endpoints.
    CORE.data.setdefault(CONF_MATTER, {})[CONF_CONNECTIVITY] = _resolve_connectivity(
        config
    )

    # Should be done during validation instead of codegen to make sure an invalid config fails early.
    build_endpoints(config, full_config)


FINAL_VALIDATE_SCHEMA = _final_validate


# Must run after wifi, ethernet and openthread (COMMUNICATION), and after mdns (NETWORK_SERVICES) so that
# matter can override the sdkconfig options set by mdns.
@coroutine_with_priority(CoroPriority.NETWORK_SERVICES - 1)
async def to_code(config: ConfigType):
    # Make ESPHome also copy the C++ files in subdirectories like entities/.
    get_component("matter").recursive_sources = True

    var = cg.new_Pvariable(config[CONF_ID])
    await cg.register_component(var, config)

    # Github repo: https://github.com/DavidvtWout/esp-matter
    # ESP registry: https://components.espressif.com/components/davidvtwout/esp_matter
    add_idf_component(
        name="davidvtwout/esp_matter",
        ref=ESP_MATTER_VERSION,
        # When testing, package esp_matter, rename to davidvtwout__esp_matter and uncomment the following line.
        # path="/path/to/esp-matter/dist/davidvtwout__esp_matter",
    )

    cg.add_define("USE_MATTER")

    # esp_matter's CMakeLists.txt defaults EXECUTABLE_COMPONENT_NAME to "main", but ESPHome
    # names the app component "src".
    cg.add_cmake_arg("EXECUTABLE_COMPONENT_NAME", "src")

    # connectedhomeip uses mbedTLS HKDF-SHA256 to derive Matter keys.
    add_idf_sdkconfig_option("CONFIG_MBEDTLS_HKDF_C", True)

    # I don't think this is actually needed. Only reason seems to be that esp_http_client is in esp-matter/CMakeLists.txt.
    # TODO: remove esp_http_client from esp-matter/CMakeLists.txt?
    require_certificate_bundle()

    # TODO: remove this try-except when esphome-matter requires ESPHome >=2026.10.0
    try:
        from esphome.components.esp32 import require_mbedtls_tls_extras

        # connectedhomeip's crypto PAL uses AES-CCM (mbedtls_ccm_*). Since ESPHome 2026.10
        # CONFIG_MBEDTLS_CCM_C is trimmed unless a component requires it, so without this the
        # link fails with "undefined reference to mbedtls_ccm_init" (Matter over WiFi).
        require_mbedtls_tls_extras(("CONFIG_MBEDTLS_CCM_C",))
    except ImportError:
        # Older ESPHome does not trim CCM, nothing to request.
        pass

    if CONF_PAIRING_CODE in config:
        passcode, discriminator = decode_pairing_code(config[CONF_PAIRING_CODE])
        cg.add_define("MATTER_PASSCODE", passcode)
        cg.add_define("MATTER_DISCRIMINATOR", discriminator)
        # Use ConfigCommissionableDataProvider instead of connectedhomeip's own provider,
        # which can only read these values from NVS.
        add_idf_sdkconfig_option("CONFIG_CUSTOM_COMMISSIONABLE_DATA_PROVIDER", True)
    _configure_basic_information(config)

    # ESPHome 2026.11+ disables IPv4 by default for Thread-only configs. If IPv4 support
    # isn't disabled in connectedhomeip too, the build fails.
    enable_ipv4 = CORE.config.get("network", {}).get("enable_ipv4", True)
    add_idf_sdkconfig_option("CONFIG_DISABLE_IPV4", not enable_ipv4)

    # Increase the commissioning window timeout from 15m to 48h.
    add_idf_sdkconfig_option("CONFIG_ENABLE_BLE_EXT_ANNOUNCEMENT", True)
    add_idf_sdkconfig_option("CONFIG_CHIP_DISCOVERY_TIMEOUT_SECS", 48 * 3600)

    # CONFIG_USE_MINIMAL_MDNS=n makes connectedhomeip use the espressif/mdns component.
    add_idf_sdkconfig_option("CONFIG_USE_MINIMAL_MDNS", False)

    connectivity = CORE.data[CONF_MATTER][CONF_CONNECTIVITY]
    use_openthread = "openthread" in CORE.loaded_integrations
    use_wifi = "wifi" in CORE.loaded_integrations
    use_ethernet = "ethernet" in CORE.loaded_integrations
    ble_commissioning = not use_openthread and not use_wifi and not use_ethernet

    # CONFIG_ENABLE_MATTER_OVER_THREAD is enabled by default and must explicitly be disabled when not needed.
    add_idf_sdkconfig_option(
        "CONFIG_ENABLE_MATTER_OVER_THREAD", connectivity == CONNECTIVITY_THREAD
    )
    if connectivity == CONNECTIVITY_THREAD and not ble_commissioning:
        # Prevent esp-matter from trying to initialize another openthread stack.
        add_idf_sdkconfig_option("CONFIG_ESP_MATTER_ENABLE_OPENTHREAD", False)
    if connectivity == CONNECTIVITY_THREAD:
        add_idf_sdkconfig_option("CONFIG_LWIP_IPV6_NUM_ADDRESSES", 6)

    add_idf_sdkconfig_option("CONFIG_ENABLE_WIFI_AP", False)
    # CONFIG_ENABLE_WIFI_STATION is enabled by default and must explicitly be disabled when not needed.
    add_idf_sdkconfig_option(
        "CONFIG_ENABLE_WIFI_STATION", connectivity == CONNECTIVITY_WIFI
    )
    if connectivity in (CONNECTIVITY_WIFI, CONNECTIVITY_ETHERNET):
        # lwIP must add the route to the thread network via the border router to its routing table.
        add_idf_sdkconfig_option("CONFIG_LWIP_IPV6_ND6_ROUTE_INFO_OPTION_SUPPORT", True)

    # Has nothing to do with telemetry... But this is how connectedhomeip names the option that enables ethernet.
    add_idf_sdkconfig_option(
        "CONFIG_ENABLE_ETHERNET_TELEMETRY", connectivity == CONNECTIVITY_ETHERNET
    )

    # CONFIG_ENABLE_CHIPOBLE is enabled by default and must explicitly be disabled when not needed.
    add_idf_sdkconfig_option("CONFIG_ENABLE_CHIPOBLE", ble_commissioning)

    # If no network is configured, commissioning over the network isn't possible and esphome-matter must fall
    # back to BlueTooth (BLE) commissioning (the default for most matter devices). In this mode, the device can be
    # commissioned as matter-over-thread or matter-over-wifi device depending on the hardware capabilities of the
    # device. If the device supports both, matter.connectivity must be set to resolve this ambiguity.
    if ble_commissioning:
        if connectivity == CONNECTIVITY_THREAD:
            # OpenThread's main loop uses select() on eventfds. ESPHome's openthread component normally requires
            # this but it isn't loaded in BLE commissioning mode.
            require_vfs_select()

            add_idf_sdkconfig_option("CONFIG_OPENTHREAD_ENABLED", True)
            add_idf_sdkconfig_option("CONFIG_OPENTHREAD_CLI", False)
            add_idf_sdkconfig_option("CONFIG_OPENTHREAD_CONSOLE_ENABLE", False)
            add_idf_sdkconfig_option("CONFIG_OPENTHREAD_SRP_CLIENT", True)

            # TODO: remove this try-except when esphome-matter requires ESPHome >=2026.10.0
            try:
                from esphome.components.esp32 import require_mbedtls_tls_extras

                # OpenThread signs SRP updates with deterministic ECDSA. Without it, every update fails on the
                # device itself with a misleading "SRP update error: internal server error". ESPHome's openthread
                # component normally requires this but it isn't loaded in BLE commissioning mode.
                require_mbedtls_tls_extras(("CONFIG_MBEDTLS_ECDSA_DETERMINISTIC",))
            except ImportError:
                # Older ESPHome does not trim deterministic ECDSA, nothing to request.
                pass
        if connectivity == CONNECTIVITY_WIFI:
            request_wifi()

            # ESPHome's mdns component disables this when `wifi` isn't configured. But connectedhomeip brings up
            # the Wi-Fi station itself after BLE commissioning, and mdns must run on it to make the device discoverable.
            # TODO: try to get this fixed in esphome itself
            add_idf_sdkconfig_option("CONFIG_MDNS_PREDEF_NETIF_STA", True)

        request_bluetooth()
        # This excludes ESPHome's own BLE components, which need Bluedroid. See _resolve_connectivity().
        add_idf_sdkconfig_option("CONFIG_BT_BLUEDROID_ENABLED", False)
        add_idf_sdkconfig_option("CONFIG_BT_NIMBLE_ENABLED", True)
        add_idf_sdkconfig_option("CONFIG_BT_NIMBLE_ENABLE_CONN_REATTEMPT", False)

    await register_endpoints(var, config)

    if connectivity == CONNECTIVITY_ETHERNET:
        # ESPHome owns the Ethernet hardware, but the Network Commissioning cluster starts connectedhomeip's own
        # Ethernet driver. The Matter spec allows leaving out this cluster when the network is configured outside
        # of Matter. Must run after register_endpoints(), which enables all mandatory root node clusters.
        add_idf_sdkconfig_option("CONFIG_CUSTOM_NETWORK_CONFIG", True)
        add_idf_sdkconfig_option("CONFIG_SUPPORT_NETWORK_COMMISSIONING_CLUSTER", False)
        add_idf_sdkconfig_option("CONFIG_ETHERNET_NETWORK_COMMISSIONING_DRIVER", False)

    if connectivity == CONNECTIVITY_THREAD:
        # Optional in the Matter spec, but controllers use it to show the Thread network name and routing role.
        add_idf_sdkconfig_option(
            "CONFIG_SUPPORT_THREAD_NETWORK_DIAGNOSTICS_CLUSTER", True
        )
