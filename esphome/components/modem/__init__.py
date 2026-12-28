import voluptuous as vol

from esphome import automation, pins
import esphome.codegen as cg
from esphome.components.const import CONF_RTS_PIN
from esphome.components.esp32 import add_idf_component, add_idf_sdkconfig_option
from esphome.components.network import add_use_address, require_ipv4
import esphome.config_validation as cv
from esphome.const import (
    CONF_BAUD_RATE,
    CONF_COMMAND,
    CONF_ENABLE_ON_BOOT,
    CONF_ID,
    CONF_MODEL,
    CONF_ON_CONNECT,
    CONF_ON_DISCONNECT,
    CONF_PIN,
    CONF_REBOOT_TIMEOUT,
    CONF_RX_BUFFER_SIZE,
    CONF_RX_PIN,
    CONF_TX_BUFFER_SIZE,
    CONF_TX_PIN,
    CONF_UPDATE_INTERVAL,
    CONF_USE_ADDRESS,
)
from esphome.core import CORE, ID, coroutine_with_priority
from esphome.coroutine import CoroPriority
from esphome.cpp_generator import MockObj
from esphome.types import ConfigType, TemplateArgsType

# Static so `api:` finds network before its dependency check; a config-dependent
# AUTO_LOAD resolves after that check and fails a cellular-only node
AUTO_LOAD = ["network"]
CODEOWNERS = ["@oarcher"]
CONFLICTS_WITH = ["captive_portal", "ethernet"]
DEPENDENCIES = ["esp32"]
DOMAIN = "modem"

CONF_PIN_CODE = "pin_code"
CONF_APN = "apn"
CONF_CTS_PIN = "cts_pin"
CONF_INIT_AT = "init_at"
CONF_ON_SYNC = "on_sync"
CONF_DTE_BUFFER_SIZE = "dte_buffer_size"
CONF_MODEM_ID = "modem_id"
CONF_POWER_KEY = "power_key"
CONF_SWITCH_ON_TIME = "switch_on_time"
CONF_SWITCH_OFF_TIME = "switch_off_time"
CONF_BOOT_TIME = "boot_time"

esp_modem_ns = cg.global_ns.namespace("esp_modem")

# Model name to the esp_modem factory that drives it
MODEM_MODELS = {
    "BG96": esp_modem_ns.create_BG96_dce,
    "SIM800": esp_modem_ns.create_SIM800_dce,
    "SIM7000": esp_modem_ns.create_SIM7000_dce,
    "SIM7070": esp_modem_ns.create_SIM7070_dce,
    "SIM7080": esp_modem_ns.create_SIM7000_dce,
    "SIM7600": esp_modem_ns.create_SIM7600_dce,
    "SIM7670": esp_modem_ns.create_SIM7600_dce,
    "GENERIC": esp_modem_ns.create_generic_dce,
}
# How long the power key is held low to switch the modem on and off, and how long until its UART answers after
# switching on, from each model's hardware design guide: BG96 V1.4 (on >= 500 ms, off >= 650 ms, UART >= 4.9 s),
# SIM800 V1.10 (on >= 1.2 s, off >= 1.5 s), SIM7000 V1.04 (on >= 1 s, off >= 1.2 s, UART >= 4.5 s), SIM7070
# V1.03 (on >= 1 s, off >= 1.2 s, UART >= 1.8 s), SIM7080G V1.03 (on >= 1 s, off >= 1.2 s, UART >= 2.5 s), SIM7600
# V1.06 (on 500 ms typical, off 2.5 s to 5 s, UART 11 to 12 s) and A7670 V1.00 for the SIM7670 model (on 50 ms
# typical, off >= 2.5 s, UART 11.2 s typical).
# The default off hold has a margin over the minimum, and each model's default boot wait is at least 5 s, since a
# modem sent bytes while it still booted (SIM7070G) stayed silent until switched off; a config may set its own. Models
# missing here need all three times in the config. The last value is the guide's switch-off minimum, which a press
# must stay below whatever the config sets.
POWER_KEY_TIMINGS = {
    "BG96": ("500ms", "1s", "5s", "650ms"),
    "SIM800": ("1200ms", "2s", "5s", "1500ms"),
    "SIM7000": ("1s", "2s", "5s", "1200ms"),
    "SIM7070": ("1s", "2s", "5s", "1200ms"),
    "SIM7080": ("1s", "2s", "5s", "1200ms"),
    "SIM7600": ("500ms", "3s", "15s", "2500ms"),
    "SIM7670": ("100ms", "3s", "15s", "2500ms"),
}

modem_ns = cg.esphome_ns.namespace("modem")
ModemComponent = modem_ns.class_("ModemComponent", cg.Component)

ModemState = modem_ns.enum("ModemState", is_class=True)


def _on_state(conf_key: str, state: str) -> automation.CallbackAutomation:
    return automation.CallbackAutomation(
        conf_key,
        "add_on_state_callback",
        params=[(ModemState, "state")],
        forward=[],
        when=f"state == modem::ModemState::{state}",
    )


def _default_use_address(config: ConfigType) -> ConfigType:
    # The host tools resolve the device through this, like the other network components
    config.setdefault(CONF_USE_ADDRESS, f"{CORE.name}.local")
    return config


_CALLBACK_AUTOMATIONS = (
    _on_state(CONF_ON_CONNECT, "MODEM_STATE_CONNECTED"),
    _on_state(CONF_ON_DISCONNECT, "MODEM_STATE_DISCONNECTING"),
    _on_state(CONF_ON_SYNC, "MODEM_STATE_SYNCED"),
)

# AT_COMMAND_SIZE - 1 in modem_component.h; the buffer keeps one byte for the terminator
MAX_AT_COMMAND_LENGTH = 127


# A SIM PIN is 4 to 8 digits; anything else would spend one of the SIM's attempts. \Z, not $, so a
# trailing newline is refused too
_validate_pin_code = cv.All(
    cv.string_strict,
    vol.Match(r"^[0-9]{4,8}\Z", msg="pin_code must be 4 to 8 digits"),
)
# The IDF UART driver needs more than its 128 byte FIFO; the setters take uint16_t
_UART_BUFFER_SIZE = cv.int_range(min=129, max=65535)

# Bytes sent to a modem that is still booting can leave it silent until switched off
_validate_boot_time = cv.All(
    cv.positive_time_period_milliseconds,
    cv.Range(min=cv.TimePeriod(seconds=1), max=cv.TimePeriod(seconds=60)),
)
# The setter takes uint16_t milliseconds
_POWER_KEY_SCHEMA = cv.maybe_simple_value(
    {
        # Pin expanders are driven from the main loop only; the modem task holds this pin
        cv.Required(CONF_PIN): pins.internal_gpio_output_pin_schema,
        cv.Optional(CONF_SWITCH_ON_TIME): cv.All(
            cv.positive_time_period_milliseconds,
            cv.Range(min=cv.TimePeriod(milliseconds=10), max=cv.TimePeriod(seconds=5)),
        ),
        cv.Optional(CONF_SWITCH_OFF_TIME): cv.All(
            cv.positive_time_period_milliseconds,
            cv.Range(
                min=cv.TimePeriod(milliseconds=100), max=cv.TimePeriod(seconds=10)
            ),
        ),
        cv.Optional(CONF_BOOT_TIME): _validate_boot_time,
    },
    key=CONF_PIN,
)


def _power_key_timings(config: ConfigType) -> ConfigType:
    """Fill the power key times the config leaves out from the model's, and check the press stays below the hold."""
    if (power_key := config.get(CONF_POWER_KEY)) is None:
        return config
    keys = (CONF_SWITCH_ON_TIME, CONF_SWITCH_OFF_TIME, CONF_BOOT_TIME)
    defaults = POWER_KEY_TIMINGS.get(config[CONF_MODEL])
    if defaults is None and any(key not in power_key for key in keys):
        raise cv.Invalid(
            f"The {config[CONF_MODEL]} model has no known power key timings; set "
            f"{CONF_SWITCH_ON_TIME}, {CONF_SWITCH_OFF_TIME} and {CONF_BOOT_TIME} from its hardware design guide",
            path=[CONF_POWER_KEY],
        )
    # A press that switches the modem on must not switch off a modem that is only slow to boot
    if defaults is not None:
        *model_times, switch_off_minimum = defaults
        for key, default in zip(keys, model_times, strict=True):
            power_key.setdefault(key, cv.positive_time_period_milliseconds(default))
        off_minimum = cv.positive_time_period_milliseconds(switch_off_minimum)
        # A shorter hold never switches off a hung modem
        if power_key[CONF_SWITCH_OFF_TIME] < off_minimum:
            raise cv.Invalid(
                f"{CONF_SWITCH_OFF_TIME} must be at least {switch_off_minimum}, the "
                f"{config[CONF_MODEL]}'s shortest hold that switches it off",
                path=[CONF_POWER_KEY, CONF_SWITCH_OFF_TIME],
            )
        if power_key[CONF_SWITCH_ON_TIME] >= off_minimum:
            raise cv.Invalid(
                f"{CONF_SWITCH_ON_TIME} must be shorter than {switch_off_minimum}, the "
                f"{config[CONF_MODEL]}'s shortest hold that switches it off",
                path=[CONF_POWER_KEY, CONF_SWITCH_ON_TIME],
            )
    if power_key[CONF_SWITCH_ON_TIME] >= power_key[CONF_SWITCH_OFF_TIME]:
        raise cv.Invalid(
            f"{CONF_SWITCH_ON_TIME} must be shorter than {CONF_SWITCH_OFF_TIME}",
            path=[CONF_POWER_KEY, CONF_SWITCH_ON_TIME],
        )
    return config


CONFIG_SCHEMA = cv.All(
    cv.Schema(
        {
            cv.GenerateID(): cv.declare_id(ModemComponent),
            cv.Required(CONF_TX_PIN): pins.internal_gpio_output_pin_schema,
            cv.Required(CONF_RX_PIN): pins.internal_gpio_input_pin_schema,
            cv.Optional(CONF_RTS_PIN): pins.internal_gpio_output_pin_schema,
            cv.Optional(CONF_CTS_PIN): pins.internal_gpio_input_pin_schema,
            cv.Optional(CONF_POWER_KEY): _POWER_KEY_SCHEMA,
            cv.Optional(CONF_BAUD_RATE): cv.positive_int,
            cv.Required(CONF_MODEL): cv.one_of(*MODEM_MODELS, upper=True),
            cv.Required(CONF_APN): cv.string,
            cv.Optional(CONF_PIN_CODE): cv.sensitive(_validate_pin_code),
            cv.Optional(CONF_USE_ADDRESS): cv.string_strict,
            # The command count is stored in a byte
            cv.Optional(CONF_INIT_AT): cv.All(
                cv.ensure_list(
                    cv.All(cv.string, cv.ByteLength(max=MAX_AT_COMMAND_LENGTH))
                ),
                cv.Length(max=255),
            ),
            cv.Optional(CONF_ENABLE_ON_BOOT, default=True): cv.boolean,
            cv.Optional(CONF_TX_BUFFER_SIZE, default=1024): _UART_BUFFER_SIZE,
            cv.Optional(CONF_RX_BUFFER_SIZE, default=1024): _UART_BUFFER_SIZE,
            # CMUX keeps 128 bytes of the DTE buffer back, so a smaller buffer could not be read
            cv.Optional(CONF_DTE_BUFFER_SIZE, default=1024): cv.int_range(
                min=256, max=65535
            ),
            cv.Optional(
                CONF_REBOOT_TIMEOUT, default="10min"
            ): cv.positive_time_period_milliseconds,
            # How often the sensor and text_sensor platforms query the modem
            # Each poll is several AT exchanges, so not more often than every 10 s; the top keeps deadlines in int32_t range
            cv.Optional(CONF_UPDATE_INTERVAL, default="60s"): cv.All(
                cv.positive_time_period_milliseconds,
                cv.Range(min=cv.TimePeriod(seconds=10), max=cv.TimePeriod(days=24)),
            ),
            **{
                cv.Optional(a.conf_key): automation.validate_automation({})
                for a in _CALLBACK_AUTOMATIONS
            },
        }
    ).extend(cv.COMPONENT_SCHEMA),
    cv.has_none_or_all_keys(CONF_RTS_PIN, CONF_CTS_PIN),
    _power_key_timings,
    _default_use_address,
    require_ipv4(DOMAIN),
)


MODEM_ID_SCHEMA = automation.maybe_simple_id(
    {cv.GenerateID(): cv.use_id(ModemComponent)}
)
SEND_AT_SCHEMA = cv.maybe_simple_value(
    {
        cv.GenerateID(): cv.use_id(ModemComponent),
        cv.Required(CONF_COMMAND): cv.templatable(
            cv.All(cv.string, cv.ByteLength(max=MAX_AT_COMMAND_LENGTH))
        ),
    },
    key=CONF_COMMAND,
)

for _name in ("enable", "disable"):
    automation.register_apply_action(
        f"modem.{_name}", MODEM_ID_SCHEMA, automation.ApplyCall(f"{_name}()")
    )
_send_at_builder = automation.apply_action_builder(
    "modem.send_at",
    SEND_AT_SCHEMA,
    # A constant renders as a literal and takes the const char * overload; a lambda returns std::string
    automation.ApplyField(CONF_COMMAND, "send_at", cg.std_string),
)


@automation.register_action(
    "modem.send_at", automation.ApplyAction, SEND_AT_SCHEMA, synchronous=True
)
async def send_at_to_code(
    config: ConfigType,
    action_id: ID,
    template_arg: cg.TemplateArguments,
    args: TemplateArgsType,
) -> MockObj:
    cg.add_define("USE_MODEM_SEND_AT")
    return await _send_at_builder(config, action_id, template_arg, args)


automation.register_apply_condition(
    "modem.connected", MODEM_ID_SCHEMA, "is_connected()"
)
automation.register_apply_condition("modem.enabled", MODEM_ID_SCHEMA, "is_enabled()")


@coroutine_with_priority(CoroPriority.COMMUNICATION)
async def to_code(config: ConfigType) -> None:
    add_idf_component(name="espressif/esp_modem", ref="2.1.0")

    add_idf_sdkconfig_option("CONFIG_LWIP_PPP_SUPPORT", True)
    # LCP echo probes notice a modem that went away without a word, which ends the PPP session
    add_idf_sdkconfig_option("CONFIG_LWIP_ENABLE_LCP_ECHO", True)
    add_idf_sdkconfig_option("CONFIG_ESP_MODEM_CMUX_DELAY_AFTER_DLCI_SETUP", 500)
    add_idf_sdkconfig_option(
        "CONFIG_ESP_MODEM_CMUX_USE_SHORT_PAYLOADS_ONLY", True
    )  # Slower but more reliable

    cg.add_define("USE_MODEM")

    model = config[CONF_MODEL]
    factory = MODEM_MODELS[model]
    tx = await cg.gpio_pin_expression(config[CONF_TX_PIN])
    rx = await cg.gpio_pin_expression(config[CONF_RX_PIN])
    var = cg.new_Pvariable(config[CONF_ID], tx, rx, model, factory, config[CONF_APN])

    cg.add(var.set_reboot_timeout(config[CONF_REBOOT_TIMEOUT]))
    add_use_address(var, config[CONF_USE_ADDRESS])
    if (pin_code := config.get(CONF_PIN_CODE)) is not None:
        cg.add_define("USE_MODEM_PIN_CODE")
        cg.add(var.set_pin_code(pin_code))

    if config[CONF_ENABLE_ON_BOOT]:
        cg.add(var.enable())

    if init_at := config.get(CONF_INIT_AT):
        # The commands are literals in flash; the component keeps a pointer to the array
        arr = cg.shared_progmem_array(
            "modem_init_at", cg.const_char_ptr, cg.ArrayInitializer(*init_at)
        )
        cg.add(var.set_init_at_commands(arr, len(init_at)))

    if (power_key := config.get(CONF_POWER_KEY)) is not None:
        cg.add_define("USE_MODEM_POWER_KEY")
        pin = await cg.gpio_pin_expression(power_key[CONF_PIN])
        cg.add(
            var.set_power_key(
                pin,
                power_key[CONF_SWITCH_ON_TIME],
                power_key[CONF_SWITCH_OFF_TIME],
                power_key[CONF_BOOT_TIME],
            )
        )

    await cg.add_pin(var.set_rts_pin, config.get(CONF_RTS_PIN))
    await cg.add_pin(var.set_cts_pin, config.get(CONF_CTS_PIN))

    cg.add_optional(var.set_baud_rate, config.get(CONF_BAUD_RATE))
    cg.add(var.set_rx_buffer_size(config[CONF_RX_BUFFER_SIZE]))
    cg.add(var.set_tx_buffer_size(config[CONF_TX_BUFFER_SIZE]))
    cg.add(var.set_dte_buffer_size(config[CONF_DTE_BUFFER_SIZE]))

    await automation.build_callback_automations(var, config, _CALLBACK_AUTOMATIONS)

    # The setter only exists with a polling platform; request_polling() calls it then
    await cg.register_component(
        var, {k: v for k, v in config.items() if k != CONF_UPDATE_INTERVAL}
    )


def request_polling(hub: MockObj) -> None:
    """Have the modem task query the modem every update_interval for the sensor platforms."""
    cg.add_define("USE_MODEM_POLL")
    cg.add(hub.set_update_interval(CORE.config[DOMAIN][CONF_UPDATE_INTERVAL]))
