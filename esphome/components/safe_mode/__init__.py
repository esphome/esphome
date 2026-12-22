from esphome import automation, preferences
import esphome.codegen as cg
import esphome.config_validation as cv
from esphome.const import (
    CONF_DISABLED,
    CONF_ID,
    CONF_NUM_ATTEMPTS,
    CONF_REBOOT_TIMEOUT,
    CONF_STORAGE,
    KEY_PAST_SAFE_MODE,
)
from esphome.core import CORE, CoroPriority, coroutine_with_priority
from esphome.cpp_generator import RawExpression
from esphome.types import ConfigType

CODEOWNERS = ["@paulmonigatti", "@jsuanet", "@kbx81"]
DOMAIN = "safe_mode"

CONF_BOOT_IS_GOOD_AFTER = "boot_is_good_after"
CONF_BOOT_IS_GOOD_ON_SHUTDOWN = "boot_is_good_on_shutdown"
CONF_ON_SAFE_MODE = "on_safe_mode"

safe_mode_ns = cg.esphome_ns.namespace("safe_mode")
SafeModeComponent = safe_mode_ns.class_("SafeModeComponent", cg.Component)


def _remove_id_if_disabled(value: ConfigType) -> ConfigType:
    value = value.copy()
    if value[CONF_DISABLED]:
        value.pop(CONF_ID)
    return value


CONFIG_SCHEMA = cv.All(
    cv.Schema(
        {
            cv.GenerateID(): cv.declare_id(SafeModeComponent),
            cv.Optional(
                CONF_BOOT_IS_GOOD_AFTER, default="1min"
            ): cv.positive_time_period_milliseconds,
            cv.Optional(CONF_BOOT_IS_GOOD_ON_SHUTDOWN, default=True): cv.boolean,
            cv.Optional(CONF_DISABLED, default=False): cv.boolean,
            cv.Optional(CONF_NUM_ATTEMPTS, default="10"): cv.positive_not_null_int,
            cv.Optional(
                CONF_REBOOT_TIMEOUT, default="5min"
            ): cv.positive_time_period_milliseconds,
            cv.Optional(CONF_ON_SAFE_MODE): automation.validate_automation({}),
            **preferences.storage_schema(),
        }
    ).extend(cv.COMPONENT_SCHEMA),
    _remove_id_if_disabled,
)


automation.register_apply_action(
    "safe_mode.mark_successful",
    cv.Schema(
        {
            cv.GenerateID(): cv.use_id(SafeModeComponent),
        }
    ),
    automation.ApplyCall("mark_successful()"),
)


_CALLBACK_AUTOMATIONS = (
    automation.CallbackAutomation(CONF_ON_SAFE_MODE, "add_on_safe_mode_callback"),
)


@coroutine_with_priority(CoroPriority.APPLICATION)
async def to_code(config: ConfigType) -> None:
    if not config[CONF_DISABLED]:
        var = await cg.new_component(config)

        if config[CONF_BOOT_IS_GOOD_ON_SHUTDOWN]:
            cg.add_define("USE_SAFE_MODE_BOOT_IS_GOOD_ON_SHUTDOWN")

        if on_safe_mode := config.get(CONF_ON_SAFE_MODE):
            cg.add_define("USE_SAFE_MODE_CALLBACK")
            cg.add_define("ESPHOME_SAFE_MODE_CALLBACK_COUNT", len(on_safe_mode))
            await automation.build_callback_automations(
                var, config, _CALLBACK_AUTOMATIONS
            )

        condition = var.should_enter_safe_mode(
            config[CONF_NUM_ATTEMPTS],
            config[CONF_REBOOT_TIMEOUT],
            config[CONF_BOOT_IS_GOOD_AFTER],
            preferences.is_in_flash(config[CONF_STORAGE]),
        )
        # Wrap in IIFEUnsafeStatement so cpp_main_section emits this
        # component's block flat rather than inside an IIFE lambda —
        # the `return` must exit setup() itself, not just the lambda.
        cg.add(cg.IIFEUnsafeStatement(RawExpression(f"if ({condition}) return")))

    CORE.data[DOMAIN] = {}
    CORE.data[DOMAIN][KEY_PAST_SAFE_MODE] = True
