"""Expose Matter commissioning-window state through the native ESPHome API."""

import esphome.codegen as cg
from esphome.components import binary_sensor
import esphome.config_validation as cv
from esphome.const import CONF_ID, ENTITY_CATEGORY_DIAGNOSTIC

from .const import CONF_COMMISSIONING_WINDOW
from .types import MatterComponent

DEPENDENCIES = ["matter"]

CONFIG_SCHEMA = cv.All(
    cv.Schema(
        {
            cv.GenerateID(): cv.use_id(MatterComponent),
            cv.Optional(CONF_COMMISSIONING_WINDOW): binary_sensor.binary_sensor_schema(
                icon="mdi:access-point",
                entity_category=ENTITY_CATEGORY_DIAGNOSTIC,
            ),
        }
    ),
    cv.has_at_least_one_key(CONF_COMMISSIONING_WINDOW),
)


async def to_code(config):
    parent = await cg.get_variable(config[CONF_ID])

    if sensor_config := config.get(CONF_COMMISSIONING_WINDOW):
        sens = await binary_sensor.new_binary_sensor(sensor_config)
        cg.add(parent.set_commissioning_window_sensor(sens))
