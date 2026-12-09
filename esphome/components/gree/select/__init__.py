import esphome.codegen as cg
from esphome.components import select
import esphome.config_validation as cv
from esphome.const import CONF_MODEL
import esphome.final_validate as fv

from .. import gree_ns
from ..climate import GreeClimate

CODEOWNERS = ["@realkibou"]

CONF_GREE_ID = "gree_id"

# Keep this order in sync with GREE_VERTICAL_SWING_POSITIONS in gree_vertical_swing_select.cpp.
VERTICAL_SWING_OPTIONS = [
    "Default",  # 0x00
    "Full Swing",  # 0x01
    "Fixed Upper",  # 0x02
    "Fixed Upper Middle",  # 0x03
    "Fixed Middle",  # 0x04
    "Fixed Lower Middle",  # 0x05
    "Fixed Lower",  # 0x06
    "Swing Lower",  # 0x07
    "Swing Middle",  # 0x09
    "Swing Upper",  # 0x0B
]

# Models whose frames carry the raw vane nibble on transmit and decode it on receive.
SUPPORTED_MODELS = frozenset({"yan", "yac", "yac1fb9", "yag", "yaw1f", "yb1fa"})

GreeVerticalSwingSelect = gree_ns.class_(
    "GreeVerticalSwingSelect", select.Select, cg.Component
)

CONFIG_SCHEMA = select.select_schema(
    GreeVerticalSwingSelect,
    icon="mdi:air-conditioner",
).extend(
    {
        cv.Required(CONF_GREE_ID): cv.use_id(GreeClimate),
    }
)

# The climate keeps one vane select, so a second entry would take over the first.
_validate_unique = fv.unique_platform_key(
    domain=select.DOMAIN,
    platform="gree",
    keys=(CONF_GREE_ID,),
    message="Only one gree select entry is allowed per climate ('{gree_id}')",
)


def _validate_model(config):
    model = fv.get_declaring_config(config[CONF_GREE_ID])[CONF_MODEL]
    if model not in SUPPORTED_MODELS:
        raise cv.Invalid(
            "Gree vertical vane select is only supported for the "
            + ", ".join(sorted(SUPPORTED_MODELS))
            + " models",
            path=[CONF_GREE_ID],
        )


def _final_validate(config):
    _validate_unique(config)
    _validate_model(config)


FINAL_VALIDATE_SCHEMA = _final_validate


async def to_code(config):
    parent = await cg.get_variable(config[CONF_GREE_ID])
    cg.add_define("USE_GREE_VERTICAL_SWING_SELECT")
    # Mark the climate before setup(), so its first restored frame already sends the raw position.
    cg.add(parent.enable_vertical_swing_select())
    var = await select.new_select(config, parent, options=VERTICAL_SWING_OPTIONS)
    await cg.register_component(var, config)
