import asyncio

import esphome.codegen as cg
import esphome.config_validation as cv
from esphome.core import CORE
import pytest

from components.matter.const import CONF_CLUSTERS, CONF_WITH_FEATURES
from components.matter.data_model.clusters import CLUSTERS_BY_CONF_KEY
from components.matter.data_model.conformance import (
    Conformance,
    resolve_feature_requirements,
)
from components.matter.endpoints import Endpoint


def test_events_enable_features() -> None:
    """The switch.initial_press requires the momentary_switch feature and should automatically enable the momentary_switch_release feature."""
    cluster = CLUSTERS_BY_CONF_KEY["switch"]
    event = cluster.get_event("initial_press")

    inferred_features = resolve_feature_requirements(
        [event.conformance],
        {feature.code: feature.conformance for feature in cluster.features},
        set(),
    )

    assert inferred_features == {"MS"}


def test_feature_cascading() -> None:
    """The switch.short_release requires the momentary_switch_release feature, which in turn requires the momentary_switch feature, so both should be enabled."""
    cluster = CLUSTERS_BY_CONF_KEY["switch"]
    event = cluster.get_event("short_release")

    inferred_features = resolve_feature_requirements(
        [event.conformance],
        {feature.code: feature.conformance for feature in cluster.features},
        set(),
    )

    assert inferred_features == {"MS", "MSR"}


@pytest.mark.parametrize(
    ("cluster_key", "feature_code", "minimum", "maximum"),
    [
        ("switch", "MS", 1, 1),
        ("occupancy_sensing", "RAD", 1, None),
        ("device_energy_management", "PA", 0, 1),
    ],
)
def test_choice_limits(
    cluster_key: str, feature_code: str, minimum: int, maximum: int | None
) -> None:
    choice = (
        CLUSTERS_BY_CONF_KEY[cluster_key].get_feature(feature_code).conformance.choice
    )

    assert (choice.min, choice.max) == (minimum, maximum)


def test_choice_applies() -> None:
    """Forecast reporting only has to be chosen when power adjustment is disabled."""
    cluster = CLUSTERS_BY_CONF_KEY["device_energy_management"]
    conformance = cluster.get_feature("SFR").conformance

    assert conformance.choice_applies(set())
    assert not conformance.choice_applies({"PA"})


def test_choice_applies_ignores_unknown_conditions() -> None:
    """Conditions on the cluster revision aren't evaluated and must not make a choice required."""
    revision_term = {"greater_or_equal": [{"revision": "current"}, {"revision": 7}]}

    assert Conformance({"optional": {"choice": "a"}}).choice_applies(set())
    assert not Conformance(
        {"optional": {"choice": "a", "term": revision_term}}
    ).choice_applies(set())


def _resolve(
    device_type: str, config: dict | None = None, clusters: dict | None = None
) -> None:
    device_config = {CONF_WITH_FEATURES: [], **(config or {})}
    Endpoint(1, {CONF_CLUSTERS: clusters or {}, device_type: device_config}).resolve()


def test_missing_feature_choice() -> None:
    with pytest.raises(cv.Invalid, match="at least 1 of these features.*radar"):
        _resolve("occupancy_sensor")
    with pytest.raises(cv.Invalid, match="exactly 1 of these features"):
        _resolve("generic_switch")

    _resolve("occupancy_sensor", {CONF_WITH_FEATURES: ["radar"]})


def test_conditional_feature_choice() -> None:
    """Without power_adjustment a forecast feature is needed, but power_adjustment itself is optional."""
    with pytest.raises(cv.Invalid, match="state_forecast_reporting"):
        _resolve("device_energy_management")

    _resolve(
        "device_energy_management", {CONF_WITH_FEATURES: ["state_forecast_reporting"]}
    )
    _resolve("device_energy_management", {CONF_WITH_FEATURES: ["power_adjustment"]})


@pytest.mark.parametrize(
    ("device_type", "feature"),
    [
        ("microwave_oven", "power_in_watts"),
        ("device_energy_management", "power_forecast_reporting"),
    ],
)
def test_multiple_satisfied_alternatives(device_type: str, feature: str) -> None:
    """A feature that is allowed for more than one reason isn't ambiguous."""
    _resolve(device_type, {CONF_WITH_FEATURES: [feature]})


def test_feature_choice_made_by_sensor() -> None:
    """Mapping a concentration sensor enables the numeric_measurement feature."""
    clusters = {"carbon_dioxide_concentration_measurement": {CONF_WITH_FEATURES: []}}

    with pytest.raises(cv.Invalid, match="numeric_measurement"):
        _resolve("air_quality_sensor", clusters=clusters)

    _resolve("air_quality_sensor", {"carbon_dioxide": "co2_id"}, clusters)


def test_feature_choice_made_by_esp_matter() -> None:
    """esp-matter always enables the cooling feature of a room_air_conditioner."""
    _resolve("room_air_conditioner")


def test_Endpoint_feature_registration() -> None:
    """Test if features are actually registered on an endpoint."""
    cluster = CLUSTERS_BY_CONF_KEY["switch"]
    event = cluster.get_event("short_release")
    assert event is not None

    endpoint = Endpoint(
        1,
        {
            CONF_CLUSTERS: {},
            "generic_switch": {CONF_WITH_FEATURES: []},
        },
    )
    endpoint.register_usage(cluster, event)
    endpoint.resolve()

    assert endpoint._cluster_configs["switch"].enabled_features == {
        "MomentarySwitch": True,
        "MomentarySwitchRelease": True,
    }

    # "simulate" an esphome var with MockObj.
    asyncio.run(endpoint.register(cg.MockObj("matter", "->")))

    # momentary_switch is a "choice" feature and must be added to the feature_flags of the device config.
    assert (
        "switch_cluster.feature_flags = esp_matter::cluster::switch_cluster::feature::momentary_switch::get_id()"
        in CORE.cpp_main_section
    )
    # momentary_switch_release is optional and is added to the cluster after it has been created.
    assert (
        "esp_matter::cluster::switch_cluster::feature::momentary_switch_release::add"
        in CORE.cpp_main_section
    )
