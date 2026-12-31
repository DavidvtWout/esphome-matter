from dataclasses import dataclass, field
from typing import TYPE_CHECKING

import esphome.codegen as cg
from esphome.components.binary_sensor import BinarySensor
from esphome.components.sensor import Sensor
from esphome.cpp_generator import MockObjClass

from ..util import snake_case
from .conformance import Conformance

if TYPE_CHECKING:
    from .clusters import Cluster


@dataclass(frozen=True, slots=True)
class Attribute:
    id: int
    name: str  # CamelCase
    conf_key: str  # snake_case
    type: str
    min: int | None = None
    max: int | None = None
    # Named bits of a bitmap attribute.
    bitmap_masks: dict[str, int] | None = field(default=None, compare=False, hash=False)
    # is_nullable: bool = False
    writable: bool = False
    optional: bool = False
    server: bool = False
    client: bool = False
    conformance: Conformance | None = field(default=None, compare=False, hash=False)
    chip_setter: str | None = None

    @classmethod
    def from_dict(cls, attribute_id: int, data: dict):
        name: str = data.get("name", data["define"])
        return cls(
            id=attribute_id,
            name=name,
            conf_key=snake_case(name),
            type=data["type"],
            min=data.get("min"),
            max=data.get("max"),
            bitmap_masks=data.get("bitmap_masks"),
            writable=data.get("writable", False),
            optional=data.get("optional", False),
            server=data.get("server", False),
            client=data.get("client", False),
            conformance=Conformance.from_dict(data.get("conformance")),
            chip_setter=data.get("chip_setter"),
        )


def attribute_value_type(attribute: Attribute):
    type_name = attribute.type
    if type_name == "boolean":
        return cg.bool_
    if type_name == "single":
        return cg.float_
    if type_name in ("char_string", "long_char_string"):
        return cg.std_string
    if type_name in (
        "int8s",
        "int16s",
        "int32s",
        "int64s",
        "temperature",
        "amperage_ma",
        "energy_mwh",
        "power_mva",
        "power_mvar",
        "power_mw",
        "voltage_mv",
    ):
        return cg.int64
    if type_name in (
        "int8u",
        "int16u",
        "int24u",
        "int32u",
        "int64u",
        "enum8",
        "enum16",
        "bitmap8",
        "bitmap16",
        "bitmap32",
        "elapsed_s",
        "epoch_s",
        "epoch_us",
        "fabric_idx",
        "node_id",
        "percent",
        "percent100ths",
        "vendor_id",
    ):
        return cg.uint64
    return None


def cluster_attribute_setter(cluster: "Cluster", attribute: Attribute):
    """C++ function that sets an attribute with a chip_setter. Requires Cluster.chip_include."""
    return cg.RawExpression(
        f"esphome::matter::cluster_attribute_setter<&{cluster.chip_fqn}::{attribute.chip_setter}>"
    )


@dataclass(frozen=True, slots=True)
class SensorAttribute:
    conf_key: str
    converter: str
    sensor_type: MockObjClass = field(default_factory=lambda: Sensor)
    features: tuple[str, ...] = ()
    # Set by DeviceType:
    cluster: "Cluster | None" = None
    attribute: Attribute | None = None


# Arranged by Cluster, Attribute
SENSOR_ATTRIBUTES = {
    "boolean_state": {  # 0x0045
        "StateValue": SensorAttribute("boolean_state", "boolean_state", BinarySensor)
    },
    "occupancy_sensing": {  # 0x0406
        "Occupancy": SensorAttribute("occupancy", "occupancy", BinarySensor)
    },
    "illuminance_measurement": {  # 0x0400
        "MeasuredValue": SensorAttribute("illuminance", "illuminance")
    },
    "temperature_measurement": {  # 0x0402
        "MeasuredValue": SensorAttribute("temperature", "temperature")
    },
    "pressure_measurement": {  # 0x0403
        "MeasuredValue": SensorAttribute("pressure", "pressure")
    },
    "flow_measurement": {  # 0x0404
        "MeasuredValue": SensorAttribute("flow", "flow")
    },
    "relative_humidity_measurement": {  # 0x0405
        "MeasuredValue": SensorAttribute("relative_humidity", "percentage")
    },
    "electrical_power_measurement": {  # 0x0090
        "Voltage": SensorAttribute("voltage", "volts"),
        "ActiveCurrent": SensorAttribute("active_current", "ampere"),
        "ReactiveCurrent": SensorAttribute("reactive_current", "ampere"),
        "ApparentCurrent": SensorAttribute("apparent_current", "ampere"),
        "ActivePower": SensorAttribute("active_power", "watts"),
        "ReactivePower": SensorAttribute("reactive_power", "watts"),
        "ApparentPower": SensorAttribute("apparent_power", "watts"),
        "RMSVoltage": SensorAttribute("rms_voltage", "volts"),
        "RMSCurrent": SensorAttribute("rms_current", "ampere"),
        "RMSPower": SensorAttribute("rms_power", "watts"),
        "Frequency": SensorAttribute("frequency", "frequency"),
        "PowerFactor": SensorAttribute("power_factor", "percentage"),
        "NeutralCurrent": SensorAttribute("neutral_current", "ampere"),
    },
    "carbon_monoxide_concentration_measurement": {  # 0x040C
        "MeasuredValue": SensorAttribute(
            "carbon_monoxide", "concentration", features=("NumericMeasurement",)
        )
    },
    "carbon_dioxide_concentration_measurement": {  # 0x040D
        "MeasuredValue": SensorAttribute(
            "carbon_dioxide", "concentration", features=("NumericMeasurement",)
        )
    },
    "nitrogen_dioxide_concentration_measurement": {  # 0x0413
        "MeasuredValue": SensorAttribute(
            "nitrogen_dioxide", "concentration", features=("NumericMeasurement",)
        )
    },
    "ozone_concentration_measurement": {  # 0x0415
        "MeasuredValue": SensorAttribute(
            "ozone", "concentration", features=("NumericMeasurement",)
        )
    },
    "pm25_concentration_measurement": {  # 0x042A
        "MeasuredValue": SensorAttribute(
            "pm_2_5", "concentration", features=("NumericMeasurement",)
        )
    },
    "formaldehyde_concentration_measurement": {  # 0x042B
        "MeasuredValue": SensorAttribute(
            "formaldehyde", "concentration", features=("NumericMeasurement",)
        )
    },
    "pm1_concentration_measurement": {  # 0x042C
        "MeasuredValue": SensorAttribute(
            "pm_1", "concentration", features=("NumericMeasurement",)
        )
    },
    "pm10_concentration_measurement": {  # 0x042D
        "MeasuredValue": SensorAttribute(
            "pm_10", "concentration", features=("NumericMeasurement",)
        )
    },
    "total_volatile_organic_compounds_concentration_measurement": {  # 0x042E
        "MeasuredValue": SensorAttribute(
            "total_voc", "concentration", features=("NumericMeasurement",)
        )
    },
    "radon_concentration_measurement": {  # 0x042F
        "MeasuredValue": SensorAttribute(
            "radon", "concentration", features=("NumericMeasurement",)
        )
    },
    "soil_measurement": {  # 0x0430
        "SoilMoistureMeasuredValue": SensorAttribute("soil_moisture", "percentage")
    },
}
