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
        for name, fixed_attribute in values.items():
            assert cluster.get_attribute_by_conf_key(name) is not None
            if fixed_attribute.feature is not None:
                assert cluster.get_feature(fixed_attribute.feature) is not None


def test_feature_values_only_on_clusters_without_choice_features():
    # Clusters with choice features get all features through feature_flags, so there is no add() call which could
    # take a value from a feature config.
    for cluster_key, values in FIXED_ATTRIBUTES.items():
        if any(fixed_attribute.feature for fixed_attribute in values.values()):
            assert not CLUSTERS_BY_CONF_KEY[cluster_key].has_choice_features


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


def test_level_percentage():
    schema = fixed_attributes_schema(CLUSTERS_BY_CONF_KEY["level_control"])
    assert schema({"min_level": "10%"}) == {"min_level": 25}
    with pytest.raises(cv.Invalid):
        schema({"max_level": 255})


def test_cluster_without_fixed_attributes():
    assert fixed_attributes_schema(CLUSTERS_BY_CONF_KEY["on_off"]) is None
