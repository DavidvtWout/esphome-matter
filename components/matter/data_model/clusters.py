from dataclasses import dataclass, field
import json
import logging
from pathlib import Path

import esphome.config_validation as cv

from ..const import CONF_FIXED_ATTRIBUTES, CONF_WITH_FEATURES
from ..util import snake_case
from .attributes import Attribute
from .commands import Command
from .conformance import Conformance
from .events import Event
from .fixed_attributes import fixed_attributes_schema

_LOGGER = logging.getLogger(__name__)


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

    @property
    def has_choice_features(self) -> bool:
        for feature in self.features:
            if feature.conformance is None:
                continue
            if feature.conformance.choice is not None:
                return True
        return False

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

    def get_attribute_by_conf_key(self, conf_key: str) -> Attribute | None:
        for attribute in self.attributes:
            if attribute.conf_key == conf_key:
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
        if fixed_attributes := fixed_attributes_schema(self):
            schema[cv.Optional(CONF_FIXED_ATTRIBUTES)] = fixed_attributes
        return schema

    def feature_flags_expression(self, features: list[Feature]) -> str | None:
        """C++ value for the feature_flags in the esp-matter config of this cluster, or None if there is nothing to set.

        Only clusters with choice features have this field. esp-matter adds all features in it when it creates the
        cluster. The features of other clusters must be added after the cluster has been created.
        """
        if not features or not self.has_choice_features:
            return None
        return " | ".join(
            f"esp_matter::cluster::{self.espm_namespace}::feature::{feature.namespace}::get_id()"
            for feature in features
        )


def _load_clusters(
    clusters_file: Path = Path(__file__).resolve().parent / "clusters.json",
) -> tuple[Cluster, ...]:
    clusters: list[Cluster] = []
    with Path(clusters_file).open() as file:
        contents = json.load(file)
    for cluster_id, cluster_data in contents.items():
        clusters.append(Cluster.from_dict({"id": int(cluster_id), **cluster_data}))
    return tuple(clusters)


CLUSTERS: tuple[Cluster, ...] = _load_clusters()
CLUSTERS_BY_ID: dict[int, Cluster] = {cluster.id: cluster for cluster in CLUSTERS}
CLUSTERS_BY_CONF_KEY: dict[str, Cluster] = {
    cluster.conf_key: cluster for cluster in CLUSTERS
}
