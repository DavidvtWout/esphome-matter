import esphome.config_validation as cv
import pytest

from components.matter.data_model.clusters import CLUSTERS_BY_CONF_KEY
from components.matter.data_model.fixed_attributes import (
    FIXED_ATTRIBUTES,
    fixed_attributes_schema,
)


def test_fixed_attributes_match_data_model():
    for cluster_key, values in FIXED_ATTRIBUTES.items():
        cluster = CLUSTERS_BY_CONF_KEY[cluster_key]
        for value in values.values():
            assert cluster.get_feature(value.feature) is not None


def test_bitmap_to_cpp():
    rock_support = FIXED_ATTRIBUTES["fan_control"]["rock_support"]
    validated = rock_support.validator(["rock_up_down", "rock_left_right"])
    assert rock_support.to_cpp(validated) == "0x03"
    with pytest.raises(cv.Invalid):
        rock_support.validator([])


def test_cluster_without_fixed_attributes():
    assert fixed_attributes_schema("on_off") is None
