import esphome.codegen as cg
from esphome.components import climate_ir, remote_base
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
    "yap1f",
    prefix="GREE_",
)

CONF_IFEEL = "ifeel"
CONF_IFEEL_INTERVAL = "ifeel_interval"


def _validate_ifeel(config: ConfigType) -> ConfigType:
    if not config.get(CONF_IFEEL):
        if CONF_IFEEL_INTERVAL in config:
            raise cv.Invalid(
                f"'{CONF_IFEEL_INTERVAL}' requires '{CONF_IFEEL}: true'",
                path=[CONF_IFEEL_INTERVAL],
            )
        return config
    # The only model whose iFeel frames were captured from a real remote;
    # cv.typed_schema pops CONF_MODEL before running branch validators.
    if config.get(CONF_MODEL, "yaa1fb8") != "yaa1fb8":
        raise cv.Invalid("iFeel is only supported for model yaa1fb8", path=[CONF_IFEEL])
    if CONF_SENSOR not in config:
        raise cv.Invalid(
            f"'{CONF_IFEEL}' requires '{CONF_SENSOR}', whose temperature it reports",
            path=[CONF_IFEEL],
        )
    return config


_COMMON_RECEIVER_SCHEMA = climate_ir.climate_ir_with_receiver_schema(
    GreeClimate
).extend(
    {
        cv.Optional(CONF_USE_FAHRENHEIT, default=False): cv.boolean,
    }
)

_YAA1FB8_SCHEMA = cv.All(
    _COMMON_RECEIVER_SCHEMA.extend(
        {
            cv.Optional(CONF_IFEEL, default=False): cv.boolean,
            # The unit goes back to its own sensor after about 10 minutes without a report
            cv.Optional(CONF_IFEEL_INTERVAL): cv.time_period_range(
                cv.positive_time_period_seconds, min="30s", max="9min"
            ),
        }
    ),
    _validate_ifeel,
)

_MODEL_SCHEMAS = {
    **{
        model: _COMMON_RECEIVER_SCHEMA
        for model in MODELS
        if model not in ("yaa1fb8", "yap1f")
    },
    "yaa1fb8": _YAA1FB8_SCHEMA,
    "yap1f": climate_ir.climate_ir_schema(GreeClimate),
}

CONFIG_SCHEMA = cv.typed_schema(
    _MODEL_SCHEMAS,
    key=CONF_MODEL,
    lower=True,
    enum=MODELS,
)


async def to_code(config: ConfigType) -> None:
    var = await climate_ir.new_climate_ir(config)
    cg.add(var.set_model(config[CONF_MODEL]))
    if config.get(CONF_USE_FAHRENHEIT):
        cg.add_define("USE_GREE_FAHRENHEIT")
        cg.add(var.set_use_fahrenheit(True))
    if config[CONF_MODEL] == "yaw1f":
        cg.add_define("USE_GREE_YAW1F")
    if config[CONF_MODEL] == "yaa1fb8":
        cg.add_define("USE_GREE_YAA1FB8")
    if config[CONF_MODEL] == "yap1f":
        cg.add_define("USE_GREE_YAP1F")
    if config.get(CONF_IFEEL):
        cg.add_define("USE_GREE_IFEEL")
        interval = config.get(CONF_IFEEL_INTERVAL, cv.TimePeriod(minutes=2))
        cg.add(var.set_ifeel_interval(interval.total_seconds))
    if remote_base.CONF_RECEIVER_ID in config:
        cg.add_define("USE_GREE_RECEIVER")
