from esphome import pins
import esphome.codegen as cg
from esphome.components import esp32, esp32_hosted, storage
from esphome.components.const import CONF_POWER_PIN
import esphome.config_validation as cv
from esphome.const import CONF_FREQUENCY
import esphome.final_validate as fv
from esphome.types import ConfigType

CODEOWNERS = ["@martijnbuts"]
DEPENDENCIES = ["esp32"]

CONF_BUS_WIDTH = "bus_width"
CONF_CARD_DETECT_PIN = "card_detect_pin"

sd_mmc_ns = cg.esphome_ns.namespace("sd_mmc")
SdMmc = sd_mmc_ns.class_("SdMmc", storage.BlockDevice, cg.Component)

# Slot 0 of the ESP32-P4 has fixed pins
SLOT = 0
PINS_ONE_LINE = (39, 43, 44)
PINS_FOUR_LINES = (39, 40, 41, 42, 43, 44)


def _claim_pins(config: ConfigType) -> ConfigType:
    """Record the fixed pins as used, so another use of them is reported."""
    for number in PINS_FOUR_LINES if config[CONF_BUS_WIDTH] == 4 else PINS_ONE_LINE:
        pins.internal_gpio_output_pin_schema(number)
    return config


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
    _claim_pins,
)


def _final_validate(config: ConfigType) -> None:
    if len(fv.platform_entries(domain=storage.DOMAIN, platform="sd_mmc")) > 1:
        raise cv.Invalid("Only one SD card can use the SDMMC slot")
    if esp32_hosted.uses_sdmmc_slot(SLOT):
        raise cv.Invalid(
            f"esp32_hosted uses SDMMC slot {SLOT}, which the SD card needs; the co-processor can use slot 1"
        )


FINAL_VALIDATE_SCHEMA = _final_validate


async def to_code(config: ConfigType) -> None:
    esp32.include_builtin_idf_component("esp_driver_sdmmc")
    esp32.include_builtin_idf_component("sdmmc")
    var = await cg.new_component(
        config, config[CONF_BUS_WIDTH], int(config[CONF_FREQUENCY] // 1000)
    )
    await cg.add_pin(var.set_card_detect_pin, config.get(CONF_CARD_DETECT_PIN))
    await cg.add_pin(var.set_power_pin, config.get(CONF_POWER_PIN))
