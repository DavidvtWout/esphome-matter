"""Attributes whose value can be set with `fixed_attributes`.

These attributes are set once when the cluster is created and never change afterwards. Which attributes qualify can't be
derived from the data model, so this is a curated list. Only attributes that belong to a feature are supported so far.
"""

from typing import TYPE_CHECKING

import esphome.config_validation as cv

if TYPE_CHECKING:
    from .attributes import Attribute
    from .clusters import Cluster

# cluster conf_key -> attribute conf_key -> spec name of the feature that creates the attribute. The attribute conf_key
# is also the member of that feature's esp_matter config_t.
FIXED_ATTRIBUTES: dict[str, dict[str, str]] = {
    "fan_control": {
        "speed_max": "MultiSpeed",
        "rock_support": "Rocking",
        "wind_support": "Wind",
    },
}


def _validator(attribute: "Attribute"):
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
        cv.Optional(name): _validator(cluster.get_attribute_by_conf_key(name))
        for cluster in clusters
        for name in FIXED_ATTRIBUTES.get(cluster.conf_key, {})
    }
    return cv.Schema(options) if options else None
