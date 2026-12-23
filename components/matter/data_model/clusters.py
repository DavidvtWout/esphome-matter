import json
import logging
from dataclasses import dataclass, field
from pathlib import Path

import esphome.codegen as cg
import esphome.config_validation as cv
from esphome.components.binary_sensor import BinarySensor
from esphome.components.sensor import Sensor
from esphome.cpp_generator import MockObjClass

from ..const import CONF_WITH_FEATURES
from ..util import snake_case
from .commands import Command
from .conformance import Conformance
from .events import Event

_LOGGER = logging.getLogger(__name__)


@dataclass(frozen=True, slots=True)
class Attribute:
    id: int
    name: str
    conf_key: str
    type: str
    nullable: bool = False
    writable: bool = False
    optional: bool = False
    server: bool = False
    client: bool = False
    chip_setter: str | None = None
    espm_config: str | None = None
    espm_create: str | None = None
    espm_volatile: bool = True
    espm_internal: bool = False
    code_driven: bool = False
    sensor_key: str | None = None
    sensor_type: MockObjClass | None = None
    converter: str | None = None
    conformance: Conformance | None = field(default=None, compare=False, hash=False)
    cluster: "Cluster | None" = field(default=None, compare=False, hash=False)

    @classmethod
    def from_dict(cls, attribute_id: int, data: dict):
        name: str = data.get("name", data["define"])
        sensor_type = data.get("sensor_type")
        if sensor_type is not None:
            sensor_type = {"BinarySensor": BinarySensor, "Sensor": Sensor}[sensor_type]
        return cls(
            id=attribute_id,
            name=name,
            conf_key=snake_case(name),
            type=data["type"],
            nullable=data.get("nullable", False),
            writable=data.get("writable", False),
            optional=data.get("optional", False),
            server=data.get("server", False),
            client=data.get("client", False),
            chip_setter=data.get("chip_setter"),
            espm_config=data.get("espm_config"),
            espm_create=data.get("espm_create"),
            espm_volatile=data.get("espm_volatile", True),
            espm_internal=data.get("espm_internal", False),
            code_driven=data.get("code_driven", False),
            sensor_key=data.get("sensor_key"),
            sensor_type=sensor_type,
            converter=data.get("converter"),
            conformance=Conformance.from_dict(data.get("conformance")),
        )

    def value_type(self):
        if self.type == "boolean":
            return cg.bool_
        if self.type == "single":
            return cg.float_
        if self.type in ("char_string", "long_char_string"):
            return cg.std_string
        if self.type in (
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
        if (
            self.type
            in (
                "int8u",
                "int16u",
                "int24u",
                "int32u",
                "int64u",
                "enum8",
                "enum16",
                "bitmap16",
                "elapsed_s",
                "epoch_s",
                "epoch_us",
                "fabric_idx",
                "node_id",
                "percent",
                "percent100ths",
                "vendor_id",
            )
            or self.type.endswith("Enum")
            or self.type.endswith("Bitmap")
        ):
            return cg.uint64
        return None

    def setter_to_code(self, cluster: "Cluster"):
        setter_type = "esphome::matter::MatterAttributeSetter"
        if not self.code_driven:
            return cg.RawExpression(
                f"static_cast<{setter_type}>(esphome::matter::set_legacy_attribute)"
            )

        if cluster.chip_fqn is None or cluster.chip_include is None:
            raise cv.Invalid(
                f"Code-driven attribute {cluster.conf_key}.{self.conf_key} "
                "does not define a CHIP cluster class"
            )
        if self.chip_setter is None:
            raise cv.Invalid(
                f"Code-driven attribute {cluster.conf_key}.{self.conf_key} "
                "does not define a CHIP setter"
            )

        if self.nullable and self.chip_setter == "SetMeasuredValue":
            value_type = {
                "int16s": "int16_t",
                "int16u": "uint16_t",
                "temperature": "int16_t",
            }.get(self.type)
            adapter = "set_code_driven_nullable_attribute"
        elif (
            not self.nullable
            and self.type == "boolean"
            and self.chip_setter
            in (
                "SetStateValue",
                "SetOccupancy",
            )
        ):
            value_type = "bool"
            adapter = "set_code_driven_attribute"
        else:
            value_type = None
            adapter = None

        if value_type is None or adapter is None:
            raise cv.Invalid(
                f"Unsupported CHIP setter signature for "
                f"{cluster.conf_key}.{self.conf_key}: {self.chip_setter}"
            )

        cg.add_global(cg.RawStatement(cluster.chip_include), prepend=True)
        return cg.RawExpression(
            f"static_cast<{setter_type}>(esphome::matter::{adapter}<"
            f"{cluster.chip_fqn}, {value_type}, "
            f"&{cluster.chip_fqn}::{self.chip_setter}>)"
        )


@dataclass(frozen=True, slots=True)
class Feature:
    bit: int
    code: str
    name: str  # CamelCase
    conformance: Conformance | None = field(default=None, compare=False, hash=False)
    # esp-matter identifier when it differs from the snake_case spec name.
    espm_namespace: str | None = None

    @classmethod
    def from_dict(cls, bit: int, data: dict):
        name = data["name"].replace("/", "").replace(" ", "").replace("-", "")
        return cls(
            bit=bit,
            code=data["code"],
            name=name,
            conformance=Conformance.from_dict(data.get("conformance")),
            espm_namespace=data.get("esp_matter_namespace"),
        )

    @property
    def namespace(self) -> str:
        """Feature name in esp_matter::cluster::<cluster>::feature::<feature> namespace."""
        return self.espm_namespace or snake_case(self.name)

    @property
    def conf_key(self):
        """YAML key. This stays the spec name even when esp-matter spells the feature differently."""
        return snake_case(self.name)


@dataclass(frozen=True, slots=True)
class Cluster:
    # -------------------------------------- #
    # Parsed directly from clusters.json     #
    # -------------------------------------- #
    id: int
    # Cluster name as defined by ZAP. May contain spaces and special characters such as "-".
    name: str
    features: tuple[Feature, ...]
    attributes: tuple[Attribute, ...]
    commands: tuple[Command, ...]
    events: tuple[Event, ...]
    # -------------------------------------- #
    # Derived attributes (unless overridden) #
    # -------------------------------------- #
    # The conf_key is the snake_case name of the cluster as used in the yaml config
    conf_key: str
    # sdkconfig cluster enable options are generaly shaped like CONFIG_SUPPORT_<CLUSTER_NAME>_CLUSTER
    sdkconfig_option: str
    # connectedhomeip fully qualified name. e.g.: chip::app::Clusters::TemperatureMeasurementCluster
    chip_fqn: str | None
    # connectedhomeip include. e.g.: #include <app/clusters/temperature-measure-server/TemperatureMeasurementCluster.h>
    chip_include: str | None
    # esp_matter class namespace. e.g.:
    espm_namespace: str
    # -------------------------------------- #
    # Set by DeviceType                      #
    # -------------------------------------- #
    server: bool = False
    client: bool = False
    server_locked: bool = False
    client_locked: bool = False

    @property
    def required(self) -> bool:
        return self.server and self.server_locked

    @classmethod
    def from_dict(cls, data: dict):
        name: str = data["name"]

        # There are some special characters such as in Wi-Fi, On/Off and PM2.5
        camel_case_name = (
            name.replace("/", "").replace(" ", "").replace("-", "").replace(".", "")
        )
        sdkconfig_option = data.get(
            "sdkconfig_option",
            f"CONFIG_SUPPORT_{
                name.replace(' ', '_')
                .replace('/', '_')
                .replace('.', '_')
                .replace('-', '')
                .upper()
            }_CLUSTER",
        )

        _features = []
        for bit, feature_data in data.get("features", {}).items():
            _features.append(Feature.from_dict(int(bit), feature_data))

        chip_class = f"{camel_case_name}Cluster"
        chip_fqn = data.get("chip_fqn", f"chip::app::Clusters::{chip_class}")
        cluster_path = snake_case(camel_case_name).replace("_", "-")
        chip_include = data.get(
            "chip_include",
            f"#include <app/clusters/{cluster_path}-server/{chip_class}.h>",
        )

        espm_namespace = data.get(
            "esp_matter_namespace",
            name.replace("/", "_")
            .replace(" ", "_")
            .replace("-", "")
            .replace(".", "")
            .lower(),
        )

        return cls(
            id=data["id"],
            name=name,
            conf_key=snake_case(camel_case_name),
            features=tuple(_features),
            attributes=tuple(
                Attribute.from_dict(int(attribute_id), attribute)
                for attribute_id, attribute in data.get("attributes", {}).items()
            ),
            commands=tuple(
                Command.from_dict(command_name, command)
                for command_name, command in data.get("commands", {}).items()
            ),
            events=tuple(
                Event.from_dict(event_name, event)
                for event_name, event in data.get("events", {}).items()
            ),
            sdkconfig_option=sdkconfig_option,
            chip_fqn=chip_fqn,
            chip_include=chip_include,
            espm_namespace=espm_namespace,
        )

    def get_feature(self, name_or_code: str) -> Feature | None:
        for feature in self.features:
            if name_or_code in (feature.name, feature.code, feature.conf_key):
                return feature
        return None

    def get_attribute(self, name_or_id: str | int) -> Attribute | None:
        for attribute in self.attributes:
            if not attribute.server:
                continue
            if name_or_id in (attribute.name, attribute.conf_key, attribute.id):
                return attribute
        return None

    def get_command(self, name_or_id: str | int) -> Command | None:
        for command in self.commands:
            if name_or_id in (command.name, command.conf_key, command.id):
                return command
        return None

    def get_event(self, name: str) -> Event | None:
        for event in self.events:
            if name in (event.name, event.conf_key, event.id):
                return event
        return None

    @property
    def schema_key(self):
        return cv.Optional(self.conf_key)

    def schema(self):
        schema = {}
        if self.features:
            # Features must be given in snake_case. e.g.: "average_measurement"
            schema[cv.Optional(CONF_WITH_FEATURES, default=list)] = cv.ensure_list(
                cv.one_of(*(feature.conf_key for feature in self.features))
            )
        return schema


def _load_clusters(
    clusters_file: Path = Path(__file__).resolve().parent / "clusters.json",
) -> tuple[Cluster, ...]:
    clusters: list[Cluster] = []
    with open(clusters_file, "r") as file:
        contents = json.load(file)
    for cluster_id, cluster_data in contents.items():
        clusters.append(Cluster.from_dict({"id": int(cluster_id), **cluster_data}))
    return tuple(clusters)


CLUSTERS: tuple[Cluster, ...] = _load_clusters()
CLUSTERS_BY_ID: dict[int, Cluster] = {cluster.id: cluster for cluster in CLUSTERS}
CLUSTERS_BY_CONF_KEY: dict[str, Cluster] = {
    cluster.conf_key: cluster for cluster in CLUSTERS
}
