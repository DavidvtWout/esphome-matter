"""Merges overrides.yaml into the generated data model.

tools/zap_converter.py also uses this module, so it can't import anything from ESPHome or the rest of the component.
"""

from pathlib import Path

import yaml

try:
    from yaml import CSafeLoader as SafeLoader
except ImportError:
    from yaml import SafeLoader

with (Path(__file__).resolve().parent / "data" / "overrides.yaml").open(
    encoding="utf-8"
) as file:
    _OVERRIDES: dict[str, dict] = yaml.load(file, Loader=SafeLoader)


def _get(items: dict, key: int | str, description: str) -> dict:
    if key not in items:
        if isinstance(key, int):
            key = f"0x{key:04X}"
        raise ValueError(f"Unknown {description} in overrides.yaml: {key}")
    return items[key]


def _apply_command_overrides(command: dict, overrides: dict, description: str) -> None:
    overrides = dict(overrides)
    args = {arg["name"]: arg for arg in command["args"]}
    for arg_overrides in overrides.pop("args", ()):
        arg = _get(args, arg_overrides["name"], f"argument of {description}")
        arg.update(arg_overrides)
    command.update(overrides)


def apply_cluster_overrides(clusters: dict[str, dict]) -> None:
    """Merge the overrides into the contents of clusters.json.

    Raises a ValueError if an override is for something that doesn't exist.
    """
    clusters_by_id = {int(id_): cluster for id_, cluster in clusters.items()}
    for cluster_id, overrides in _OVERRIDES["clusters"].items():
        cluster = _get(clusters_by_id, cluster_id, "cluster")
        cluster_name = cluster["name"]
        overrides = dict(overrides)

        attributes = {
            int(id_): attribute
            for id_, attribute in cluster.get("attributes", {}).items()
        }
        for id_, attribute_overrides in overrides.pop("attributes", {}).items():
            attribute = _get(attributes, id_, f"attribute of {cluster_name}")
            attribute.update(attribute_overrides)

        features = {
            feature["code"]: feature for feature in cluster.get("features", {}).values()
        }
        for code, feature_overrides in overrides.pop("features", {}).items():
            feature = _get(features, code, f"feature of {cluster_name}")
            feature.update(feature_overrides)

        commands = {
            command["id"]: command for command in cluster.get("commands", {}).values()
        }
        for id_, command_overrides in overrides.pop("commands", {}).items():
            command = _get(commands, id_, f"command of {cluster_name}")
            _apply_command_overrides(
                command, command_overrides, f"{cluster_name} command 0x{id_:02X}"
            )

        cluster.update(overrides)
