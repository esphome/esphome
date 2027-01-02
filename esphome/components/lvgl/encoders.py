from esphome.automation import parent_ref
import esphome.codegen as cg
from esphome.components import binary_sensor
from esphome.components.binary_sensor import BinarySensor
from esphome.components.rotary_encoder import DOMAIN as ROTARY_ENCODER_DOMAIN
from esphome.components.rotary_encoder.sensor import RotaryEncoderSensor
import esphome.config_validation as cv
from esphome.const import CONF_GROUP, CONF_ID, CONF_SENSOR

from .defines import (
    CONF_DEFAULT_GROUP,
    CONF_ENCODERS,
    CONF_ENTER_BUTTON,
    CONF_INITIAL_FOCUS,
    CONF_LEFT_BUTTON,
    CONF_LONG_PRESS_REPEAT_TIME,
    CONF_LONG_PRESS_TIME,
    CONF_RIGHT_BUTTON,
    add_lv_use,
)
from .lvcode import lv, lv_add, lv_assign, lv_expr, lv_Pvariable
from .schemas import ENCODER_SCHEMA
from .types import lv_group_t, lv_indev_type_t, lv_key_t
from .widgets import get_widgets

ENCODERS_CONFIG = cv.ensure_list(
    ENCODER_SCHEMA.extend(
        {
            cv.Required(CONF_ENTER_BUTTON): cv.use_id(BinarySensor),
            cv.Required(CONF_SENSOR): cv.Any(
                cv.All(
                    cv.use_id(RotaryEncoderSensor),
                    cv.requires_component(ROTARY_ENCODER_DOMAIN),
                ),
                cv.Schema(
                    {
                        cv.Required(CONF_LEFT_BUTTON): cv.use_id(BinarySensor),
                        cv.Required(CONF_RIGHT_BUTTON): cv.use_id(BinarySensor),
                    }
                ),
            ),
        }
    )
)


def get_default_group(config):
    default_group = cg.Pvariable(config[CONF_DEFAULT_GROUP], lv_expr.group_create())
    cg.add(lv.group_set_default(default_group))
    return default_group


def add_key_button(
    listener: cg.MockObj, button: cg.MockObj, key: cg.Expression
) -> None:
    """Send ``key`` to ``listener`` on each state change of the binary sensor ``button``."""
    state = binary_sensor.STATE_LISTENERS.param("state")
    binary_sensor.register_state_listener(
        button, parent_ref(listener).event(key, state)
    )


async def encoders_to_code(var, config, default_group):
    for enc_conf in config[CONF_ENCODERS]:
        add_lv_use("KEY_LISTENER")
        lpt = enc_conf[CONF_LONG_PRESS_TIME].total_milliseconds
        lprt = enc_conf[CONF_LONG_PRESS_REPEAT_TIME].total_milliseconds
        listener = cg.new_Pvariable(
            enc_conf[CONF_ID], lv_indev_type_t.LV_INDEV_TYPE_ENCODER, lpt, lprt
        )
        await cg.register_parented(listener, var)
        if sensor_config := enc_conf.get(CONF_SENSOR):
            if isinstance(sensor_config, dict):
                b_sensor = await cg.get_variable(sensor_config[CONF_LEFT_BUTTON])
                add_key_button(listener, b_sensor, lv_key_t.LV_KEY_LEFT)
                b_sensor = await cg.get_variable(sensor_config[CONF_RIGHT_BUTTON])
                add_key_button(listener, b_sensor, lv_key_t.LV_KEY_RIGHT)
            else:
                add_lv_use("ROTARY_ENCODER")
                sensor_config = await cg.get_variable(sensor_config)
                lv_add(listener.set_sensor(sensor_config))
        b_sensor = await cg.get_variable(enc_conf[CONF_ENTER_BUTTON])
        add_key_button(listener, b_sensor, lv_key_t.LV_KEY_ENTER)
        if group := enc_conf.get(CONF_GROUP):
            group = lv_Pvariable(lv_group_t, group)
            lv_assign(group, lv_expr.group_create())
        else:
            group = default_group
        lv.indev_set_group(listener.get_drv(), group)


async def initial_focus_to_code(config):
    for enc_conf in config[CONF_ENCODERS]:
        if default_focus := enc_conf.get(CONF_INITIAL_FOCUS):
            widget = await get_widgets(default_focus)
            # After the listener blocks are installed, so the entities on_focus reaches run their automations
            cg.add_after_listener_install(lv_expr.group_focus_obj(widget[0].obj))
