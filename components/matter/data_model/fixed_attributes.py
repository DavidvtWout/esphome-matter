"""Attributes whose value can be set with `fixed_attributes`.

These attributes are set once when the cluster is created and never change afterwards. Which attributes qualify can't be
derived from the data model, so this is a curated list. Only attributes that belong to a feature are supported so far.
"""

from collections.abc import Callable
from dataclasses import dataclass
from typing import Any

import esphome.config_validation as cv


@dataclass(frozen=True, slots=True)
class FixedAttribute:
    # Spec name of the feature that creates the attribute. The attribute key is also the member of the feature's
    # esp_matter config_t.
    feature: str
    validator: Callable[[Any], Any]
    to_cpp: Callable[[Any], str]


def _bitmap(*names: str) -> tuple[Callable[[Any], Any], Callable[[Any], str]]:
    """A list of flags, given in bit order."""
    validator = cv.All(cv.ensure_list(cv.one_of(*names, lower=True)), cv.Length(min=1))

    def to_cpp(value: list[str]) -> str:
        return f"0x{sum(1 << names.index(name) for name in set(value)):02X}"

    return validator, to_cpp


# Keys are cluster and attribute conf_keys.
FIXED_ATTRIBUTES: dict[str, dict[str, FixedAttribute]] = {
    "fan_control": {
        "speed_max": FixedAttribute("MultiSpeed", cv.int_range(min=1, max=100), str),
        "rock_support": FixedAttribute(
            "Rocking", *_bitmap("rock_left_right", "rock_up_down", "rock_round")
        ),
        "wind_support": FixedAttribute("Wind", *_bitmap("sleep_wind", "natural_wind")),
    },
}


def fixed_attributes_schema(*cluster_keys: str):
    """Schema of `fixed_attributes` for the given clusters, or None if they don't have any."""
    options = {
        cv.Optional(name): value.validator
        for cluster_key in cluster_keys
        for name, value in FIXED_ATTRIBUTES.get(cluster_key, {}).items()
    }
    return cv.Schema(options) if options else None
