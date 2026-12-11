import esphome.codegen as cg
from esphome.components import climate_ir, remote_base
from esphome.components.const import CONF_HORIZONTAL_DEFAULT, CONF_VERTICAL_DEFAULT
import esphome.config_validation as cv
from esphome.const import CONF_MODEL, CONF_SENSOR, CONF_USE_FAHRENHEIT
from esphome.types import ConfigType

from . import gree_ns

CODEOWNERS = ["@orestismers"]

AUTO_LOAD = ["climate_ir"]
GreeClimate = gree_ns.class_("GreeClimate", climate_ir.ClimateIR)

Model = gree_ns.enum("Model")
MODELS = Model.options(
    "generic",
    "yan",
    "yaa",
    "yac",
    "yac1fb9",
    "yb1fa",
    "yx1ff",
    "yag",
    "yaw1f",
    "yaa1fb8",
    prefix="GREE_",
)

HorizontalDirections = gree_ns.enum("HorizontalDirections")
HORIZONTAL_DIRECTIONS = HorizontalDirections.options(
    "auto", "left", "mleft", "middle", "mright", "right", prefix="HORIZONTAL_DIRECTION_"
)

VerticalDirections = gree_ns.enum("VerticalDirections")
VERTICAL_DIRECTIONS = VerticalDirections.options(
    "auto", "up", "mup", "middle", "mdown", "down", prefix="VERTICAL_DIRECTION_"
)

CONF_IFEEL = "ifeel"
CONF_IFEEL_INTERVAL = "ifeel_interval"

HORIZONTAL_DEFAULT_MODELS = frozenset({"yac", "yag", "yaw1f"})
VERTICAL_DEFAULT_MODELS = frozenset(
    {"yan", "yaa", "yac", "yac1fb9", "yag", "yaw1f", "yaa1fb8"}
)


def _validate_direction_defaults(config: ConfigType) -> ConfigType:
    model = str(config[CONF_MODEL])
    if (
        str(config[CONF_HORIZONTAL_DEFAULT]) != "auto"
        and model not in HORIZONTAL_DEFAULT_MODELS
    ):
        raise cv.Invalid(
            f"'horizontal_default' is not supported for model {model}",
            path=[CONF_HORIZONTAL_DEFAULT],
        )
    if (
        str(config[CONF_VERTICAL_DEFAULT]) != "auto"
        and model not in VERTICAL_DEFAULT_MODELS
    ):
        raise cv.Invalid(
            f"'vertical_default' is not supported for model {model}",
            path=[CONF_VERTICAL_DEFAULT],
        )
    return config


def _validate_ifeel(config: ConfigType) -> ConfigType:
    if not config[CONF_IFEEL]:
        if CONF_IFEEL_INTERVAL in config:
            raise cv.Invalid(
                f"'{CONF_IFEEL_INTERVAL}' requires '{CONF_IFEEL}: true'",
                path=[CONF_IFEEL_INTERVAL],
            )
        return config
    # The only model whose iFeel frames were captured from a real remote
    if config[CONF_MODEL] != "yaa1fb8":
        raise cv.Invalid("iFeel is only supported for model yaa1fb8", path=[CONF_IFEEL])
    if CONF_SENSOR not in config:
        raise cv.Invalid(
            f"'{CONF_IFEEL}' requires '{CONF_SENSOR}', whose temperature it reports",
            path=[CONF_IFEEL],
        )
    return config


CONFIG_SCHEMA = cv.All(
    climate_ir.climate_ir_with_receiver_schema(GreeClimate).extend(
        {
            cv.Required(CONF_MODEL): cv.enum(MODELS, lower=True),
            cv.Optional(CONF_USE_FAHRENHEIT, default=False): cv.boolean,
            cv.Optional(CONF_HORIZONTAL_DEFAULT, default="auto"): cv.enum(
                HORIZONTAL_DIRECTIONS, lower=True
            ),
            cv.Optional(CONF_VERTICAL_DEFAULT, default="auto"): cv.enum(
                VERTICAL_DIRECTIONS, lower=True
            ),
            cv.Optional(CONF_IFEEL, default=False): cv.boolean,
            # The unit goes back to its own sensor after about 10 minutes without a report
            cv.Optional(CONF_IFEEL_INTERVAL): cv.time_period_range(
                cv.positive_time_period_seconds, min="30s", max="9min"
            ),
        }
    ),
    _validate_ifeel,
    _validate_direction_defaults,
)


async def to_code(config: ConfigType) -> None:
    var = await climate_ir.new_climate_ir(config)
    cg.add(var.set_model(config[CONF_MODEL]))
    if config[CONF_HORIZONTAL_DEFAULT] != "auto":
        cg.add(var.set_horizontal_default(config[CONF_HORIZONTAL_DEFAULT]))
    if config[CONF_VERTICAL_DEFAULT] != "auto":
        cg.add(var.set_vertical_default(config[CONF_VERTICAL_DEFAULT]))
    if config[CONF_USE_FAHRENHEIT]:
        cg.add_define("USE_GREE_FAHRENHEIT")
        cg.add(var.set_use_fahrenheit(True))
    if config[CONF_MODEL] == "yaw1f":
        cg.add_define("USE_GREE_YAW1F")
    if config[CONF_MODEL] == "yaa1fb8":
        cg.add_define("USE_GREE_YAA1FB8")
    if config[CONF_IFEEL]:
        cg.add_define("USE_GREE_IFEEL")
        interval = config.get(CONF_IFEEL_INTERVAL, cv.TimePeriod(minutes=2))
        cg.add(var.set_ifeel_interval(interval.total_seconds))
    if remote_base.CONF_RECEIVER_ID in config:
        cg.add_define("USE_GREE_RECEIVER")
