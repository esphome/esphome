"""Test-only rescue for risky nRF52 flashes on the Adafruit UF2 bootloader (see README.md)."""

import esphome.codegen as cg
from esphome.components.logger import request_log_listener
from esphome.components.zephyr import zephyr_add_prj_conf
import esphome.config_validation as cv
from esphome.const import CONF_ID
from esphome.types import ConfigType

DOMAIN = "nrf_rescue"
DEPENDENCIES = ["nrf52", "logger"]

CONF_DEADLINE = "deadline"
CONF_FLASH_PAGE = "flash_page"
CONF_STACK_INFO = "stack_info"
CONF_ASSERT = "assert"
CONF_LOG_TAIL = "log_tail"
CONF_REPORT_EVERY = "report_every"
CONF_SELF_TEST = "self_test"
CONF_PRJ_CONF = "prj_conf"
CONF_MAX_BOOTS = "max_boots"
CONF_KEEP_RECORD = "keep_record"


def validate_flash_page(value: int) -> int:
    # nRF52840 Adafruit layouts: app from 0x26000/0x27000, settings at 0xF2000, bootloader at 0xF4000
    value = cv.hex_uint32_t(value)
    if value % 0x1000 or not 0x27000 <= value < 0xF2000:
        raise cv.Invalid(
            "flash_page must be a 4 KB aligned page from 0x27000 up to 0xF1000"
        )
    return value


nrf_rescue_ns = cg.esphome_ns.namespace("nrf_rescue")
NrfRescue = nrf_rescue_ns.class_("NrfRescue", cg.Component)

CONFIG_SCHEMA = cv.Schema(
    {
        cv.GenerateID(): cv.declare_id(NrfRescue),
        # 0 disables the timer: only fatal errors, watchdog and lockup resets enter the bootloader
        cv.Optional(CONF_DEADLINE, default="90s"): cv.positive_time_period_seconds,
        # Boots in a row without a power cycle before the next one enters the bootloader (0: off)
        cv.Optional(CONF_MAX_BOOTS, default=5): cv.int_range(min=0, max=1000),
        # A 4 KB page outside the app image, the settings partition and the bootloader
        cv.Optional(CONF_FLASH_PAGE, default=0xF1000): validate_flash_page,
        # The deadline enters the bootloader without saving a record, so a reader keeps the failed build's one
        cv.Optional(CONF_KEEP_RECORD, default=False): cv.boolean,
        cv.Optional(CONF_STACK_INFO, default=True): cv.boolean,
        cv.Optional(CONF_ASSERT, default=False): cv.boolean,
        cv.Optional(CONF_LOG_TAIL, default=True): cv.boolean,
        cv.Optional(CONF_REPORT_EVERY, default="15s"): cv.positive_time_period_seconds,
        # Extra Zephyr Kconfig for experiments, e.g. {USB_NRFX_WORK_QUEUE_STACK_SIZE: 2048}
        cv.Optional(CONF_PRJ_CONF, default={}): cv.Schema(
            {cv.string: cv.Any(cv.boolean, cv.int_, cv.string)}
        ),
        # 10 s after boot: "fault" dereferences a bad pointer, "hang" spins with interrupts locked (watchdog)
        cv.Optional(CONF_SELF_TEST, default="none"): cv.one_of(
            "none", "fault", "hang", lower=True
        ),
    }
).extend(cv.COMPONENT_SCHEMA)


async def to_code(config: ConfigType) -> None:
    var = cg.new_Pvariable(config[CONF_ID])
    await cg.register_component(var, config)
    cg.add_define("NRF_RESCUE_DEADLINE_S", config[CONF_DEADLINE].total_seconds)
    cg.add_define("NRF_RESCUE_FLASH_PAGE", config[CONF_FLASH_PAGE])
    cg.add_define("NRF_RESCUE_MAX_BOOTS", config[CONF_MAX_BOOTS])
    cg.add_define("NRF_RESCUE_REPORT_EVERY_S", config[CONF_REPORT_EVERY].total_seconds)
    if config[CONF_SELF_TEST] != "none":
        cg.add_define("NRF_RESCUE_SELF_TEST_" + config[CONF_SELF_TEST].upper())
    for key, value in config[CONF_PRJ_CONF].items():
        zephyr_add_prj_conf(key, value)
    zephyr_add_prj_conf("THREAD_NAME", True)
    zephyr_add_prj_conf("THREAD_MONITOR", True)
    # the event and fatal hooks read k_thread::stack_info either way
    zephyr_add_prj_conf("THREAD_STACK_INFO", True)
    if config[CONF_STACK_INFO]:
        cg.add_define("NRF_RESCUE_STACK_INFO")
        zephyr_add_prj_conf("INIT_STACKS", True)
    if config[CONF_KEEP_RECORD]:
        cg.add_define("NRF_RESCUE_KEEP_RECORD")
    if config[CONF_ASSERT]:
        zephyr_add_prj_conf("ASSERT", True)
    if config[CONF_LOG_TAIL]:
        request_log_listener()
        cg.add_define("NRF_RESCUE_LOG_TAIL")
