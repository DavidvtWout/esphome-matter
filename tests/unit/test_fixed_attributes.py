import esphome.config_validation as cv
import pytest

from components.matter.data_model.clusters import CLUSTERS_BY_CONF_KEY
from components.matter.data_model.fixed_attributes import (
    FIXED_ATTRIBUTES,
    fixed_attribute_to_cpp,
    fixed_attributes_schema,
)


def test_fixed_attributes_match_data_model():
    for cluster_key, values in FIXED_ATTRIBUTES.items():
        cluster = CLUSTERS_BY_CONF_KEY[cluster_key]
        for name, feature in values.items():
            assert cluster.get_attribute_by_conf_key(name) is not None
            assert cluster.get_feature(feature) is not None


def test_bitmap_values():
    cluster = CLUSTERS_BY_CONF_KEY["fan_control"]
    schema = fixed_attributes_schema(cluster)
    validated = schema({"rock_support": ["rock_up_down", "rock_left_right"]})
    attribute = cluster.get_attribute_by_conf_key("rock_support")
    assert fixed_attribute_to_cpp(attribute, validated["rock_support"]) == "0x03"
    with pytest.raises(cv.Invalid):
        schema({"rock_support": []})


def test_numeric_range():
    schema = fixed_attributes_schema(CLUSTERS_BY_CONF_KEY["fan_control"])
    with pytest.raises(cv.Invalid):
        schema({"speed_max": 0})


def test_cluster_without_fixed_attributes():
    assert fixed_attributes_schema(CLUSTERS_BY_CONF_KEY["on_off"]) is None
