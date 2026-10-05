import re
from pathlib import Path

import pytest

from components.matter.data_model.clusters import CLUSTERS, Attribute, Cluster
from components.matter.data_model.device_types import DEVICE_TYPES, DeviceType
from tests.integration.required_device_types import REQUIRED_DEVICE_TYPES

LEGACY_CLUSTER_HEADER = (
    Path("components")
    / "esp_matter"
    / "data_model"
    / "legacy"
    / "esp_matter_cluster_impl.h"
)
GENERATED_CLUSTERS_PATH = (
    Path("components") / "esp_matter" / "data_model" / "generated" / "clusters"
)
unknown_device_types = [
    name
    for name in REQUIRED_DEVICE_TYPES
    if not any(device_type.name == name for device_type in DEVICE_TYPES)
]
assert not unknown_device_types, (
    f"Unknown required device types: {', '.join(sorted(unknown_device_types))}"
)
REQUIRED_CLUSTER_IDS = [
    cluster.id
    for device_type in DEVICE_TYPES
    if device_type.name in REQUIRED_DEVICE_TYPES
    for cluster in device_type.clusters
]


def _required_or_allowed(value, name: str, required: bool):
    if required:
        return pytest.param(value, id=name)
    return pytest.param(
        value,
        id=name,
        marks=pytest.mark.allowed_to_fail(reason="Not required to be supported yet"),
    )


DEVICE_TYPE_PARAMS = tuple(
    _required_or_allowed(
        device_type,
        device_type.name,
        device_type.name in REQUIRED_DEVICE_TYPES,
    )
    for device_type in sorted(DEVICE_TYPES, key=lambda device_type: device_type.name)
)
CLUSTER_PARAMS = tuple(
    _required_or_allowed(cluster, cluster.conf_key, cluster.id in REQUIRED_CLUSTER_IDS)
    for cluster in sorted(CLUSTERS, key=lambda cluster: cluster.conf_key)
)
ATTRIBUTE_SETTER_PARAMS = tuple(
    pytest.param(
        cluster,
        attribute,
        id=f"{cluster.conf_key}.{attribute.conf_key}",
    )
    for cluster in sorted(CLUSTERS, key=lambda cluster: cluster.conf_key)
    for attribute in sorted(cluster.attributes, key=lambda attribute: attribute.id)
    if attribute.server
)
ATTRIBUTE_CONVERTER_PARAMS = tuple(
    pytest.param(
        cluster,
        attribute,
        id=f"{cluster.conf_key}.{attribute.conf_key}",
    )
    for cluster in sorted(CLUSTERS, key=lambda cluster: cluster.conf_key)
    for attribute in sorted(cluster.attributes, key=lambda attribute: attribute.id)
    if attribute.converter is not None
)


@pytest.mark.parametrize(
    "device_type",
    DEVICE_TYPE_PARAMS,
)
def test_device_type_is_defined_in_esp_matter(
    esp_matter_device_type_ids: set[int],
    device_type: DeviceType,
) -> None:
    assert device_type.id in esp_matter_device_type_ids, (
        f"esp-matter does not define {device_type.name} ({device_type.id:#06x})"
    )


def _chip_header_path(esp_matter_source: Path, cluster: Cluster) -> Path:
    include = re.fullmatch(r"#include <(.+)>", cluster.chip_include)
    assert include is not None, f"Invalid CHIP include: {cluster.chip_include}"
    return (
        esp_matter_source / "connectedhomeip" / "connectedhomeip" / "src" / include[1]
    )


@pytest.mark.parametrize(
    "cluster",
    CLUSTER_PARAMS,
)
def test_cluster_is_used_by_device_type(cluster: Cluster) -> None:
    assert any(
        device_type_cluster.id == cluster.id
        for device_type in DEVICE_TYPES
        for device_type_cluster in device_type.clusters
    ), f"No device type refers to {cluster.conf_key}"


@pytest.mark.parametrize(
    "cluster",
    CLUSTER_PARAMS,
)
def test_cluster_espm_namespace(
    esp_matter_source: Path,
    cluster: Cluster,
) -> None:
    esp_matter_header = esp_matter_source / LEGACY_CLUSTER_HEADER
    assert re.search(
        rf"^namespace {re.escape(cluster.espm_namespace)} \{{$",
        esp_matter_header.read_text(),
        re.MULTILINE,
    ), f"esp-matter does not define cluster namespace {cluster.espm_namespace}"


@pytest.mark.parametrize(
    "cluster",
    CLUSTER_PARAMS,
)
def test_cluster_chip_include(
    esp_matter_source: Path,
    cluster: Cluster,
) -> None:
    if cluster.chip_include is None:
        pytest.skip("CHIP include is not required")
    chip_header = _chip_header_path(esp_matter_source, cluster)
    assert chip_header.is_file(), f"Missing CHIP header: {cluster.chip_include}"


@pytest.mark.parametrize(
    "cluster",
    CLUSTER_PARAMS,
)
def test_cluster_chip_fqn(
    esp_matter_source: Path,
    cluster: Cluster,
) -> None:
    if cluster.chip_include is None or cluster.chip_fqn is None:
        pytest.skip("CHIP class is not required")
    chip_header = _chip_header_path(esp_matter_source, cluster)
    if not chip_header.is_file():
        pytest.skip("CHIP include test failed")

    *namespaces, chip_class = cluster.chip_fqn.split("::")
    contents = chip_header.read_text()
    for namespace in namespaces:
        assert re.search(
            rf"\bnamespace\s+(?:\w+::)*{re.escape(namespace)}(?:::\w+)*\s*\{{",
            contents,
        ), (
            f"Namespace {namespace} from {cluster.chip_fqn} is not declared by {cluster.chip_include}"
        )
    assert re.search(
        rf"\b(?:class|struct)\s+{re.escape(chip_class)}\b",
        contents,
    ), f"{cluster.chip_fqn} is not declared by {cluster.chip_include}"


@pytest.mark.parametrize(
    "cluster,attribute",
    ATTRIBUTE_SETTER_PARAMS,
)
def test_cluster_attribute_has_chip_setter(
    esp_matter_source: Path,
    cluster: Cluster,
    attribute: Attribute,
) -> None:
    if attribute.chip_setter is None:
        pytest.skip("CHIP setter is not defined")
    if cluster.chip_include is None or cluster.chip_fqn is None:
        pytest.skip("CHIP class is not available")

    chip_header = _chip_header_path(esp_matter_source, cluster)
    if not chip_header.is_file():
        pytest.skip("CHIP include test failed")

    contents = chip_header.read_text()
    setter = attribute.chip_setter
    assert setter is not None
    assert re.search(rf"\b{re.escape(setter)}\s*\(", contents) is not None, (
        f"{cluster.chip_fqn} does not declare {setter}"
    )


@pytest.mark.parametrize(
    "cluster,attribute",
    ATTRIBUTE_CONVERTER_PARAMS,
)
def test_cluster_attribute_converter_is_defined(
    cluster: Cluster,
    attribute: Attribute,
) -> None:
    header = Path("components/matter/matter_conversions.h").read_text()
    namespace = re.search(
        r"namespace to_matter \{(.*?)\n\} // namespace to_matter",
        header,
        re.DOTALL,
    )
    assert namespace is not None
    assert attribute.converter is not None
    assert re.search(rf"\b{re.escape(attribute.converter)}\s*\(", namespace[1]), (
        f"esphome::matter::conversion::to_matter::{attribute.converter} "
        f"is not declared for {cluster.conf_key}.{attribute.conf_key}"
    )


@pytest.mark.parametrize(
    "cluster,attribute",
    ATTRIBUTE_SETTER_PARAMS,
)
def test_cluster_attribute_code_driven_metadata(
    connectedhomeip_source: Path,
    cluster: Cluster,
    attribute: Attribute,
) -> None:
    config = (
        connectedhomeip_source
        / "src"
        / "app"
        / "common"
        / "templates"
        / "config-data.yaml"
    ).read_text()
    section = re.search(
        r"^CodeDrivenClusters:\s*\n(?P<body>(?:^[ \t].*\n?)*)",
        config,
        re.MULTILINE,
    )
    assert section is not None, "Missing CodeDrivenClusters in config-data.yaml"
    code_driven_clusters = set(
        re.findall(r"^\s+-\s+(.+?)\s*$", section["body"], re.MULTILINE)
    )
    expected = cluster._name in code_driven_clusters
    assert attribute.code_driven == expected, (
        f"Expected code_driven={expected} for {cluster.conf_key}.{attribute.conf_key}"
    )


@pytest.mark.parametrize(
    "cluster",
    CLUSTER_PARAMS,
)
def test_cluster_espm_attribute_metadata(
    esp_matter_source: Path,
    cluster: Cluster,
) -> None:
    mismatches = []
    source = (
        esp_matter_source
        / GENERATED_CLUSTERS_PATH
        / cluster.espm_namespace
        / f"{cluster.espm_namespace}.cpp"
    )
    if not source.is_file():
        pytest.skip("Generated esp-matter cluster source is not available")
    contents = source.read_text()

    for attribute in cluster.attributes:
        if not attribute.server:
            continue
        creator = f"create_{attribute.conf_key}"
        function = re.search(
            rf"attribute_t\s*\*{re.escape(creator)}\s*\([^)]*\)\s*\{{(.*?)\n\}}",
            contents,
            re.DOTALL,
        )
        create_call = (
            re.search(
                r"esp_matter::attribute::create\s*\([^;]+\);",
                function[1],
                re.DOTALL,
            )
            if function is not None
            else None
        )
        if create_call is None:
            expected = (None, None, True, False)
        else:
            internal = "ATTRIBUTE_FLAG_MANAGED_INTERNALLY" in create_call[0]
            nonvolatile = "ATTRIBUTE_FLAG_NONVOLATILE" in create_call[0]
            config = re.search(
                rf"\b{re.escape(creator)}\s*\(\s*cluster\s*,\s*config->(\w+)\s*\)",
                contents,
            )
            config_name = config[1] if config is not None and not internal else None
            create_name = creator if not internal and config is None else None
            expected = (config_name, create_name, not nonvolatile, internal)

        actual = (
            attribute.espm_config,
            attribute.espm_create,
            attribute.espm_volatile,
            attribute.espm_internal,
        )
        if actual != expected:
            mismatches.append(
                f"{attribute.conf_key}: expected {expected}, got {actual}"
            )

    assert not mismatches, "\n".join(mismatches)
