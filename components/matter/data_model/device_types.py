from dataclasses import dataclass, replace
import json
import logging
from pathlib import Path

from esphome import automation
from esphome.components import light
import esphome.config_validation as cv
from esphome.const import CONF_LIGHT_ID

from ..const import (
    CONF_FIXED_ATTRIBUTES,
    CONF_MAX_LEVEL,
    CONF_MIN_LEVEL,
    CONF_WITH_FEATURES,
)
from ..util import maybe_empty
from .attributes import SENSOR_ATTRIBUTES, SensorAttribute
from .clusters import CLUSTERS_BY_ID, Cluster, Feature
from .conformance import Conformance
from .fixed_attributes import FIXED_ATTRIBUTES, fixed_attributes_schema

_LOGGER = logging.getLogger(__name__)

# Features that esp-matter always enables when it creates the device type.
ESP_MATTER_DEFAULT_FEATURES = {"room_air_conditioner": ("cooling",)}


def _parse_cluster_include(cluster_id: int, data: dict) -> Cluster:
    cluster = CLUSTERS_BY_ID[cluster_id]
    include_conformance = {
        code: Conformance.from_dict(feature_data.get("conformance"))
        for code, feature_data in data.get("features", {}).items()
    }

    def compose(feature: Feature) -> Feature:
        refinement = include_conformance.get(feature.code)
        if refinement is None:
            return feature
        conformance = (
            feature.conformance.compose(refinement)
            if feature.conformance is not None
            else refinement
        )
        return replace(feature, conformance=conformance)

    features = tuple(compose(feature) for feature in cluster.features)

    # TODO: also update attribute, command and event info
    return replace(
        cluster,
        features=features,
        server=data.get("server", False),
        client=data.get("client", False),
        server_locked=data.get("server_locked", False),
        client_locked=data.get("client_locked", False),
    )


def _move_to_fixed_attributes(config):
    """Move the deprecated level options of the light device types to `fixed_attributes`."""
    deprecated = [key for key in (CONF_MIN_LEVEL, CONF_MAX_LEVEL) if key in config]
    if not deprecated:
        return config
    config = dict(config)
    fixed_attributes = dict(config.get(CONF_FIXED_ATTRIBUTES, {}))
    for key in deprecated:
        if key in fixed_attributes:
            raise cv.Invalid(
                f"'{key}' is also set in '{CONF_FIXED_ATTRIBUTES}'", path=[key]
            )
        _LOGGER.warning(
            "'%s' is deprecated and will be removed in February 2027. Use '%s: %s' instead.",
            key,
            CONF_FIXED_ATTRIBUTES,
            key,
        )
        fixed_attributes[key] = config.pop(key)
    config[CONF_FIXED_ATTRIBUTES] = fixed_attributes
    return config


@dataclass(frozen=True, slots=True)
class DeviceType:
    id: int
    name: str  # snake_case
    clusters: tuple[Cluster, ...] = ()
    sensor_attributes: tuple[SensorAttribute, ...] = ()

    @classmethod
    def from_dict(cls, device_type_id: int, data: dict):
        clusters = tuple(
            _parse_cluster_include(int(cluster_id), cluster_data)
            for cluster_id, cluster_data in data["clusters"].items()
        )
        sensor_attributes = []
        for cluster in clusters:
            if cluster.server_locked and not cluster.server:
                continue
            for attribute_name, sensor_attribute in SENSOR_ATTRIBUTES.get(
                cluster.conf_key, {}
            ).items():
                sensor_attributes.append(
                    replace(
                        sensor_attribute,
                        cluster=cluster,
                        attribute=cluster.get_attribute(attribute_name),
                    )
                )

        return cls(
            name=data["name"],
            id=device_type_id,
            clusters=clusters,
            sensor_attributes=tuple(sensor_attributes),
        )

    @property
    def namespace(self) -> str:
        """esp_matter::endpoints::<device_type>"""
        return self.name

    @property
    def conf_key(self) -> str:
        return self.name

    @property
    def server_clusters(self) -> tuple[Cluster, ...]:
        return tuple(
            cluster
            for cluster in self.clusters
            if cluster.server or not cluster.server_locked
        )

    @property
    def client_clusters(self) -> tuple[Cluster, ...]:
        return tuple(
            cluster
            for cluster in self.clusters
            if cluster.client or not cluster.client_locked
        )

    def get_features(self) -> set[Feature]:
        """Get all features that the clusters of this device type supports."""
        features = set()
        for cluster in self.server_clusters:
            features.update(cluster.features)
        return features

    def configured_server_clusters(self, config: dict) -> set[Cluster]:
        clusters = {cluster for cluster in self.server_clusters if cluster.required}
        for sensor_attribute in self.sensor_attributes:
            if config.get(sensor_attribute.conf_key) is not None:
                clusters.add(CLUSTERS_BY_ID[sensor_attribute.cluster.id])
        return clusters

    @property
    def schema_key(self):
        return cv.Optional(self.conf_key)

    def _schema(self):
        schema = {
            cv.Optional(sensor_attribute.conf_key): cv.use_id(
                sensor_attribute.sensor_type
            )
            for sensor_attribute in self.sensor_attributes
        }

        # TODO: validate complex conform rules for features. The ensures that the user
        #  can't create invalid device_type configs that result in runtime errors.
        if self.get_features():
            # Features must be given in snake_case. e.g.: "average_measurement"
            schema[cv.Optional(CONF_WITH_FEATURES, default=list)] = cv.ensure_list(
                cv.one_of(*(feature.conf_key for feature in self.get_features()))
            )

        if fixed_attributes := fixed_attributes_schema(*self.server_clusters):
            schema[cv.Optional(CONF_FIXED_ATTRIBUTES)] = fixed_attributes

        # TODO: replace with something better
        if self.name.endswith("light"):
            schema[cv.Optional(CONF_LIGHT_ID)] = cv.use_id(light.LightState)

        if self.name.endswith("light") and any(
            cluster.conf_key == "level_control" and cluster.required
            for cluster in self.server_clusters
        ):
            # TODO: remove min_level and max_level in February 2027
            level = FIXED_ATTRIBUTES["level_control"]["min_level"].validator
            schema[cv.Optional(CONF_MIN_LEVEL)] = level
            schema[cv.Optional(CONF_MAX_LEVEL)] = level

        # If a device type is a simple sensor with only a single sensor attribute, the config may be simplified from;
        #   temperature_sensor:
        #     temperature: sensor_id
        # to;
        #   temperature_sensor: sensor_id
        if len(self.sensor_attributes) == 1:
            sensor_attribute = self.sensor_attributes[0]
            schema = automation.maybe_conf(sensor_attribute.conf_key, schema)

        return schema

    def schema(self):
        # TODO: only maybe_empty if there are no clusters or features for which a mandatory choice must be made.
        return cv.All(maybe_empty(self._schema()), _move_to_fixed_attributes)


# class ElectricalSensor(DeviceType):
#     def _schema(self):
#         schema = DeviceType._schema(self)
#         schema[cv.Required("with_clusters")] = cv.All(
#             cv.ensure_list(
#                 cv.one_of("ElectricalEnergyMeasurement", "ElectricalPowerMeasurement")
#             ),
#             cv.Length(min=1),
#         )
#         return schema
#
#     def _config_expression(self, config: dict):
#         namespace = f"esp_matter::endpoint::{self.namespace}"
#         lines = ["[] {", f"{namespace}::config_t config{{}};"]
#         lines.extend(self._feature_config_lines(config))
#         for cluster_name in config["with_clusters"]:
#             lines.append(f"config.with_{snake_case(cluster_name)}();")
#         lines.extend(("return config;", "}()"))
#         return cg.RawExpression("\n".join(lines))
#
#     def configured_server_clusters(self, config: dict) -> set[Cluster]:
#         clusters = DeviceType.configured_server_clusters(self, config)
#         clusters.update(
#             CLUSTERS_BY_CONF_KEY[cluster_name] for cluster_name in config["with_clusters"]
#         )
#         return clusters
#
#     def register(self, var, endpoint_id: int, config: dict) -> set[Cluster]:
#         created_clusters = DeviceType.register(self, var, endpoint_id, config)
#         # esp_matter is written by idiots and doesn't properly guard cluster compilation...
#         for cluster_name in (
#             "electrical_energy_measurement",
#             "electrical_power_measurement",
#         ):
#             created_clusters.add(CLUSTERS_BY_CONF_KEY[cluster_name])
#         return created_clusters


DEVICE_TYPE_OVERRIDES = {
    # "electrical_sensor": ElectricalSensor,
}


def _load_device_types(
    device_types_file: Path = Path(__file__).resolve().parent
    / "data"
    / "device_types.json",
) -> tuple[DeviceType, ...]:
    device_types: list[DeviceType] = []

    with Path(device_types_file).open() as file:
        contents = json.load(file)

    for device_type_id, device_type_data in contents.items():
        device_type_class = DEVICE_TYPE_OVERRIDES.get(
            device_type_data["name"], DeviceType
        )
        device_types.append(
            device_type_class.from_dict(int(device_type_id), device_type_data)
        )

    return tuple(device_types)


DEVICE_TYPES: tuple[DeviceType, ...] = _load_device_types()
DEVICE_TYPES_BY_ID: dict[int, DeviceType] = {
    device_type.id: device_type for device_type in DEVICE_TYPES
}
DEVICE_TYPES_BY_CONF_KEY: dict[str, DeviceType] = {
    device_type.conf_key: device_type for device_type in DEVICE_TYPES
}
