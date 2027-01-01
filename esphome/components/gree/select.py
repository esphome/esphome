from esphome import codegen as cg
from esphome.components import select
import esphome.config_validation as cv
from esphome.const import ENTITY_CATEGORY_CONFIG
import esphome.final_validate as fv
from esphome.types import ConfigType

from .climate import CONF_MODEL, GreeClimate

CODEOWNERS = ["@orestismers"]

CONF_GREE_ID = "gree_id"
CONF_HORIZONTAL_SWING = "horizontal_swing"
CONF_VERTICAL_SWING = "vertical_swing"

HORIZONTAL_SWING_OPTIONS = [
    "Off",
    "Swing",
    "Left",
    "Middle Left",
    "Middle",
    "Middle Right",
    "Right",
    "Left and Right",
    "Swing Outward",
]
VERTICAL_SWING_OPTIONS = [
    "Off",
    "Swing",
    "Up",
    "Middle Up",
    "Middle",
    "Middle Down",
    "Down",
    "Swing Up",
    "Swing Middle",
    "Swing Down",
]

VERTICAL_SWING_MODELS = frozenset({"yan", "yac", "yag", "yaw1f", "yaa1fb8", "yag1fb3"})
HORIZONTAL_SWING_MODELS = frozenset({"yac", "yag", "yaw1f", "yag1fb3"})

CONFIG_SCHEMA = cv.All(
    cv.Schema(
        {
            cv.Required(CONF_GREE_ID): cv.use_id(GreeClimate),
            cv.Optional(CONF_HORIZONTAL_SWING): select.select_schema(
                select.ApplySelect,
                entity_category=ENTITY_CATEGORY_CONFIG,
                icon="mdi:arrow-left-right",
            ),
            cv.Optional(CONF_VERTICAL_SWING): select.select_schema(
                select.ApplySelect,
                entity_category=ENTITY_CATEGORY_CONFIG,
                icon="mdi:arrow-up-down",
            ),
        }
    ),
    cv.has_at_least_one_key(CONF_HORIZONTAL_SWING, CONF_VERTICAL_SWING),
)


def _validate_model(config: ConfigType) -> None:
    model = fv.get_declaring_config(config[CONF_GREE_ID])[CONF_MODEL]
    if CONF_VERTICAL_SWING in config and model not in VERTICAL_SWING_MODELS:
        raise cv.Invalid(
            f"Gree model {model} does not support {CONF_VERTICAL_SWING} select",
            path=[CONF_VERTICAL_SWING],
        )
    if CONF_HORIZONTAL_SWING in config and model not in HORIZONTAL_SWING_MODELS:
        raise cv.Invalid(
            f"Gree model {model} does not support {CONF_HORIZONTAL_SWING} select",
            path=[CONF_HORIZONTAL_SWING],
        )


_validate_unique = fv.unique_platform_key(
    domain=select.DOMAIN,
    platform="gree",
    keys=(CONF_GREE_ID,),
    message="Only one gree select entry is allowed per climate ('{gree_id}')",
)


def _final_validate(config: ConfigType) -> None:
    _validate_unique(config)
    _validate_model(config)


FINAL_VALIDATE_SCHEMA = _final_validate


async def to_code(config: ConfigType) -> None:
    hub = await cg.get_variable(config[CONF_GREE_ID])
    cg.add_define("USE_GREE_SELECT")
    selects = select.sub_selects(config, parent=hub)
    await selects(
        CONF_HORIZONTAL_SWING,
        options=HORIZONTAL_SWING_OPTIONS,
        apply="set_horizontal_swing(index)",
    )
    await selects(
        CONF_VERTICAL_SWING,
        options=VERTICAL_SWING_OPTIONS,
        apply="set_vertical_swing(index)",
    )
