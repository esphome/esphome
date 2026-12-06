import esphome.codegen as cg
from esphome.components import light, spi
import esphome.config_validation as cv
from esphome.const import CONF_NUM_LEDS, CONF_OUTPUT_ID
from esphome.types import ConfigType

CONF_USE_GLOBAL_BRIGHTNESS = "use_global_brightness"

spi_led_strip_ns = cg.esphome_ns.namespace("spi_led_strip")
SpiLedStrip = spi_led_strip_ns.class_(
    "SpiLedStrip", light.AddressableLight, spi.SPIDevice
)


def _validate_global_brightness(config: ConfigType) -> ConfigType:
    # The current limit rescales the stored levels at full global brightness, which would throw the extra
    # precision away on every frame it touches
    if config[CONF_USE_GLOBAL_BRIGHTNESS] and light.CONF_MAX_CURRENT_MA in config.get(
        light.CONF_POWER_ESTIMATION, {}
    ):
        raise cv.Invalid(
            f"{light.CONF_MAX_CURRENT_MA} is not supported with {CONF_USE_GLOBAL_BRIGHTNESS}",
            path=[light.CONF_POWER_ESTIMATION, light.CONF_MAX_CURRENT_MA],
        )
    return config


CONFIG_SCHEMA = cv.All(
    light.ADDRESSABLE_LIGHT_SCHEMA.extend(
        {
            cv.GenerateID(CONF_OUTPUT_ID): cv.declare_id(SpiLedStrip),
            cv.Optional(CONF_NUM_LEDS, default=1): cv.positive_not_null_int,
            cv.Optional(CONF_USE_GLOBAL_BRIGHTNESS, default=False): cv.boolean,
        }
    ).extend(spi.spi_device_schema(False, "1MHz")),
    _validate_global_brightness,
)


async def to_code(config: ConfigType) -> None:
    var = cg.new_Pvariable(config[CONF_OUTPUT_ID], config[CONF_NUM_LEDS])
    await light.register_light(var, config)
    await spi.register_spi_device(var, config)
    await cg.register_component(var, config)
    buffer = cg.static_buffer(
        config[CONF_OUTPUT_ID],
        cg.uint8,
        spi_led_strip_ns.buffer_bytes(config[CONF_NUM_LEDS]),
        psram=True,
        align=4,
    )
    cg.add(var.set_buffer(buffer))
    if config[CONF_USE_GLOBAL_BRIGHTNESS]:
        cg.add_define("USE_SPI_LED_STRIP_GLOBAL_BRIGHTNESS")
        cg.add(var.set_use_global_brightness(True))
