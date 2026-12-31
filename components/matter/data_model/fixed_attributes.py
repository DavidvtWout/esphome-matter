"""Attributes whose value can be set with `fixed_attributes`.

Matter calls these attributes "Fixed": they are set once when the cluster is created and never change afterwards. This is
a curated list of the ones that are supported, because clusters.json doesn't contain which attributes are fixed.
"""

from collections.abc import Callable
from dataclasses import dataclass
from typing import TYPE_CHECKING, Any

import esphome.config_validation as cv

from .units import percentage

if TYPE_CHECKING:
    from .attributes import Attribute
    from .clusters import Cluster


@dataclass(frozen=True, slots=True)
class FixedAttribute:
    # Spec name of the feature that creates the attribute, or None if it's created together with the cluster. The
    # attribute conf_key is also the member of the esp_matter config_t of that feature or cluster.
    feature: str | None = None
    # Overrides the validator that is derived from the data model.
    validator: Callable[[Any], Any] | None = None


_LEVEL = FixedAttribute(validator=cv.All(percentage(), cv.int_range(min=1, max=254)))

# Keys are cluster and attribute conf_keys.
FIXED_ATTRIBUTES: dict[str, dict[str, FixedAttribute]] = {
    "fan_control": {
        "speed_max": FixedAttribute("MultiSpeed"),
        "rock_support": FixedAttribute("Rocking"),
        "wind_support": FixedAttribute("Wind"),
    },
    "level_control": {
        "min_level": _LEVEL,
        "max_level": _LEVEL,
    },
}


def _validator(attribute: "Attribute", fixed_attribute: FixedAttribute):
    if fixed_attribute.validator is not None:
        return fixed_attribute.validator
    if attribute.bitmap_masks:
        return cv.All(
            cv.ensure_list(cv.one_of(*attribute.bitmap_masks, lower=True)),
            cv.Length(min=1),
        )
    return cv.int_range(min=attribute.min, max=attribute.max)


def fixed_attribute_to_cpp(attribute: "Attribute", value: int | list[str]) -> str:
    if attribute.bitmap_masks:
        mask = 0
        for name in value:
            mask |= attribute.bitmap_masks[name]
        return f"0x{mask:02X}"
    return str(value)


def fixed_attributes_schema(*clusters: "Cluster"):
    """Schema of `fixed_attributes` for the given clusters, or None if they don't have any."""
    options = {
        cv.Optional(name): _validator(cluster.get_attribute(name), fixed_attribute)
        for cluster in clusters
        for name, fixed_attribute in FIXED_ATTRIBUTES.get(cluster.conf_key, {}).items()
    }
    return cv.Schema(options) if options else None
