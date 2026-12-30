from esphome import pins
import esphome.codegen as cg
from esphome.components import esp32, storage
import esphome.config_validation as cv
from esphome.const import CONF_FREQUENCY
from esphome.types import ConfigType

CODEOWNERS = ["@martijnbuts"]
DEPENDENCIES = ["esp32"]

CONF_BUS_WIDTH = "bus_width"
CONF_CARD_DETECT_PIN = "card_detect_pin"
CONF_POWER_PIN = "power_pin"

sd_mmc_ns = cg.esphome_ns.namespace("sd_mmc")
SdMmc = sd_mmc_ns.class_("SdMmc", storage.BlockDevice, cg.Component)

CONFIG_SCHEMA = cv.All(
    storage.block_device_schema(SdMmc).extend(
        {
            cv.Optional(CONF_BUS_WIDTH, default=4): cv.one_of(1, 4, int=True),
            cv.Optional(CONF_FREQUENCY, default="40MHz"): cv.All(
                cv.frequency, cv.Range(min=400e3, max=40e6)
            ),
            cv.Optional(CONF_CARD_DETECT_PIN): pins.gpio_input_pin_schema,
            cv.Optional(CONF_POWER_PIN): pins.gpio_output_pin_schema,
        }
    ),
    esp32.only_on_variant(supported=[esp32.VARIANT_ESP32P4]),
)


async def to_code(config: ConfigType) -> None:
    esp32.include_builtin_idf_component("esp_driver_sdmmc")
    esp32.include_builtin_idf_component("sdmmc")
    var = await cg.new_component(
        config, config[CONF_BUS_WIDTH], int(config[CONF_FREQUENCY] // 1000)
    )
    await cg.add_pin(var.set_card_detect_pin, config.get(CONF_CARD_DETECT_PIN))
    await cg.add_pin(var.set_power_pin, config.get(CONF_POWER_PIN))
